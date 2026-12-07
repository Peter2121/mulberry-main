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

// OAuth2 over HTTP (OAUTH2-PLAN.md, task 5.1): the Bearer authorization of
// a CalDAV, CardDAV or WebDAV preferences account.  Each such client owns
// one and asks it from its GetAuthorization(), which the client's request
// loop calls on a 401 (the WebDAV preferences also before the first
// request):
//
// - first time: the token in memory, or a refreshed one;
// - the token sent was refused: forgotten (here and in the token manager)
//   and refreshed; a token that had just been refreshed and is refused
//   again (the server blaming the token): a new sign-in; a token from a
//   sign-in refused: the failure is shown;
// - a token that worked for a while and then gets a 401 has expired: a
//   refresh, without any message.
//
// The token is never sent without TLS (but to a server on this machine),
// and the log only gets a fingerprint of it.

#ifndef __COAUTH2HTTP__MULBERRY__
#define __COAUTH2HTTP__MULBERRY__

#include "COAuth2BearerChallenge.h"

#include "cdstring.h"

#include <chrono>
#include <functional>
#include <string>

namespace http
{
class CHTTPAuthorization;
}
class CINETAccount;

class COAuth2HTTPAuthorizer
{
public:
	COAuth2HTTPAuthorizer() {}
	~COAuth2HTTPAuthorizer();

	// The authorization to send, or (CHTTPAuthorization*) -1 when there is
	// none (the failure shown, but not for a sign-in the user cancelled).
	// www_authenticate: the WWW-Authenticate headers of the 401 (empty when
	// asked before any request).  pause: the client's busy pause
	// (INETPauseAction); log: a line for the client's protocol log.
	http::CHTTPAuthorization* Authorize(const CINETAccount* acct, const cdstrvect& www_authenticate,
		const std::function<void(bool)>& pause, const std::function<void(const cdstring&)>& log);

private:
	std::string								mToken;			// the token last handed out
	std::string								mProvider;		// its provider and user, to forget it
	std::string								mUser;
	oauth2bearer::ESource					mSource = oauth2bearer::ESource::eMemory;
	std::chrono::steady_clock::time_point	mObtained;

	void Forget();
};

#endif
