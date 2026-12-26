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

#include "COAuth2Tokens.h"

#include "AppScope.h"
#include "Blocking.h"
#include "CAppIdentity.h"
#include "CAuthenticator.h"
#include "CINETAccount.h"
#include "CMailControl.h"
#include "COAuth2AccountClient.h"
#include "COAuth2Providers.h"
#include "CPasswordManager.h"
#include "CSecretForms.h"
#include "CTimingLog.h"
#include "IoContext.h"
#include "MainLoop.h"
#include "ThreadStop.h"
#include "WaitPumping.h"

#include "oauth2/Sasl.h"

#include <atomic>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <condition_variable>
#include <exception>
#include <memory>
#include <mutex>

namespace async = mulberry::async;

namespace
{

std::mutex sLock;
std::unique_ptr<COAuth2Manager> sManager;
COAuth2Tokens::SignInHandler sSignIn;
std::unique_ptr<async::IoContext> sWaits;		// GetAccessTokenAsync()'s waits
bool sStopped = false;

// One sign-in at a time (async plan 9.7).  Each provider's sign-ins run on
// its own manager thread, so two providers may ask at once (accounts started
// together); the sign-in dialog runs the work posted to the main thread in
// its loop, so a second dialog would open inside the first, which could not
// end before it.  Created once, never destroyed (used until the threads
// are joined at quit, rule of 10.7 R11)
struct SSignInTurn
{
	std::mutex						mLock;
	std::condition_variable_any		mFree;
	bool							mTaken = false;
};

SSignInTurn& SignInTurn()
{
	static SSignInTurn* sTurn = new SSignInTurn;
	return *sTurn;
}

// Waits for the turn; false: stopped meanwhile
bool TakeSignInTurn(std::stop_token stop, const std::string& provider)
{
	SSignInTurn& turn = SignInTurn();
	const std::chrono::steady_clock::time_point start = std::chrono::steady_clock::now();
	bool waited = false;
	{
		std::unique_lock<std::mutex> lock(turn.mLock);
		waited = turn.mTaken;
		if (!turn.mFree.wait(lock, stop, [&turn]() { return !turn.mTaken; }))
			return false;
		turn.mTaken = true;
	}
	if (waited)
		timinglog::Write("oauth2", "sign-in turn", std::chrono::steady_clock::now() - start,
			"provider \"" + provider + "\": waited for another sign-in");
	return true;
}

void GiveSignInTurn()
{
	SSignInTurn& turn = SignInTurn();
	{
		std::lock_guard<std::mutex> lock(turn.mLock);
		turn.mTaken = false;
	}
	turn.mFree.notify_all();
}

// The handler of the GUI layer, read when the sign-in starts; one at a time
bool SignIn(const COAuth2Manager::Request& request, std::stop_token stop, oauth2::TokenResponse& response,
	oauth2::TokenError& error)
{
	COAuth2Tokens::SignInHandler handler;
	{
		std::lock_guard<std::mutex> guard(sLock);
		handler = sSignIn;
	}
	if (!handler)
	{
		error.kind = oauth2::TokenError::Kind::Config;
		error.message = "no sign-in is possible here";
		return false;
	}

	// Stopped while another sign-in ran (quitting, the account logged off)
	if (!TakeSignInTurn(stop, request.provider.id))
	{
		error = oauth2::TokenError();
		error.kind = oauth2::TokenError::Kind::Cancelled;
		error.message = "cancelled";
		return false;
	}
	struct SGiveTurn
	{
		~SGiveTurn() { GiveSignInTurn(); }
	} give_turn;
	return handler(request, stop, response, error);
}

// The keyring of the run (CPasswordManager): none before it is chosen, or
// with --no-keyring the session's memory
bool GetSecret(const std::string& key, std::string& value)
{
	CPasswordManager* manager = CPasswordManager::GetManager();
	cdstring secret;
	if (manager == NULL || !manager->GetSecret(key.c_str(), secret))
		return false;
	value = secret.c_str();
	return true;
}

bool SetSecret(const std::string& key, const std::string& value)
{
	CPasswordManager* manager = CPasswordManager::GetManager();
	return manager != NULL && manager->SetSecret(key.c_str(), value.c_str());
}

bool RemoveSecret(const std::string& key)
{
	CPasswordManager* manager = CPasswordManager::GetManager();
	return manager != NULL && manager->RemoveSecret(key.c_str());
}

} // namespace

