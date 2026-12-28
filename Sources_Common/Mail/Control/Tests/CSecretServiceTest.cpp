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
//   secret-service-test crypto     the encrypted session's algorithm (no bus needed)
//   secret-service-test store [encrypted|plain] [previous]
//                                  with an unlocked gnome-keyring, in an encrypted
//                                  (the default) or plain session (kept for the
//                                  future fallback preference); "previous": the
//                                  items left by the run before are read first
//   secret-service-test locked     with its collection locked (no prompter)
//   secret-service-test error NAME the error expected from IsAvailable()
//   secret-service-test threaded   CThreadedSecretServiceStore (no bus needed)
//   secret-service-test fake-provider no-encryption|bad-key READY
//                                  a fake provider on the bus (writes READY
//                                  once it owns the name), for:
//   secret-service-test fallback no-encryption|bad-key

#include "CSecretServiceCrypto.h"
#include "CSecretServiceStore.h"
#include "CThreadedSecretServiceStore.h"

#include <dbus/dbus.h>
#include <openssl/bn.h>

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

	// The store marker (task 2.5)
	a = store.KeyAttributes(secretkeys::StoreMarker);
	CHECK(a.size() == 2 && a["application"] == cApplication && a["type"] == "store-marker");
	CHECK(store.KeyLabel(secretkeys::StoreMarker) == "mulberry-test: store-marker");
	CHECK(CSecretServiceStore::AttributesKey(a) == secretkeys::StoreMarker);

	// Malformed OAuth2 keys are kept whole, as passwords would be
	a = store.KeyAttributes("oauth2:google");
	CHECK(a["type"] == "password" && a["account"] == "oauth2:google");
	CHECK(CSecretServiceStore::AttributesKey(CSecretServiceStore::Attributes()).empty());
	CSecretServiceStore::Attributes unknown;
	unknown["type"] = "something-else";
	CHECK(CSecretServiceStore::AttributesKey(unknown).empty());
}

CSecretServiceCrypto::Bytes FromHex(const char* hex)
{
	CSecretServiceCrypto::Bytes bytes;
	for (size_t i = 0; hex[i] && hex[i + 1]; i += 2)
	{
		unsigned int byte = 0;
		std::sscanf(hex + i, "%2x", &byte);
		bytes.push_back((unsigned char) byte);
	}
	return bytes;
}

// The other side's public key set to p + delta (delta >= -1)
bool FinishWithPrimePlus(int delta)
{
	BIGNUM* p = BN_get_rfc2409_prime_1024(nullptr);
	if (delta < 0)
		BN_sub_word(p, (BN_ULONG) -delta);
	else
		BN_add_word(p, (BN_ULONG) delta);
	CSecretServiceCrypto::Bytes key(BN_num_bytes(p));
	BN_bn2bin(p, key.data());
	BN_free(p);
	CSecretServiceCrypto side;
	CSecretServiceCrypto::Bytes mine;
	return side.Start(mine) && side.Finish(key);
}

