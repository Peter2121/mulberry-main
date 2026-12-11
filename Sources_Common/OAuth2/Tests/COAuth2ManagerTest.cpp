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

// Tests of COAuth2Manager (OAUTH2-PLAN.md, task 3.3): one refresh for many
// callers, the keyring entry of the refresh token, expiry, rotation, the
// errors, cancellation.  The keyring, the token endpoint, the sign-in and
// the clock are fakes: no network, no keyring, no GUI.  This program's main
// thread plays Mulberry's main thread; the callers are other threads.

#include "COAuth2Manager.h"

#include "MainThread.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <map>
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
std::mutex sCheckLock;

void Check(bool ok, const char* what, int line)
{
	std::lock_guard<std::mutex> guard(sCheckLock);
	++sChecks;
	if (!ok)
	{
		++sFailures;
		std::fprintf(stderr, "FAILED line %d: %s\n", line, what);
	}
}

#define CHECK(x) Check((x), #x, __LINE__)

const char* cKey = "oauth2:google:a@gmail.com";

// The fakes, shared by the manager's threads and the test
struct Fakes
{
	std::mutex							lock;
	std::map<std::string, std::string>	keyring;
	int									reads = 0;
	int									writes = 0;
	int									removes = 0;
	std::atomic<int>					refreshes{0};
	std::atomic<int>					sign_ins{0};
	std::atomic<std::time_t>			now{1000};
	std::atomic<int>					delay_ms{0};		// each refresh takes this long
	std::atomic<bool>					hold{false};		// refreshes wait while true (or until stopped)
	std::atomic<bool>					sign_in_hold{false};	// sign-ins wait while true (or until stopped)
	std::atomic<bool>					saw_stop{false};
	std::string							last_refresh_token;	// sent by the last refresh
	std::vector<std::string>			last_scopes;
	std::string							error;			// the next refreshes fail with it ("invalid_grant"...)
	std::string							rotate_to;		// the next refresh returns this refresh token
	int									issued = 0;		// access tokens issued

	// Scopes (task 5.3).  granted: the grant of the refresh token; a refresh
	// asking for others fails with invalid_scope, else its answer lists the
	// scopes asked for (empty: no list in the answer).  refresh_lists: the
	// next refreshes answer this list instead.  sign_in_grants: what a
	// sign-in grants (empty: no list in its answer).
	std::vector<std::string>			granted;
	std::vector<std::string>			refresh_lists;
	std::vector<std::string>			sign_in_grants;
	std::string							last_sign_in_reason;
	std::vector<std::string>			last_sign_in_scopes;	// asked by the last sign-in

	// Sign Out (task 6.5)
	std::vector<std::string>			revoked;		// the tokens revoked
	std::string							revoke_error;	// the revocation fails with it
};

