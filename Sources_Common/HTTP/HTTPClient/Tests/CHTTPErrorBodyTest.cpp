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

// Tests of CHTTPErrorBody: the copy of an error body and its message (JSON,
// Google GData XML).
// No GUI, no network.

#include "CHTTPErrorBody.h"

#include <cstdio>
#include <sstream>
#include <string>

using namespace http;

namespace
{

int sChecks = 0;
int sFailures = 0;

void Check(bool ok, const char* what, int line)
{
	++sChecks;
	if (!ok)
	{
		++sFailures;
		std::fprintf(stderr, "FAILED line %d: %s\n", line, what);
	}
}

#define CHECK(expr) Check((expr), #expr, __LINE__)

// Google's answer when the CardDAV API is not enabled (HTTPlog.txt, shortened)
const char* cGoogle403 =
	"{\n"
	"  \"error\": {\n"
	"    \"code\": 403,\n"
	"    \"message\": \"Google Contacts CardDAV API has not been used in project 1 before or it is disabled. Enable it by visiting https://console.developers.google.com/apis/api/carddav.googleapis.com/overview?project=1 then retry.\",\n"
	"    \"status\": \"PERMISSION_DENIED\",\n"
	"    \"details\": [\n"
	"      {\n"
	"        \"@type\": \"type.googleapis.com/google.rpc.ErrorInfo\",\n"
	"        \"reason\": \"SERVICE_DISABLED\",\n"
	"        \"metadata\": {\"service\": \"carddav.googleapis.com\"}\n"
	"      },\n"
	"      {\n"
	"        \"@type\": \"type.googleapis.com/google.rpc.LocalizedMessage\",\n"
	"        \"locale\": \"en-US\",\n"
	"        \"message\": \"the localized one\"\n"
	"      }\n"
	"    ]\n"
	"  }\n"
	"}\n";

// Google CalDAV's answer when the CalDAV API is not enabled (HTTPlog.txt)
const char* cGoogleGData403 =
	"<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
	"<errors xmlns=\"http://schemas.google.com/g/2005\">\n"
	" <error>\n"
	"  <domain>GData</domain>\n"
	"  <code>accessNotConfigured</code>\n"
	"  <internalReason>CalDAV API has not been used in project 1 before or it is disabled. Enable it by visiting https://console.developers.google.com/apis/api/caldav.googleapis.com/overview?project=1 then retry.</internalReason>\n"
	" </error>\n"
	"</errors>\n";

}

