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

// The OAuth2 token manager (OAUTH2-PLAN.md, task 3.3): access tokens for the
// accounts, without GUI, keyring or cdstring.  The keyring, the token
// endpoint and the sign-in (task 3.4) are functions given by the
// application (Backend), so a test runs it alone.
//
// - One entry per (provider, user), shared by every account and connection
//   of that user: the same Google user's IMAP, SMTP, CalDAV and CardDAV use
//   one refresh token (Google allows 100 refresh tokens per user and
//   client).  The refresh token is read from the keyring under
//   "oauth2:<provider>:<user>" when first needed, and written back when the
//   provider replaces it (rotation).
// - Access tokens are kept in memory, per scope list (a Microsoft access
//   token is for one service), and refreshed 2 minutes before they expire.
// - One refresh (or sign-in) at a time per entry, made on the entry's own
//   I/O thread in the manager's scope; every caller asking meanwhile waits
//   for it and gets its result: one HTTP request for any number of waiters
//   (ASYNC-HARMONIZATION-PLAN.md, pattern 6.4).  A refresh token used twice
//   at once would be lost with rotation.
// - GetAccessToken() blocks: a protocol or I/O thread calls it, never the
//   main thread (rule R5).  A caller's stop token ends its own wait only;
//   the refresh goes on for the others.  The manager's destructor stops what
//   is running and waits for it.

#ifndef __COAUTH2MANAGER__MULBERRY__
#define __COAUTH2MANAGER__MULBERRY__

#include "oauth2/Provider.h"

// X11 defines None (0L), a value of oauth2::TokenError::Kind: hidden while
// the core's header is read, for the GUI files that include X11 first
#pragma push_macro("None")
#undef None
#include "oauth2/TokenClient.h"
#pragma pop_macro("None")

#include <condition_variable>
#include <ctime>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <stop_token>
#include <string>
#include <vector>

namespace mulberry::async
{
class IoContext;
}

class COAuth2Manager
{
public:
	// Margin before the expiry at which an access token is refreshed
	static const long cRefreshMargin = 120;		// seconds

	// What an account asks for
	struct Request
	{
		oauth2::Provider			provider;	// the account's client applied (WithAccountSettings),
												// its secret included
		std::string					user;		// the account's user (an e-mail address)
		std::vector<std::string>	scopes;		// Provider::ScopesFor() of the account's service

		// One consent for every service (task 5.3): a sign-in asks for these
		// (every scope group of the provider: Google's mail, calendar and
		// contacts), so that one refresh token serves all the user's
		// accounts; empty: scopes
		std::vector<std::string>	sign_in_scopes;
		// The service's own scopes (not "always"), which the grant must
		// include: the user may untick a service on the consent page;
		// empty: not checked
		std::vector<std::string>	required_scopes;
		// The service, for messages: "mail", "calendar", "contacts"
		std::string					service;
		// Why a sign-in is asked: the question shown before it, with Sign In
		// and Cancel; empty: none, the sign-in starts at once
		std::string					sign_in_reason;
	};

	enum EStatus
	{
		eOK,
		eSignInRequired,	// no refresh token, or the provider refused it (invalid_grant)
		eClientProblem,		// the provider refused the client (ID, secret, tenant)
		eFailed,			// network, timeout, server error...
		eCancelled,			// the caller's or the manager's stop
		eScopeNotGranted	// the grant does not include the service (task 5.3)
	};

	// Where an access token came from (for the logs)
	enum ESource
	{
		eFromMemory,
		eRefreshed,
		eSignedIn
	};

	struct Result
	{
		EStatus				status = eFailed;
		std::string			access_token;	// eOK
		ESource				source = eFromMemory;	// eOK
		oauth2::TokenError	error;			// the provider's or the network's error, when there is one
		std::string			message;		// one readable line, never a secret; empty for eOK
	};

	// What the application provides
	struct Backend
	{
		// The keyring (the secret store): Get false when not found
		std::function<bool(const std::string& key, std::string& value)>			get_secret;
		std::function<bool(const std::string& key, const std::string& value)>	set_secret;
		std::function<bool(const std::string& key)>								remove_secret;

		// The token endpoint; empty: oauth2::RefreshToken()
		std::function<bool(const oauth2::TokenEndpoint& endpoint, const std::string& refresh_token,
			const std::vector<std::string>& scopes, const oauth2::HttpSettings& settings,
			oauth2::TokenResponse& response, oauth2::TokenError& error)>			refresh;