void TestCrypto()
{
	// HKDF-SHA256 without salt and info: RFC 5869, test case 3
	{
		const CSecretServiceCrypto::Bytes ikm(22, 0x0b);
		unsigned char okm[42];
		CHECK(CSecretServiceCrypto::Hkdf(ikm.data(), ikm.size(), okm, sizeof(okm)));
		CHECK(CSecretServiceCrypto::Bytes(okm, okm + sizeof(okm)) == FromHex("8da4e775a563c18f715f802a063c5a31"
			"b8a11f5c5ee1879ec3454e5f3c738d2d9d201395faa4b61a96c8"));
	}

	// Two sides agree on a key: what one encrypts, the other decrypts
	CSecretServiceCrypto client;
	CSecretServiceCrypto service;
	CSecretServiceCrypto::Bytes client_key;
	CSecretServiceCrypto::Bytes service_key;
	CSecretServiceCrypto::Bytes iv;
	CSecretServiceCrypto::Bytes cipher;
	std::string plain;
	CHECK(!client.Encrypt("x", iv, cipher));				// no key yet
	CHECK(client.Start(client_key) && service.Start(service_key));
	CHECK(!client_key.empty() && client_key.size() <= 128 && client_key != service_key);
	CHECK(client.Finish(service_key) && service.Finish(client_key));
	CHECK(client.IsReady() && service.IsReady());
	CHECK(!client.Finish(service_key));					// the private key is gone
	CHECK(client.IsReady());

	for (const std::string& text : { std::string(), std::string("a"), std::string(15, 'b'), std::string(16, 'c'),
		std::string(17, 'd'), std::string("1//token \xc3\xa4\0with a zero byte", 25) })
	{
		CHECK(client.Encrypt(text, iv, cipher) && iv.size() == 16 && cipher.size() == (text.size() / 16 + 1) * 16);
		plain = "previous";
		CHECK(service.Decrypt(iv, cipher, plain) && plain == text);
		CHECK(service.Encrypt(text, iv, cipher) && client.Decrypt(iv, cipher, plain) && plain == text);
	}

	// A new IV each time
	CSecretServiceCrypto::Bytes iv2;
	CSecretServiceCrypto::Bytes cipher2;
	CHECK(client.Encrypt("same", iv, cipher) && client.Encrypt("same", iv2, cipher2) && iv != iv2 && cipher != cipher2);

	// Refused: wrong IV length, length not a multiple of 16, wrong padding
	CHECK(client.Encrypt("abc", iv, cipher));
	CHECK(!service.Decrypt(CSecretServiceCrypto::Bytes(15, 0), cipher, plain));
	CHECK(!service.Decrypt(iv, CSecretServiceCrypto::Bytes(17, 0), plain));
	CHECK(!service.Decrypt(iv, CSecretServiceCrypto::Bytes(), plain));
	CSecretServiceCrypto::Bytes changed = iv;
	changed[15] ^= 0x20;		// the last padding byte becomes 0x2d
	CHECK(!service.Decrypt(changed, cipher, plain) && !service.GetError().empty());
	CHECK(service.Decrypt(iv, cipher, plain) && plain == "abc");

	// Another key: not the same text
	CSecretServiceCrypto other;
	CSecretServiceCrypto third;
	CSecretServiceCrypto::Bytes other_key;
	CSecretServiceCrypto::Bytes third_key;
	CHECK(other.Start(other_key) && third.Start(third_key) && other.Finish(third_key));
	plain.clear();
	CHECK(!other.Decrypt(iv, cipher, plain) || plain != "abc");

	// The other side's key out of range, or too long
	CSecretServiceCrypto side;
	CSecretServiceCrypto::Bytes mine;
	CHECK(side.Start(mine) && !side.Finish(CSecretServiceCrypto::Bytes(1, 0)));
	CHECK(side.Start(mine) && !side.Finish(CSecretServiceCrypto::Bytes(1, 1)));
	CHECK(side.Start(mine) && !side.Finish(CSecretServiceCrypto::Bytes()));
	CHECK(side.Start(mine) && !side.Finish(CSecretServiceCrypto::Bytes(129, 1)));
	CHECK(!FinishWithPrimePlus(-1) && !FinishWithPrimePlus(0) && !FinishWithPrimePlus(1));
	CHECK(FinishWithPrimePlus(-2));						// p - 2: in range
	CHECK(side.Start(mine) && side.Finish(CSecretServiceCrypto::Bytes(1, 2)));		// 2: in range
}

