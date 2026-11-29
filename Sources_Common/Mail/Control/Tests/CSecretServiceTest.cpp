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

// Tests of CSecretServiceStore (OAUTH2-PLAN.md, task 2.4a), run by
// secret-service-tests.sh on a private session bus:
//
//   secret-service-test keys       keys and attributes (no bus needed)
//   secret-service-test store      with an unlocked gnome-keyring
//   secret-service-test locked     with its collection locked (no prompter)
//   secret-service-test error NAME the error expected from IsAvailable()
//   secret-service-test threaded   CThreadedSecretServiceStore (no bus needed)

#include "CSecretServiceStore.h"
#include "CThreadedSecretServiceStore.h"

#include <atomic>
#include <memory>

#include <chrono>
#include <cstdio>
#include <cstring>
#include <string>
#include <thread>

namespace
{

const char* const cApplication = "mulberry-test";

int sChecks = 0;
int sFailures = 0;

void Check(bool ok, const char* what, int line)
{
	++sChecks;
	if (!ok)
	{
		++sFailures;
		std::printf("FAILED (line %d): %s\n", line, what);
	}
}
#define CHECK(x) Check((x), #x, __LINE__)

void ShowError(const CSecretServiceStore& store)
{
	if (store.GetLastError() != CSecretServiceStore::eNone)
		std::printf("    (last error: %s: %s)\n", CSecretServiceStore::ErrorName(store.GetLastError()),
			store.GetLastErrorMessage().c_str());
}

void TestKeys()
{
	CSecretServiceStore store(cApplication);
	CSecretServiceStore::Attributes a = store.KeyAttributes("imaps:jane@imap.example.org");
	CHECK(a.size() == 3 && a["application"] == cApplication && a["type"] == "password" &&
		a["account"] == "imaps:jane@imap.example.org");
	CHECK(store.KeyLabel("imaps:jane@imap.example.org") == "mulberry-test: password \xe2\x80\x93 imaps:jane@imap.example.org");

	a = store.KeyAttributes("oauth2:google:jane@gmail.com");
	CHECK(a.size() == 4 && a["type"] == "oauth2-refresh-token" && a["provider"] == "google" &&
		a["user"] == "jane@gmail.com");
	CHECK(store.KeyLabel("oauth2:google:jane@gmail.com") == "mulberry-test: oauth2-refresh-token \xe2\x80\x93 jane@gmail.com");

	a = store.KeyAttributes("oauth2-client-secret:google:910-abc.apps.googleusercontent.com");
	CHECK(a.size() == 4 && a["type"] == "oauth2-client-secret" && a["provider"] == "google" &&
		a["client_id"] == "910-abc.apps.googleusercontent.com");

	// The way back, for every kind
	for (const char* key : { "imaps:jane@imap.example.org", "https://jane@dav.example.org",
		"oauth2:google:jane@gmail.com", "oauth2:microsoft:u:with:colons@x",
		"oauth2-client-secret:google:910-abc.apps.googleusercontent.com" })
		CHECK(CSecretServiceStore::AttributesKey(store.KeyAttributes(key)) == key);

	// Malformed OAuth2 keys are kept whole, as passwords would be
	a = store.KeyAttributes("oauth2:google");
	CHECK(a["type"] == "password" && a["account"] == "oauth2:google");
	CHECK(CSecretServiceStore::AttributesKey(CSecretServiceStore::Attributes()).empty());
	CSecretServiceStore::Attributes unknown;
	unknown["type"] = "something-else";
	CHECK(CSecretServiceStore::AttributesKey(unknown).empty());
}

void TestStore()
{
	CSecretServiceStore store(cApplication);
	store.SetTimeouts(5000, 5000);
	CHECK(store.IsAvailable());
	ShowError(store);

	const std::string token = "oauth2:google:jane@gmail.com";
	const std::string secret = "oauth2-client-secret:google:910-abc.apps.googleusercontent.com";
	const std::string password = "imaps:jane@imap.example.org";
	std::string value = "kept?";

	// Not found: false, and no error
	CHECK(!store.Get(token, value) && store.GetLastError() == CSecretServiceStore::eNone);

	CHECK(store.Set(token, "1//token-one"));
	ShowError(store);
	CHECK(store.Get(token, value) && value == "1//token-one");
	CHECK(store.Set(token, "1//token-two") && store.Get(token, value) && value == "1//token-two");
	CHECK(store.Set(token, "1//token-two"));		// unchanged
	CHECK(store.Set(secret, "GOCSPX-secret") && store.Set(password, "p\xc3\xa4ss w=rd;"));
	CHECK(store.Get(password, value) && value == "p\xc3\xa4ss w=rd;");

	// One item per key, whatever was set before
	std::vector<std::string> keys;
	CHECK(store.ListKeys(keys) && keys.size() == 3);
	int found = 0;
	for (const std::string& key : keys)
		found += key == token || key == secret || key == password;
	CHECK(found == 3);

	// Refused entries
	CHECK(!store.Set("", "v") && store.GetLastError() == CSecretServiceStore::eRefused);
	CHECK(!store.Set(token, "a\nb") && store.GetLastError() == CSecretServiceStore::eRefused);
	CHECK(store.Get(token, value) && value == "1//token-two");

	// Another application's items are not seen
	CSecretServiceStore other("another-app");
	CHECK(!other.Get(token, value) && other.GetLastError() == CSecretServiceStore::eNone);
	CHECK(other.ListKeys(keys) && keys.empty());

	// Remove, present then absent
	CHECK(store.Remove(token) && !store.Get(token, value));
	CHECK(store.Remove(token));
	CHECK(store.ListKeys(keys) && keys.size() == 2);

	// Left for the script to look at with secret-tool: the client secret and
	// the password; and a token written again
	CHECK(store.Set(token, "1//token-three"));
}

void TestLocked()
{
	// gnome-keyring has no prompter here: the unlock cannot succeed, but it
	// must end cleanly and in time
	CSecretServiceStore store(cApplication);
	store.SetTimeouts(5000, 3000);
	std::string value;
	const auto start = std::chrono::steady_clock::now();
	CHECK(!store.Get("oauth2:google:jane@gmail.com", value));
	const CSecretServiceStore::EError error = store.GetLastError();
	CHECK(error == CSecretServiceStore::eCancelled || error == CSecretServiceStore::eTimeout ||
		error == CSecretServiceStore::eFailed);
	CHECK(std::chrono::steady_clock::now() - start < std::chrono::seconds(15));
	std::printf("    locked collection: %s (%s)\n", CSecretServiceStore::ErrorName(error),
		store.GetLastErrorMessage().c_str());

	// The cancel flag ends the wait at once
	std::atomic<bool> cancel(false);
	CSecretServiceStore waiting(cApplication);
	waiting.SetTimeouts(5000, 60000);
	waiting.SetCancelFlag(&cancel);
	std::thread stopper([&cancel]() {
		std::this_thread::sleep_for(std::chrono::milliseconds(500));
		cancel = true;
	});
	const auto begin = std::chrono::steady_clock::now();
	const bool got = waiting.Get("oauth2:google:jane@gmail.com", value);
	stopper.join();
	CHECK(!got);
	CHECK(std::chrono::steady_clock::now() - begin < std::chrono::seconds(10));
	std::printf("    with the cancel flag: %s\n", CSecretServiceStore::ErrorName(waiting.GetLastError()));
}

// A store whose calls take a while, honour the cancel flag, and count how
// many run at once
class SlowStore : public CSecretServiceStore
{
public:
	SlowStore(int delay_ms, std::atomic<int>& running, std::atomic<int>& most)
		: CSecretServiceStore(cApplication), mDelay(delay_ms), mRunning(running), mMost(most) {}

