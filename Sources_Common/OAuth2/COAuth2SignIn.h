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

// The OAuth2 sign-in in the browser (OAUTH2-PLAN.md, task 3.4), without GUI:
// the steps of the core library in order, as oauth2-tool's login does them.
//
// 1. the client ID's form is checked offline (Microsoft: a UUID);
// 2. the loopback listener is opened (the redirect URI and its port);
// 3. the client registration is checked with the provider (ProbeClient), so
//    a wrong client ID or secret is reported here, not as a provider's
//    error page in the browser;
// 4. the authorization URL (PKCE, state, login_hint: the account's user) is
//    given to the progress function, and the browser is opened;
// 5. the browser's redirect is waited for (time limit, stop token), or the
//    URL the browser ended on, pasted by the user (task 6.2: Mulberry on
//    another computer than the browser, whose redirect cannot reach it):
//    Settings::take_pasted; a pasted URL that is not the answer is reported
//    as progress (ePasteRefused) and the wait goes on;
// 6. the code is exchanged for the tokens.
// 7. (task 3.5) the caller checks the account signed in (CheckAccount()):
//    the user may have chosen another account in the browser.
//
// The sign-in on another device (task 6.1, RunDevice(); RFC 8628), for
// providers with a device authorization endpoint (Microsoft):
//
// 1. the client ID's form is checked offline;
// 2. a code is asked for (this also checks the client registration);
// 3. the code, the address where to type it and its expiry are given to the
//    progress function;
// 4. the token endpoint is polled until the user has signed in on the other
//    device, refused, or the code expired (stop token: at once).
//
// Run() and RunDevice() block for the whole sign-in (minutes): an I/O thread
// calls them.  The error is a TokenError, as the token manager reports it
// (COAuth2Manager::Backend::sign_in): its message is one readable line.

#ifndef __COAUTH2SIGNIN__MULBERRY__
#define __COAUTH2SIGNIN__MULBERRY__

#include "COAuth2Manager.h"

#include "oauth2/Browser.h"
#include "oauth2/DeviceCode.h"

#include <ctime>
#include <functional>
#include <stop_token>
#include <string>
#include <vector>

class COAuth2SignIn
{
public:
	enum EStep
	{
		eChecking,		// the client registration is checked with the provider
		eWaiting,		// the URL is known, the browser opened (or not): waiting for it
		eExchanging,	// the browser came back: the code is exchanged
		eRequestingCode,	// another device: a code is asked for
		eDeviceWaiting,		// another device: the code is shown, the token endpoint polled
		ePasteRefused		// a pasted URL is not the answer (message): still waiting
	};

	struct Progress
	{
		EStep		step = eChecking;
		std::string	url;				// eWaiting: the authorization URL
		bool		browser_opened = false;	// eWaiting
		std::string	browser_message;	// eWaiting, not opened: what was tried
		long		timeout = 0;		// eWaiting: seconds
		bool		listening = true;	// eWaiting: false: only a pasted URL can come (debug switch)
		std::string	message;			// ePasteRefused: why
		std::string	user_code;			// eDeviceWaiting: what the user types
		std::string	verification_uri;	// eDeviceWaiting: where
		std::string	verification_uri_complete;	// eDeviceWaiting: the same with the code; may be empty
		std::time_t	expires_at = 0;		// eDeviceWaiting: when the code expires
	};

	// Called on the sign-in's thread
	typedef std::function<void(const Progress& progress)> ProgressFunction;

	struct Settings
	{
		std::string				app_name;		// on the browser's last page
		long					timeout = 300;	// seconds, for the browser
		bool					select_account = false;	// the provider shows its account chooser
		oauth2::HttpSettings	http;			// the stop token is Run()'s

		// Task 6.2: the URL the browser ended on, pasted by the user, taken
		// (empty: none); called on the sign-in's thread every 100 ms while
		// waiting for the browser
		std::function<std::string()>	take_pasted;
		// Debug switch (task 6.2): false closes the listener once its port
		// is known, as if the browser could not reach it (another computer):
		// only a pasted URL ends the wait
		bool					listen = true;

		// The core's functions; tests replace them
		std::function<oauth2::BrowserLaunch(const std::string& url)>	browser;
		std::function<bool(const oauth2::Provider& provider, const std::vector<std::string>& scopes,
			const std::string& redirect_uri, const oauth2::HttpSettings& settings,
			oauth2::TokenError& error)>									probe;
		std::function<bool(const oauth2::TokenEndpoint& endpoint, const std::string& code,
			const std::string& code_verifier, const std::string& redirect_uri,
			const oauth2::HttpSettings& settings, oauth2::TokenResponse& response,
			oauth2::TokenError& error)>									exchange;
		std::function<bool(const oauth2::Provider& provider, const std::vector<std::string>& scopes,
			const oauth2::HttpSettings& settings, oauth2::DeviceAuthorization& authorization,
			oauth2::TokenError& error)>									device_request;
		std::function<bool(const oauth2::TokenEndpoint& endpoint,
			const oauth2::DeviceAuthorization& authorization, long max_wait,
			const oauth2::HttpSettings& settings, oauth2::TokenResponse& response,
			oauth2::TokenError& error)>									device_wait;
	};

	// True with the token endpoint's answer; false with error (kind
	// Cancelled for a stop)
	static bool Run(const COAuth2Manager::Request& request, const Settings& settings,
		const ProgressFunction& progress, std::stop_token stop, oauth2::TokenResponse& response,
		oauth2::TokenError& error);

	// The same on another device (settings.timeout and select_account are
	// not used: the code's own lifetime is the limit)
	static bool RunDevice(const COAuth2Manager::Request& request, const Settings& settings,
		const ProgressFunction& progress, std::stop_token stop, oauth2::TokenResponse& response,
		oauth2::TokenError& error);

	// "5 minutes", "1 minute", "30 seconds"
	static std::string Duration(long seconds);

	// The "prompt" that makes the provider show its account chooser: the
	// provider's own prompt values with "select_account" added (Google:
	// "select_account consent", Microsoft: "select_account")
	static std::string SelectAccountPrompt(const oauth2::Provider& provider);

	// The account signed in (task 3.5): the ID token's e-mail address (or
	// Microsoft's preferred_username), compared with the account's user
	// without regard to case
	struct AccountCheck
	{
		enum EResult
		{
			eSame,
			eDifferent,		// message: "You signed in to <provider> as <address>; this account is <user>."
			eUnknown		// no ID token, unreadable, or without an address: not checked; message says why
		};
		EResult		result = eUnknown;
		std::string	address;	// signed in as; empty when unknown
		std::string	message;
		std::string	note;		// for the log, also when eSame: an ID token issued to another client
	};
	static AccountCheck CheckAccount(const COAuth2Manager::Request& request, const oauth2::TokenResponse& response);
};

#endif