COAuth2Manager::Backend MakeBackend(Fakes& fakes, bool with_sign_in)
{
	COAuth2Manager::Backend backend;
	backend.get_secret = [&fakes](const std::string& key, std::string& value)
	{
		std::lock_guard<std::mutex> guard(fakes.lock);
		++fakes.reads;
		std::map<std::string, std::string>::const_iterator found = fakes.keyring.find(key);
		if (found == fakes.keyring.end())
			return false;
		value = found->second;
		return true;
	};
	backend.set_secret = [&fakes](const std::string& key, const std::string& value)
	{
		std::lock_guard<std::mutex> guard(fakes.lock);
		++fakes.writes;
		fakes.keyring[key] = value;
		return true;
	};
	backend.remove_secret = [&fakes](const std::string& key)
	{
		std::lock_guard<std::mutex> guard(fakes.lock);
		++fakes.removes;
		fakes.keyring.erase(key);
		return true;
	};
	backend.refresh = [&fakes](const oauth2::TokenEndpoint& endpoint, const std::string& refresh_token,
		const std::vector<std::string>& scopes, const oauth2::HttpSettings& settings,
		oauth2::TokenResponse& response, oauth2::TokenError& error)
	{
		++fakes.refreshes;
		for (int waited = 0; waited < fakes.delay_ms || fakes.hold; waited += 5)
		{
			if (settings.stop.stop_requested())
			{
				fakes.saw_stop = true;
				error.kind = oauth2::TokenError::Kind::Cancelled;
				error.message = "cancelled";
				return false;
			}
			std::this_thread::sleep_for(5ms);
		}
		std::lock_guard<std::mutex> guard(fakes.lock);
		fakes.last_refresh_token = refresh_token;
		fakes.last_scopes = scopes;
		if (endpoint.client_id != "g-client")
		{
			error.kind = oauth2::TokenError::Kind::Config;
			error.message = "wrong client";
			return false;
		}
		if (!fakes.error.empty())
		{
			error.kind = oauth2::TokenError::Kind::OAuth;
			error.error = fakes.error;
			error.message = fakes.error + ": refused";
			return false;
		}
		if (!fakes.granted.empty())
		{
			for (const std::string& scope : scopes)
			{
				if (std::find(fakes.granted.begin(), fakes.granted.end(), scope) == fakes.granted.end())
				{
					error.kind = oauth2::TokenError::Kind::OAuth;
					error.error = "invalid_scope";
					error.message = "invalid_scope: not granted";
					return false;
				}
			}
			response.scope_given = true;
			response.scopes = scopes;
		}
		if (!fakes.refresh_lists.empty())
		{
			response.scope_given = true;
			response.scopes = fakes.refresh_lists;
		}
		response.access_token = "access-" + std::to_string(++fakes.issued);
		response.token_type = "Bearer";
		response.expires_in = 3600;
		response.received_at = fakes.now;
		response.refresh_token = fakes.rotate_to;
		fakes.rotate_to.clear();
		return true;
	};
	if (with_sign_in)
	{
		backend.sign_in = [&fakes](const COAuth2Manager::Request& request, std::stop_token stop,
			oauth2::TokenResponse& response, oauth2::TokenError& error)
		{
			++fakes.sign_ins;
			while (fakes.sign_in_hold)
			{
				if (stop.stop_requested())
				{
					error.kind = oauth2::TokenError::Kind::Cancelled;
					error.message = "cancelled";
					return false;
				}
				std::this_thread::sleep_for(5ms);
			}
			std::lock_guard<std::mutex> guard(fakes.lock);
			fakes.last_sign_in_reason = request.sign_in_reason;
			fakes.last_sign_in_scopes = request.sign_in_scopes;
			if (!fakes.sign_in_grants.empty())
			{
				response.scope_given = true;
				response.scopes = fakes.sign_in_grants;
				fakes.granted = fakes.sign_in_grants;		// the new grant
			}
			response.access_token = "signed-in-" + std::to_string(++fakes.issued);
			response.expires_in = 3600;
			response.received_at = fakes.now;
			response.refresh_token = "refresh-from-sign-in";
			return true;
		};
	}
	backend.revoke = [&fakes](const oauth2::Provider& provider, const std::string& token,
		const oauth2::HttpSettings&, oauth2::TokenError& error)
	{
		std::lock_guard<std::mutex> guard(fakes.lock);
		if (provider.revocation_endpoint.empty())
			return false;
		if (!fakes.revoke_error.empty())
		{
			error.kind = oauth2::TokenError::Kind::Network;
			error.message = fakes.revoke_error;
			return false;
		}
		fakes.revoked.push_back(token);
		return true;
	};
	backend.now = [&fakes]() { return fakes.now.load(); };
	return backend;
}

COAuth2Manager::Request MakeRequest(const std::string& user = "a@gmail.com",
	const std::vector<std::string>& scopes = { "https://mail.google.com/" })
{
	COAuth2Manager::Request request;
	request.provider.id = "google";
	request.provider.name = "Google";
	request.provider.token_endpoint = "https://oauth2.example.test/token";
	request.provider.client_id = "g-client";
	request.user = user;
	request.scopes = scopes;
	return request;
}

// SignOut() on another thread
COAuth2Manager::Result SignOut(COAuth2Manager& manager, const COAuth2Manager::Request& request, bool revoke = true)
{
	COAuth2Manager::Result result;
	std::jthread caller([&]() { result = manager.SignOut(request, revoke); });
	caller.join();
	return result;
}

// GetAccessToken() on another thread (callers are never the main thread)
COAuth2Manager::Result Ask(COAuth2Manager& manager, const COAuth2Manager::Request& request,
	bool interactive = false, std::stop_token stop = std::stop_token())
{
	COAuth2Manager::Result result;
	std::jthread caller([&]() { result = manager.GetAccessToken(request, interactive, stop); });
	caller.join();
	return result;
}

std::string Stored(Fakes& fakes, const std::string& key = cKey)
{
	std::lock_guard<std::mutex> guard(fakes.lock);
	std::map<std::string, std::string>::const_iterator found = fakes.keyring.find(key);
	return found == fakes.keyring.end() ? std::string() : found->second;
}