void TestStore(const std::string& session, bool previous)
{
	CSecretServiceStore store(cApplication);
	store.SetTimeouts(5000, 5000);
	if (session == "plain")
		store.SetSessionMode(CSecretServiceStore::eSessionPlain);
	CHECK(store.IsAvailable());
	ShowError(store);
	CHECK(store.GetSessionAlgorithm() == (session == "plain" ? "plain" : CSecretServiceCrypto::cAlgorithm));
	std::printf("    session: %s\n", store.GetSessionAlgorithm().c_str());
	bool locked = true;
	CHECK(store.IsLocked(locked) && !locked);
	CHECK(store.UnlockKeyring());						// already unlocked: no prompt

	const std::string token = "oauth2:google:jane@gmail.com";
	const std::string secret = "oauth2-client-secret:google:910-abc.apps.googleusercontent.com";
	const std::string password = "imaps:jane@imap.example.org";
	std::string value = "kept?";

	// What the run before left, written in the other kind of session
	if (previous)
	{
		CHECK(store.Get(token, value) && value == "1//token-three");
		CHECK(store.Get(secret, value) && value == "GOCSPX-secret");
		CHECK(store.Get(password, value) && value == "p\xc3\xa4ss w=rd;");
	}
	CHECK(store.Remove(token) && store.Remove(secret) && store.Remove(password));

	// The store marker (task 2.5): found without unlocking, then removed so
	// that the counts below stay the same
	bool exists = true;
	CHECK(store.Exists(secretkeys::StoreMarker, exists) && !exists);
	CHECK(store.Set(secretkeys::StoreMarker, "This application keeps its secrets in this keyring"));
	CHECK(store.Exists(secretkeys::StoreMarker, exists) && exists);
	CHECK(store.Exists(token, exists) && !exists);
	CHECK(store.Remove(secretkeys::StoreMarker) && store.Exists(secretkeys::StoreMarker, exists) && !exists);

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

	// Exists(): the locked items are seen at once, nothing is unlocked
	bool found = false;
	const auto search = std::chrono::steady_clock::now();
	CHECK(store.Exists("oauth2:google:jane@gmail.com", found) && found);
	CHECK(store.Exists(secretkeys::StoreMarker, found) && !found);
	bool locked = false;
	CHECK(store.IsLocked(locked) && locked);
	CHECK(std::chrono::steady_clock::now() - search < std::chrono::seconds(2));
	ShowError(store);

	// UnlockKeyring(): no prompter here, so it fails, cleanly and in time
	const auto unlock = std::chrono::steady_clock::now();
	CHECK(!store.UnlockKeyring());
	CHECK(store.GetLastError() == CSecretServiceStore::eCancelled || store.GetLastError() == CSecretServiceStore::eTimeout ||
		store.GetLastError() == CSecretServiceStore::eFailed);
	CHECK(std::chrono::steady_clock::now() - unlock < std::chrono::seconds(15));
	std::printf("    unlock without prompter: %s (%s)\n", CSecretServiceStore::ErrorName(store.GetLastError()),
		store.GetLastErrorMessage().c_str());
	CHECK(store.IsLocked(locked) && locked);

	const auto start = std::chrono::steady_clock::now();
	CHECK(!store.Get("oauth2:google:jane@gmail.com", value));
	const CSecretServiceStore::EError error = store.GetLastError();
	CHECK(error == CSecretServiceStore::eCancelled || error == CSecretServiceStore::eTimeout ||
		error == CSecretServiceStore::eFailed);
	CHECK(std::chrono::steady_clock::now() - start < std::chrono::seconds(15));
	std::printf("    locked collection: %s (%s)\n", CSecretServiceStore::ErrorName(error),
		store.GetLastErrorMessage().c_str());

	// A stop requested ends the wait at once
	std::stop_source cancel;
	CSecretServiceStore waiting(cApplication);
	waiting.SetTimeouts(5000, 60000);
	std::thread stopper([&cancel]() {
		std::this_thread::sleep_for(std::chrono::milliseconds(500));
		cancel.request_stop();
	});
	const auto begin = std::chrono::steady_clock::now();
	const bool got = waiting.Get("oauth2:google:jane@gmail.com", value, cancel.get_token());
	stopper.join();
	CHECK(!got);
	CHECK(std::chrono::steady_clock::now() - begin < std::chrono::seconds(10));
	std::printf("    with a stop requested: %s\n", CSecretServiceStore::ErrorName(waiting.GetLastError()));
}

// A store whose calls take a while, honour their stop token, and count how
// many run at once (and how many began)
class SlowStore : public CSecretServiceStore
{
public:
	SlowStore(int delay_ms, std::atomic<int>& running, std::atomic<int>& most)
		: CSecretServiceStore(cApplication), mDelay(delay_ms), mRunning(running), mMost(most) {}

	using CSecretServiceStore::Get;
	virtual bool Get(const std::string& key, std::string& value, std::stop_token stop) const
	{
		++mBegun;
		const int now = ++mRunning;
		if (now > mMost)
			mMost = now;
		bool cancelled = false;
		for (int waited = 0; waited < mDelay && !cancelled; waited += 10)
		{
			std::this_thread::sleep_for(std::chrono::milliseconds(10));
			cancelled = stop.stop_requested();
		}
		--mRunning;
		if (cancelled)
			return Fail(eCancelled, "cancelled");
		value = "value-of-" + key;
		Fail(eNone, "");
		return true;
	}

