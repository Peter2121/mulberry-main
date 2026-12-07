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

// OAuth2 over HTTP (OAUTH2-PLAN.md, task 5.1), the parts without Mulberry
// or GUI dependencies: the server's Bearer challenge (RFC 6750 section 3)
// and what to do after a 401.  Tested by oauth2-bearer-test.

#ifndef __COAUTH2BEARERCHALLENGE__MULBERRY__
#define __COAUTH2BEARERCHALLENGE__MULBERRY__

#include <string>
#include <vector>

namespace oauth2bearer
{

// The Bearer challenge of a 401: WWW-Authenticate: Bearer realm="...",
// error="invalid_token", error_description="..."
struct Challenge
{
	bool		present = false;	// a Bearer challenge was found
	std::string	error;				// "invalid_token", "insufficient_scope", "invalid_request"; may be empty
	std::string	description;		// error_description
	std::string	scope;				// scope (insufficient_scope)
};

// The Bearer challenge among the WWW-Authenticate header values (each may
// hold several challenges: Basic realm="a", Bearer error="invalid_token")
Challenge ParseChallenge(const std::vector<std::string>& www_authenticate);

// Where the token being judged came from
enum class ESource
{
	eMemory,			// the token in memory, still believed valid
	eRefreshed,			// just refreshed
	eSignedIn			// from a sign-in just made
};

// What to do when the server asks for authorization
enum class EStep
{
	eToken,				// first request: the token in memory, or a refreshed one
	eRefresh,			// the token was refused or has expired: forget it, refresh
	eSignIn,			// a token just refreshed was refused: a new sign-in
	eGiveUp				// show the failure
};

// had_token: a token was sent and the server answered 401.  fresh: that
// token was obtained moments ago (a token that worked for a while and then
// got a 401 has expired: a refresh, never a sign-in)
EStep NextStep(bool had_token, bool fresh, ESource source, const Challenge& challenge);

// One readable line for the failure shown to the user
std::string FailureMessage(const Challenge& challenge);

}

#endif
