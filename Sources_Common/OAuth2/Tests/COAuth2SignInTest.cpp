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

// Tests of COAuth2SignIn (OAUTH2-PLAN.md, task 3.4): the steps in order,
// the browser's answers, the errors, cancellation.  The loopback listener is
// the real one; the browser is a thread sending the redirect to it, the
// client check and the code exchange are fakes: no network beyond
// 127.0.0.1, no GUI.

#include "COAuth2SignIn.h"

#include "oauth2/Pkce.h"

#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>

#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

using namespace std::chrono_literals;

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

std::string Param(const std::string& url, const std::string& name)
{
	const std::string::size_type query = url.find('?');
	oauth2::Params params;
	if (query == std::string::npos || !oauth2::ParseQuery(url.substr(query + 1), params))
		return std::string();
	for (const auto& param : params)
	{
		if (param.first == name)
			return param.second;
	}
	return std::string();
}

// GET of "http://127.0.0.1:PORT/path?query", the answer ignored
void Get(const std::string& url)
{
	const std::string prefix = "http://127.0.0.1:";
	if (url.compare(0, prefix.size(), prefix) != 0)
		return;
	const std::string rest = url.substr(prefix.size());
	// "PORT", "PORT/path?query" or "PORT?query" (a redirect URI without path)
	const std::string::size_type end = rest.find_first_of("/?");
	const int port = std::stoi(rest.substr(0, end));
	std::string target = end == std::string::npos ? "/" : rest.substr(end);
	if (target[0] == '?')
		target = "/" + target;

	const int fd = ::socket(AF_INET, SOCK_STREAM, 0);
	sockaddr_in address;
	std::memset(&address, 0, sizeof(address));
	address.sin_family = AF_INET;
	address.sin_port = htons(port);
	address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
	if (::connect(fd, reinterpret_cast<sockaddr*>(&address), sizeof(address)) == 0)
	{
		// The listener wants the redirect's host and port, as a browser sends them
		const std::string request = "GET " + target + " HTTP/1.1\r\nHost: 127.0.0.1:" + std::to_string(port) +
			"\r\nConnection: close\r\n\r\n";
		(void) ::write(fd, request.data(), request.size());
		char buffer[4096];
		while (::read(fd, buffer, sizeof(buffer)) > 0) {}
	}
	::close(fd);
}

// What the fakes saw and do
struct Fakes
{
	std::mutex					lock;
	std::vector<std::string>	steps;
	std::string					url;			// the authorization URL
	std::atomic<int>			probes{0};
	std::atomic<int>			browsers{0};
	std::string					probe_error;	// the client check fails with it
	std::string					answer;			// the browser's redirect query, "code" or "error"
	std::string					code;			// exchanged
	std::string					verifier;
	std::string					redirect_uri;
	std::vector<std::jthread>	browsers_running;
	bool						listening = true;	// eWaiting's
	std::vector<std::string>	refused;		// ePasteRefused's messages
	std::vector<std::string>	to_paste;		// pasted in turn once the URL is known; "{redirect}", "{state}" replaced
};

// Pastes fakes.to_paste in turn, once the authorization URL is known
std::function<std::string()> Paster(Fakes& fakes)
{
	return [&fakes]()
	{
		std::lock_guard<std::mutex> guard(fakes.lock);
		if (fakes.url.empty() || fakes.to_paste.empty())
			return std::string();
		std::string text = fakes.to_paste.front();
		fakes.to_paste.erase(fakes.to_paste.begin());
		for (const char* name : { "redirect", "state" })
		{
			const std::string mark = std::string("{") + name + "}";
			const std::string value = Param(fakes.url, std::string(name) == "redirect" ? "redirect_uri" : name);
			for (std::string::size_type at; (at = text.find(mark)) != std::string::npos; )
				text.replace(at, mark.size(), value);
		}
		return text;
	};
}

