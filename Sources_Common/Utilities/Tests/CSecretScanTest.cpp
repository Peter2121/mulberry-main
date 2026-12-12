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

// secretscan (OAUTH2-PLAN.md, tasks 2.9a and 2.9b): the registry (every
// form, inside URLs and quoted fields, nothing under the minimum length),
// the shapes (URL password, credential parameters, private keys), merging,
// removal, and a size like a preferences file's in little time.

#include "CSecretScan.h"

#include <chrono>
#include <cstdio>
#include <string>
#include <vector>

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

#define CHECK(x) Check((x), #x, __LINE__)

using secretscan::Finding;

std::string Part(const std::string& text, const Finding& finding)
{
	return text.substr(finding.offset, finding.length);
}

} // namespace

int main()
{
	// --- The registry: each form found where it is written
	{
		secretscan::Registry registry;
		// p@ss"word1: raw, escaped in a quoted field, percent-encoded in a URL
		registry.Add({ "p@ss\"word1", "p@ss\\\"word1", "p%40ss%22word1", "p%40ss%22word1" });
		CHECK(registry.Size() == 3);		// the same form twice counts once

		std::string text = "(\"Work\" \"dav.example.com\" \"user\" \"p@ss\\\"word1\")";
		std::vector<Finding> found = registry.Find(text);
		CHECK(found.size() == 1 && found[0].kind == Finding::eKnownSecret);
		CHECK(found.size() == 1 && Part(text, found[0]) == "p@ss\\\"word1");

		text = "https://user:p%40ss%22word1@dav.example.com/cal/";
		found = registry.Find(text);
		CHECK(found.size() == 1 && Part(text, found[0]) == "p%40ss%22word1");

		text = "a signature with p@ss\"word1 in it, and p@ss\"word1 again";
		CHECK(registry.Find(text).size() == 2);
		CHECK(registry.Find("p@ss\"word2 p@ss\"word").empty());
		CHECK(registry.Find("").empty());

		// Removed, the rest kept
		text = "\"user\" \"p@ss\\\"word1\" \"true\"";
		CHECK(secretscan::Remove(text, registry.Find(text)) == "\"user\" \"\" \"true\"");
	}

	// --- Too short: not registered
	{
		secretscan::Registry registry;
		registry.Add({ "abc12", "abc12" });
		CHECK(registry.Size() == 0);
		CHECK(registry.Find("abc12 abc12").empty());
		registry.Add({});
		CHECK(registry.Size() == 0);
	}

	// --- A form beginning another: the longest is found
	{
		secretscan::Registry registry;
		registry.Add({ "secret-one" });
		registry.Add({ "secret-one-two" });
		const std::string text = "x secret-one-two y";
		const std::vector<Finding> found = registry.Find(text);
		CHECK(found.size() >= 1 && Part(text, found[0]) == "secret-one-two");
	}

	// --- Shapes: the password of a URL
	{
		std::string text = "(\"Cal\" \"https://alice:pa55w0rd@dav.example.com:8443/caldav/\" \"x\")";
		std::vector<Finding> found = secretscan::FindShapes(text);
		CHECK(found.size() == 1 && found[0].kind == Finding::eURLPassword);
		CHECK(found.size() == 1 && Part(text, found[0]) == "pa55w0rd");
		CHECK(found.size() == 1 && found[0].host == "dav.example.com");
		CHECK(found.size() == 1 && found[0].IsShape());
		CHECK(secretscan::Remove(text, found) == "(\"Cal\" \"https://alice:@dav.example.com:8443/caldav/\" \"x\")");

		// No password, no finding
		CHECK(secretscan::FindShapes("https://alice@dav.example.com/caldav/").empty());
		CHECK(secretscan::FindShapes("https://dav.example.com:8443/caldav/").empty());
		CHECK(secretscan::FindShapes("https://alice:@dav.example.com/").empty());
		// Not a URL
		CHECK(secretscan::FindShapes("alice:pa55w0rd@example.com").empty());
		CHECK(secretscan::FindShapes("://alice:pa55w0rd@example.com").empty());
		// An '@' in the path is not a user
		CHECK(secretscan::FindShapes("https://example.com/a:b@c").empty());
	}

	// --- Shapes: credential parameters
	{
		std::string text = "webcal://cal.example.org/feed.ics?user=bob&token=AbC123&Key=K9;x=1#frag";
		std::vector<Finding> found = secretscan::FindShapes(text);
		CHECK(found.size() == 2);
		CHECK(found.size() == 2 && found[0].kind == Finding::eURLParameter && Part(text, found[0]) == "AbC123");
		CHECK(found.size() == 2 && found[0].parameter == "token" && found[0].host == "cal.example.org");
		CHECK(found.size() == 2 && Part(text, found[1]) == "K9" && found[1].parameter == "Key");
		CHECK(secretscan::FindShapes("https://example.com/?token=&user=bob").empty());
		CHECK(secretscan::FindShapes("https://example.com/?keyboard=1&monkey=2").empty());
		// The URL ends at a quote: what follows is not its query
		CHECK(secretscan::FindShapes("\"https://example.com/\" \"?token=abc\"").empty());
	}

	// --- Shapes: private keys
	{
		const std::string text = "x -----BEGIN RSA PRIVATE KEY-----\\nMIIEow\\n-----END RSA PRIVATE KEY----- y";
		const std::vector<Finding> found = secretscan::FindShapes(text);
		CHECK(found.size() == 1 && found[0].kind == Finding::ePrivateKey);
		CHECK(found.size() == 1 && Part(text, found[0]).find("-----BEGIN") == 0);
		CHECK(found.size() == 1 && Part(text, found[0]).rfind("KEY-----") + 8 == found[0].length);
		CHECK(secretscan::FindShapes("-----BEGIN CERTIFICATE-----\\nMIIB\\n-----END CERTIFICATE-----").empty());
	}

	// --- Both, merged: a known secret that is also a URL's password is not
	// a shape (it cannot be kept)
	{
		secretscan::Registry registry;
		registry.Add({ "pa55w0rd" });
		const std::string text = "https://alice:pa55w0rd@dav.example.com/ and https://x/?sig=zz";
		const std::vector<Finding> found = secretscan::FindAll(registry, text);
		CHECK(found.size() == 2);
		CHECK(found.size() == 2 && found[0].kind == Finding::eKnownSecret && !found[0].IsShape());
		CHECK(found.size() == 2 && found[0].host == "dav.example.com");
		CHECK(found.size() == 2 && found[1].kind == Finding::eURLParameter);
		CHECK(secretscan::Remove(text, found) == "https://alice:@dav.example.com/ and https://x/?sig=");
	}

	// --- No finding carries the secret's text
	{
		secretscan::Registry registry;
		registry.Add({ "TopSecret99" });
		const std::string text = "https://u:TopSecret99@h.example/?token=TopSecret99";
		for (const Finding& finding : secretscan::FindAll(registry, text))
			CHECK(finding.host.find("TopSecret99") == std::string::npos &&
				finding.parameter.find("TopSecret99") == std::string::npos);
	}

	// --- A preferences file's size, many secrets: little time
	{
		secretscan::Registry registry;
		for (int i = 0; i < 40; ++i)
			registry.Add({ "secret-number-" + std::to_string(i) + "-xyz" });
		std::string text;
		while (text.size() < 300000)
			text += "\"Some account\" \"imap.example.com\" \"someone@example.com\" \"\" true false 12345 ";
		text += "secret-number-17-xyz";
		const auto start = std::chrono::steady_clock::now();
		const std::vector<Finding> found = secretscan::FindAll(registry, text);
		const auto elapsed = std::chrono::steady_clock::now() - start;
		CHECK(found.size() == 1 && Part(text, found[0]) == "secret-number-17-xyz");
		CHECK(elapsed < std::chrono::milliseconds(500));
		std::printf("secret-scan-test: 300 KB, 40 secrets: %lld ms\n",
			static_cast<long long>(std::chrono::duration_cast<std::chrono::milliseconds>(elapsed).count()));
	}

	// --- The credentials of an address taken out (task 2.9d)
	{
		std::string url = "https://alice:p%40ss%3Aw0rd@dav.example.com:8443/caldav/?x=1";
		std::string user;
		std::string password;
		CHECK(secretscan::SplitUserInfo(url, user, password));
		CHECK(url == "https://dav.example.com:8443/caldav/?x=1");
		CHECK(user == "alice" && password == "p@ss:w0rd");

		// A user without password
		url = "https://bob@dav.example.com/";
		CHECK(secretscan::SplitUserInfo(url, user, password));
		CHECK(url == "https://dav.example.com/" && user == "bob" && password.empty());

		// A server field without scheme
		url = "carol:Secret99x@imap.example.com";
		CHECK(secretscan::SplitUserInfo(url, user, password));
		CHECK(url == "imap.example.com" && user == "carol" && password == "Secret99x");

		// Nothing to take; an '@' in the path is not a user
		url = "https://dav.example.com/a@b/";
		CHECK(!secretscan::SplitUserInfo(url, user, password));
		CHECK(url == "https://dav.example.com/a@b/" && user.empty() && password.empty());
		url = "imap.example.com";
		CHECK(!secretscan::SplitUserInfo(url, user, password));

		CHECK(secretscan::CredentialParameters("https://x.example/f.ics?user=a&token=b&KEY=c") ==
			std::vector<std::string>({ "token", "KEY" }));
		CHECK(secretscan::CredentialParameters("https://x.example/f.ics?user=a").empty());
	}

	// --- Wipe
	{
		std::string text = "to be wiped";
		secretscan::Wipe(text);
		CHECK(text.empty());
	}

	if (sFailures == 0)
		std::printf("secret-scan-test: all %d checks passed\n", sChecks);
	else
		std::printf("secret-scan-test: %d of %d checks failed\n", sFailures, sChecks);
	return sFailures == 0 ? 0 : 1;
}
