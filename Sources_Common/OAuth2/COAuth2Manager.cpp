/*
    Copyright (c) 2026 Mulberry contributors. All rights reserved.

    Licensed under the Apache License, Version 2.0 (the "License");
    you may not use this file except in compliance with the License.
    You may obtain a copy of the License at

        http://www.apache.org/licenses/LICENSE-2.0

    Unless required by applicable law or agreed to in writing, software
    distributed under the License is distributed on an "AS IS" BASIS,
    WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
    See the License for the specific language governing permissions and
    limitations under the License.
*/

#include "COAuth2Manager.h"

#include "COAuth2ErrorAdvice.h"

#include "Blocking.h"
#include "CSecretStore.h"
#include "IoContext.h"
#include "MainThread.h"
#include "MxExecution.h"

#include <algorithm>
#include <exception>
#include <utility>

namespace async = mulberry::async;

// The refresh (or sign-in) in progress for an entry, and its result for the
// callers waiting for it
struct COAuth2Manager::Pending
{
	bool			done = false;
	bool			signing_in = false;		// the sign-in started: quiet callers stop waiting
	EMode			mode = eQuiet;
	std::string		scopes_key;
	Result			result;
};

// One (provider, user).  Its fields are read and written under mLock; only
// the entry's I/O thread calls the keyring and the token endpoint for it.
struct COAuth2Manager::Entry
{
	std::string								key;		// secretkeys::RefreshToken()
	bool									loaded = false;	// the keyring was read
	std::string								refresh_token;
	std::map<std::string, oauth2::Tokens>	access;		// by scopes key
	std::time_t								signed_in_at = 0;	// the last sign-in
	std::shared_ptr<Pending>				pending;
	std::unique_ptr<async::IoContext>		io;			// created with the first request
};

struct COAuth2Manager::Scope
{
	mx::counting_scope scope;
};

namespace
{

std::string ScopesKey(const std::vector<std::string>& scopes)
{
	std::string key;
	for (const std::string& scope : scopes)
		key += (key.empty() ? "" : " ") + scope;
	return key;
}

std::string ProviderName(const oauth2::Provider& provider)
{
	return provider.name.empty() ? provider.id : provider.name;
}

COAuth2Manager::Result Failure(COAuth2Manager::EStatus status, const std::string& message,
	const oauth2::TokenError& error = oauth2::TokenError())
{
	COAuth2Manager::Result result;
	result.status = status;
	result.error = error;
	result.message = message;
	return result;
}

// A failed token request, as a result; then what the provider's error
// means and where the registration guide explains it (task 6.4)
COAuth2Manager::Result FromError(const COAuth2Manager::Request& request, const oauth2::TokenError& error,
	const char* what)
{
	const std::string provider = ProviderName(request.provider);
	const std::string detail = error.message.empty() ? std::string(oauth2::KindName(error.kind)) : error.message;
	COAuth2Manager::Result result;
	if (error.kind == oauth2::TokenError::Kind::Cancelled)
		return Failure(COAuth2Manager::eCancelled, std::string(what) + " to " + provider + " was cancelled.", error);
	if (error.IsClientProblem())
		result = Failure(COAuth2Manager::eClientProblem, provider + " refused the OAuth2 client of " + request.user +
			": " + detail, error);
	else if (error.RequiresSignIn())
		result = Failure(COAuth2Manager::eSignInRequired, provider + " refused the sign-in of " + request.user +
			": sign in again (" + detail + ").", error);
	else
		result = Failure(COAuth2Manager::eFailed, std::string(what) + " to " + provider + " for " + request.user +
			" failed: " + detail, error);

	const std::string advice = COAuth2ErrorAdvice::ForError(request.provider, error);
	if (!advice.empty())
	{
		const char last = result.message.empty() ? '.' : result.message.back();
		result.message += std::string(last == '.' ? " " : ". ") + advice;
	}
	return result;
}

// What the service is called in messages
std::string ServiceText(const COAuth2Manager::Request& request)
{
	if (request.service == oauth2::cScopeCalendar)
		return "the calendar";
	if (request.service == oauth2::cScopeContacts)
		return "the contacts";
	if (request.service == oauth2::cScopeMail)
		return "the mail";
	return "this service";
}

// The grant includes the service's scopes (task 5.3): the answer lists the
// scopes granted, when they differ from those asked for (RFC 6749 5.1)
bool Granted(const COAuth2Manager::Request& request, const oauth2::TokenResponse& response)
{
	if (!response.scope_given)
		return true;
	for (const std::string& scope : request.required_scopes)
	{
		if (std::find(response.scopes.begin(), response.scopes.end(), scope) == response.scopes.end())
			return false;
	}
	return true;
}

std::string NotGrantedText(const COAuth2Manager::Request& request)
{
	return "Access to " + ServiceText(request) + " of " + request.user + " was not granted at the sign-in to " +
		ProviderName(request.provider) + ".";
}

} // namespace

