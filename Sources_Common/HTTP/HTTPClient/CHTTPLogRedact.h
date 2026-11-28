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

// Credentials out of the HTTP log (OAUTH2-PLAN.md, task 2.1).  Standard
// library only, so that it can be tested on its own.

#ifndef CHTTPLogRedact_H
#define CHTTPLogRedact_H

#include <string>

namespace http {

// A copy of an HTTP header block for the log: the value of each
// Authorization and Proxy-Authorization header (name without case) becomes
// "SCHEME <redacted N bytes>", N the length of the credentials after the
// scheme ("Basic", "Digest", "Bearer"), or "<redacted N bytes>" for a value
// without a scheme.  Everything else, line ends included, is unchanged.
// Digest credentials are redacted whole: their response is derived from the
// password.
std::string RedactHeadersForLog(const std::string& headers);

}	// namespace http

#endif	// CHTTPLogRedact_H