	int Begun() const
	{
		return mBegun;
	}

private:
	int mDelay;
	std::atomic<int>& mRunning;
	std::atomic<int>& mMost;
	mutable std::atomic<int> mBegun{0};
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

	// A cancel while waiting for another thread's call: the wait ends at
	// once, the call not made; the other call answered
	{
		most = 0;
		const std::thread::id canceller = std::this_thread::get_id();
		unsigned long calls = 0;
		SlowStore* slow = new SlowStore(1500, running, most);
		CThreadedSecretServiceStore store(std::unique_ptr<CSecretServiceStore>(slow),
			[&]() { return (std::this_thread::get_id() == canceller) && (++calls >= 3); });
		std::string first;
		bool ok_first = false;
		std::thread a([&]() { ok_first = store.Get("a", first); });
		while (running == 0)
			std::this_thread::sleep_for(std::chrono::milliseconds(5));
		std::string second;
		const auto start = std::chrono::steady_clock::now();
		CHECK(!store.Get("b", second));
		CHECK(store.GetLastError() == CSecretServiceStore::eCancelled);
		CHECK(std::chrono::steady_clock::now() - start < std::chrono::milliseconds(800));
		a.join();
		CHECK(ok_first && first == "value-of-a");
		CHECK(slow->Begun() == 1 && most == 1);
	}

	// A call made by the pump while its thread waits for another thread's
	// call: refused at once, no deadlock; both outer calls answered
	{
		most = 0;
		const std::thread::id main_id = std::this_thread::get_id();
		CThreadedSecretServiceStore* self = nullptr;
		bool nested_result = true;
		CSecretServiceStore::EError nested_error = CSecretServiceStore::eNone;
		bool tried = false;
		CThreadedSecretServiceStore store(std::unique_ptr<CSecretServiceStore>(new SlowStore(600, running, most)),
			[&]()
			{
				if (!tried && self && (std::this_thread::get_id() == main_id))
				{
					tried = true;
					std::string inner;
					nested_result = self->Get("nested", inner);
					nested_error = self->GetLastError();
				}
				return false;
			});
		self = &store;
		std::string first;
		bool ok_first = false;
		std::thread a([&]() { ok_first = store.Get("a", first); });
		while (running == 0)
			std::this_thread::sleep_for(std::chrono::milliseconds(5));
		std::string outer;
		CHECK(store.Get("outer", outer) && outer == "value-of-outer");
		a.join();
		CHECK(ok_first && first == "value-of-a");
		CHECK(tried && !nested_result && nested_error == CSecretServiceStore::eFailed);
	}
}

