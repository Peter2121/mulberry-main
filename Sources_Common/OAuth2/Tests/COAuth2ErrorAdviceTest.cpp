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

// COAuth2ErrorAdvice (OAUTH2-PLAN.md, task 6.4): the advice for each known
// error of each provider, the guide and section named (checked against the
// guides' headings when the source tree is there), nothing for unknown
// errors, the admin-consent address.

#include "COAuth2ErrorAdvice.h"

#include "oauth2/Encoding.h"

#include <cstdio>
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

bool Contains(const std::string& text, const std::string& part)
{
	return text.find(part) != std::string::npos;
}

oauth2::Provider Google()
{
	oauth2::Provider provider;
	provider.id = "google";
	provider.name = "Google";
	provider.client_id = "g-client";
	return provider;
}

oauth2::Provider Microsoft(const std::string& tenant = "common")
{
	oauth2::Provider provider;
	provider.id = "microsoft";
	provider.name = "Microsoft";
	provider.client_id = "00000000-1111-2222-3333-444444444444";
	provider.tenant = tenant;
	provider.scopes["always"] = { "offline_access", "openid", "email", "profile" };
	provider.scopes["mail"] = { "https://outlook.office.com/IMAP.AccessAsUser.All",
		"https://outlook.office.com/SMTP.Send", "offline_access" };
	return provider;
}

oauth2::Provider Yahoo()
{
	oauth2::Provider provider;
	provider.id = "yahoo";
	provider.name = "Yahoo";
	provider.client_id = "y-client";
	return provider;
}

oauth2::TokenError OAuth(const std::string& code, const std::string& subtype = std::string(), long aadsts = 0)
{
	oauth2::TokenError error;
	error.kind = oauth2::TokenError::Kind::OAuth;
	error.error = code;
	error.subtype = subtype;
	error.aadsts = aadsts;
	error.message = code;
	return error;
}

// The section named by an advice ('See "<section>" in <guide>.')
std::string Section(const std::string& advice)
{
	const std::string::size_type start = advice.rfind("See \"");
	if (start == std::string::npos)
		return std::string();
	const std::string::size_type end = advice.find("\" in ", start + 5);
	return end == std::string::npos ? std::string() : advice.substr(start + 5, end - start - 5);
}

// The guide's "## " and "### " headings, when the source tree is there
std::string Headings(const std::string& guide)
{
	for (const char* dir : { "../docs/oauth2/", "docs/oauth2/", "../../docs/oauth2/" })
	{
		std::ifstream file(std::string(dir) + guide);
		if (!file)
			continue;
		std::string headings;
		std::string line;
		while (std::getline(file, line))
		{
			if (line.compare(0, 3, "## ") == 0)
				headings += "\n" + line.substr(3) + "\n";
			else if (line.compare(0, 4, "### ") == 0)
				headings += "\n" + line.substr(4) + "\n";
		}
		return headings;
	}
	return std::string();
}

// The advice names its guide, and a section the guide has
void CheckSection(const oauth2::Provider& provider, const std::string& advice, int line)
{
	const std::string guide = COAuth2ErrorAdvice::GuideName(provider);
	Check(Contains(advice, " in " + guide + "."), "the guide named", line);
	const std::string section = Section(advice);
	Check(!section.empty(), "a section named", line);
	const std::string headings = Headings(guide);
	if (!headings.empty())
		Check(Contains(headings, "\n" + section + "\n"), ("the guide has the section \"" + section + "\"").c_str(), line);
}

#define CHECK_SECTION(provider, advice) CheckSection((provider), (advice), __LINE__)

} // namespace