COAuth2SignIn::Settings MakeSettings(Fakes& fakes, long timeout = 10)
{
	COAuth2SignIn::Settings settings;
	settings.app_name = "Test";
	settings.timeout = timeout;
	settings.probe = [&fakes](const oauth2::Provider&, const std::vector<std::string>&, const std::string&,
		const oauth2::HttpSettings&, oauth2::TokenError& error)
	{
		++fakes.probes;
		if (fakes.probe_error.empty())
			return true;
		error.kind = oauth2::TokenError::Kind::OAuth;
		error.error = fakes.probe_error;
		error.message = fakes.probe_error + ": unknown client";
		return false;
	};
	settings.browser = [&fakes](const std::string& url)
	{
		++fakes.browsers;
		oauth2::BrowserLaunch launch;
		launch.opened = true;
		launch.command = "fake";
		if (fakes.answer.empty())
			return launch;		// the user never comes back
		const std::string redirect = Param(url, "redirect_uri");
		const std::string state = fakes.answer == "wrong-state" ? std::string("forged") : Param(url, "state");
		const std::string query = fakes.answer == "error" ? "error=access_denied&error_description=No&state=" + state
			: "code=the-code&state=" + state;
		fakes.browsers_running.emplace_back([redirect, query]() { Get(redirect + "?" + query); });
		return launch;
	};
	settings.exchange = [&fakes](const oauth2::TokenEndpoint& endpoint, const std::string& code,
		const std::string& verifier, const std::string& redirect_uri, const oauth2::HttpSettings&,
		oauth2::TokenResponse& response, oauth2::TokenError&)
	{
		fakes.code = code;
		fakes.verifier = verifier;
		fakes.redirect_uri = redirect_uri;
		response.access_token = "access-" + endpoint.client_id;
		response.refresh_token = "refresh";
		response.expires_in = 3600;
		return true;
	};
	return settings;
}

COAuth2SignIn::ProgressFunction Record(Fakes& fakes)
{
	return [&fakes](const COAuth2SignIn::Progress& progress)
	{
		std::lock_guard<std::mutex> guard(fakes.lock);
		static const char* const names[] = { "checking", "waiting", "exchanging", "requesting-code", "device-waiting",
			"paste-refused" };
		fakes.steps.push_back(names[progress.step]);
		if (progress.step == COAuth2SignIn::eWaiting)
		{
			fakes.url = progress.url;
			fakes.listening = progress.listening;
		}
		if (progress.step == COAuth2SignIn::ePasteRefused)
			fakes.refused.push_back(progress.message);
	};
}

// The sign-in on another device (task 6.1): what the fakes saw and do
struct DeviceFakes
{
	std::mutex					lock;
	std::vector<std::string>	steps;
	COAuth2SignIn::Progress		shown;			// the eDeviceWaiting progress
	std::vector<std::string>	scopes;			// asked for
	std::string					request_error;	// the code request fails with it ("AADSTS700016": unknown client)
	std::string					wait_error;		// the polling ends with it; "timeout", "stop" (waits for the stop)
	long						aadsts = 0;
	std::string					device_code;	// polled with
	std::atomic<bool>			waiting{false};
};

