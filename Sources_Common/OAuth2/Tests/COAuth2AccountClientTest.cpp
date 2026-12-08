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

// Tests of COAuth2AccountClient (OAUTH2-PLAN.md, task 3.2b): the provider
// "Automatic" chooses, and where an account's client and its secret come
// from.  The configurations are loaded from texts; no file is written.
//
//   oauth2-account-client-test <system provider file of the source tree>

#include "COAuth2AccountClient.h"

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

const char* cHome = "/home/tester";
const char* cSystemFile = "/usr/local/etc/mulberry/oauth2-providers.conf.json";
const char* cUserFile = "/home/tester/.config/mulberry/oauth2-providers.conf.json";

// Google with its secret, Microsoft without (a public client)
const char* cUserText =
	"{\n"
	"  \"version\": 1,\n"
	"  \"providers\": {\n"
	"    \"google\": { \"client_id\": \"g-client\", \"client_secret\": \"g-secret\" },\n"
	"    \"microsoft\": { \"client_id\": \"00000000-0000-0000-0000-000000000000\" }\n"
	"  }\n"
	"}\n";

typedef COAuth2AccountClient Client;

Client::Settings Account(const std::string& provider, const std::string& server, const std::string& user)
{
	Client::Settings settings;
	settings.provider = provider;
	settings.server = server;
	settings.user = user;
	return settings;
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
	::setenv("HOME", cHome, 1);

	// --- Server names
	CHECK(Client::HostOf("imap.gmail.com") == "imap.gmail.com");
	CHECK(Client::HostOf("imap.gmail.com:993") == "imap.gmail.com");
	CHECK(Client::HostOf("[::1]:993") == "::1");
	CHECK(Client::HostOf("https://www.googleapis.com/caldav/v2/") == "www.googleapis.com");
	CHECK(Client::HostOf("").empty());

	oauth2::ProviderConfig config;
	oauth2::ConfigError error;

	// --- No system file: no configuration, whatever the user file says
	CHECK(config.LoadTexts("", "", cUserFile, cUserText, error));
	Client client = Client::Describe(config, Account("automatic", "imap.gmail.com", "a@gmail.com"));
	CHECK(client.mProviderState == Client::eNoConfiguration);
	CHECK(client.mProvider == nullptr);
	CHECK(client.ClientText(Account("automatic", "", ""), cSystemFile) ==
		"OAuth2 provider configuration not found (expected at " + std::string(cSystemFile) + ").");

	CHECK(config.LoadTexts(cSystemFile, system_text, cUserFile, cUserText, error));

	// --- The popup: Automatic, the providers in the files' order, then an
	// unknown choice kept
	std::vector<std::pair<std::string, std::string>> choices = Client::Choices(config, "automatic");
	CHECK(choices.size() == 7);
	CHECK(choices[0].first == "automatic" && choices[0].second == "Automatic");
	CHECK(choices[1].first == "google" && choices[1].second == "Google");
	CHECK(choices[2].first == "microsoft" && choices[2].second == "Microsoft");
	CHECK(choices[5].second == "Mail.ru");
	CHECK(choices[6].first == "zoho");
	CHECK(Client::Choices(config, "google").size() == 7);
	choices = Client::Choices(config, "acme");
	CHECK(choices.size() == 8 && choices[7].first == "acme" && choices[7].second == "acme (not in the provider files)");

	// --- Automatic: the server first, then the user's domain
	const oauth2::Provider* google = config.Find("google");
	const oauth2::Provider* microsoft = config.Find("microsoft");
	CHECK(google != nullptr && microsoft != nullptr);
	CHECK(Client::Resolve(config, "automatic", "imap.gmail.com:993", "") == google);
	CHECK(Client::Resolve(config, "automatic", "outlook.office365.com", "a@gmail.com") == microsoft);
	CHECK(Client::Resolve(config, "automatic", "mail.example.org", "a@gmail.com") == google);
	CHECK(Client::Resolve(config, "", "", "a@googlemail.com") == google);
	CHECK(Client::Resolve(config, "automatic", "mail.example.org", "a@example.org") == nullptr);
	CHECK(Client::Resolve(config, "microsoft", "imap.gmail.com", "a@gmail.com") == microsoft);
	CHECK(Client::Resolve(config, "acme", "imap.gmail.com", "") == nullptr);

	// --- The user file's client, its secret in the same file
	Client::Settings settings = Account("automatic", "imap.gmail.com", "a@gmail.com");
	client = Client::Describe(config, settings);
	CHECK(client.mProviderState == Client::eProviderFound && client.mProvider == google);
	CHECK(client.mAutomatic && client.ProviderText() == "-> Google");
	CHECK(client.mClient == Client::eClientUserFile && client.mClientID == "g-client");
	CHECK(client.mSecret == Client::eSecretFile && client.mSecretFile == cUserFile);
	CHECK(client.ClientText(settings, cSystemFile) ==
		"Client from ~/.config/mulberry/oauth2-providers.conf.json; secret in that file.");

	// The keyring is looked up first, for (provider, client ID)
	std::string asked;
	client = Client::Describe(config, settings,
		[&asked](const std::string& provider, const std::string& client_id)
		{ asked = provider + ":" + client_id; return true; });
	CHECK(asked == "google:g-client");
	CHECK(client.mSecret == Client::eSecretKeyring);
	CHECK(Contains(client.ClientText(settings, cSystemFile), "; secret in the keyring."));
	CHECK(Contains(client.ClientText(settings, cSystemFile, true), "; secret kept for this session only."));

	// --- Microsoft chosen, the user file's client without a secret
	settings = Account("microsoft", "outlook.office365.com", "a@outlook.com");
	client = Client::Describe(config, settings);
	CHECK(!client.mAutomatic && client.ProviderText().empty());
	CHECK(client.mClient == Client::eClientUserFile);
	CHECK(client.mSecret == Client::eSecretNone);
	CHECK(Contains(client.ClientText(settings, cSystemFile), "; no secret (public client)."));
	CHECK(client.mProvider->UsesTenant() && client.mProvider->tenant == "common");

	// --- The account's own client: the files' secret is another client's
	settings = Account("google", "imap.gmail.com", "a@gmail.com");
	settings.client_id = "own-client";
	client = Client::Describe(config, settings);
	CHECK(client.mClient == Client::eClientOwn && client.mClientID == "own-client");
	CHECK(client.mSecret == Client::eSecretNone);
	CHECK(client.ClientText(settings, cSystemFile) == "This account's own client; no secret (public client).");
	settings.own_secret = true;
	client = Client::Describe(config, settings);
	CHECK(client.mSecret == Client::eSecretOwn);
	CHECK(client.ClientText(settings, cSystemFile) == "This account's own client; new secret, stored in the keyring at OK.");

	// The own client ID equal to the files': the files' secret applies
	settings.client_id = "g-client";
	settings.own_secret = false;
	client = Client::Describe(config, settings);
	CHECK(client.mClient == Client::eClientOwn && client.mSecret == Client::eSecretFile);

	// --- No client ID anywhere (Yahoo has none in either file)
	settings = Account("yahoo", "imap.mail.yahoo.com", "a@yahoo.com");
	client = Client::Describe(config, settings);
	CHECK(client.mProviderState == Client::eProviderFound && client.mClient == Client::eClientNone);
	CHECK(Contains(client.ClientText(settings, cSystemFile), "No client ID"));

	// --- Automatic finds nothing; an unknown provider
	settings = Account("automatic", "mail.example.org:993", "a@example.org");
	client = Client::Describe(config, settings);
	CHECK(client.mProviderState == Client::eAutomaticNotFound && client.ProviderText() == "-> none found");
	CHECK(client.ClientText(settings, cSystemFile) ==
		"No provider lists the server mail.example.org or the domain example.org: choose one.");
	settings = Account("automatic", "", "someone");
	CHECK(Client::Describe(config, settings).ClientText(settings, cSystemFile) ==
		"No provider lists this account: choose one.");
	settings = Account("acme", "imap.gmail.com", "a@gmail.com");
	client = Client::Describe(config, settings);
	CHECK(client.mProviderState == Client::eProviderUnknown);
	CHECK(client.ClientText(settings, cSystemFile) == "The provider \"acme\" is not in the provider files.");

	// --- A client in the system file (a site installation), its secret
	// in the user file
	std::string site_text = system_text;
	const std::string old_id = "\"client_id\": \"\"";
	std::string::size_type pos = site_text.find("\"yandex\": {");
	pos = pos == std::string::npos ? pos : site_text.find(old_id, pos);
	CHECK(pos != std::string::npos);
	if (pos != std::string::npos)
		site_text.replace(pos, old_id.size(), "\"client_id\": \"site-client\"");
	oauth2::ProviderConfig site;
	CHECK(site.LoadTexts(cSystemFile, site_text, cUserFile,
		"{ \"version\": 1, \"providers\": { \"yandex\": { \"client_secret\": \"y-secret\" } } }", error));
	settings = Account("automatic", "imap.yandex.com", "a@yandex.ru");
	client = Client::Describe(site, settings);
	CHECK(client.mClient == Client::eClientSystemFile && client.mClientID == "site-client");
	CHECK(client.mSecret == Client::eSecretFile && client.mSecretFile == cUserFile);
	CHECK(client.ClientText(settings, cSystemFile) == "Client from " + std::string(cSystemFile) +
		"; secret in ~/.config/mulberry/oauth2-providers.conf.json.");

	// --- The token manager's request (task 3.3)
	COAuth2Manager::Request request;
	std::string request_error;
	std::string looked_up;
	const Client::SecretLookup keyring = [&looked_up](const std::string& provider, const std::string& client_id,
		std::string& secret)
	{
		looked_up = provider + ":" + client_id;
		if (client_id != "own-client")
			return false;
		secret = "keyring-secret";
		return true;
	};
	const std::vector<std::string> mail = { "mail" };

	// The files' client and secret; the scopes of the service
	settings = Account("automatic", "imap.gmail.com", "a@gmail.com");
	CHECK(Client::MakeRequest(config, settings, "", keyring, mail, request, request_error));
	CHECK(looked_up == "google:g-client");
	CHECK(request.provider.id == "google" && request.user == "a@gmail.com");
	CHECK(request.provider.client_id == "g-client" && request.provider.client_secret == "g-secret");
	CHECK(request.scopes == std::vector<std::string>({ "openid", "email", "https://mail.google.com/" }));

	// One consent for every service (task 5.3): a sign-in asks for all of
	// Google's groups; the grant must include the service's own scopes
	CHECK(request.sign_in_scopes == std::vector<std::string>({ "openid", "email",
		"https://www.googleapis.com/auth/calendar", "https://www.googleapis.com/auth/carddav",
		"https://mail.google.com/" }));
	CHECK(request.required_scopes == std::vector<std::string>({ "https://mail.google.com/" }));
	CHECK(request.service == "mail");
	CHECK(Client::MakeRequest(config, settings, "", keyring, std::vector<std::string>(1, "contacts"), request,
		request_error));
	CHECK(request.scopes == std::vector<std::string>({ "openid", "email", "https://www.googleapis.com/auth/carddav" }));
	CHECK(request.required_scopes == std::vector<std::string>({ "https://www.googleapis.com/auth/carddav" }));
	CHECK(request.service == "contacts");
	CHECK(request.sign_in_scopes.size() == 5);

	// The account's own client: the keyring's secret, never the files'
	settings.client_id = "own-client";
	CHECK(Client::MakeRequest(config, settings, "", keyring, mail, request, request_error));
	CHECK(request.provider.client_id == "own-client" && request.provider.client_secret == "keyring-secret");
	CHECK(Client::MakeRequest(config, settings, "", Client::SecretLookup(), mail, request, request_error));
	CHECK(request.provider.client_id == "own-client" && request.provider.client_secret.empty());

	// A secret typed and not yet stored comes first
	looked_up.clear();
	CHECK(Client::MakeRequest(config, settings, "typed", keyring, mail, request, request_error));
	CHECK(request.provider.client_secret == "typed" && looked_up.empty());

	// Microsoft: the account's tenant in the token endpoint
	settings = Account("microsoft", "outlook.office365.com", "a@example.com");
	settings.tenant = "contoso.example";
	CHECK(Client::MakeRequest(config, settings, "", keyring, mail, request, request_error));
	CHECK(oauth2::TokenEndpointOf(request.provider).url ==
		"https://login.microsoftonline.com/contoso.example/oauth2/v2.0/token");
	CHECK(request.scopes.size() == 7 && request.scopes[0] == "offline_access");
	CHECK(request.sign_in_scopes == request.scopes);		// Microsoft: mail only (task 5.3)
	CHECK(request.required_scopes.size() == 3);

	// No provider, no client ID: the panel's message
	settings = Account("automatic", "mail.example.org", "a@example.org");
	CHECK(!Client::MakeRequest(config, settings, "", keyring, mail, request, request_error));
	CHECK(request_error == "No provider lists the server mail.example.org or the domain example.org: choose one.");
	settings = Account("yahoo", "imap.mail.yahoo.com", "a@yahoo.com");
	CHECK(!Client::MakeRequest(config, settings, "", keyring, mail, request, request_error));
	CHECK(Contains(request_error, "No client ID"));

	if (sFailures)
	{
		std::fprintf(stderr, "oauth2-account-client-test: %d of %d checks failed\n", sFailures, sChecks);
		return 1;
	}
	std::printf("oauth2-account-client-test: all %d checks passed\n", sChecks);
	return 0;
}