		// The sign-in in the browser (task 3.4), asked when there is no usable
		// refresh token and the caller allows it; true with the token
		// endpoint's answer.  Empty: no sign-in (eSignInRequired).
		std::function<bool(const Request& request, std::stop_token stop,
			oauth2::TokenResponse& response, oauth2::TokenError& error)>			sign_in;

		// The revocation endpoint (task 6.5); empty: oauth2::RevokeToken()
		std::function<bool(const oauth2::Provider& provider, const std::string& token,
			const oauth2::HttpSettings& settings, oauth2::TokenError& error)>	revoke;

		// The clock; empty: std::time()
		std::function<std::time_t()>											now;

		// The HTTP settings of the requests (the stop token is the manager's)
		oauth2::HttpSettings													http;

		// Debug (task 4.3): access tokens believed to expire this many
		// seconds after they are received, when it is sooner than the
		// provider says; the refresh margin is then at most a quarter of it.
		// 0: the provider's lifetime.
		long																	lifetime = 0;
	};

	explicit COAuth2Manager(Backend backend);
	~COAuth2Manager();

	// An access token for the request.  interactive: a sign-in may be asked
	// for (a user's action, not a background check).  Blocks until the
	// token is known, the refresh or sign-in ends, or stop.  Not interactive,
	// a caller that joined another caller's request stops waiting with
	// eSignInRequired when that request starts a sign-in: the sign-in's
	// dialog may need the thread that waits (the main thread's quiet try in
	// COAuth2Tokens::TokenForLogon, whose interactive try then joins it).
	Result GetAccessToken(const Request& request, bool interactive, std::stop_token stop = std::stop_token());

	// A new sign-in, even with a refresh token (task 4.1): the server
	// refused a token just refreshed.  A sign-in made in the last minute
	// counts as this one (several connections refused at once ask once).
	Result SignIn(const Request& request, std::stop_token stop = std::stop_token());

	// Sign Out (task 6.5): the refresh token and the access tokens of the
	// request's provider and user are forgotten, here and in the keyring
	// (every service: one sign-in serves them all), after the refresh or
	// sign-in in progress, if any, has ended; then, with revoke, the refresh
	// token is revoked at the provider when it has a revocation endpoint
	// (Google).  Without revoke the grant stays at the provider (a sign-out
	// on this computer only, the user's choice).
	// eOK with a message saying what was done (also when nothing was kept);
	// eFailed when the revocation failed (the local removal is done all the
	// same; the message says so); eCancelled on stop before the removal.
	// Not on the main thread: it may wait, and the revocation is a request.
	Result SignOut(const Request& request, bool revoke, std::stop_token stop = std::stop_token());

	// The server refused the access token: it is forgotten (only when it is
	// still the one in memory), so the next call refreshes
	void InvalidateAccessToken(const std::string& provider, const std::string& user, const std::string& access_token);

	// Refreshes and sign-ins started (for the tests)
	unsigned long GetRequestCount() const;

	// Seconds before the expiry at which a token is refreshed
	long GetRefreshMargin() const
		{ return mMargin; }

private:
	enum EMode
	{
		eQuiet,				// the token in memory, or refreshed
		eInteractive,		// also a sign-in when there is no usable refresh token
		eForceSignIn		// a sign-in
	};

	struct Pending;
	struct Entry;

	Backend							mBackend;
	mutable std::mutex				mLock;		// mEntries, the entries, mClosing
	std::condition_variable_any		mDone;		// a pending refresh completed
	std::map<std::string, std::unique_ptr<Entry>>	mEntries;	// by refresh token key
	bool							mClosing = false;
	unsigned long					mCallers = 0;	// inside GetAccessToken(): the destructor waits for them
	unsigned long					mRequests = 0;
	long							mMargin = cRefreshMargin;
	struct Scope;
	std::unique_ptr<Scope>			mScope;		// after mEntries: destroyed (joined) first

	std::time_t Now() const;

	Result Get(const Request& request, EMode mode, std::stop_token stop);

	// On the entry's I/O thread: the refresh, or the sign-in
	Result Obtain(Entry& entry, const Request& request, EMode mode, std::stop_token stop);
	Result SignIn(Entry& entry, const Request& request, const std::string& scopes_key, std::stop_token stop);
	void Keep(Entry& entry, const std::string& scopes_key, const oauth2::TokenResponse& response);

	COAuth2Manager(const COAuth2Manager&) = delete;
	COAuth2Manager& operator=(const COAuth2Manager&) = delete;
};

#endif