// Many callers at once: one refresh, the same token for all; then the token
// in memory until 2 minutes before its expiry
void TestOneRefresh()
{
	Fakes fakes;
	fakes.keyring[cKey] = "refresh-1";
	fakes.delay_ms = 300;
	COAuth2Manager manager(MakeBackend(fakes, false));

	const int cCallers = 8;
	std::vector<COAuth2Manager::Result> results(cCallers);
	{
		std::vector<std::jthread> callers;
		for (int i = 0; i < cCallers; ++i)
			callers.emplace_back([&manager, &results, i]()
			{
				// Two spellings of the user: one entry (providers ignore the case)
				results[i] = manager.GetAccessToken(MakeRequest(i % 2 ? "A@Gmail.com" : "a@gmail.com"), false);
			});
	}
	CHECK(fakes.refreshes == 1);
	CHECK(manager.GetRequestCount() == 1);
	CHECK(fakes.reads == 1);
	CHECK(fakes.last_refresh_token == "refresh-1");
	int same = 0;
	for (const COAuth2Manager::Result& result : results)
		same += result.status == COAuth2Manager::eOK && result.access_token == "access-1" ? 1 : 0;
	CHECK(same == cCallers);
	CHECK(fakes.writes == 0);		// no rotation: the keyring is not written

	// In memory: no new request
	fakes.delay_ms = 0;
	CHECK(Ask(manager, MakeRequest()).access_token == "access-1");
	CHECK(Ask(manager, MakeRequest()).source == COAuth2Manager::eFromMemory);
	CHECK(results[0].source == COAuth2Manager::eRefreshed);
	fakes.now = 1000 + 3600 - COAuth2Manager::cRefreshMargin - 1;
	CHECK(Ask(manager, MakeRequest()).access_token == "access-1");
	CHECK(fakes.refreshes == 1);

	// 2 minutes before the expiry: refreshed
	fakes.now = 1000 + 3600 - COAuth2Manager::cRefreshMargin;
	CHECK(Ask(manager, MakeRequest()).access_token == "access-2");
	CHECK(fakes.refreshes == 2 && fakes.reads == 1);

	// Other scopes (another service): their own access token, the same
	// refresh token
	const std::vector<std::string> calendar = { "https://www.googleapis.com/auth/calendar" };
	COAuth2Manager::Result result = Ask(manager, MakeRequest("a@gmail.com", calendar));
	CHECK(result.status == COAuth2Manager::eOK && result.access_token == "access-3");
	CHECK(fakes.last_scopes == calendar && fakes.last_refresh_token == "refresh-1");
	CHECK(Ask(manager, MakeRequest()).access_token == "access-2");
	CHECK(fakes.refreshes == 3);

	// The server refused the token: forgotten, the next call refreshes; a
	// token that is no longer the one in memory changes nothing
	manager.InvalidateAccessToken("google", "A@GMAIL.COM", "access-1");
	CHECK(Ask(manager, MakeRequest()).access_token == "access-2");
	manager.InvalidateAccessToken("google", "a@gmail.com", "access-2");
	CHECK(Ask(manager, MakeRequest()).access_token == "access-4");
	CHECK(fakes.refreshes == 4);

	// Another user: another entry, its own keyring entry
	result = Ask(manager, MakeRequest("b@gmail.com"));
	CHECK(result.status == COAuth2Manager::eSignInRequired);
	CHECK(result.message == "b@gmail.com is not signed in to Google.");
	CHECK(fakes.reads == 2 && fakes.refreshes == 4);
}

// A new refresh token replaces the old one, in memory and in the keyring
void TestRotation()
{
	Fakes fakes;
	fakes.keyring[cKey] = "refresh-1";
	fakes.rotate_to = "refresh-2";
	COAuth2Manager manager(MakeBackend(fakes, false));
	CHECK(Ask(manager, MakeRequest()).status == COAuth2Manager::eOK);
	CHECK(Stored(fakes) == "refresh-2" && fakes.writes == 1);

	fakes.now = 1000 + 3600;
	CHECK(Ask(manager, MakeRequest()).status == COAuth2Manager::eOK);
	CHECK(fakes.last_refresh_token == "refresh-2");
	CHECK(fakes.writes == 1 && fakes.reads == 1);
}