COAuth2SignIn::Settings MakeDeviceSettings(DeviceFakes& fakes)
{
	COAuth2SignIn::Settings settings;
	settings.app_name = "Test";
	settings.device_request = [&fakes](const oauth2::Provider&, const std::vector<std::string>& scopes,
		const oauth2::HttpSettings&, oauth2::DeviceAuthorization& authorization, oauth2::TokenError& error)
	{
		fakes.scopes = scopes;
		if (fakes.request_error == "AADSTS700016")
		{
			error.kind = oauth2::TokenError::Kind::OAuth;
			error.error = "unauthorized_client";
			error.aadsts = 700016;
			error.message = "unauthorized_client: AADSTS700016: Application not found";
			return false;
		}
		if (!fakes.request_error.empty())
		{
			error.kind = oauth2::TokenError::Kind::Network;
			error.message = fakes.request_error;
			return false;
		}
		authorization.device_code = "the-device-code";
		authorization.user_code = "ABCD-1234";
		authorization.verification_uri = "https://login.example.test/device";
		authorization.verification_uri_complete = "https://login.example.test/device?code=ABCD-1234";
		authorization.expires_in = 900;
		authorization.interval = 5;
		authorization.received_at = 1000;
		return true;
	};
	settings.device_wait = [&fakes](const oauth2::TokenEndpoint& endpoint,
		const oauth2::DeviceAuthorization& authorization, long, const oauth2::HttpSettings& http,
		oauth2::TokenResponse& response, oauth2::TokenError& error)
	{
		fakes.device_code = authorization.device_code;
		fakes.waiting = true;
		if (fakes.wait_error == "stop")
		{
			while (!http.stop.stop_requested())
				std::this_thread::sleep_for(5ms);
			error.kind = oauth2::TokenError::Kind::Cancelled;
			error.message = "cancelled";
			return false;
		}
		if (fakes.wait_error == "timeout")
		{
			error.kind = oauth2::TokenError::Kind::Timeout;
			error.message = "the code expired after 900 s without a sign-in";
			return false;
		}
		if (!fakes.wait_error.empty())
		{
			error.kind = oauth2::TokenError::Kind::OAuth;
			error.error = fakes.wait_error;
			error.aadsts = fakes.aadsts;
			error.message = fakes.wait_error + ": from the provider";
			return false;
		}
		response.access_token = "access-" + endpoint.client_id;
		response.refresh_token = "refresh";
		response.expires_in = 3600;
		return true;
	};
	return settings;
}

COAuth2SignIn::ProgressFunction RecordDevice(DeviceFakes& fakes)
{
	return [&fakes](const COAuth2SignIn::Progress& progress)
	{
		std::lock_guard<std::mutex> guard(fakes.lock);
		static const char* const names[] = { "checking", "waiting", "exchanging", "requesting-code", "device-waiting" };
		fakes.steps.push_back(names[progress.step]);
		if (progress.step == COAuth2SignIn::eDeviceWaiting)
			fakes.shown = progress;
	};
}

COAuth2Manager::Request MakeDeviceRequest()
{
	COAuth2Manager::Request request;
	request.provider.id = "microsoft";
	request.provider.name = "Microsoft";
	request.provider.authorization_endpoint = "https://login.example.test/authorize";
	request.provider.token_endpoint = "https://login.example.test/token";
	request.provider.device_authorization_endpoint = "https://login.example.test/devicecode";
	request.provider.redirect = "http://127.0.0.1";
	request.provider.client_id = "m-client";
	request.user = "a@outlook.com";
	request.scopes = { "offline_access", "https://outlook.office.com/IMAP.AccessAsUser.All" };
	request.sign_in_scopes = { "openid", "offline_access", "https://outlook.office.com/IMAP.AccessAsUser.All",
		"https://outlook.office.com/SMTP.Send" };
	return request;
}

COAuth2Manager::Request MakeRequest()
{
	COAuth2Manager::Request request;
	request.provider.id = "google";
	request.provider.name = "Google";
	request.provider.authorization_endpoint = "https://accounts.example.test/auth";
	request.provider.token_endpoint = "https://oauth2.example.test/token";
	request.provider.redirect = "http://127.0.0.1";
	request.provider.client_id = "g-client";
	request.provider.authorization_params["access_type"] = "offline";
	request.provider.authorization_params["prompt"] = "consent";
	request.user = "a@gmail.com";
	request.scopes = { "openid", "https://mail.google.com/" };
	return request;
}