COAuth2Manager* COAuth2Tokens::Manager()
{
	std::lock_guard<std::mutex> guard(sLock);
	if (sStopped)
		return NULL;
	if (!sManager)
	{
		COAuth2Manager::Backend backend;
		backend.get_secret = GetSecret;
		backend.set_secret = SetSecret;
		backend.remove_secret = RemoveSecret;
		backend.sign_in = SignIn;

		// Debug switch (task 4.3): MULBERRY_OAUTH2_LIFETIME=<seconds> makes
		// tokens believed to expire sooner; each refresh is then noted on
		// standard error
		const char* lifetime = ::getenv(CAppIdentity::EnvironmentVariable("OAUTH2_LIFETIME").c_str());
		if (lifetime != NULL && ::atol(lifetime) > 0)
		{
			backend.lifetime = ::atol(lifetime);
			const std::string app = CAppIdentity::Get().name;
			std::fprintf(stderr, "%s: OAuth2 tokens believed to expire after %ld s (OAUTH2_LIFETIME)\n",
				app.c_str(), backend.lifetime);
			backend.refresh = [app](const oauth2::TokenEndpoint& endpoint, const std::string& refresh_token,
				const std::vector<std::string>& scopes, const oauth2::HttpSettings& settings,
				oauth2::TokenResponse& response, oauth2::TokenError& error)
			{
				const bool ok = oauth2::RefreshToken(endpoint, refresh_token, scopes, settings, response, error);
				if (ok)
					std::fprintf(stderr, "%s: OAuth2 token refreshed (%s)\n", app.c_str(), endpoint.url.c_str());
				else
					std::fprintf(stderr, "%s: OAuth2 refresh failed: %s\n", app.c_str(), error.message.c_str());
				return ok;
			};
		}

		sManager.reset(new COAuth2Manager(backend));
	}
	return sManager.get();
}

void COAuth2Tokens::Stop()
{
	std::unique_ptr<COAuth2Manager> manager;
	std::unique_ptr<async::IoContext> waits;
	{
		std::lock_guard<std::mutex> guard(sLock);
		sStopped = true;
		manager.swap(sManager);
		waits.swap(sWaits);
		sSignIn = SignInHandler();
	}
	// Outside the lock: the manager waits for its work; the waits were in
	// the application's scope, joined by Shutdown()
	manager.reset();
	waits.reset();
}

void COAuth2Tokens::SetSignInHandler(SignInHandler handler)
{
	std::lock_guard<std::mutex> guard(sLock);
	sSignIn = std::move(handler);
}

COAuth2SignIn::Settings COAuth2Tokens::SignInSettings()
{
	COAuth2SignIn::Settings settings;
	settings.app_name = CAppIdentity::Get().name;
	settings.timeout = 300;

	// Debug switch (task 6.2): the browser cannot come back, the URL it
	// ends on must be pasted
	static const bool sNoListener = []()
	{
		const std::string name = CAppIdentity::EnvironmentVariable("OAUTH2_NO_LISTENER");
		const char* value = ::getenv(name.c_str());
		const bool set = value != NULL && *value != 0 && std::string(value) != "0";
		if (set)
			std::fprintf(stderr, "%s: %s is set: the browser's sign-ins do not come back, paste the URL\n",
				CAppIdentity::Get().name.c_str(), name.c_str());
		return set;
	}();
	settings.listen = !sNoListener;
	return settings;
}