int main()
{
	// --- Google
	{
		const oauth2::Provider google = Google();
		CHECK(COAuth2ErrorAdvice::GuideName(google) == "register-google.md");
		const char* const codes[] = { "admin_policy_enforced", "org_internal", "invalid_grant", "access_denied",
			"invalid_client", "unauthorized_client", "redirect_uri_mismatch" };
		for (const char* code : codes)
		{
			const std::string advice = COAuth2ErrorAdvice::ForError(google, OAuth(code));
			CHECK(!advice.empty());
			CHECK_SECTION(google, advice);
		}
		CHECK(Contains(COAuth2ErrorAdvice::ForError(google, OAuth("admin_policy_enforced")), "administrator"));
		CHECK(Contains(COAuth2ErrorAdvice::ForError(google, OAuth("org_internal")), "Internal"));
		CHECK(Section(COAuth2ErrorAdvice::ForError(google, OAuth("org_internal"))) ==
			"Choose the audience type first: Personal mode (recommended) or External");
		const std::string rapt = COAuth2ErrorAdvice::ForError(google, OAuth("invalid_grant", "invalid_rapt"));
		CHECK(Contains(rapt, "session control") && Contains(rapt, "sign in again"));
		CHECK(Contains(COAuth2ErrorAdvice::ForError(google, OAuth("invalid_grant")), "7 days"));
		CHECK(Contains(COAuth2ErrorAdvice::ForError(google, OAuth("access_denied")), "test user"));
		CHECK(Contains(COAuth2ErrorAdvice::ForError(google, OAuth("redirect_uri_mismatch")), "Desktop app"));
		// Unknown errors, and other kinds of failure: nothing
		CHECK(COAuth2ErrorAdvice::ForError(google, OAuth("temporarily_unavailable")).empty());
		oauth2::TokenError network;
		network.kind = oauth2::TokenError::Kind::Network;
		network.error = "invalid_grant";
		CHECK(COAuth2ErrorAdvice::ForError(google, network).empty());
		// No admin consent for Google
		CHECK(COAuth2ErrorAdvice::AdminConsentUrl(google).empty());

		const std::string browser = COAuth2ErrorAdvice::BrowserErrors(google);
		CHECK(Contains(browser, "admin_policy_enforced") && Contains(browser, "org_internal"));
		CHECK(Contains(browser, "user cap") && Contains(browser, "access_denied"));
		CHECK(Contains(browser, "\"Troubleshooting\" of register-google.md"));
		const std::string none = COAuth2ErrorAdvice::NoAnswer(google);
		CHECK(Contains(none, "If Google showed an error") && Contains(none, "register-google.md"));
	}

	// --- Microsoft: by AADSTS code
	{
		const oauth2::Provider microsoft = Microsoft();
		CHECK(COAuth2ErrorAdvice::GuideName(microsoft) == "register-microsoft.md");
		const long codes[] = { 65001, 65004, 90094, 90095, 50020, 700016, 50059, 50011, 50173, 7000218 };
		for (long code : codes)
		{
			const std::string advice = COAuth2ErrorAdvice::ForError(microsoft, OAuth("invalid_request", "", code));
			CHECK(!advice.empty());
			CHECK_SECTION(microsoft, advice);
		}
		CHECK(Section(COAuth2ErrorAdvice::ForError(microsoft, OAuth("invalid_grant", "", 65001))) == "Step 5: consent");
		const std::string approval = COAuth2ErrorAdvice::ForError(microsoft, OAuth("access_denied", "", 90094));
		CHECK(Contains(approval, "administrator") && Contains(approval, COAuth2ErrorAdvice::AdminConsentUrl(microsoft)));
		CHECK(Contains(COAuth2ErrorAdvice::ForError(microsoft, OAuth("invalid_request", "", 50020)), "\"consumers\""));
		CHECK(Contains(COAuth2ErrorAdvice::ForError(microsoft, OAuth("invalid_client", "", 7000218)),
			"Allow public client flows"));
		CHECK(Contains(COAuth2ErrorAdvice::ForError(microsoft, OAuth("invalid_grant", "", 50173)), "password"));
		// Without a known code: by the error
		CHECK(Contains(COAuth2ErrorAdvice::ForError(microsoft, OAuth("invalid_grant")), "sign in again"));
		CHECK(Contains(COAuth2ErrorAdvice::ForError(microsoft, OAuth("invalid_client")), "tenant"));
		CHECK(COAuth2ErrorAdvice::ForError(microsoft, OAuth("invalid_request", "", 12345)).empty());

		const std::string browser = COAuth2ErrorAdvice::BrowserErrors(microsoft);
		CHECK(Contains(browser, "Need admin approval") && Contains(browser, "AADSTS90094"));
		CHECK(Contains(browser, "AADSTS50020") && Contains(browser, "AADSTS700016"));
		CHECK(Contains(browser, "\"Step 5: consent\"") && Contains(browser, "register-microsoft.md"));
	}

	// --- Microsoft: the admin-consent address
	{
		const std::string url = COAuth2ErrorAdvice::AdminConsentUrl(Microsoft());
		CHECK(url.rfind("https://login.microsoftonline.com/organizations/v2.0/adminconsent?", 0) == 0);
		CHECK(Contains(url, "client_id=00000000-1111-2222-3333-444444444444"));
		CHECK(Contains(url, "redirect_uri=http%3A%2F%2Flocalhost"));
		// Every scope once, without OpenID Connect's
		CHECK(Contains(url, "scope=offline_access%20https%3A%2F%2Foutlook.office.com%2FIMAP.AccessAsUser.All%20"
			"https%3A%2F%2Foutlook.office.com%2FSMTP.Send"));
		CHECK(!Contains(url, "openid") && !Contains(url, "profile") && !Contains(url, "email"));
		// A tenant that names a directory is kept; the generic ones are not
		CHECK(Contains(COAuth2ErrorAdvice::AdminConsentUrl(Microsoft("contoso.onmicrosoft.com")),
			"microsoftonline.com/contoso.onmicrosoft.com/v2.0/adminconsent?"));
		for (const char* tenant : { "", "common", "consumers", "organizations" })
			CHECK(Contains(COAuth2ErrorAdvice::AdminConsentUrl(Microsoft(tenant)), "/organizations/v2.0/"));
		oauth2::Provider no_client = Microsoft();
		no_client.client_id.clear();
		CHECK(COAuth2ErrorAdvice::AdminConsentUrl(no_client).empty());
	}

	// --- Yahoo
	{
		const oauth2::Provider yahoo = Yahoo();
		const std::string scope = COAuth2ErrorAdvice::ForError(yahoo, OAuth("invalid_scope"));
		CHECK(Contains(scope, "mail access"));
		CHECK(Section(scope) == "C. Request mail access (commercial access form)");
		CHECK_SECTION(yahoo, scope);
		const std::string client = COAuth2ErrorAdvice::ForError(yahoo, OAuth("invalid_client"));
		CHECK(Contains(client, "public or confidential"));
		CHECK_SECTION(yahoo, client);
		CHECK(Contains(COAuth2ErrorAdvice::BrowserErrors(yahoo), "invalid_scope"));
	}

	// --- Sign Out (task 6.5): where to remove the access, and the guide's section
	{
		const std::string google = COAuth2ErrorAdvice::ManageAccess(Google());
		CHECK(Contains(google, "https://myaccount.google.com/permissions"));
		CHECK_SECTION(Google(), google);
		const std::string microsoft = COAuth2ErrorAdvice::ManageAccess(Microsoft());
		CHECK(Contains(microsoft, "https://account.live.com/consent/Manage") &&
			Contains(microsoft, "https://myapps.microsoft.com"));
		CHECK_SECTION(Microsoft(), microsoft);
		CHECK(COAuth2ErrorAdvice::ManageAccess(Yahoo()).empty());
	}

	// --- A provider without a guide: nothing
	{
		oauth2::Provider other;
		other.id = "zoho";
		other.name = "Zoho";
		CHECK(COAuth2ErrorAdvice::GuideName(other).empty());
		CHECK(COAuth2ErrorAdvice::ForError(other, OAuth("invalid_client")).empty());
		CHECK(COAuth2ErrorAdvice::BrowserErrors(other).empty());
		CHECK(COAuth2ErrorAdvice::NoAnswer(other).empty());
	}

	if (sFailures == 0)
		std::printf("oauth2-error-advice-test: all %d checks passed\n", sChecks);
	else
		std::printf("oauth2-error-advice-test: %d of %d checks failed\n", sFailures, sChecks);
	return sFailures == 0 ? 0 : 1;
}
