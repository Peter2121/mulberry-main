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

// Tests of COAuth2ClientSecrets (OAUTH2-PLAN.md, task 3.2c): which client
// secrets the preferences dialog's OK stores in the keyring, which it
// refuses, which entries it removes.  No keyring, no GUI.
//
//   oauth2-client-secrets-test <system provider file of the source tree>

#include "COAuth2ClientSecrets.h"

#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <sstream>
#include <string>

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

std::string ReadText(const std::string& path)
{
	std::ifstream in(path.c_str());
	std::ostringstream text;
	text << in.rdbuf();
	return text.str();
}

bool Contains(const std::string& text, const std::string& part)
{
	return text.find(part) != std::string::npos;
}

const char* cSystemFile = "/usr/local/etc/mulberry/oauth2-providers.conf.json";
const char* cUserFile = "/home/tester/.config/mulberry/oauth2-providers.conf.json";

// Google's client in the user file, with its secret
const char* cUserText =
	"{ \"version\": 1, \"providers\": {"
	" \"google\": { \"client_id\": \"g-client\", \"client_secret\": \"g-secret\" } } }";

const char* cOwnKey = "oauth2-client-secret:google:own-client";
const char* cFilesKey = "oauth2-client-secret:google:g-client";

typedef COAuth2ClientSecrets Secrets;

Secrets::Account Account(const std::string& name, const std::string& provider, const std::string& server,
	const std::string& user, const std::string& client_id = "", const std::string& secret = "")
{
	Secrets::Account account;
	account.name = name;
	account.settings.provider = provider;
	account.settings.server = server;
	account.settings.user = user;
	account.settings.client_id = client_id;
	account.typed_secret = secret;
	return account;
}

} // namespace