// The errors: a refused refresh token is removed; a refused client keeps it
void TestErrors()
{
	Fakes fakes;
	fakes.keyring[cKey] = "refresh-1";
	fakes.error = "invalid_client";
	COAuth2Manager manager(MakeBackend(fakes, false));
	COAuth2Manager::Result result = Ask(manager, MakeRequest());
	CHECK(result.status == COAuth2Manager::eClientProblem);
	// Then what it means, and where the guide explains it (task 6.4)
	CHECK(result.message == "Google refused the OAuth2 client of a@gmail.com: invalid_client: refused. "
		"The client ID or secret is mistyped, or the client was deleted. See \"What to record\" in register-google.md.");
	CHECK(Stored(fakes) == "refresh-1" && fakes.removes == 0);

	// A failure is not kept: the next call asks again
	fakes.error = "temporarily_unavailable";
	result = Ask(manager, MakeRequest());
	CHECK(result.status == COAuth2Manager::eFailed && fakes.refreshes == 2);
	CHECK(result.message == "The token request to Google for a@gmail.com failed: temporarily_unavailable: refused");

	// Expired or revoked: removed from the keyring, then no request until a
	// sign-in
	fakes.error = "invalid_grant";
	result = Ask(manager, MakeRequest());
	CHECK(result.status == COAuth2Manager::eSignInRequired);
	CHECK(result.message.rfind("Google refused the sign-in of a@gmail.com: sign in again (invalid_grant: refused). "
		"The authorization was revoked", 0) == 0);
	CHECK(result.message.find("\"Troubleshooting\" in register-google.md.") != std::string::npos);
	CHECK(Stored(fakes).empty() && fakes.removes == 1);
	result = Ask(manager, MakeRequest());
	CHECK(result.status == COAuth2Manager::eSignInRequired && fakes.refreshes == 3 && fakes.reads == 1);

	// A sign-in asked for, but none available yet (task 3.4)
	result = Ask(manager, MakeRequest(), true);
	CHECK(result.status == COAuth2Manager::eSignInRequired);

	// Called on the main thread: refused at once
	result = manager.GetAccessToken(MakeRequest(), false);
	CHECK(result.status == COAuth2Manager::eFailed && fakes.refreshes == 3);
}

// The sign-in, only for an interactive caller; its refresh token stored
void TestSignIn()
{
	Fakes fakes;
	fakes.keyring[cKey] = "refresh-1";
	fakes.error = "invalid_grant";
	COAuth2Manager manager(MakeBackend(fakes, true));
	CHECK(Ask(manager, MakeRequest()).status == COAuth2Manager::eSignInRequired);
	CHECK(fakes.sign_ins == 0);

	fakes.error.clear();
	COAuth2Manager::Result result = Ask(manager, MakeRequest(), true);
	CHECK(result.status == COAuth2Manager::eOK && result.access_token == "signed-in-1");
	CHECK(result.source == COAuth2Manager::eSignedIn);
	CHECK(fakes.sign_ins == 1 && Stored(fakes) == "refresh-from-sign-in");

	// Then refreshed with it, without a sign-in
	fakes.now = 1000 + 3600;
	result = Ask(manager, MakeRequest(), true);
	CHECK(result.status == COAuth2Manager::eOK && result.access_token == "access-2");
	CHECK(fakes.last_refresh_token == "refresh-from-sign-in" && fakes.sign_ins == 1);
}

// A quiet caller joining a request that starts a sign-in stops waiting at
// once with "sign-in required" (the main thread's quiet try: the sign-in's
// dialog needs that thread); an interactive caller joins it and gets its
// token; a quiet caller after it, the token in memory
void TestQuietDuringSignIn()
{
	Fakes fakes;
	fakes.keyring[cKey] = "refresh-1";
	fakes.error = "invalid_grant";
	fakes.sign_in_hold = true;
	COAuth2Manager manager(MakeBackend(fakes, true));

	COAuth2Manager::Result asked;
	COAuth2Manager::Result joined;
	COAuth2Manager::Result quiet;
	{
		std::jthread interactive([&]() { asked = manager.GetAccessToken(MakeRequest(), true); });
		for (int i = 0; i < 400 && fakes.sign_ins == 0; ++i)
			std::this_thread::sleep_for(5ms);
		CHECK(fakes.sign_ins == 1);

		// Joining while the sign-in runs: no wait
		const auto start = std::chrono::steady_clock::now();
		quiet = Ask(manager, MakeRequest(), false);
		CHECK(std::chrono::steady_clock::now() - start < 1s);
		CHECK(quiet.status == COAuth2Manager::eSignInRequired);
		CHECK(quiet.message == "A sign-in of a@gmail.com to Google is in progress.");

		// The interactive try that follows joins the same sign-in
		std::jthread second([&]() { joined = manager.GetAccessToken(MakeRequest(), true); });
		std::this_thread::sleep_for(50ms);
		fakes.error.clear();
		fakes.sign_in_hold = false;
	}
	CHECK(asked.status == COAuth2Manager::eOK && asked.access_token == "signed-in-1");
	CHECK(joined.status == COAuth2Manager::eOK && joined.access_token == "signed-in-1");
	CHECK(fakes.sign_ins == 1);
	CHECK(Ask(manager, MakeRequest(), false).source == COAuth2Manager::eFromMemory);

	// A quiet caller waiting for a refresh (no sign-in) still waits for it
	fakes.now = 1000 + 3600;
	fakes.hold = true;
	{
		std::jthread first([&]() { asked = manager.GetAccessToken(MakeRequest(), true); });
		for (int i = 0; i < 400 && fakes.refreshes == 1; ++i)
			std::this_thread::sleep_for(5ms);
		std::jthread waiting([&]() { quiet = manager.GetAccessToken(MakeRequest(), false); });
		std::this_thread::sleep_for(50ms);
		fakes.hold = false;
	}
	CHECK(quiet.status == COAuth2Manager::eOK && quiet.access_token == asked.access_token);
	CHECK(fakes.sign_ins == 1);
}