namespace
{

// The manager's work on an I/O thread (callers of the manager are never the
// main thread), then done on the main thread, unless the application quits
// first.  False when nothing was started.
template <class Work>
bool RunAsync(COAuth2Manager* manager, std::unique_ptr<async::IoContext>& waits, std::mutex& lock,
	std::stop_token stop, Work work, std::function<void(const COAuth2Manager::Result& result)> done)
{
	async::IoContext* io = NULL;
	{
		std::lock_guard<std::mutex> guard(lock);
		if (manager != NULL && !waits)
			waits.reset(new async::IoContext("oauth2 waits"));
		io = waits.get();
	}
	if (manager == NULL || io == NULL)
		return false;

	typedef COAuth2Manager::Result Result;
	auto wait = mx::starts_on(io->GetScheduler(), async::Blocking(
		[manager, work, stop](std::stop_token scope_stop)
		{
			// Either stop ends the wait: the caller's, or the application's
			std::stop_source both;
			std::stop_callback caller(stop, [&both]() { both.request_stop(); });
			std::stop_callback application(scope_stop, [&both]() { both.request_stop(); });
			return work(manager, both.get_token());
		}))
		| mx::upon_error([](std::exception_ptr) noexcept
		{
			Result result;
			result.message = "Internal error in the OAuth2 token manager.";
			return result;
		})
		| mx::continues_on(async::Main().GetScheduler())
		| mx::then([done](Result result) noexcept
		{
			try
			{
				done(result);
			}
			catch (...)
			{
				async::ReportException(std::current_exception());
			}
		});
	mx::spawn(std::move(wait), async::AppScope().get_token());
	return true;
}

} // namespace

bool COAuth2Tokens::GetAccessTokenAsync(const COAuth2Manager::Request& request, bool interactive,
	std::stop_token stop, std::function<void(const COAuth2Manager::Result& result)> done)
{
	return RunAsync(Manager(), sWaits, sLock, stop,
		[request, interactive](COAuth2Manager* manager, std::stop_token both)
		{
			return manager->GetAccessToken(request, interactive, both);
		}, std::move(done));
}

bool COAuth2Tokens::SignOutAsync(const COAuth2Manager::Request& request, bool revoke, std::stop_token stop,
	std::function<void(const COAuth2Manager::Result& result)> done)
{
	return RunAsync(Manager(), sWaits, sLock, stop,
		[request, revoke](COAuth2Manager* manager, std::stop_token both)
		{
			return manager->SignOut(request, revoke, both);
		}, std::move(done));
}

namespace
{

COAuth2Manager::Result Cancelled(const char* message)
{
	COAuth2Manager::Result result;
	result.status = COAuth2Manager::eCancelled;
	result.message = message;
	return result;
}

// A wait on the main thread, pump() running meanwhile (WaitPumping)
template <class Pump>
COAuth2Manager::Result WaitOnMain(COAuth2Manager* manager, const COAuth2Manager::Request& request, bool interactive,
	bool sign_in, Pump pump)
{
	try
	{
		auto answer = async::WaitPumping(async::Blocking(
			[manager, request, interactive, sign_in](std::stop_token stop)
			{
				return sign_in ? manager->SignIn(request, stop) : manager->GetAccessToken(request, interactive, stop);
			}), pump);
		if (!answer)
			return Cancelled("Cancelled.");
		return std::get<0>(*answer);
	}
	catch (const std::exception& e)
	{
		COAuth2Manager::Result result;
		result.message = std::string("Internal error in the OAuth2 token manager: ") + e.what();
		return result;
	}
}

// The access token remembered by the secret registry (task 2.9a): never
// written in the preferences
COAuth2Manager::Result Remembered(const COAuth2Manager::Result& result)
{
	if (result.status == COAuth2Manager::eOK)
		secretforms::Remember(result.access_token.c_str());
	return result;
}

} // namespace

COAuth2Manager::Result COAuth2Tokens::TokenForLogon(const COAuth2Manager::Request& request, bool sign_in,
	const std::function<void(bool)>& pause)
{
	COAuth2Manager* manager = Manager();
	if (manager == NULL)
		return Cancelled("Cancelled: the application is quitting.");

	// A protocol thread waits; a sign-in's dialog is shown by the main thread.
	// A background logon stopped meanwhile (async plan 9.7, step 3): the
	// request ends at once
	if (!async::InMainThread())
	{
		const std::stop_token stop = async::ThreadStop();
		return Remembered(sign_in ? manager->SignIn(request, stop) : manager->GetAccessToken(request, true, stop));
	}

	// The main thread: first without a sign-in, the busy machinery running
	if (!sign_in)
	{
		CBusyContext busy;
		const cdstring desc = ("Getting an OAuth2 access token from " +
			(request.provider.name.empty() ? request.provider.id : request.provider.name)).c_str();
		COAuth2Manager::Result result;
		{
			StMailBusy busy_lock(&busy, &desc);
			result = WaitOnMain(manager, request, false, false, [&busy]() { return CMailControl::ProcessBusy(&busy); });
		}
		// A sign-in needed, or offered (the grant does not include the
		// service, task 5.3): asked below, interactively
		if ((result.status != COAuth2Manager::eSignInRequired) &&
			(result.status != COAuth2Manager::eScopeNotGranted))
			return Remembered(result);
	}

	// A sign-in: its dialog is posted to the main thread, run here
	if (pause)
		pause(true);
	const COAuth2Manager::Result result = WaitOnMain(manager, request, true, sign_in, []()
	{
		async::PollMain();
		return false;
	});
	if (pause)
		pause(false);
	return Remembered(result);
}

