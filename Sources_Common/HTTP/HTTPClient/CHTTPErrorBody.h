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

// The body of an HTTP error answer, for the error shown to the user.
// Google (and Microsoft) explain a refusal in the body only, the status line
// just saying "Forbidden".  In JSON (Google's CardDAV, Microsoft):
//   {"error": {"code": 403, "message": "Google Contacts CardDAV API has not
//    been used in project ... Enable it by visiting ...", ...}}
// or in Google's GData XML (Google's CalDAV):
//   <errors xmlns="http://schemas.google.com/g/2005"><error>...
//    <internalReason>CalDAV API has not been used in project ...</internalReason>
//
// error_body_buf: a stream buffer that passes the body on to the request's
// own output (if any) and keeps a bounded copy of it.
// ErrorBodyMessage(): the message of such a body.
// No Mulberry dependencies (tested by http-error-body-test).

#ifndef __CHTTPERRORBODY__MULBERRY__
#define __CHTTPERRORBODY__MULBERRY__

#include <cstddef>
#include <ostream>
#include <streambuf>
#include <string>

namespace http
{

class error_body_buf : public std::streambuf
{
public:
	// target: where the body goes otherwise (NULL: discarded); copy: the
	// copy kept, at most limit bytes
	error_body_buf(std::ostream* target, std::string& copy, std::size_t limit);

protected:
	virtual int_type overflow(int_type c);
	virtual std::streamsize xsputn(const char* s, std::streamsize n);
	virtual int sync();

private:
	std::ostream*	mTarget;
	std::string&	mCopy;
	std::size_t		mLimit;
};

// The error message of an error body; empty when there is none.  At most
// max_length bytes, on one line (cut with "...").
// - JSON (the body starts with '{'): the "message" of its "error" object
//   ({"error": {"message": "..."}}), else a top-level "message", else the
//   "error_description" or a string "error" (OAuth2 style);
// - XML (starts with '<'): the text of the first <internalReason> (Google
//   GData); other XML (e.g. a WebDAV <D:error>) gives none.
std::string ErrorBodyMessage(const std::string& body, std::size_t max_length = 600);

}

#endif
