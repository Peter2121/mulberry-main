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

// What a provider's OAuth2 error means and what to do (OAUTH2-PLAN.md, task
// 6.4), with the section of the registration guide (docs/oauth2/register-
// <provider>.md) that tells more.  No GUI: the token manager adds the advice
// to its messages, the sign-in dialog shows the errors a provider only shows
// on its own page in the browser (they never come back to the application).
//
// Known: Google admin_policy_enforced, org_internal, invalid_rapt,
// access_denied, invalid_grant, invalid_client, redirect_uri_mismatch, the
// unverified application's user cap (browser only); Microsoft AADSTS65001,
// 65004, 90094, 90095 (with the admin-consent address), 50020, 700016, 50011,
// 50173, 7000218; Yahoo invalid_client and invalid_scope.

#ifndef __COAUTH2ERRORADVICE__MULBERRY__
#define __COAUTH2ERRORADVICE__MULBERRY__

#include "oauth2/Provider.h"
#include "oauth2/TokenClient.h"

#include <string>
#include <vector>

class COAuth2ErrorAdvice
{
public:
	// One or two sentences for this error of this provider, ending with
	// 'See "<section>" in <guide>.'; empty when nothing specific is known.
	// Never a secret: only the error's codes are read (and, for Microsoft's
	// admin approval, the client ID and tenant, which are not secret).
	static std::string ForError(const oauth2::Provider& provider, const oauth2::TokenError& error);

	// The errors the provider shows only on its page in the browser, one per
	// line ("<code>: <what to do>"), then where to read more; empty for a
	// provider without a guide
	static std::string BrowserErrors(const oauth2::Provider& provider);

	// For a browser sign-in that got no answer: the error page the provider
	// may have shown instead, and where it is explained; empty without a guide
	static std::string NoAnswer(const oauth2::Provider& provider);

	// Microsoft: the address an administrator opens to consent for the whole
	// work directory (register-microsoft.md, "Step 5: consent"): the
	// account's tenant when it names one, else "organizations"; the
	// provider's scopes but the OpenID Connect ones.  Empty for another
	// provider or without a client ID.
	static std::string AdminConsentUrl(const oauth2::Provider& provider);

	// Sign Out (task 6.5): where the user withdraws the application's access
	// at the provider ('Remove the access in ...'); empty without a guide
	static std::string ManageAccess(const oauth2::Provider& provider);

	// "register-google.md"; empty for a provider without a guide
	static std::string GuideName(const oauth2::Provider& provider);
};

#endif
