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

/*
	CHTTPAuthorizationBearer.h

	Description:	"Authorization: Bearer <token>" (RFC 6750), the OAuth2
					access token of an account (OAUTH2-PLAN.md, task 5.1)
*/

#ifndef CHTTPAuthorizationBearer_H
#define CHTTPAuthorizationBearer_H

#include "CHTTPAuthorization.h"

#include <string>


namespace http {

class CHTTPAuthorizationBearer: public CHTTPAuthorization
{
public:
	explicit CHTTPAuthorizationBearer(const std::string& token)
		: mToken(token) {}
	virtual ~CHTTPAuthorizationBearer();		// the token is wiped

	virtual void GenerateAuthorization(std::ostream& os, const CHTTPRequestResponse* request) const;

private:
	std::string	mToken;
};

}	// namespace http

#endif	// CHTTPAuthorizationBearer_H