	virtual bool Get(const std::string& key, std::string& value) const
	{
		const int now = ++mRunning;
		if (now > mMost)
			mMost = now;
		bool cancelled = false;
		for (int waited = 0; waited < mDelay && !cancelled; waited += 10)
		{
			std::this_thread::sleep_for(std::chrono::milliseconds(10));
			cancelled = Cancelled();
		}
		--mRunning;
		if (cancelled)
			return Fail(eCancelled, "cancelled");
		value = "value-of-" + key;
		Fail(eNone, "");
		return true;
	}

private:
	int mDelay;
	std::atomic<int>& mRunning;
	std::atomic<int>& mMost;
};

void TestThreaded()
{
	std::atomic<int> running(0);
	std::atomic<int> most(0);
	std::string value;

	// The pump runs while the call waits; the result comes back
	{
		CThreadedSecretServiceStore store(std::unique_ptr<CSecretServiceStore>(new SlowStore(400, running, most)),
			[]() { return false; });
		CHECK(store.Get("k", value) && value == "value-of-k");
		CHECK(store.GetPumpCount() >= 4);
		CHECK(store.GetLastError() == CSecretServiceStore::eNone);
	}

	// The pump cancels: the call ends at once as cancelled
	{
		unsigned long calls = 0;
		CThreadedSecretServiceStore store(std::unique_ptr<CSecretServiceStore>(new SlowStore(20000, running, most)),
			[&calls]() { return ++calls >= 6; });
		const auto start = std::chrono::steady_clock::now();
		CHECK(!store.Get("k", value));
		CHECK(store.GetLastError() == CSecretServiceStore::eCancelled);
		CHECK(std::chrono::steady_clock::now() - start < std::chrono::seconds(3));
		CHECK(calls >= 6);
		// The next call is not cancelled by the old flag
		calls = 0;
		std::unique_ptr<CThreadedSecretServiceStore> quick(new CThreadedSecretServiceStore(
			std::unique_ptr<CSecretServiceStore>(new SlowStore(100, running, most)), []() { return false; }));
		CHECK(quick->Get("again", value) && value == "value-of-again");
	}

	// A call made by the pump itself (an event handled while waiting):
	// refused at once, no deadlock
	{
		CThreadedSecretServiceStore* self = nullptr;
		bool nested_result = true;
		CSecretServiceStore::EError nested_error = CSecretServiceStore::eNone;
		bool tried = false;
		CThreadedSecretServiceStore store(std::unique_ptr<CSecretServiceStore>(new SlowStore(300, running, most)),
			[&]()
			{
				if (!tried && self)
				{
					tried = true;
					std::string inner;
					nested_result = self->Get("nested", inner);
					nested_error = self->GetLastError();
				}
				return false;
			});
		self = &store;
		CHECK(store.Get("outer", value) && value == "value-of-outer");
		CHECK(tried && !nested_result && nested_error == CSecretServiceStore::eFailed);
	}

	// Two threads: one call at a time, both answered
	{
		most = 0;
		CThreadedSecretServiceStore store(std::unique_ptr<CSecretServiceStore>(new SlowStore(300, running, most)),
			[]() { return false; });
		std::string first;
		std::string second;
		bool ok_first = false;
		bool ok_second = false;
		std::thread a([&]() { ok_first = store.Get("a", first); });
		std::thread b([&]() { ok_second = store.Get("b", second); });
		a.join();
		b.join();
		CHECK(ok_first && ok_second && first == "value-of-a" && second == "value-of-b");
		CHECK(most == 1);
	}
}

} // namespace

int main(int argc, char* argv[])
{
	const std::string mode = argc > 1 ? argv[1] : "";
	if (mode == "keys")
		TestKeys();
	else if (mode == "store")
		TestStore();
	else if (mode == "locked")
		TestLocked();
	else if (mode == "threaded")
		TestThreaded();
	else if (mode == "error" && argc > 2)
	{
		CSecretServiceStore store(cApplication);
		store.SetTimeouts(5000, 5000);
		CHECK(!store.IsAvailable());
		std::printf("    %s: %s\n", CSecretServiceStore::ErrorName(store.GetLastError()),
			store.GetLastErrorMessage().c_str());
		CHECK(std::strcmp(CSecretServiceStore::ErrorName(store.GetLastError()), argv[2]) == 0);
	}
	else
	{
		std::printf("usage: secret-service-test keys|store|locked|threaded|error NAME\n");
		return 2;
	}
	if (sFailures)
	{
		std::printf("secret-service-test %s: %d of %d checks failed\n", mode.c_str(), sFailures, sChecks);
		return 1;
	}
	std::printf("secret-service-test %s: all %d checks passed\n", mode.c_str(), sChecks);
	return 0;
}
