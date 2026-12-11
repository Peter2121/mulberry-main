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

#include "COAuth2ErrorAdvice.h"

#include "oauth2/Encoding.h"

#include <algorithm>

namespace
{

// The sections of the guides (their headings, word for word)
const char* const cGoogleTrouble = "Troubleshooting";
const char* const cGoogleAudience = "Choose the audience type first: Personal mode (recommended) or External";
const char* const cGoogleRecord = "What to record";
const char* const cMicrosoftRegister = "Step 1: register the application";
const char* const cMicrosoftRedirect = "Step 2: redirect URIs";
const char* const cMicrosoftPublic = "Step 3: allow public client flows (for the device code)";
const char* const cMicrosoftConsent = "Step 5: consent";
const char* const cMicrosoftRecord = "What to record";
const char* const cMicrosoftTrouble = "Troubleshooting";
const char* const cGoogleRevoke = "Revoking access (for tests)";
const char* const cMicrosoftRevoke = "Revoking access (for tests)";
const char* const cYahooAccess = "C. Request mail access (commercial access form)";
const char* const cYahooTrouble = "Troubleshooting";

enum EProvider
{
	eOther,
	eGoogle,
	eMicrosoft,
	eYahoo
};

EProvider Which(const oauth2::Provider& provider)
{
	if (provider.id == "google")
		return eGoogle;
	if (provider.id == "microsoft")
		return eMicrosoft;
	if (provider.id == "yahoo")
		return eYahoo;
	return eOther;
}

std::string Name(const oauth2::Provider& provider)
{
	return provider.name.empty() ? provider.id : provider.name;
}

std::string See(const oauth2::Provider& provider, const char* section)
{
	return std::string(" See \"") + section + "\" in " + COAuth2ErrorAdvice::GuideName(provider) + ".";
}

// The tenant of a work directory, or empty for the generic ones
bool NamesTenant(const std::string& tenant)
{
	return !tenant.empty() && tenant != "common" && tenant != "organizations" && tenant != "consumers";
}

std::string AdminApproval(const oauth2::Provider& provider)
{
	std::string text = "An administrator of the work directory must consent to this application once for all its users";
	const std::string url = COAuth2ErrorAdvice::AdminConsentUrl(provider);
	if (!url.empty())
		text += ", by opening this address: " + url;
	return text + "." + See(provider, cMicrosoftConsent);
}

std::string ForGoogle(const oauth2::Provider& provider, const oauth2::TokenError& error)
{
	if (error.error == "admin_policy_enforced")
		return "The administrator of your Google Workspace blocks this application: ask them to allow it "
			"(Admin console, Security, API controls)." + See(provider, cGoogleTrouble);
	if (error.error == "org_internal")
		return "This client is limited to the users of another Google Workspace organisation (audience "
			"Internal): use a client of your own." + See(provider, cGoogleAudience);
	if (error.error == "invalid_grant" && error.subtype == "invalid_rapt")
		return "Your Google Workspace asks you to sign in again from time to time (session control): sign in "
			"again." + See(provider, cGoogleTrouble);
	if (error.error == "invalid_grant")
		return "The authorization was revoked, has expired (after 7 days for a client in Testing mode), the "
			"password was changed, or it was unused for 6 months: sign in again." + See(provider, cGoogleTrouble);
	if (error.error == "access_denied")
		return "The sign-in was declined in the browser, or this Google account is not a test user of a client "
			"in Testing mode (add it to the client's audience)." + See(provider, cGoogleTrouble);
	if (error.error == "invalid_client" || error.error == "unauthorized_client")
		return "The client ID or secret is mistyped, or the client was deleted." + See(provider, cGoogleRecord);
	if (error.error == "redirect_uri_mismatch")
		return "The client is not of the type Desktop app." + See(provider, cGoogleTrouble);
	return std::string();
}

std::string ForMicrosoft(const oauth2::Provider& provider, const oauth2::TokenError& error)
{
	switch (error.aadsts)
	{
	case 65001:
		return "Consent to this application is missing for this account: sign in again and accept it; on a work "
			"account an administrator may have to consent." + See(provider, cMicrosoftConsent);
	case 65004:
	case 90094:
	case 90095:
		return AdminApproval(provider);
	case 50020:
		return "This account is not in the directory the account's tenant names: set the tenant to \"common\" "
			"(any account), \"consumers\" (personal accounts) or \"organizations\" (work accounts), or use an "
			"account of that directory." + See(provider, cMicrosoftTrouble);
	case 700016:
	case 50059:
		return "The client ID is wrong, or the application is not registered for this kind of account or for "
			"this tenant." + See(provider, cMicrosoftRegister);
	case 50011:
		return "The redirect URI is not registered for the application." + See(provider, cMicrosoftRedirect);
	case 50173:
		return "The password was changed or the access revoked since the last sign-in: sign in again." +
			See(provider, cMicrosoftTrouble);
	case 7000218:
		return "Turn on \"Allow public client flows\" in the application's registration." +
			See(provider, cMicrosoftPublic);
	default:
		break;
	}
	if (error.error == "invalid_grant")
		return "The sign-in has expired or was revoked: sign in again." + See(provider, cMicrosoftTrouble);
	if (error.error == "invalid_client" || error.error == "unauthorized_client")
		return "The client ID or the tenant is wrong." + See(provider, cMicrosoftRecord);
	return std::string();
}

std::string ForYahoo(const oauth2::Provider& provider, const oauth2::TokenError& error)
{
	if (error.error == "invalid_scope")
		return "Yahoo has not granted mail access to this application: it has to be requested from Yahoo." +
			See(provider, cYahooAccess);
	if (error.error == "invalid_client" || error.error == "unauthorized_client")
		return "The client ID or secret is wrong, or the client's type (public or confidential) is not the "
			"registered one." + See(provider, cYahooTrouble);
	return std::string();
}

} // namespace