int main()
{
	// Google
	{
		const std::string m = ErrorBodyMessage(cGoogle403);
		CHECK(m.find("Google Contacts CardDAV API has not been used") == 0);
		CHECK(m.find("carddav.googleapis.com/overview?project=1 then retry.") != std::string::npos);
		CHECK(m.find("localized") == std::string::npos);
	}

	// Microsoft Graph style, members in another order
	CHECK(ErrorBodyMessage("{\"error\":{\"code\":\"InvalidAuthenticationToken\",\"message\":\"Access token has expired.\"}}") ==
		"Access token has expired.");
	CHECK(ErrorBodyMessage("{\"error\":{\"innerError\":{\"message\":\"inner\"},\"message\":\"outer\"}}") == "outer");

	// OAuth2 style: error and error_description
	CHECK(ErrorBodyMessage("{\"error\":\"invalid_grant\",\"error_description\":\"Bad Request\"}") == "Bad Request");
	CHECK(ErrorBodyMessage("{\"error\":\"invalid_grant\"}") == "invalid_grant");

	// A top-level message
	CHECK(ErrorBodyMessage("{\"message\":\"Not found\",\"code\":404}") == "Not found");

	// Nothing usable
	CHECK(ErrorBodyMessage("").empty());
	CHECK(ErrorBodyMessage("<html>Forbidden</html>").empty());
	CHECK(ErrorBodyMessage("[1,2,3]").empty());
	CHECK(ErrorBodyMessage("{\"error\":{\"code\":500}}").empty());
	CHECK(ErrorBodyMessage("{}").empty());

	// Escapes, \u (with a surrogate pair), lines joined
	CHECK(ErrorBodyMessage("{\"error\":{\"message\":\"say \\\"hi\\\"\\nnow \\u00e9\\ud83d\\ude00 a\\/b\"}}") ==
		"say \"hi\" now \xc3\xa9\xf0\x9f\x98\x80 a/b");
	CHECK(ErrorBodyMessage("{\"error\":{\"message\":\"lone \\ud800 surrogate\"}}") == "lone \xef\xbf\xbd surrogate");

	// A body cut short: what was read counts
	CHECK(ErrorBodyMessage("{\"error\":{\"message\":\"cut\",\"details\":[{\"a\":") == "cut");
	CHECK(ErrorBodyMessage("{\"error\":{\"message\":\"unterminated").empty());

	// Deep nesting does not recurse without end
	{
		std::string deep = "{\"x\":";
		for (int i = 0; i < 100000; ++i)
			deep += '[';
		CHECK(ErrorBodyMessage(deep).empty());
		CHECK(ErrorBodyMessage("{\"x\":[[[[1]]]],\"error\":{\"message\":\"after\"}}") == "after");
	}

	// Length bound, not inside a UTF-8 character
	{
		const std::string long_msg = "{\"error\":{\"message\":\"" + std::string(1000, 'a') + "\"}}";
		const std::string m = ErrorBodyMessage(long_msg, 50);
		CHECK(m.size() == 50);
		CHECK(m.compare(47, 3, "...") == 0);

		const std::string utf = "{\"error\":{\"message\":\"\xc3\xa9\xc3\xa9\xc3\xa9\xc3\xa9\xc3\xa9\"}}";
		const std::string u = ErrorBodyMessage(utf, 8);
		CHECK(u == "\xc3\xa9\xc3\xa9...");
	}

	// Google GData XML
	{
		const std::string m = ErrorBodyMessage(cGoogleGData403);
		CHECK(m.find("CalDAV API has not been used in project 1") == 0);
		CHECK(m.find("caldav.googleapis.com/overview?project=1 then retry.") != std::string::npos);
	}
	CHECK(ErrorBodyMessage("<?xml version=\"1.0\"?><errors><error><code>loginRequired</code>"
		"<internalReason>Login Required.</internalReason></error></errors>") == "Login Required.");

	// A prefix, attributes, entities, character references, lines joined
	CHECK(ErrorBodyMessage("<g:errors xmlns:g=\"x\"><g:internalReason lang=\"en\">a &amp; b &lt;c&gt; &quot;d&quot; &apos;e&apos;\n"
		"&#233;&#xE9; &bogus; & f</g:internalReason></g:errors>") ==
		"a & b <c> \"d\" 'e' \xc3\xa9\xc3\xa9 &bogus; & f");

	// XML without internalReason (a WebDAV error), or only look-alikes
	CHECK(ErrorBodyMessage("<?xml version=\"1.0\"?><D:error xmlns:D=\"DAV:\"><D:need-privileges/></D:error>").empty());
	CHECK(ErrorBodyMessage("<errors><internalReasonX>no</internalReasonX><internalReason/></errors>").empty());
	CHECK(ErrorBodyMessage("<errors>internalReason</errors>").empty());
	CHECK(ErrorBodyMessage("<errors><internalReason>unterminated").empty());
	CHECK(ErrorBodyMessage("<e></internalReason><internalReason>second</internalReason></e>") == "second");

	// Blanks and a BOM before the body; text that is neither
	CHECK(ErrorBodyMessage("\xEF\xBB\xBF \n {\"error\":{\"message\":\"bom\"}}") == "bom");
	CHECK(ErrorBodyMessage("  \n<x><internalReason>lead</internalReason></x>") == "lead");
	CHECK(ErrorBodyMessage("Forbidden").empty());
	CHECK(ErrorBodyMessage("   ").empty());

	// The length bound applies to XML too
	{
		const std::string body = "<x><internalReason>" + std::string(1000, 'b') + "</internalReason></x>";
		CHECK(ErrorBodyMessage(body, 20).size() == 20);
	}

	// The stream buffer: the body goes on to the target, a bounded copy is kept
	{
		std::ostringstream target;
		std::string copy;
		error_body_buf buf(&target, copy, 10);
		std::ostream os(&buf);
		os << "0123456789abcdef";
		os.put('g');
		os.flush();
		CHECK(target.str() == "0123456789abcdefg");
		CHECK(copy == "0123456789");
	}
	{
		std::string copy;
		error_body_buf buf(NULL, copy, 16384);
		std::ostream os(&buf);
		os << cGoogle403;
		CHECK(os.good());
		CHECK(copy == cGoogle403);
		CHECK(ErrorBodyMessage(copy).find("Enable it by visiting") != std::string::npos);
	}

	if (sFailures)
	{
		std::fprintf(stderr, "http-error-body-test: %d of %d checks failed\n", sFailures, sChecks);
		return 1;
	}
	std::printf("http-error-body-test: all %d checks passed\n", sChecks);
	return 0;
}
