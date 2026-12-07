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
	CHTTPAuthorizationBearer.cpp

	Description:	"Authorization: Bearer <token>" (RFC 6750)
*/

#include "CHTTPAuthorizationBearer.h"

#include "CHTTPDefinitions.h"

using namespace http;

CHTTPAuthorizationBearer::~CHTTPAuthorizationBearer()
{
	// A credential: not left in freed memory
	volatile char* p = mToken.empty() ? NULL : &mToken[0];
	for (size_t i = 0; i < mToken.size(); ++i)
		p[i] = 0;
}

void CHTTPAuthorizationBearer::GenerateAuthorization(std::ostream& os, const CHTTPRequestResponse* request) const
{
	// The log never gets it: RedactHeadersForLog() hides Authorization values
	os << cHeaderAuthorization << cHeaderDelimiter << "Bearer " << mToken << net_endl;
}