COAuth2Manager::COAuth2Manager(Backend backend)
	: mBackend(std::move(backend)), mScope(new Scope)
{
	if (mBackend.lifetime > 0 && mBackend.lifetime / 4 < mMargin)
		mMargin = mBackend.lifetime / 4;
}

COAuth2Manager::~COAuth2Manager()
{
	{
		std::lock_guard<std::mutex> guard(mLock);
		mClosing = true;
	}
	mDone.notify_all();

	// The callers waiting return "cancelled"
	{
		std::unique_lock<std::mutex> lock(mLock);
		mDone.wait(lock, [this] { return mCallers == 0; });
	}

	// What runs sees its stop token (the HTTP request ends as cancelled);
	// then the I/O threads are joined with the entries
	mScope->scope.request_stop();
	mx::this_thread::sync_wait(mScope->scope.join());
	mEntries.clear();
}

std::time_t COAuth2Manager::Now() const
{
	return mBackend.now ? mBackend.now() : std::time(nullptr);
}

unsigned long COAuth2Manager::GetRequestCount() const
{
	std::lock_guard<std::mutex> guard(mLock);
	return mRequests;
}

COAuth2Manager::Result COAuth2Manager::GetAccessToken(const Request& request, bool interactive, std::stop_token stop)
{
	return Get(request, interactive ? eInteractive : eQuiet, stop);
}

COAuth2Manager::Result COAuth2Manager::SignIn(const Request& request, std::stop_token stop)
{
	return Get(request, eForceSignIn, stop);
}

COAuth2Manager::Result COAuth2Manager::Get(const Request& request, EMode mode, std::stop_token stop)
{
	const bool interactive = mode != eQuiet;
	// The main thread would wait for itself when a sign-in needs the user
	// interface (rule R5)
	if (async::InMainThread())
		return Failure(eFailed, "Internal error: an OAuth2 access token was asked for on the main thread.");
	if (request.provider.id.empty() || request.user.empty())
		return Failure(eFailed, "Internal error: an OAuth2 access token was asked for without a provider or a user.");

	const std::string key = secretkeys::RefreshToken(request.provider.id, request.user);
	const std::string scopes_key = ScopesKey(request.scopes);

	std::unique_lock<std::mutex> lock(mLock);
	struct Caller
	{
		COAuth2Manager& mManager;
		explicit Caller(COAuth2Manager& manager) : mManager(manager) { ++mManager.mCallers; }
		~Caller() { --mManager.mCallers; mManager.mDone.notify_all(); }		// mLock held
	} caller(*this);
	while (true)
	{
		if (mClosing)
			return Failure(eCancelled, "Cancelled: the application is quitting.");

		std::unique_ptr<Entry>& slot = mEntries[key];
		if (!slot)
		{
			slot.reset(new Entry);
			slot->key = key;
		}
		Entry& entry = *slot;

		// A token in memory, not about to expire; for a new sign-in, only
		// when one was just made
		std::map<std::string, oauth2::Tokens>::const_iterator found = entry.access.find(scopes_key);
		const bool recent_sign_in = entry.signed_in_at != 0 && Now() - entry.signed_in_at < 60;
		if (found != entry.access.end() && !found->second.NeedsRefresh(Now(), mMargin) &&
			(mode != eForceSignIn || recent_sign_in))
		{
			Result result;
			result.status = eOK;
			result.access_token = found->second.access_token;
			result.source = eFromMemory;
			return result;
		}

		// Join the refresh in progress, or start one
		std::shared_ptr<Pending> pending = entry.pending;
		if (!pending)
		{
			pending = std::make_shared<Pending>();
			pending->mode = mode;
			pending->scopes_key = scopes_key;
			entry.pending = pending;
			if (!entry.io)
				entry.io.reset(new async::IoContext("oauth2 " + request.provider.id));
			++mRequests;

			auto work = mx::starts_on(entry.io->GetScheduler(), async::Blocking(
				[this, &entry, request, mode, pending](std::stop_token work_stop) noexcept
				{
					Result result;
					try
					{
						result = Obtain(entry, request, mode, work_stop);
					}
					catch (const std::exception& e)
					{
						result = Failure(eFailed, std::string("Internal error in the OAuth2 token manager: ") + e.what());
					}
					catch (...)
					{
						result = Failure(eFailed, "Internal error in the OAuth2 token manager.");
					}
					std::lock_guard<std::mutex> guard(mLock);
					pending->result = std::move(result);
					pending->done = true;
					if (entry.pending == pending)
						entry.pending.reset();
					mDone.notify_all();
				}))
				| mx::upon_error([](std::exception_ptr) noexcept {});
			mx::spawn(std::move(work), mScope->scope.get_token());
		}

		// A quiet caller does not wait for a sign-in: its dialog may need this
		// caller's thread (the main thread's quiet try, which then asks
		// interactively and joins it)
		if (!mDone.wait(lock, stop, [this, &pending, interactive]
			{ return pending->done || mClosing || (!interactive && pending->signing_in); }))
			return Failure(eCancelled, "Cancelled.");
		if (!pending->done && !mClosing)
			return Failure(eSignInRequired, "A sign-in of " + request.user + " to " +
				ProviderName(request.provider) + " is in progress.");
		if (!pending->done)
			return Failure(eCancelled, "Cancelled: the application is quitting.");

		const Result& result = pending->result;

		// A sign-in is needed, but the one that finished could not ask for
		// it: this caller may
		if (result.status == eSignInRequired && interactive && pending->mode == eQuiet)
			continue;

		// A new sign-in asked for, but the one that finished was a refresh
		if (mode == eForceSignIn && pending->mode != eForceSignIn)
			continue;

		// The refresh made for these scopes, or a failure that a refresh for
		// other scopes would meet too
		if (pending->scopes_key == scopes_key || result.status != eOK)
			return result;

		// Done for other scopes: the refresh token is now known, the token in
		// memory is looked at again
	}
}