std::string COAuth2ErrorAdvice::GuideName(const oauth2::Provider& provider)
{
	switch (Which(provider))
	{
	case eGoogle:		return "register-google.md";
	case eMicrosoft:	return "register-microsoft.md";
	case eYahoo:		return "register-yahoo.md";
	default:			return std::string();
	}
}

std::string COAuth2ErrorAdvice::ForError(const oauth2::Provider& provider, const oauth2::TokenError& error)
{
	if (error.kind != oauth2::TokenError::Kind::OAuth)
		return std::string();
	switch (Which(provider))
	{
	case eGoogle:		return ForGoogle(provider, error);
	case eMicrosoft:	return ForMicrosoft(provider, error);
	case eYahoo:		return ForYahoo(provider, error);
	default:			return std::string();
	}
}

std::string COAuth2ErrorAdvice::BrowserErrors(const oauth2::Provider& provider)
{
	std::string text;
	switch (Which(provider))
	{
	case eGoogle:
		text = "Errors Google shows in the browser:\n"
			"- \"Error 400: admin_policy_enforced\": your Google Workspace's administrator blocks this application.\n"
			"- \"Error 403: org_internal\": the client is limited to another organisation's users; use a client "
				"of your own.\n"
			"- \"Error 403: access_denied\": this account is not a test user of a client in Testing mode; add it "
				"to the client's audience.\n"
			"- \"Google hasn't verified this app\": expected for your own client; continue with Advanced.\n"
			"- \"This app has reached its user cap\" or \"app is blocked\": an unverified client is limited to "
				"100 users; use a client of your own.\n"
			"- \"Error 400: redirect_uri_mismatch\": the client is not of the type Desktop app.\n";
		return text + "More in \"" + cGoogleTrouble + "\" of " + GuideName(provider) + ".";
	case eMicrosoft:
		text = "Errors Microsoft shows in the browser:\n"
			"- \"Need admin approval\" (AADSTS90094, AADSTS90095): an administrator of the work directory must "
				"consent once for all its users; Copy Admin Address gives the address to send them.\n"
			"- AADSTS65004: the consent page ended without approval; on a work account, the same.\n"
			"- AADSTS50020: the account is not in the directory of the account's tenant; set the tenant to "
				"\"common\", \"consumers\" or \"organizations\".\n"
			"- AADSTS700016: wrong client ID, or the application is not registered for this kind of account.\n"
			"- AADSTS50011: the redirect URI is not registered for the application.\n";
		return text + "More in \"" + cMicrosoftConsent + "\" and \"" + cMicrosoftTrouble + "\" of " +
			GuideName(provider) + ".";
	case eYahoo:
		text = "Errors Yahoo shows in the browser:\n"
			"- invalid_scope: Yahoo has not granted mail access to this application.\n"
			"- a redirect_uri error: the redirect URI differs from the registered one.\n";
		return text + "More in \"" + cYahooTrouble + "\" of " + GuideName(provider) + ".";
	default:
		return std::string();
	}
}

std::string COAuth2ErrorAdvice::ManageAccess(const oauth2::Provider& provider)
{
	switch (Which(provider))
	{
	case eGoogle:
		return "Remove it at https://myaccount.google.com/permissions if needed." + See(provider, cGoogleRevoke);
	case eMicrosoft:
		return "Remove it at https://account.live.com/consent/Manage (personal account) or "
			"https://myapps.microsoft.com (work account)." + See(provider, cMicrosoftRevoke);
	default:
		return std::string();
	}
}

std::string COAuth2ErrorAdvice::NoAnswer(const oauth2::Provider& provider)
{
	const std::string guide = GuideName(provider);
	if (guide.empty())
		return std::string();
	return "If " + Name(provider) + " showed an error in the browser instead, \"" +
		(Which(provider) == eMicrosoft ? cMicrosoftTrouble : Which(provider) == eGoogle ? cGoogleTrouble : cYahooTrouble) +
		"\" in " + guide + " explains it.";
}

std::string COAuth2ErrorAdvice::AdminConsentUrl(const oauth2::Provider& provider)
{
	if (Which(provider) != eMicrosoft || provider.client_id.empty())
		return std::string();

	// Every scope the application asks for, but OpenID Connect's (not
	// consented to by an administrator), each once
	std::vector<std::string> scopes;
	for (const auto& group : provider.scopes)
	{
		for (const std::string& scope : group.second)
		{
			if (scope == "openid" || scope == "email" || scope == "profile")
				continue;
			if (std::find(scopes.begin(), scopes.end(), scope) == scopes.end())
				scopes.push_back(scope);
		}
	}
	std::string scope_list;
	for (const std::string& scope : scopes)
		scope_list += (scope_list.empty() ? "" : " ") + scope;

	const std::string tenant = NamesTenant(provider.tenant) ? provider.tenant : std::string("organizations");
	oauth2::Params params = { { "client_id", provider.client_id }, { "redirect_uri", "http://localhost" } };
	if (!scope_list.empty())
		params.emplace_back("scope", scope_list);
	return "https://login.microsoftonline.com/" + oauth2::PercentEncode(tenant) + "/v2.0/adminconsent?" +
		oauth2::BuildQuery(params);
}
