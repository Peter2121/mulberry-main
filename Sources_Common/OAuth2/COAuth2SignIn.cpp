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

#include "COAuth2SignIn.h"

#include "COAuth2ErrorAdvice.h"

#include "oauth2/Authorization.h"
#include "oauth2/IdToken.h"
#include "oauth2/Listener.h"
#include "oauth2/Pkce.h"
#include "oauth2/Random.h"

namespace
{

typedef oauth2::TokenError::Kind Kind;

bool Fail(oauth2::TokenError& error, Kind kind, const std::string& message)
{
	error = oauth2::TokenError();
	error.kind = kind;
	error.message = message;
	return false;
}

bool Cancelled(oauth2::TokenError& error)
{
	return Fail(error, Kind::Cancelled, "cancelled");
}

} // namespace

std::string COAuth2SignIn::Duration(long seconds)
{
	if (seconds >= 60 && seconds % 60 == 0)
		return std::to_string(seconds / 60) + (seconds == 60 ? " minute" : " minutes");
	return std::to_string(seconds) + (seconds == 1 ? " second" : " seconds");
}

std::string COAuth2SignIn::SelectAccountPrompt(const oauth2::Provider& provider)
{
	std::string prompt = "select_account";
	const std::map<std::string, std::string>::const_iterator found = provider.authorization_params.find("prompt");
	if (found == provider.authorization_params.end())
		return prompt;
	// Space-separated values (OpenID Connect): select_account once
	std::string::size_type start = 0;
	const std::string& values = found->second;
	while (start < values.size())
	{
		std::string::size_type end = values.find(' ', start);
		if (end == std::string::npos)
			end = values.size();
		const std::string value = values.substr(start, end - start);
		if (!value.empty() && value != "select_account")
			prompt += " " + value;
		start = end + 1;
	}
	return prompt;
}

namespace
{

std::string LowerAscii(const std::string& text)
{
	std::string lower = text;
	for (char& c : lower)
	{
		if (c >= 'A' && c <= 'Z')
			c = c - 'A' + 'a';
	}
	return lower;
}

} // namespace

COAuth2SignIn::AccountCheck COAuth2SignIn::CheckAccount(const COAuth2Manager::Request& request,
	const oauth2::TokenResponse& response)
{
	AccountCheck check;
	const oauth2::Provider& provider = request.provider;
	const std::string provider_name = provider.name.empty() ? provider.id : provider.name;
	const std::string unchecked = ": the account signed in is not checked against " + request.user + ".";

	if (response.id_token.empty())
	{
		check.message = provider_name + " gave no ID token" + unchecked;
		return check;
	}
	oauth2::IdTokenClaims claims;
	std::string error;
	if (!oauth2::ParseIdToken(response.id_token, claims, error))
	{
		check.message = provider_name + "'s ID token is unreadable (" + error + ")" + unchecked;
		return check;
	}
	if (!claims.HasAudience(provider.client_id))
		check.note = provider_name + "'s ID token was issued to another client than " + provider.client_id + ".";
	check.address = claims.Address();
	if (check.address.empty())
	{
		check.message = provider_name + "'s ID token has no e-mail address" + unchecked;
		return check;
	}
	if (LowerAscii(check.address) == LowerAscii(request.user))
	{
		check.result = AccountCheck::eSame;
		return check;
	}
	check.result = AccountCheck::eDifferent;
	check.message = "You signed in to " + provider_name + " as " + check.address + "; this account is " +
		request.user + ".";
	return check;
}