COAuth2Manager::Result COAuth2Manager::Obtain(Entry& entry, const Request& request, EMode mode,
	std::stop_token stop)
{
	const std::string scopes_key = ScopesKey(request.scopes);
	const bool interactive = mode != eQuiet;
	if (mode == eForceSignIn)
		return SignIn(entry, request, scopes_key, stop);

	// The refresh token, from the keyring the first time
	std::string refresh_token;
	bool loaded = false;
	{
		std::lock_guard<std::mutex> guard(mLock);
		refresh_token = entry.refresh_token;
		loaded = entry.loaded;
	}
	if (!loaded)
	{
		std::string stored;
		if (mBackend.get_secret && mBackend.get_secret(entry.key, stored))
			refresh_token = stored;
		std::lock_guard<std::mutex> guard(mLock);
		entry.refresh_token = refresh_token;
		entry.loaded = true;
	}

	if (refresh_token.empty())
	{
		if (interactive)
			return SignIn(entry, request, scopes_key, stop);
		return Failure(eSignInRequired, request.user + " is not signed in to " + ProviderName(request.provider) + ".");
	}

	oauth2::HttpSettings settings = mBackend.http;
	settings.stop = stop;
	oauth2::TokenResponse response;
	oauth2::TokenError error;
	const oauth2::TokenEndpoint endpoint = oauth2::TokenEndpointOf(request.provider);
	const bool refreshed = mBackend.refresh ?
		mBackend.refresh(endpoint, refresh_token, request.scopes, settings, response, error) :
		oauth2::RefreshToken(endpoint, refresh_token, request.scopes, settings, response, error);

	// The grant does not include the service (task 5.3): a grant made before
	// one consent covered every service, or the service unticked at the
	// sign-in.  The provider refuses the scopes (invalid_scope), or leaves
	// them out of its answer.  Interactive: a new sign-in is offered, with
	// the reason; quiet: the failure.
	if ((refreshed && !Granted(request, response)) ||
		(!refreshed && (error.kind == oauth2::TokenError::Kind::OAuth) && (error.error == "invalid_scope")))
	{
		const std::string text = NotGrantedText(request);
		if (interactive)
		{
			Request asked = request;
			asked.sign_in_reason = text + "\n\nSign in again, and allow every access on " +
				ProviderName(request.provider) + "'s page?";
			return SignIn(entry, asked, scopes_key, stop);
		}
		return Failure(eScopeNotGranted, text);
	}

	if (refreshed)
	{
		Keep(entry, scopes_key, response);
		Result result;
		result.status = eOK;
		result.access_token = response.access_token;
		result.source = eRefreshed;
		return result;
	}

	// Expired, revoked or already used: forgotten, here and in the keyring
	if (error.RequiresSignIn())
	{
		{
			std::lock_guard<std::mutex> guard(mLock);
			if (entry.refresh_token == refresh_token)
			{
				entry.refresh_token.clear();
				entry.access.clear();
			}
		}
		if (mBackend.remove_secret)
			mBackend.remove_secret(entry.key);
		if (interactive)
			return SignIn(entry, request, scopes_key, stop);
	}
	return FromError(request, error, "The token request");
}

