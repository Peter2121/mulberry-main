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

	// The scope groups of the account's service: "mail", "calendar" or
	// "contacts"
	static std::vector<std::string> ScopeGroups(const CINETAccount* acct);

	// The request of an OAuth2 account; false with a readable message when
	// it is not an OAuth2 account, or its provider or client is not found
	static bool MakeRequest(const CINETAccount* acct, COAuth2Manager::Request& request, std::string& error);
};

#endif