int main(int argc, char* argv[])
{
	if (argc != 2)
	{
		std::fprintf(stderr, "usage: %s <system provider file>\n", argv[0]);
		return 2;
	}
	const std::string system_text = ReadText(argv[1]);
	if (system_text.empty())
	{
		std::fprintf(stderr, "%s: cannot read %s\n", argv[0], argv[1]);
		return 2;
	}
	::setenv("HOME", "/home/tester", 1);

	oauth2::ProviderConfig config;
	oauth2::ConfigError error;
	CHECK(config.LoadTexts(cSystemFile, system_text, cUserFile, cUserText, error));

	std::vector<Secrets::Account> before;
	std::vector<Secrets::Account> after;

	// --- Keys: the provider resolved as the panel shows it, the client ID
	// the account's own or the files'
	CHECK(Secrets::KeyOf(config, Account("a", "automatic", "imap.gmail.com", "", "own-client").settings) == cOwnKey);
	CHECK(Secrets::KeyOf(config, Account("a", "automatic", "mail.example.org", "a@gmail.com").settings) == cFilesKey);
	CHECK(Secrets::KeyOf(config, Account("a", "google", "", "").settings) == cFilesKey);
	CHECK(Secrets::KeyOf(config, Account("a", "automatic", "mail.example.org", "a@example.org", "x").settings).empty());
	CHECK(Secrets::KeyOf(config, Account("a", "yahoo", "", "", "").settings).empty());		// no client ID
	CHECK(Secrets::KeyOf(config, Account("a", "acme", "", "", "x").settings).empty());		// not in the files

	// --- A secret typed for the account's own client: stored, nothing removed
	after.push_back(Account("IMAP", "automatic", "imap.gmail.com", "a@gmail.com", "own-client", "s1"));
	Secrets::Plan plan = Secrets::Decide(config, Secrets::KeysInUse(config, before), after);
	CHECK(plan.store.size() == 1 && plan.refused.empty() && plan.remove.empty());
	CHECK(plan.store.size() == 1 && plan.store[0].key == cOwnKey && plan.store[0].secret == "s1");
	CHECK(plan.store.size() == 1 && plan.store[0].accounts == std::vector<size_t>({ 0 }));

	// --- Two accounts on one client, the same secret: one entry for both;
	// an account without a typed secret on that client changes nothing
	after.push_back(Account("SMTP", "google", "smtp.gmail.com", "a@gmail.com", "own-client", "s1"));
	after.push_back(Account("CalDAV", "google", "apidata.googleusercontent.com", "a@gmail.com", "own-client"));
	plan = Secrets::Decide(config, Secrets::KeysInUse(config, before), after);
	CHECK(plan.store.size() == 1 && plan.refused.empty());
	CHECK(plan.store.size() == 1 && plan.store[0].accounts == std::vector<size_t>({ 0, 1 }));

	// Different secrets: both refused, with both names
	after[1].typed_secret = "s2";
	plan = Secrets::Decide(config, Secrets::KeysInUse(config, before), after);
	CHECK(plan.store.empty() && plan.refused.size() == 1);
	CHECK(plan.refused.size() == 1 && Contains(plan.refused[0], "IMAP, SMTP: different client secrets") &&
		Contains(plan.refused[0], "own-client of Google") && Contains(plan.refused[0], "none was stored"));

	// --- A secret for the provider files' client (no own client ID):
	// stored under the files' client
	after.clear();
	after.push_back(Account("IMAP", "automatic", "imap.gmail.com", "a@gmail.com", "", "s3"));
	plan = Secrets::Decide(config, Secrets::KeysInUse(config, before), after);
	CHECK(plan.store.size() == 1 && plan.store[0].key == cFilesKey);

	// --- Refused: no provider, no client ID, a provider not in the files
	after.clear();
	after.push_back(Account("Work", "automatic", "mail.example.org", "a@example.org", "x", "s"));
	after.push_back(Account("Yahoo", "yahoo", "imap.mail.yahoo.com", "a@yahoo.com", "", "s"));
	after.push_back(Account("Acme", "acme", "imap.acme.test", "a@acme.test", "x", "s"));
	plan = Secrets::Decide(config, Secrets::KeysInUse(config, before), after);
	CHECK(plan.store.empty() && plan.refused.size() == 3);
	CHECK(plan.refused.size() == 3 && plan.refused[0] ==
		"Work: the client secret was not stored: no provider is found for its server or e-mail domain: choose one.");
	CHECK(plan.refused.size() == 3 && plan.refused[1] == "Yahoo: the client secret was not stored: it has no client ID.");
	CHECK(plan.refused.size() == 3 && Contains(plan.refused[2], "the provider \"acme\" is not in the provider files"));

	// --- Removal: the last account using the client leaves it
	before.clear();
	before.push_back(Account("IMAP", "automatic", "imap.gmail.com", "a@gmail.com", "own-client"));
	before.push_back(Account("SMTP", "automatic", "smtp.gmail.com", "a@gmail.com", "own-client"));
	after = before;
	plan = Secrets::Decide(config, Secrets::KeysInUse(config, before), after);
	CHECK(plan.store.empty() && plan.remove.empty() && plan.refused.empty());

	after.pop_back();						// SMTP: another method
	plan = Secrets::Decide(config, Secrets::KeysInUse(config, before), after);
	CHECK(plan.remove.empty());				// IMAP still uses it

	after[0].settings.client_id.clear();	// IMAP: the files' client
	plan = Secrets::Decide(config, Secrets::KeysInUse(config, before), after);
	CHECK(plan.remove == std::vector<std::string>({ cOwnKey }));

	after.clear();							// no OAuth2 account left
	plan = Secrets::Decide(config, Secrets::KeysInUse(config, before), after);
	CHECK(plan.remove == std::vector<std::string>({ cOwnKey }));

	// The provider files' client is never removed: its secret may have been
	// moved to the keyring (task 3.6)
	before.clear();
	before.push_back(Account("IMAP", "google", "imap.gmail.com", "a@gmail.com"));
	plan = Secrets::Decide(config, Secrets::KeysInUse(config, before), after);
	CHECK(plan.remove.empty());

	// A secret replaced on the same client: stored, not removed
	before.clear();
	before.push_back(Account("IMAP", "google", "imap.gmail.com", "a@gmail.com", "own-client"));
	after = before;
	after[0].typed_secret = "s4";
	plan = Secrets::Decide(config, Secrets::KeysInUse(config, before), after);
	CHECK(plan.store.size() == 1 && plan.store[0].key == cOwnKey && plan.remove.empty());

	// --- No system file: nothing resolved, so nothing stored or removed
	oauth2::ProviderConfig none;
	CHECK(none.LoadTexts("", "", cUserFile, cUserText, error));
	plan = Secrets::Decide(none, Secrets::KeysInUse(none, before), after);
	CHECK(plan.store.empty() && plan.remove.empty() && plan.refused.size() == 1);
	CHECK(plan.refused.size() == 1 && Contains(plan.refused[0], "there is no OAuth2 provider configuration"));

	if (sFailures)
	{
		std::fprintf(stderr, "oauth2-client-secrets-test: %d of %d checks failed\n", sFailures, sChecks);
		return 1;
	}
	std::printf("oauth2-client-secrets-test: all %d checks passed\n", sChecks);
	return 0;
}