// A new sign-in asked for (task 4.1: a refreshed token refused), even with
// a refresh token; one made in the last minute counts
void TestForcedSignIn()
{
	Fakes fakes;
	fakes.keyring[cKey] = "refresh-1";
	COAuth2Manager manager(MakeBackend(fakes, true));
	CHECK(Ask(manager, MakeRequest()).access_token == "access-1");

	COAuth2Manager::Result result;
	std::jthread caller([&]() { result = manager.SignIn(MakeRequest()); });
	caller.join();
	CHECK(result.status == COAuth2Manager::eOK && result.access_token == "signed-in-2");
	CHECK(fakes.sign_ins == 1 && Stored(fakes) == "refresh-from-sign-in");

	// Several connections refused at once: one sign-in
	{
		std::vector<std::jthread> callers;
		for (int i = 0; i < 4; ++i)
			callers.emplace_back([&manager]() { manager.SignIn(MakeRequest()); });
	}
	CHECK(fakes.sign_ins == 1);
	CHECK(Ask(manager, MakeRequest()).access_token == "signed-in-2");

	// A minute later, a new one
	fakes.now = 1000 + 61;
	std::jthread again([&]() { result = manager.SignIn(MakeRequest()); });
	again.join();
	CHECK(fakes.sign_ins == 2 && result.access_token == "signed-in-3");
	CHECK(fakes.refreshes == 1);
}

// Debug lifetime (task 4.3): tokens believed to expire sooner, the margin
// shortened with it
void TestLifetime()
{
	Fakes fakes;
	fakes.keyring[cKey] = "refresh-1";
	COAuth2Manager::Backend backend = MakeBackend(fakes, false);
	backend.lifetime = 60;
	COAuth2Manager manager(backend);
	CHECK(manager.GetRefreshMargin() == 15);
	CHECK(Ask(manager, MakeRequest()).access_token == "access-1");

	// Kept until 15 s before the 60 s, then refreshed
	fakes.now = 1000 + 60 - 16;
	CHECK(Ask(manager, MakeRequest()).access_token == "access-1");
	fakes.now = 1000 + 60 - 15;
	CHECK(Ask(manager, MakeRequest()).access_token == "access-2");
	CHECK(fakes.refreshes == 2);

	// Longer than the provider's: the provider's (3600 s) is kept
	Fakes others;
	others.keyring[cKey] = "refresh-1";
	COAuth2Manager::Backend long_backend = MakeBackend(others, false);
	long_backend.lifetime = 7200;
	COAuth2Manager long_manager(long_backend);
	CHECK(long_manager.GetRefreshMargin() == COAuth2Manager::cRefreshMargin);
	CHECK(Ask(long_manager, MakeRequest()).access_token == "access-1");
	others.now = 1000 + 3600 - COAuth2Manager::cRefreshMargin;
	CHECK(Ask(long_manager, MakeRequest()).access_token == "access-2");
}

