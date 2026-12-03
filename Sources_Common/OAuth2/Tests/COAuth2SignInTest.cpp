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
};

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
		static const char* const names[] = { "checking", "waiting", "exchanging" };
		fakes.steps.push_back(names[progress.step]);
		if (progress.step == COAuth2SignIn::eWaiting)
			fakes.url = progress.url;
	};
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
	request.user = "a@gmail.com";
	request.scopes = { "openid", "https://mail.google.com/" };
	return request;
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
		CHECK(error.message == "no answer from the browser within 1 second");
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