bool COAuth2SignIn::Run(const COAuth2Manager::Request& request, const Settings& settings,
	const ProgressFunction& progress, std::stop_token stop, oauth2::TokenResponse& response,
	oauth2::TokenError& error)
{
	const oauth2::Provider& provider = request.provider;
	oauth2::HttpSettings http = settings.http;
	http.stop = stop;

	// 1. The client ID, offline
	if (provider.client_id.empty())
		return Fail(error, Kind::Config, "no client ID");
	std::string form_error;
	if (!oauth2::CheckClientIdFormat(provider, form_error))
		return Fail(error, Kind::Config, form_error);

	// 2. The listener: its port is in the redirect URI
	oauth2::LoopbackListener listener;
	std::string listen_error;
	if (!listener.Open(provider.redirect, listen_error, http.log))
		return Fail(error, Kind::Config, "cannot wait for the browser: " + listen_error);
	const std::string redirect_uri = listener.RedirectUri();		// kept: Wait() forgets it
	if (!settings.listen)
	{
		listener.Close();
		if (http.log)
			http.log("* listener closed (debug switch): only a pasted URL can end the sign-in");
	}

	// 3. The registration, with the provider
	if (progress)
	{
		Progress step;
		step.step = eChecking;
		progress(step);
	}
	// One consent for every service of the provider (task 5.3)
	const std::vector<std::string>& scopes = request.sign_in_scopes.empty() ? request.scopes : request.sign_in_scopes;
	oauth2::TokenError probe_error;
	const bool registered = settings.probe ?
		settings.probe(provider, scopes, redirect_uri, http, probe_error) :
		oauth2::ProbeClient(provider, scopes, redirect_uri, http, probe_error);
	if (stop.stop_requested())
		return Cancelled(error);
	if (!registered)
	{
		// An OAuth2 error here is always a refused client; Microsoft's
		// "unknown client" (AADSTS700016...) is not an invalid_client, but
		// is reported as the client's problem all the same (the original
		// error stays in the message)
		error = probe_error;
		if (error.kind == Kind::OAuth && !error.IsClientProblem())
			error.error = "invalid_client";
		return false;
	}

	// 4. The URL, the browser
	const oauth2::Pkce pkce = oauth2::MakePkce();
	const std::string state = oauth2::MakeState();
	oauth2::AuthorizationRequest authorization;
	authorization.scopes = scopes;
	authorization.redirect_uri = redirect_uri;
	authorization.state = state;
	if (provider.pkce)
		authorization.code_challenge = pkce.challenge;
	authorization.login_hint = request.user;
	if (settings.select_account)
		authorization.overrides.emplace_back("prompt", SelectAccountPrompt(provider));
	const std::string url = oauth2::BuildAuthorizationUrl(provider, authorization);

	const oauth2::BrowserLaunch launch = settings.browser ? settings.browser(url) : oauth2::OpenBrowser(url, http.log);
	if (progress)
	{
		Progress step;
		step.step = eWaiting;
		step.url = url;
		step.browser_opened = launch.opened;
		step.browser_message = launch.message;
		step.timeout = settings.timeout;
		step.listening = settings.listen;
		progress(step);
	}

	// 5. The browser's answer
	oauth2::ListenerSettings wait;
	wait.app_name = settings.app_name;
	wait.timeout = settings.timeout;
	wait.stop = stop;
	wait.log = http.log;
	wait.take_pasted = settings.take_pasted;
	wait.pasted_refused = [&progress](const std::string& message)
	{
		if (progress)
		{
			Progress step;
			step.step = ePasteRefused;
			step.message = message;
			progress(step);
		}
	};
	const oauth2::RedirectResult redirect = listener.Wait(state, wait);
	switch (redirect.outcome)
	{
	case oauth2::RedirectResult::Outcome::Code:
		break;
	case oauth2::RedirectResult::Outcome::Error:
		error = oauth2::TokenError();
		error.kind = Kind::OAuth;
		error.error = redirect.error;
		error.description = redirect.error_description;
		error.uri = redirect.error_uri;
		error.aadsts = oauth2::FindAadstsCode(redirect.error_description);		// Microsoft (task 6.4)
		error.message = "the provider did not sign you in: " + redirect.error +
			(redirect.error_description.empty() ? std::string() : ": " + redirect.error_description);
		return false;
	case oauth2::RedirectResult::Outcome::Timeout:
	{
		// The provider may have shown an error page instead (task 6.4)
		const std::string advice = COAuth2ErrorAdvice::NoAnswer(provider);
		return Fail(error, Kind::Timeout, "no answer from the browser within " + Duration(settings.timeout) +
			(advice.empty() ? std::string() : ". " + advice));
	}
	case oauth2::RedirectResult::Outcome::Cancelled:
		return Cancelled(error);
	default:
		return Fail(error, Kind::Protocol, redirect.message);
	}
	if (stop.stop_requested())
		return Cancelled(error);

	// 6. The tokens
	if (progress)
	{
		Progress step;
		step.step = eExchanging;
		progress(step);
	}
	const oauth2::TokenEndpoint endpoint = oauth2::TokenEndpointOf(provider);
	const std::string verifier = provider.pkce ? pkce.verifier : std::string();
	const bool exchanged = settings.exchange ?
		settings.exchange(endpoint, redirect.code, verifier, redirect_uri, http, response, error) :
		oauth2::ExchangeCode(endpoint, redirect.code, verifier, redirect_uri, http, response, error);
	if (!exchanged && error.kind == Kind::OAuth && error.RequiresSignIn())
		error.message = "the code from the browser was refused: " + error.message;
	return exchanged;
}