// A caller's stop ends its wait only; the manager's end stops the refresh
void TestCancel()
{
	Fakes fakes;
	fakes.keyring[cKey] = "refresh-1";
	fakes.hold = true;
	std::unique_ptr<COAuth2Manager> manager(new COAuth2Manager(MakeBackend(fakes, false)));

	std::stop_source stop;
	COAuth2Manager::Result first;
	COAuth2Manager::Result second;
	{
		std::jthread one([&]() { first = manager->GetAccessToken(MakeRequest(), false, stop.get_token()); });
		std::jthread two([&]() { second = manager->GetAccessToken(MakeRequest(), false); });
		for (int i = 0; i < 400 && fakes.refreshes == 0; ++i)
			std::this_thread::sleep_for(5ms);
		std::this_thread::sleep_for(50ms);
		const auto start = std::chrono::steady_clock::now();
		stop.request_stop();
		one.join();
		CHECK(std::chrono::steady_clock::now() - start < 1s);
		CHECK(first.status == COAuth2Manager::eCancelled);
		fakes.hold = false;
	}
	CHECK(second.status == COAuth2Manager::eOK && second.access_token == "access-1");
	CHECK(fakes.refreshes == 1 && !fakes.saw_stop);

	// The manager destroyed during a refresh: the refresh sees the stop, the
	// caller gets "cancelled"
	fakes.hold = true;
	fakes.now = 1000 + 3600;
	COAuth2Manager::Result third;
	{
		std::jthread caller([&]() { third = manager->GetAccessToken(MakeRequest(), false); });
		for (int i = 0; i < 400 && fakes.refreshes == 1; ++i)
			std::this_thread::sleep_for(5ms);
		std::this_thread::sleep_for(50ms);
		const auto start = std::chrono::steady_clock::now();
		// The caller must not outlive the manager: it returns once the
		// refresh is stopped, before the destructor finishes
		std::jthread destroy([&manager]() { manager.reset(); });
		caller.join();
		destroy.join();
		CHECK(std::chrono::steady_clock::now() - start < 1s);
	}
	CHECK(third.status == COAuth2Manager::eCancelled);
	CHECK(fakes.saw_stop);
}

// One consent for every service (task 5.3): a grant without the account's
// service, a refresh refused (invalid_scope) or answering without its
// scopes; quiet: the failure; interactive: a sign-in offered with the
// reason, asking for every service; the service unticked at that sign-in
void TestScopes()
{
	const std::string mail = "https://mail.google.com/";
	const std::string calendar = "https://www.googleapis.com/auth/calendar";
	const std::string contacts = "https://www.googleapis.com/auth/carddav";

	COAuth2Manager::Request request = MakeRequest("a@gmail.com", { "openid", calendar });
	request.sign_in_scopes = { "openid", calendar, contacts, mail };
	request.required_scopes = { calendar };
	request.service = "calendar";

	// A grant made for mail only (before task 5.3): invalid_scope
	{
		Fakes fakes;
		fakes.keyring[cKey] = "refresh-1";
		fakes.granted = { "openid", mail };
		COAuth2Manager manager(MakeBackend(fakes, true));

		const COAuth2Manager::Result quiet = Ask(manager, request, false);
		CHECK(quiet.status == COAuth2Manager::eScopeNotGranted);
		CHECK(quiet.message.find("the calendar of a@gmail.com was not granted") != std::string::npos);
		CHECK(fakes.sign_ins == 0);
		CHECK(Stored(fakes) == "refresh-1");		// still good for mail

		// Mail is still served by the old grant
		COAuth2Manager::Request mail_request = MakeRequest("a@gmail.com", { "openid", mail });
		mail_request.required_scopes = { mail };
		mail_request.service = "mail";
		CHECK(Ask(manager, mail_request, false).status == COAuth2Manager::eOK);

		// Interactive: the sign-in offered, with the reason, for every service
		fakes.sign_in_grants = { "openid", calendar, contacts, mail };
		const COAuth2Manager::Result asked = Ask(manager, request, true);
		CHECK(asked.status == COAuth2Manager::eOK);
		CHECK(asked.source == COAuth2Manager::eSignedIn);
		CHECK(fakes.sign_ins == 1);
		CHECK(fakes.last_sign_in_reason.find("the calendar") != std::string::npos);
		CHECK(fakes.last_sign_in_scopes == request.sign_in_scopes);
		CHECK(Stored(fakes) == "refresh-from-sign-in");

		// The new grant serves both, by refresh
		fakes.now += 4000;
		CHECK(Ask(manager, request, false).status == COAuth2Manager::eOK);
		CHECK(Ask(manager, mail_request, false).status == COAuth2Manager::eOK);
		CHECK(fakes.sign_ins == 1);
	}

	// The calendar unticked at the offered sign-in: the failure, the new
	// refresh token kept (for mail), no access token for the calendar
	{
		Fakes fakes;
		fakes.keyring[cKey] = "refresh-1";
		fakes.granted = { "openid", mail };
		fakes.sign_in_grants = { "openid", mail, contacts };
		COAuth2Manager manager(MakeBackend(fakes, true));

		const COAuth2Manager::Result asked = Ask(manager, request, true);
		CHECK(asked.status == COAuth2Manager::eScopeNotGranted);
		CHECK(asked.message.find("Allow it") != std::string::npos);
		CHECK(fakes.sign_ins == 1);					// offered once, not again
		CHECK(Stored(fakes) == "refresh-from-sign-in");

		// Asked again quietly: refused again, no sign-in
		CHECK(Ask(manager, request, false).status == COAuth2Manager::eScopeNotGranted);
		CHECK(fakes.sign_ins == 1);
	}

	// A provider answering a refresh with a scope list without the service
	{
		Fakes fakes;
		fakes.keyring[cKey] = "refresh-1";
		fakes.refresh_lists = { "openid", mail };
		COAuth2Manager manager(MakeBackend(fakes, true));
		CHECK(Ask(manager, request, false).status == COAuth2Manager::eScopeNotGranted);

		// A request without required scopes (another provider's) is not checked
		COAuth2Manager::Request unchecked = MakeRequest("a@gmail.com", { "openid", calendar });
		CHECK(Ask(manager, unchecked, false).status == COAuth2Manager::eOK);
	}
}

} // namespace