// A fake Secret Service provider: OpenSession only, and ReadAlias.
// no-encryption: the encrypted algorithm is answered with NotSupported;
// bad-key: it is accepted, with an invalid public key (1).
int RunFakeProvider(const std::string& kind, const char* ready)
{
	DBusError error;
	dbus_error_init(&error);
	DBusConnection* connection = dbus_bus_get_private(DBUS_BUS_SESSION, &error);
	if (!connection || dbus_bus_request_name(connection, "org.freedesktop.secrets", DBUS_NAME_FLAG_DO_NOT_QUEUE,
		&error) != DBUS_REQUEST_NAME_REPLY_PRIMARY_OWNER)
	{
		std::printf("fake provider: %s\n", error.message ? error.message : "no bus");
		return 1;
	}
	if (FILE* file = std::fopen(ready, "w"))
	{
		std::fprintf(file, "ready\n");
		std::fclose(file);
	}
	const char* const session = "/org/freedesktop/secrets/session/fake";
	const char* const collection = "/org/freedesktop/secrets/collection/fake";
	const auto end = std::chrono::steady_clock::now() + std::chrono::seconds(20);
	while (std::chrono::steady_clock::now() < end && dbus_connection_read_write(connection, 100))
	{
		while (DBusMessage* message = dbus_connection_pop_message(connection))
		{
			DBusMessage* reply = nullptr;
			if (dbus_message_is_method_call(message, "org.freedesktop.Secret.Service", "OpenSession"))
			{
				const char* algorithm = "";
				DBusMessageIter it;
				dbus_message_iter_init(message, &it);
				if (dbus_message_iter_get_arg_type(&it) == DBUS_TYPE_STRING)
					dbus_message_iter_get_basic(&it, &algorithm);
				const bool plain = std::strcmp(algorithm, "plain") == 0;
				if (!plain && kind == "no-encryption")
					reply = dbus_message_new_error(message, DBUS_ERROR_NOT_SUPPORTED, "Algorithm not supported");
				else
				{
					reply = dbus_message_new_method_return(message);
					DBusMessageIter out;
					DBusMessageIter variant;
					dbus_message_iter_init_append(reply, &out);
					dbus_message_iter_open_container(&out, DBUS_TYPE_VARIANT, plain ? "s" : "ay", &variant);
					if (plain)
					{
						const char* empty = "";
						dbus_message_iter_append_basic(&variant, DBUS_TYPE_STRING, &empty);
					}
					else
					{
						DBusMessageIter bytes;
						const unsigned char one[] = { 1 };
						const unsigned char* data = one;
						dbus_message_iter_open_container(&variant, DBUS_TYPE_ARRAY, "y", &bytes);
						dbus_message_iter_append_fixed_array(&bytes, DBUS_TYPE_BYTE, &data, 1);
						dbus_message_iter_close_container(&variant, &bytes);
					}
					dbus_message_iter_close_container(&out, &variant);
					dbus_message_iter_append_basic(&out, DBUS_TYPE_OBJECT_PATH, &session);
				}
			}
			else if (dbus_message_is_method_call(message, "org.freedesktop.Secret.Service", "ReadAlias"))
			{
				reply = dbus_message_new_method_return(message);
				dbus_message_append_args(reply, DBUS_TYPE_OBJECT_PATH, &collection, DBUS_TYPE_INVALID);
			}
			else if (dbus_message_get_type(message) == DBUS_MESSAGE_TYPE_METHOD_CALL)
				reply = dbus_message_new_error(message, DBUS_ERROR_UNKNOWN_METHOD, "not in the fake provider");
			if (reply)
			{
				dbus_connection_send(connection, reply, nullptr);
				dbus_message_unref(reply);
			}
			dbus_message_unref(message);
		}
	}
	dbus_connection_close(connection);
	dbus_connection_unref(connection);
	return 0;
}

// Against the fake provider
void TestFallback(const std::string& kind)
{
	if (kind == "no-encryption")
	{
		// The default, encrypted only: refused
		CSecretServiceStore strict(cApplication);
		strict.SetTimeouts(5000, 5000);
		CHECK(!strict.IsAvailable() && strict.GetLastError() == CSecretServiceStore::eFailed);
		CHECK(strict.GetLastErrorMessage().find("does not support encrypted sessions") != std::string::npos);
		CHECK(strict.GetSessionAlgorithm().empty());
		std::printf("    %s\n", strict.GetLastErrorMessage().c_str());

		// The future fallback (eSessionAuto, not used yet): a plain session
		CSecretServiceStore store(cApplication);
		store.SetTimeouts(5000, 5000);
		store.SetSessionMode(CSecretServiceStore::eSessionAuto);
		CHECK(store.IsAvailable() && store.GetSessionAlgorithm() == "plain");
		ShowError(store);
	}
	else
	{
		// An invalid public key from the provider: no session, no fallback
		CSecretServiceStore store(cApplication);
		store.SetTimeouts(5000, 5000);
		CHECK(!store.IsAvailable() && store.GetLastError() == CSecretServiceStore::eFailed);
		CHECK(store.GetLastErrorMessage().find("encrypted session") != std::string::npos);
		CHECK(store.GetSessionAlgorithm().empty());
		std::printf("    %s\n", store.GetLastErrorMessage().c_str());
	}
}

} // namespace

int main(int argc, char* argv[])
{
	const std::string mode = argc > 1 ? argv[1] : "";
	if (mode == "keys")
		TestKeys();
	else if (mode == "crypto")
		TestCrypto();
	else if (mode == "store")
		TestStore(argc > 2 ? argv[2] : "encrypted", argc > 3 && std::strcmp(argv[3], "previous") == 0);
	else if (mode == "fake-provider" && argc > 3)
		return RunFakeProvider(argv[2], argv[3]);
	else if (mode == "fallback" && argc > 2)
		TestFallback(argv[2]);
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
		std::printf("usage: secret-service-test keys|crypto|store [encrypted|plain] [previous]|locked|threaded|"
			"error NAME|fake-provider KIND READY|fallback KIND\n");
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