bool COAuth2SignIn::RunDevice(const COAuth2Manager::Request& request, const Settings& settings,
	const ProgressFunction& progress, std::stop_token stop, oauth2::TokenResponse& response,
	oauth2::TokenError& error)
{
	const oauth2::Provider& provider = request.provider;
	const std::string provider_name = provider.name.empty() ? provider.id : provider.name;
	oauth2::HttpSettings http = settings.http;
	http.stop = stop;

	// 1. The client ID, offline
	if (!provider.SupportsDeviceCode())
		return Fail(error, Kind::Config, provider_name + " offers no sign-in on another device");
	if (provider.client_id.empty())
		return Fail(error, Kind::Config, "no client ID");
	std::string form_error;
	if (!oauth2::CheckClientIdFormat(provider, form_error))
		return Fail(error, Kind::Config, form_error);

	// 2. The code; the request also checks the client registration
	if (progress)
	{
		Progress step;
		step.step = eRequestingCode;
		progress(step);
	}
	const std::vector<std::string>& scopes = request.sign_in_scopes.empty() ? request.scopes : request.sign_in_scopes;
	oauth2::DeviceAuthorization authorization;
	const bool requested = settings.device_request ?
		settings.device_request(provider, scopes, http, authorization, error) :
		oauth2::RequestDeviceAuthorization(provider, scopes, http, authorization, error);
	if (stop.stop_requested())
		return Cancelled(error);
	if (!requested)
	{
		// Microsoft's "unknown client" (AADSTS700016...) is reported as the
		// client's problem, as by the browser sign-in's client check
		if (error.kind == Kind::OAuth && oauth2::IsUnknownClient(error) && !error.IsClientProblem())
			error.error = "invalid_client";
		if (error.kind == Kind::OAuth)
			error.message = "no code from " + provider_name + ": " + error.message;
		return false;
	}

	// 3. The code shown
	if (progress)
	{
		Progress step;
		step.step = eDeviceWaiting;
		step.user_code = authorization.user_code;
		step.verification_uri = authorization.verification_uri;
		step.verification_uri_complete = authorization.verification_uri_complete;
		step.expires_at = authorization.received_at + authorization.expires_in;
		progress(step);
	}

	// 4. The sign-in on the other device
	const oauth2::TokenEndpoint endpoint = oauth2::TokenEndpointOf(provider);
	const bool granted = settings.device_wait ?
		settings.device_wait(endpoint, authorization, 0, http, response, error) :
		oauth2::WaitForDeviceToken(endpoint, authorization, 0, http, response, error);
	if (granted)
		return true;
	if (error.kind == Kind::Cancelled || stop.stop_requested())
		return Cancelled(error);
	if (error.kind == Kind::Timeout)
	{
		error.message = "the code expired after " + Duration(authorization.expires_in) + " without a sign-in";
		return false;
	}
	if (error.kind == Kind::OAuth)
	{
		switch (oauth2::ClassifyDevicePoll(error))
		{
		case oauth2::DevicePoll::Denied:
			error.message = "the sign-in was refused on the other device (" + error.error + ")";
			break;
		case oauth2::DevicePoll::Expired:
			error.message = provider_name + " says the code expired (" + error.error + "): sign in again";
			break;
		default:
			// Microsoft's AADSTS7000218 (public client flows off in the
			// registration) is explained by the token manager with the
			// other provider errors (COAuth2ErrorAdvice, task 6.4)
			break;
		}
	}
	return false;
}