std::string COAuth2Tokens::ChooseMechanism(const std::vector<std::string>& provider_sasl,
	const std::function<bool(const std::string& mechanism)>& offered, std::string& error)
{
	std::vector<std::string> wanted = provider_sasl;
	const char* value = ::getenv(CAppIdentity::EnvironmentVariable("OAUTH2_SASL").c_str());
	std::string forced = value != NULL ? value : "";
	for (char& c : forced)
		c = static_cast<char>(::toupper(static_cast<unsigned char>(c)));
	if (!forced.empty())
		wanted.assign(1, forced);
	else if (wanted.empty())
		wanted.assign(1, oauth2::cSaslXOAuth2);

	for (const std::string& name : wanted)
	{
		if ((name == oauth2::cSaslOAuthBearer || name == oauth2::cSaslXOAuth2) && offered(name))
			return name;
	}

	error = "The server does not offer the OAuth2 sign-in ";
	for (std::vector<std::string>::const_iterator iter = wanted.begin(); iter != wanted.end(); ++iter)
		error += (iter == wanted.begin() ? "" : " or ") + *iter;
	error += !forced.empty() ? " (chosen by OAUTH2_SASL in the environment)." : ".";
	return std::string();
}

bool COAuth2Tokens::SpoilThisToken()
{
	static const bool sBreak = []()
	{
		const char* value = ::getenv(CAppIdentity::EnvironmentVariable("OAUTH2_BREAK_TOKEN").c_str());
		return value != NULL && *value != 0 && std::string(value) != "0";
	}();
	static std::atomic<bool> sSpoiled(false);
	return sBreak && !sSpoiled.exchange(true);
}

std::vector<std::string> COAuth2Tokens::ScopeGroups(const CINETAccount* acct)
{
	switch (acct->GetServerType())
	{
	case CINETAccount::eCalDAVCalendar:
		return std::vector<std::string>(1, oauth2::cScopeCalendar);
	case CINETAccount::eCardDAVAdbk:
		return std::vector<std::string>(1, oauth2::cScopeContacts);
	default:
		return std::vector<std::string>(1, oauth2::cScopeMail);
	}
}

bool COAuth2Tokens::MakeRequest(const CINETAccount* acct, COAuth2Manager::Request& request, std::string& error)
{
	const CAuthenticatorOAuth2* auth = acct == NULL ? NULL :
		dynamic_cast<const CAuthenticatorOAuth2*>(acct->GetAuthenticator().GetAuthenticator());
	if (auth == NULL)
	{
		error = "Internal error: not an OAuth2 account.";
		return false;
	}

	COAuth2AccountClient::Settings settings;
	settings.provider = auth->GetProvider().c_str();
	settings.client_id = auth->GetClientID().c_str();
	settings.tenant = auth->GetTenant().c_str();
	settings.server = acct->GetServerIP().c_str();
	settings.user = auth->GetUID().c_str();

	const COAuth2AccountClient::SecretLookup keyring = [](const std::string& provider, const std::string& client_id,
		std::string& secret)
	{
		return GetSecret(CPasswordManager::ClientSecretKey(provider.c_str(), client_id.c_str()).c_str(), secret);
	};
	return COAuth2AccountClient::MakeRequest(COAuth2Providers::Get(), settings, auth->GetClientSecret().c_str(),
		keyring, ScopeGroups(acct), request, error);
}
