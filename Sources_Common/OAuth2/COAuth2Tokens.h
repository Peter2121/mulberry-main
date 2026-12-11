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

// The application's OAuth2 token manager (OAUTH2-PLAN.md, task 3.3): the
// COAuth2Manager of the run, with the keyring of CPasswordManager and the
// provider files of COAuth2Providers, and the token request of an account.
// The protocols (stage 4) ask it for access tokens from their threads:
//
//   COAuth2Manager::Request request;
//   std::string error;
//   if (COAuth2Tokens::MakeRequest(acct, request, error) && COAuth2Tokens::Manager() != NULL)
//       result = COAuth2Tokens::Manager()->GetAccessToken(request, interactive, stop);

#ifndef __COAUTH2TOKENS__MULBERRY__
#define __COAUTH2TOKENS__MULBERRY__

#include "COAuth2Manager.h"
#include "COAuth2SignIn.h"

#include <functional>
#include <stop_token>
#include <string>
#include <vector>

class CINETAccount;

class COAuth2Tokens
{
public:
	// The manager, created at the first call; NULL after Stop()
	static COAuth2Manager* Manager();

	// At quit, after mulberry::async::Shutdown(): what runs is stopped and
	// waited for
	static void Stop();

	// The sign-in in the browser (task 3.4), given by the GUI layer at start
	// (rule R6): called on a manager's thread, never the main thread.
	// Without it a sign-in fails ("no sign-in is possible here").
	typedef std::function<bool(const COAuth2Manager::Request& request, std::stop_token stop,
		oauth2::TokenResponse& response, oauth2::TokenError& error)> SignInHandler;
	static void SetSignInHandler(SignInHandler handler);

	// The settings of a sign-in: the application's name on the browser's
	// last page, 5 minutes for the browser.  Debug switch (task 6.2):
	// MULBERRY_OAUTH2_NO_LISTENER set (not "0") closes the listener, so the
	// browser cannot come back and the URL it ends on must be pasted (as
	// from a remote X session)
	static COAuth2SignIn::Settings SignInSettings();

	// GetAccessToken() for the main thread (the preferences' Sign In Now):
	// waits on an I/O thread, then calls done on the main thread, unless the
	// application quits first.  stop ends the wait (eCancelled).  False when
	// nothing was started (the application is quitting): done is not called.
	static bool GetAccessTokenAsync(const COAuth2Manager::Request& request, bool interactive,
		std::stop_token stop, std::function<void(const COAuth2Manager::Result& result)> done);

	// COAuth2Manager::SignOut() for the main thread (the preferences' Sign
	// Out, task 6.5), the same way
	static bool SignOutAsync(const COAuth2Manager::Request& request, bool revoke, std::stop_token stop,
		std::function<void(const COAuth2Manager::Result& result)> done);

	// The access token for a connection's logon (task 4.1), on any thread;
	// a sign-in may be asked for.  sign_in: a new sign-in (the server refused
	// a token just refreshed).  On the main thread, which must not block:
	// the refresh waits with the busy machinery running (the user's cancel
	// key gives eCancelled); a sign-in waits with the main loop running, for
	// its dialog, between pause(true) and pause(false).
	static COAuth2Manager::Result TokenForLogon(const COAuth2Manager::Request& request, bool sign_in,
		const std::function<void(bool)>& pause);

	// The SASL mechanism of a logon (tasks 4.2, 4.4): the first of the
	// provider's list ("sasl" in the provider files; empty: XOAUTH2) that the
	// server offers; the environment's MULBERRY_OAUTH2_SASL replaces the
	// list (debug).  Empty, with a readable message, when none is offered.
	static std::string ChooseMechanism(const std::vector<std::string>& provider_sasl,
		const std::function<bool(const std::string& mechanism)>& offered, std::string& error);

	// The scope groups of the account's service: "mail", "calendar" or
	// "contacts"
	static std::vector<std::string> ScopeGroups(const CINETAccount* acct);

	// Debug switch (task 4.1): MULBERRY_OAUTH2_BREAK_TOKEN set (not "0")
	// spoils the first token sent in this run, once (any protocol: mail,
	// CalDAV, CardDAV), so that the server refuses it and the refresh path
	// runs.  True for the token to spoil.
	static bool SpoilThisToken();

	// The request of an OAuth2 account; false with a readable message when
	// it is not an OAuth2 account, or its provider or client is not found
	static bool MakeRequest(const CINETAccount* acct, COAuth2Manager::Request& request, std::string& error);
};

#endif
