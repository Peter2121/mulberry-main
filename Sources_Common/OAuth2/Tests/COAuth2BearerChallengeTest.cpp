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

// Tests of oauth2bearer (OAUTH2-PLAN.md, task 5.1): the Bearer challenge of
// a 401 and the step that follows.  No GUI, no network.

#include "COAuth2BearerChallenge.h"

#include <cstdio>
#include <string>
#include <vector>

using namespace oauth2bearer;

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

Challenge Parse(const std::vector<std::string>& headers)
{
	return ParseChallenge(headers);
}

} // namespace

int main()
{
	// No header, no Bearer challenge
	{
		const Challenge c = Parse({});
		CHECK(!c.present);
		CHECK(c.error.empty());
	}
	{
		const Challenge c = Parse({"Basic realm=\"x\""});
		CHECK(!c.present);
	}

	// Google's answer to an expired token
	{
		const Challenge c = Parse({"Bearer realm=\"https://accounts.google.com/\", error=\"invalid_token\""});
		CHECK(c.present);
		CHECK(c.error == "invalid_token");
		CHECK(c.description.empty());
	}

	// Bare Bearer (no token sent)
	{
		const Challenge c = Parse({"Bearer"});
		CHECK(c.present);
		CHECK(c.error.empty());
	}
	{
		const Challenge c = Parse({"Bearer realm=\"example\""});
		CHECK(c.present);
		CHECK(c.error.empty());
	}

	// Case of names, token values, description and scope (RFC 6750 examples)
	{
		const Challenge c = Parse({"bearer Error=invalid_token, ERROR_DESCRIPTION=\"The access token expired\""});
		CHECK(c.present);
		CHECK(c.error == "invalid_token");
		CHECK(c.description == "The access token expired");
	}
	{
		const Challenge c = Parse({"Bearer error=\"insufficient_scope\", scope=\"https://www.googleapis.com/auth/calendar\""});
		CHECK(c.error == "insufficient_scope");
		CHECK(c.scope == "https://www.googleapis.com/auth/calendar");
	}

	// Escaped quote inside a quoted string
	{
		const Challenge c = Parse({"Bearer error=\"invalid_token\", error_description=\"say \\\"hi\\\"\""});
		CHECK(c.description == "say \"hi\"");
	}

	// Several challenges in one header: the Bearer one, and only its
	// parameters (not those of the challenge after it)
	{
		const Challenge c = Parse({"Basic realm=\"a\", Bearer error=\"invalid_token\", Digest realm=\"b\", error=\"other\""});
		CHECK(c.present);
		CHECK(c.error == "invalid_token");
	}
	{
		const Challenge c = Parse({"Digest realm=\"b\", error=\"other\", Bearer realm=\"c\""});
		CHECK(c.present);
		CHECK(c.error.empty());
	}

	// Several headers: the one with the Bearer challenge
	{
		const Challenge c = Parse({"Basic realm=\"a\"", "Bearer error=invalid_request"});
		CHECK(c.present);
		CHECK(c.error == "invalid_request");
	}

	// Malformed values do not stop the parse (unclosed quote, stray chars)
	{
		const Challenge c = Parse({"Bearer error=\"invalid_token"});
		CHECK(c.present);
		CHECK(c.error == "invalid_token");
	}
	{
		const Challenge c = Parse({"Bearer ;; error=\"invalid_token\""});
		CHECK(c.error == "invalid_token");
	}
	{
		const Challenge c = Parse({"Bearer error="});
		CHECK(c.present);
		CHECK(c.error.empty());
	}

	// Steps
	const Challenge none;
	Challenge invalid;
	invalid.present = true;
	invalid.error = "invalid_token";
	Challenge request;
	request.present = true;
	request.error = "invalid_request";

	// First request: a token
	CHECK(NextStep(false, false, ESource::eMemory, none) == EStep::eToken);
	CHECK(NextStep(false, false, ESource::eSignedIn, invalid) == EStep::eToken);

	// A token that worked a while: expired, a refresh whatever its source
	CHECK(NextStep(true, false, ESource::eMemory, invalid) == EStep::eRefresh);
	CHECK(NextStep(true, false, ESource::eRefreshed, invalid) == EStep::eRefresh);
	CHECK(NextStep(true, false, ESource::eSignedIn, none) == EStep::eRefresh);

	// Refused at once: from memory, a refresh
	CHECK(NextStep(true, true, ESource::eMemory, invalid) == EStep::eRefresh);
	CHECK(NextStep(true, true, ESource::eMemory, request) == EStep::eRefresh);

	// Refused at once after a refresh: a sign-in when the token is blamed
	// (or nothing said), else give up
	CHECK(NextStep(true, true, ESource::eRefreshed, invalid) == EStep::eSignIn);
	CHECK(NextStep(true, true, ESource::eRefreshed, none) == EStep::eSignIn);
	CHECK(NextStep(true, true, ESource::eRefreshed, request) == EStep::eGiveUp);

	// Refused at once after a sign-in: give up
	CHECK(NextStep(true, true, ESource::eSignedIn, invalid) == EStep::eGiveUp);
	CHECK(NextStep(true, true, ESource::eSignedIn, none) == EStep::eGiveUp);

	// Messages
	CHECK(FailureMessage(none) == "The server refused the OAuth2 access token.");
	CHECK(FailureMessage(invalid) == "The server refused the OAuth2 access token (invalid_token).");
	{
		Challenge c;
		c.error = "invalid_token";
		c.description = "Token revoked";
		CHECK(FailureMessage(c) == "The server refused the OAuth2 access token: Token revoked.");
	}
	{
		Challenge c;
		c.error = "insufficient_scope";
		CHECK(FailureMessage(c).find("does not include this service") != std::string::npos);
	}

	if (sFailures)
	{
		std::fprintf(stderr, "oauth2-bearer-test: %d of %d checks failed\n", sFailures, sChecks);
		return 1;
	}
	std::printf("oauth2-bearer-test: all %d checks passed\n", sChecks);
	return 0;
}