// An unsigned ID token with these claims (a JSON object's members)
oauth2::TokenResponse WithIdToken(const std::string& claims)
{
	oauth2::TokenResponse response;
	response.access_token = "access";
	response.id_token = oauth2::Base64UrlEncode("{\"alg\":\"RS256\"}") + "." +
		oauth2::Base64UrlEncode("{" + claims + "}") + ".c2ln";
	return response;
}

} // namespace

int main()
{
	// --- The whole sign-in: the steps in order, the URL, the exchange
	{
		Fakes fakes;
		fakes.answer = "code";
		oauth2::TokenResponse response;
		oauth2::TokenError error;
		CHECK(COAuth2SignIn::Run(MakeRequest(), MakeSettings(fakes), Record(fakes), std::stop_token(),
			response, error));
		CHECK(response.access_token == "access-g-client" && response.refresh_token == "refresh");
		CHECK(fakes.steps == std::vector<std::string>({ "checking", "waiting", "exchanging" }));
		CHECK(fakes.probes == 1 && fakes.browsers == 1);
		CHECK(Contains(fakes.url, "https://accounts.example.test/auth?"));
		CHECK(Param(fakes.url, "client_id") == "g-client" && Param(fakes.url, "login_hint") == "a@gmail.com");
		CHECK(Param(fakes.url, "scope") == "openid https://mail.google.com/");
		CHECK(Param(fakes.url, "access_type") == "offline" && Param(fakes.url, "code_challenge_method") == "S256");
		CHECK(fakes.code == "the-code" && oauth2::IsValidPkceVerifier(fakes.verifier));
		CHECK(oauth2::PkceChallengeS256(fakes.verifier) == Param(fakes.url, "code_challenge"));
		CHECK(fakes.redirect_uri == Param(fakes.url, "redirect_uri"));
		CHECK(Contains(fakes.redirect_uri, "http://127.0.0.1:"));
	}

	// --- The provider refused the sign-in in the browser
	{
		Fakes fakes;
		fakes.answer = "error";
		oauth2::TokenResponse response;
		oauth2::TokenError error;
		CHECK(!COAuth2SignIn::Run(MakeRequest(), MakeSettings(fakes), Record(fakes), std::stop_token(),
			response, error));
		CHECK(error.kind == oauth2::TokenError::Kind::OAuth && error.error == "access_denied");
		CHECK(error.message == "the provider did not sign you in: access_denied: No");
		CHECK(fakes.code.empty());
	}

	// --- Microsoft's error brought back by the browser: its AADSTS code is
	// read from the description (task 6.4)
	{
		Fakes fakes;
		fakes.to_paste = { "{redirect}?error=access_denied&error_description=AADSTS65004%3A+User+declined+to+consent"
			"&state={state}" };
		COAuth2SignIn::Settings settings = MakeSettings(fakes);
		settings.take_pasted = Paster(fakes);
		oauth2::TokenResponse response;
		oauth2::TokenError error;
		CHECK(!COAuth2SignIn::Run(MakeRequest(), settings, Record(fakes), std::stop_token(), response, error));
		CHECK(error.error == "access_denied" && error.aadsts == 65004);
	}

	// --- The client refused before the browser: no browser
	{
		Fakes fakes;
		fakes.answer = "code";
		fakes.probe_error = "unauthorized_client";
		oauth2::TokenResponse response;
		oauth2::TokenError error;
		CHECK(!COAuth2SignIn::Run(MakeRequest(), MakeSettings(fakes), Record(fakes), std::stop_token(),
			response, error));
		CHECK(error.IsClientProblem() && error.message == "unauthorized_client: unknown client");
		CHECK(fakes.browsers == 0 && fakes.steps == std::vector<std::string>({ "checking" }));

		// Another refusal is said as the client's problem too
		fakes.probe_error = "invalid_request";
		CHECK(!COAuth2SignIn::Run(MakeRequest(), MakeSettings(fakes), Record(fakes), std::stop_token(),
			response, error));
		CHECK(error.IsClientProblem() && Contains(error.message, "invalid_request"));
	}

	// --- A client ID not in the provider's form: nothing sent
	{
		Fakes fakes;
		COAuth2Manager::Request request = MakeRequest();
		request.provider.client_id_format = oauth2::cClientIdUuid;
		oauth2::TokenResponse response;
		oauth2::TokenError error;
		CHECK(!COAuth2SignIn::Run(request, MakeSettings(fakes), Record(fakes), std::stop_token(), response, error));
		CHECK(error.kind == oauth2::TokenError::Kind::Config && fakes.probes == 0);
	}

	// --- No answer: the time limit
	{
		Fakes fakes;
		oauth2::TokenResponse response;
		oauth2::TokenError error;
		const auto start = std::chrono::steady_clock::now();
		CHECK(!COAuth2SignIn::Run(MakeRequest(), MakeSettings(fakes, 1), Record(fakes), std::stop_token(),
			response, error));
		CHECK(error.kind == oauth2::TokenError::Kind::Timeout);
		// With the error page Google may have shown instead (task 6.4)
		CHECK(error.message == "no answer from the browser within 1 second. If Google showed an error in the "
			"browser instead, \"Troubleshooting\" in register-google.md explains it.");
		CHECK(std::chrono::steady_clock::now() - start < 5s);
	}

	// --- A redirect with another state is not the answer
	{
		Fakes fakes;
		fakes.answer = "wrong-state";
		oauth2::TokenResponse response;
		oauth2::TokenError error;
		CHECK(!COAuth2SignIn::Run(MakeRequest(), MakeSettings(fakes, 2), Record(fakes), std::stop_token(),
			response, error));
		CHECK(fakes.code.empty());
	}

	// --- Cancelled while waiting for the browser
	{
		Fakes fakes;
		std::stop_source stop;
		oauth2::TokenResponse response;
		oauth2::TokenError error;
		bool ok = true;
		std::jthread signin([&]()
		{
			ok = COAuth2SignIn::Run(MakeRequest(), MakeSettings(fakes, 60), Record(fakes), stop.get_token(),
				response, error);
		});
		for (int i = 0; i < 400 && fakes.browsers == 0; ++i)
			std::this_thread::sleep_for(5ms);
		std::this_thread::sleep_for(50ms);
		const auto start = std::chrono::steady_clock::now();
		stop.request_stop();
		signin.join();
		CHECK(!ok && error.kind == oauth2::TokenError::Kind::Cancelled);
		CHECK(std::chrono::steady_clock::now() - start < 2s);
	}

	// --- The URL the browser ended on, pasted (task 6.2), the listener
	// closed (the debug switch): refused pastes are reported, the right one
	// is exchanged with the sign-in's own redirect URI and verifier
	{
		Fakes fakes;
		fakes.to_paste = { "{redirect}?code=c1&state=forged", "{redirect}",
			"  {redirect}?code=pasted-code&\n state={state}  " };
		COAuth2SignIn::Settings settings = MakeSettings(fakes);
		settings.listen = false;
		settings.take_pasted = Paster(fakes);
		oauth2::TokenResponse response;
		oauth2::TokenError error;
		CHECK(COAuth2SignIn::Run(MakeRequest(), settings, Record(fakes), std::stop_token(), response, error));
		CHECK(response.access_token == "access-g-client");
		CHECK(!fakes.listening);
		CHECK(fakes.steps == std::vector<std::string>({ "checking", "waiting", "paste-refused", "paste-refused",
			"exchanging" }));
		CHECK(fakes.refused.size() == 2 && Contains(fakes.refused[0], "wrong state"));
		CHECK(fakes.refused.size() == 2 && Contains(fakes.refused[1], "no parameters"));
		CHECK(fakes.code == "pasted-code" && fakes.redirect_uri == Param(fakes.url, "redirect_uri"));
		CHECK(oauth2::PkceChallengeS256(fakes.verifier) == Param(fakes.url, "code_challenge"));
		// The browser was still opened: the user signs in there
		CHECK(fakes.browsers == 1);
	}

	// --- The provider's refusal, pasted; and a paste while listening
	{
		Fakes fakes;
		fakes.to_paste = { "{redirect}?error=access_denied&error_description=No&state={state}" };
		COAuth2SignIn::Settings settings = MakeSettings(fakes);
		settings.take_pasted = Paster(fakes);
		oauth2::TokenResponse response;
		oauth2::TokenError error;
		CHECK(!COAuth2SignIn::Run(MakeRequest(), settings, Record(fakes), std::stop_token(), response, error));
		CHECK(fakes.listening);
		CHECK(error.kind == oauth2::TokenError::Kind::OAuth && error.error == "access_denied");
		CHECK(error.message == "the provider did not sign you in: access_denied: No");
		CHECK(fakes.code.empty());
	}

	// --- The listener closed and nothing pasted: the time limit, as usual
	{
		Fakes fakes;
		COAuth2SignIn::Settings settings = MakeSettings(fakes, 1);
		settings.listen = false;
		settings.take_pasted = Paster(fakes);
		oauth2::TokenResponse response;
		oauth2::TokenError error;
		CHECK(!COAuth2SignIn::Run(MakeRequest(), settings, Record(fakes), std::stop_token(), response, error));
		CHECK(error.kind == oauth2::TokenError::Kind::Timeout);
	}

	// --- Sign In Again (task 3.5): the provider's account chooser, its own
	// prompt values kept
	{
		Fakes fakes;
		fakes.answer = "code";
		oauth2::TokenResponse response;
		oauth2::TokenError error;
		CHECK(COAuth2SignIn::Run(MakeRequest(), MakeSettings(fakes), Record(fakes), std::stop_token(),
			response, error));
		CHECK(Param(fakes.url, "prompt") == "consent");
		COAuth2SignIn::Settings settings = MakeSettings(fakes);
		settings.select_account = true;
		CHECK(COAuth2SignIn::Run(MakeRequest(), settings, Record(fakes), std::stop_token(), response, error));
		CHECK(Param(fakes.url, "prompt") == "select_account consent");
		CHECK(Param(fakes.url, "login_hint") == "a@gmail.com");

		oauth2::Provider provider;
		CHECK(COAuth2SignIn::SelectAccountPrompt(provider) == "select_account");
		provider.authorization_params["prompt"] = "select_account  consent";
		CHECK(COAuth2SignIn::SelectAccountPrompt(provider) == "select_account consent");
	}

	// --- The account signed in (task 3.5)
	{
		typedef COAuth2SignIn::AccountCheck AccountCheck;
		const COAuth2Manager::Request request = MakeRequest();
		AccountCheck check = COAuth2SignIn::CheckAccount(request,
			WithIdToken("\"aud\":\"g-client\",\"email\":\"A@Gmail.com\",\"email_verified\":true"));
		CHECK(check.result == AccountCheck::eSame && check.address == "A@Gmail.com" && check.note.empty());

		// Another account chosen in the browser
		check = COAuth2SignIn::CheckAccount(request, WithIdToken("\"aud\":\"g-client\",\"email\":\"b@gmail.com\""));
		CHECK(check.result == AccountCheck::eDifferent && check.address == "b@gmail.com");
		CHECK(check.message == "You signed in to Google as b@gmail.com; this account is a@gmail.com.");

		// Microsoft: preferred_username, no email
		check = COAuth2SignIn::CheckAccount(request,
			WithIdToken("\"aud\":\"g-client\",\"preferred_username\":\"a@gmail.com\""));
		CHECK(check.result == AccountCheck::eSame);

		// Not checked: no ID token, unreadable, no address
		oauth2::TokenResponse none;
		check = COAuth2SignIn::CheckAccount(request, none);
		CHECK(check.result == AccountCheck::eUnknown && check.address.empty());
		CHECK(check.message == "Google gave no ID token: the account signed in is not checked against a@gmail.com.");
		none.id_token = "not-a-token";
		check = COAuth2SignIn::CheckAccount(request, none);
		CHECK(check.result == AccountCheck::eUnknown && Contains(check.message, "ID token is unreadable"));
		check = COAuth2SignIn::CheckAccount(request, WithIdToken("\"aud\":\"g-client\",\"name\":\"A\""));
		CHECK(check.result == AccountCheck::eUnknown && Contains(check.message, "has no e-mail address"));

		// Issued to another client: noted
		check = COAuth2SignIn::CheckAccount(request, WithIdToken("\"aud\":\"other\",\"email\":\"a@gmail.com\""));
		CHECK(check.result == AccountCheck::eSame && Contains(check.note, "issued to another client"));
	}

	// --- Another device (task 6.1): the steps, the code shown, the tokens
	{
		DeviceFakes fakes;
		oauth2::TokenResponse response;
		oauth2::TokenError error;
		CHECK(COAuth2SignIn::RunDevice(MakeDeviceRequest(), MakeDeviceSettings(fakes), RecordDevice(fakes),
			std::stop_token(), response, error));
		CHECK(response.access_token == "access-m-client" && response.refresh_token == "refresh");
		CHECK(fakes.steps == std::vector<std::string>({ "requesting-code", "device-waiting" }));
		CHECK(fakes.shown.user_code == "ABCD-1234");
		CHECK(fakes.shown.verification_uri == "https://login.example.test/device");
		CHECK(fakes.shown.verification_uri_complete == "https://login.example.test/device?code=ABCD-1234");
		CHECK(fakes.shown.expires_at == 1900);
		// One consent for every service (task 5.3); the device code polled with
		CHECK(fakes.scopes.size() == 4 && fakes.scopes[0] == "openid");
		CHECK(fakes.device_code == "the-device-code");
	}

	// --- A provider without a device code endpoint (Google): nothing sent
	{
		DeviceFakes fakes;
		COAuth2Manager::Request request = MakeDeviceRequest();
		request.provider.name = "Google";
		request.provider.device_authorization_endpoint.clear();
		oauth2::TokenResponse response;
		oauth2::TokenError error;
		CHECK(!COAuth2SignIn::RunDevice(request, MakeDeviceSettings(fakes), RecordDevice(fakes), std::stop_token(),
			response, error));
		CHECK(error.kind == oauth2::TokenError::Kind::Config);
		CHECK(error.message == "Google offers no sign-in on another device");
		CHECK(fakes.steps.empty() && fakes.scopes.empty());
	}

	// --- A client ID not in the provider's form: nothing sent
	{
		DeviceFakes fakes;
		COAuth2Manager::Request request = MakeDeviceRequest();
		request.provider.client_id_format = oauth2::cClientIdUuid;
		oauth2::TokenResponse response;
		oauth2::TokenError error;
		CHECK(!COAuth2SignIn::RunDevice(request, MakeDeviceSettings(fakes), RecordDevice(fakes), std::stop_token(),
			response, error));
		CHECK(error.kind == oauth2::TokenError::Kind::Config && fakes.scopes.empty());
	}

	// --- The code refused: Microsoft's unknown client is the client's problem
	{
		DeviceFakes fakes;
		fakes.request_error = "AADSTS700016";
		oauth2::TokenResponse response;
		oauth2::TokenError error;
		CHECK(!COAuth2SignIn::RunDevice(MakeDeviceRequest(), MakeDeviceSettings(fakes), RecordDevice(fakes),
			std::stop_token(), response, error));
		CHECK(error.IsClientProblem());
		CHECK(error.message == "no code from Microsoft: unauthorized_client: AADSTS700016: Application not found");
		CHECK(fakes.steps == std::vector<std::string>({ "requesting-code" }) && fakes.device_code.empty());

		// A network failure is said as it is
		fakes.request_error = "connection refused";
		CHECK(!COAuth2SignIn::RunDevice(MakeDeviceRequest(), MakeDeviceSettings(fakes), RecordDevice(fakes),
			std::stop_token(), response, error));
		CHECK(error.kind == oauth2::TokenError::Kind::Network && error.message == "connection refused");
	}

	// --- Refused on the other device, expired, the code's lifetime over
	{
		DeviceFakes fakes;
		oauth2::TokenResponse response;
		oauth2::TokenError error;
		fakes.wait_error = "access_denied";
		CHECK(!COAuth2SignIn::RunDevice(MakeDeviceRequest(), MakeDeviceSettings(fakes), RecordDevice(fakes),
			std::stop_token(), response, error));
		CHECK(error.message == "the sign-in was refused on the other device (access_denied)");
		fakes.wait_error = "authorization_declined";
		CHECK(!COAuth2SignIn::RunDevice(MakeDeviceRequest(), MakeDeviceSettings(fakes), RecordDevice(fakes),
			std::stop_token(), response, error));
		CHECK(error.message == "the sign-in was refused on the other device (authorization_declined)");
		fakes.wait_error = "expired_token";
		CHECK(!COAuth2SignIn::RunDevice(MakeDeviceRequest(), MakeDeviceSettings(fakes), RecordDevice(fakes),
			std::stop_token(), response, error));
		CHECK(error.message == "Microsoft says the code expired (expired_token): sign in again");
		fakes.wait_error = "timeout";
		CHECK(!COAuth2SignIn::RunDevice(MakeDeviceRequest(), MakeDeviceSettings(fakes), RecordDevice(fakes),
			std::stop_token(), response, error));
		CHECK(error.kind == oauth2::TokenError::Kind::Timeout);
		CHECK(error.message == "the code expired after 15 minutes without a sign-in");

		// Microsoft: public client flows off in the registration
		fakes.wait_error = "invalid_client";
		fakes.aadsts = 7000218;
		CHECK(!COAuth2SignIn::RunDevice(MakeDeviceRequest(), MakeDeviceSettings(fakes), RecordDevice(fakes),
			std::stop_token(), response, error));
		// Explained once, by the token manager (COAuth2ErrorAdvice, task 6.4)
		CHECK(error.aadsts == 7000218 && !Contains(error.message, "Allow public client flows"));
		CHECK(Contains(error.message, "invalid_client: from the provider"));
	}

	// --- Cancelled while waiting for the other device
	{
		DeviceFakes fakes;
		fakes.wait_error = "stop";
		std::stop_source stop;
		oauth2::TokenResponse response;
		oauth2::TokenError error;
		bool ok = true;
		std::jthread signin([&]()
		{
			ok = COAuth2SignIn::RunDevice(MakeDeviceRequest(), MakeDeviceSettings(fakes), RecordDevice(fakes),
				stop.get_token(), response, error);
		});
		for (int i = 0; i < 400 && !fakes.waiting; ++i)
			std::this_thread::sleep_for(5ms);
		const auto start = std::chrono::steady_clock::now();
		stop.request_stop();
		signin.join();
		CHECK(!ok && error.kind == oauth2::TokenError::Kind::Cancelled && error.message == "cancelled");
		CHECK(std::chrono::steady_clock::now() - start < 2s);
	}

	CHECK(COAuth2SignIn::Duration(300) == "5 minutes" && COAuth2SignIn::Duration(60) == "1 minute");
	CHECK(COAuth2SignIn::Duration(90) == "90 seconds");

	if (sFailures)
	{
		std::fprintf(stderr, "oauth2-sign-in-test: %d of %d checks failed\n", sFailures, sChecks);
		return 1;
	}
	std::printf("oauth2-sign-in-test: all %d checks passed\n", sChecks);
	return 0;
}
