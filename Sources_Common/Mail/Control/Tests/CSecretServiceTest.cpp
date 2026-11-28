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

#include "CSecretServiceStore.h"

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
		std::printf("usage: secret-service-test keys|store|locked|error NAME\n");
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