// Sign Out (task 6.5): forgotten here and in the keyring, revoked where the
// provider can, the next connection asks to sign in
void TestSignOut()
{
	const auto contains = [](const std::string& text, const std::string& part)
		{ return text.find(part) != std::string::npos; };

	// Signed in, with a revocation endpoint (Google)
	{
		Fakes fakes;
		fakes.keyring[cKey] = "refresh-1";
		COAuth2Manager manager(MakeBackend(fakes, true));
		COAuth2Manager::Request request = MakeRequest();
		request.provider.revocation_endpoint = "https://oauth2.example.test/revoke";
		CHECK(Ask(manager, request).status == COAuth2Manager::eOK);

		COAuth2Manager::Result result = SignOut(manager, request);
		CHECK(result.status == COAuth2Manager::eOK);
		CHECK(result.message.rfind("Signed out a@gmail.com from Google: the authorization is removed from this "
			"computer and revoked at Google.", 0) == 0);
		CHECK(contains(result.message, "Every account of a@gmail.com at Google asks to sign in again"));
		CHECK(fakes.revoked == std::vector<std::string>({ "refresh-1" }));
		CHECK(fakes.keyring.count(cKey) == 0 && fakes.removes == 1);

		// The access token in memory is gone too; quiet: no request, no
		// keyring read; interactive: a sign-in
		const int refreshes = fakes.refreshes;
		const int reads = fakes.reads;
		CHECK(Ask(manager, request).status == COAuth2Manager::eSignInRequired);
		CHECK(fakes.refreshes == refreshes && fakes.reads == reads);
		CHECK(Ask(manager, request, true).status == COAuth2Manager::eOK && fakes.sign_ins == 1);

		// Signed out again after that sign-in: its refresh token is revoked
		CHECK(SignOut(manager, request).status == COAuth2Manager::eOK);
		CHECK(fakes.revoked.size() == 2 && fakes.revoked[1] == "refresh-from-sign-in");

		// Nothing left: said so, nothing revoked
		result = SignOut(manager, request);
		CHECK(result.status == COAuth2Manager::eOK);
		CHECK(result.message == "a@gmail.com was not signed in to Google on this computer.");
		CHECK(fakes.revoked.size() == 2);
	}

	// On this computer only (the user's choice): forgotten, not revoked
	{
		Fakes fakes;
		fakes.keyring[cKey] = "refresh-1";
		COAuth2Manager manager(MakeBackend(fakes, false));
		COAuth2Manager::Request request = MakeRequest();
		request.provider.revocation_endpoint = "https://oauth2.example.test/revoke";
		CHECK(Ask(manager, request).status == COAuth2Manager::eOK);
		const COAuth2Manager::Result result = SignOut(manager, request, false);
		CHECK(result.status == COAuth2Manager::eOK && fakes.revoked.empty());
		CHECK(result.message.rfind("Signed out a@gmail.com from Google: the authorization is removed from this "
			"computer; it stays granted at Google (not revoked).", 0) == 0);
		CHECK(contains(result.message, "Sign Out and Revoke") &&
			contains(result.message, "https://myaccount.google.com/permissions"));
		CHECK(fakes.keyring.empty());
		CHECK(Ask(manager, request).status == COAuth2Manager::eSignInRequired);
	}

	// Never used in this run: the keyring's refresh token is revoked
	{
		Fakes fakes;
		fakes.keyring[cKey] = "refresh-kept";
		COAuth2Manager manager(MakeBackend(fakes, false));
		COAuth2Manager::Request request = MakeRequest();
		request.provider.revocation_endpoint = "https://oauth2.example.test/revoke";
		CHECK(SignOut(manager, request).status == COAuth2Manager::eOK);
		CHECK(fakes.revoked == std::vector<std::string>({ "refresh-kept" }) && fakes.keyring.empty());
		CHECK(fakes.refreshes == 0);
	}

	// No revocation endpoint (Microsoft): removed here only, said so
	{
		Fakes fakes;
		fakes.keyring[cKey] = "refresh-1";
		COAuth2Manager manager(MakeBackend(fakes, false));
		COAuth2Manager::Request request = MakeRequest();
		request.provider.id = "microsoft";
		request.provider.name = "Microsoft";
		const std::string key = "oauth2:microsoft:a@gmail.com";
		fakes.keyring[key] = "refresh-ms";
		const COAuth2Manager::Result result = SignOut(manager, request);
		CHECK(result.status == COAuth2Manager::eOK && fakes.revoked.empty());
		CHECK(contains(result.message, "removed from this computer.") && !contains(result.message, "revoked at"));
		CHECK(contains(result.message, "Microsoft offers applications no way to revoke it"));
		CHECK(contains(result.message, "https://account.live.com/consent/Manage"));
		CHECK(fakes.keyring.count(key) == 0 && fakes.keyring.count(cKey) == 1);
	}

	// The revocation fails: removed here all the same, the failure said
	{
		Fakes fakes;
		fakes.keyring[cKey] = "refresh-1";
		fakes.revoke_error = "connection refused";
		COAuth2Manager manager(MakeBackend(fakes, false));
		COAuth2Manager::Request request = MakeRequest();
		request.provider.revocation_endpoint = "https://oauth2.example.test/revoke";
		const COAuth2Manager::Result result = SignOut(manager, request);
		CHECK(result.status == COAuth2Manager::eFailed);
		CHECK(contains(result.message, "removed from this computer, but revoking it at Google failed: "
			"connection refused."));
		CHECK(contains(result.message, "https://myaccount.google.com/permissions"));
		CHECK(fakes.keyring.empty());
		CHECK(Ask(manager, request).status == COAuth2Manager::eSignInRequired);
	}

	// A refresh in progress ends first; its token is not kept
	{
		Fakes fakes;
		fakes.keyring[cKey] = "refresh-1";
		fakes.hold = true;
		COAuth2Manager manager(MakeBackend(fakes, false));
		COAuth2Manager::Request request = MakeRequest();
		request.provider.revocation_endpoint = "https://oauth2.example.test/revoke";
		COAuth2Manager::Result asked;
		std::jthread caller([&]() { asked = manager.GetAccessToken(request, false); });
		for (int i = 0; i < 400 && fakes.refreshes == 0; ++i)
			std::this_thread::sleep_for(5ms);
		COAuth2Manager::Result signed_out;
		std::jthread out([&]() { signed_out = manager.SignOut(request, true); });
		std::this_thread::sleep_for(50ms);
		CHECK(fakes.revoked.empty());		// still waiting for the refresh
		fakes.hold = false;
		caller.join();
		out.join();
		CHECK(asked.status == COAuth2Manager::eOK);
		CHECK(signed_out.status == COAuth2Manager::eOK && fakes.revoked.size() == 1);
		CHECK(Ask(manager, request).status == COAuth2Manager::eSignInRequired);
	}

	// Not on the main thread
	{
		Fakes fakes;
		COAuth2Manager manager(MakeBackend(fakes, false));
		CHECK(manager.SignOut(MakeRequest(), true).status == COAuth2Manager::eFailed);
	}
}

int main()
{
	// As Mulberry does at start: otherwise the first thread using the main
	// loop would be taken for the main thread
	mulberry::async::AttachMainThread();

	TestOneRefresh();
	TestRotation();
	TestErrors();
	TestSignIn();
	TestQuietDuringSignIn();
	TestForcedSignIn();
	TestLifetime();
	TestCancel();
	TestScopes();
	TestSignOut();

	if (sFailures)
	{
		std::fprintf(stderr, "oauth2-manager-test: %d of %d checks failed\n", sFailures, sChecks);
		return 1;
	}
	std::printf("oauth2-manager-test: all %d checks passed\n", sChecks);
	return 0;
}