COAuth2Manager::Result COAuth2Manager::SignIn(Entry& entry, const Request& request, const std::string& scopes_key,
	std::stop_token stop)
{
	if (!mBackend.sign_in)
		return Failure(eSignInRequired, request.user + " is not signed in to " + ProviderName(request.provider) + ".");

	// Quiet callers waiting for this request stop waiting (Get())
	{
		std::lock_guard<std::mutex> guard(mLock);
		if (entry.pending)
			entry.pending->signing_in = true;
	}
	mDone.notify_all();

	oauth2::TokenResponse response;
	oauth2::TokenError error;
	if (!mBackend.sign_in(request, stop, response, error))
	{
		Result result = FromError(request, error, "The sign-in");
		if (result.status == eSignInRequired)		// the code refused: the sign-in failed
			result.status = eFailed;
		return result;
	}
	Keep(entry, scopes_key, response);
	{
		std::lock_guard<std::mutex> guard(mLock);
		entry.signed_in_at = Now();
	}

	// The service unticked at this sign-in (task 5.3): the refresh token is
	// kept for the other services, not the access token for this one
	if (!Granted(request, response))
	{
		{
			std::lock_guard<std::mutex> guard(mLock);
			entry.access.erase(scopes_key);
		}
		return Failure(eScopeNotGranted, NotGrantedText(request) + " Allow it on " + ProviderName(request.provider) +
			"'s page at the next sign-in (the account's Sign In Now in the preferences).");
	}

	Result result;
	result.status = eOK;
	result.access_token = response.access_token;
	result.source = eSignedIn;
	return result;
}

void COAuth2Manager::Keep(Entry& entry, const std::string& scopes_key, const oauth2::TokenResponse& response)
{
	oauth2::Tokens tokens;
	bool rotated = false;
	{
		std::lock_guard<std::mutex> guard(mLock);
		tokens.refresh_token = entry.refresh_token;
		rotated = oauth2::UpdateTokens(tokens, response);

		// Debug: a shorter believed lifetime (task 4.3)
		if (mBackend.lifetime > 0)
		{
			const std::time_t received = response.received_at != 0 ? response.received_at : Now();
			const std::time_t believed = received + mBackend.lifetime;
			if (tokens.expires_at == 0 || believed < tokens.expires_at)
				tokens.expires_at = believed;
		}
		entry.refresh_token = tokens.refresh_token;
		entry.loaded = true;
		tokens.refresh_token.clear();		// kept once, in the entry
		entry.access[scopes_key] = tokens;
	}

	// A new refresh token replaces the old one in the keyring; when it cannot
	// be stored (no keyring, the migration declined) it is kept in memory
	// for the session
	if (rotated && mBackend.set_secret)
	{
		std::string refresh_token;
		{
			std::lock_guard<std::mutex> guard(mLock);
			refresh_token = entry.refresh_token;
		}
		mBackend.set_secret(entry.key, refresh_token);
	}
}

COAuth2Manager::Result COAuth2Manager::SignOut(const Request& request, bool revoke, std::stop_token stop)
{
	if (async::InMainThread())
		return Failure(eFailed, "Internal error: an OAuth2 sign-out was asked for on the main thread.");
	if (request.provider.id.empty() || request.user.empty())
		return Failure(eFailed, "Internal error: an OAuth2 sign-out was asked for without a provider or a user.");
	const std::string provider = ProviderName(request.provider);
	const std::string key = secretkeys::RefreshToken(request.provider.id, request.user);

	// Counted as a caller: the destructor waits for it
	std::string refresh_token;
	bool loaded = false;
	{
		std::unique_lock<std::mutex> lock(mLock);
		++mCallers;
		struct Leave
		{
			COAuth2Manager& mManager;
			~Leave() { --mManager.mCallers; mManager.mDone.notify_all(); }		// mLock held
		} leave{*this};

		std::unique_ptr<Entry>& slot = mEntries[key];
		if (!slot)
		{
			slot.reset(new Entry);
			slot->key = key;
		}
		Entry& entry = *slot;

		// A refresh or a sign-in in progress ends first: its tokens would be
		// kept after the sign-out
		if (!mDone.wait(lock, stop, [this, &entry] { return !entry.pending || mClosing; }))
			return Failure(eCancelled, "Cancelled.");
		if (mClosing)
			return Failure(eCancelled, "Cancelled: the application is quitting.");

		refresh_token = entry.refresh_token;
		loaded = entry.loaded;
		entry.refresh_token.clear();
		entry.access.clear();
		entry.signed_in_at = 0;
		entry.loaded = true;		// nothing to read from the keyring any more
		++mCallers;					// kept for the steps below, without the lock
	}
	struct Done
	{
		COAuth2Manager& mManager;
		~Done()
		{
			std::lock_guard<std::mutex> guard(mManager.mLock);
			--mManager.mCallers;
			mManager.mDone.notify_all();
		}
	} done{*this};

	// The keyring's copy: read for the revocation if it was never loaded,
	// then removed
	if (!loaded && mBackend.get_secret)
	{
		std::string stored;
		if (mBackend.get_secret(key, stored))
			refresh_token = stored;
	}
	if (mBackend.remove_secret)
		mBackend.remove_secret(key);

	Result result;
	result.status = eOK;
	if (refresh_token.empty())
	{
		result.message = request.user + " was not signed in to " + provider + " on this computer.";
		return result;
	}

	const std::string every = " Every account of " + request.user + " at " + provider +
		" asks to sign in again at its next connection; connections already open stay open until they close.";
	const std::string removed = "Signed out " + request.user + " from " + provider +
		": the authorization is removed from this computer";
	if (request.provider.revocation_endpoint.empty())
	{
		const std::string manage = COAuth2ErrorAdvice::ManageAccess(request.provider);
		result.message = removed + "." + every + " " + provider +
			" offers applications no way to revoke it: the access stays listed in the account's settings" +
			(manage.empty() ? std::string(".") : ". " + manage);
		return result;
	}
	if (!revoke)
	{
		// This computer only: the grant stays at the provider
		const std::string manage = COAuth2ErrorAdvice::ManageAccess(request.provider);
		result.message = removed + "; it stays granted at " + provider + " (not revoked)." + every +
			(manage.empty() ? std::string() : " To revoke it later: Sign Out and Revoke. " + manage);
		return result;
	}

	oauth2::HttpSettings settings = mBackend.http;
	settings.stop = stop;
	oauth2::TokenError error;
	const bool revoked = mBackend.revoke ? mBackend.revoke(request.provider, refresh_token, settings, error) :
		oauth2::RevokeToken(request.provider, refresh_token, std::string(), settings, error);
	if (revoked)
	{
		result.message = removed + " and revoked at " + provider + "." + every;
		return result;
	}
	const std::string manage = COAuth2ErrorAdvice::ManageAccess(request.provider);
	result.status = error.kind == oauth2::TokenError::Kind::Cancelled ? eCancelled : eFailed;
	result.error = error;
	result.message = removed + ", but revoking it at " + provider + " failed: " +
		(error.message.empty() ? std::string(oauth2::KindName(error.kind)) : error.message) + "." + every +
		(manage.empty() ? std::string() : " " + manage);
	return result;
}

void COAuth2Manager::InvalidateAccessToken(const std::string& provider, const std::string& user,
	const std::string& access_token)
{
	std::lock_guard<std::mutex> guard(mLock);
	std::map<std::string, std::unique_ptr<Entry>>::iterator found =
		mEntries.find(secretkeys::RefreshToken(provider, user));
	if (found == mEntries.end())
		return;
	std::map<std::string, oauth2::Tokens>& access = found->second->access;
	for (std::map<std::string, oauth2::Tokens>::iterator it = access.begin(); it != access.end(); )
	{
		if (it->second.access_token == access_token)
			it = access.erase(it);
		else
			++it;
	}
}
