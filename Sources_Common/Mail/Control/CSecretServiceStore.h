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

// The system keyring through the freedesktop Secret Service D-Bus API
// (gnome-keyring, KeePassXC, KWallet), over libdbus-1 (OAUTH2-PLAN.md, task
// 2.4a), without Mulberry dependencies.
//
// Secrets travel only in an encrypted session (CSecretServiceCrypto, task
// 2.4c): a provider without encryption is not used (decided 2026-11-29; no
// known provider needs a "plain" session, and secrets would be readable on
// the bus).  The plain modes exist for tests and for the future preference
// below; nothing in Mulberry or its tools sets them.
//
// Secrets are items of the default collection.  Each key becomes a set of
// attributes (see KeyAttributes()), which is how the item is found again;
// "application" keeps this application's items apart from the others.  A
// locked collection or item is unlocked with the provider's own prompt.
//
// Every call blocks until the answer, its time limit, or the cancel flag
// (prompts wait for the user): call it off the UI thread (task 2.4b).

#ifndef __CSECRETSERVICESTORE__MULBERRY__
#define __CSECRETSERVICESTORE__MULBERRY__

#include "CSecretStore.h"

#include <map>
#include <memory>
#include <stop_token>
#include <string>
#include <vector>

struct DBusConnection;
class CSecretServiceCrypto;

class CSecretServiceStore : public CSecretStore
{
public:
	enum EError
	{
		eNone,
		eNoBus,				// no session bus
		eNoProvider,		// nobody serves org.freedesktop.secrets on it
		eNoCollection,		// no default collection (KeePassXC: no database exposed as default)
		eCancelled,			// the user dismissed the provider's prompt, or the cancel flag was set
		eTimeout,			// no answer in time
		eRefused,			// an invalid key or value (IsValidSecret)
		eFailed				// any other D-Bus or provider error
	};

	typedef std::map<std::string, std::string> Attributes;

	// How secrets travel on the bus
	//
	// TODO (after the GUI toolkit change, when the preferences dialog is
	// refactored): a preference to allow eSessionAuto, the plain session as a
	// fallback for a provider without encryption, off by default and with a
	// warning.  Until then Mulberry always uses eSessionEncrypted.
	enum ESessionMode
	{
		eSessionEncrypted,	// encrypted only: a provider without encryption is not used (eFailed; default)
		eSessionAuto,		// encrypted, or plain when the provider has no encryption (not used yet)
		eSessionPlain		// plain only (tests)
	};

	// application: the "application" attribute and the labels' prefix (the
	// identity's name, "Mulberry")
	explicit CSecretServiceStore(const std::string& application);
	virtual ~CSecretServiceStore();

	// Time limits: each D-Bus call (default 10 s); the wait for the user at a
	// provider's prompt (default 120 s)
	void SetTimeouts(int call_ms, int prompt_ms)
	{
		mCallTimeout = call_ms;
		mPromptTimeout = prompt_ms;
	}
	// Before the first call
	void SetSessionMode(ESessionMode mode)
	{
		mSessionMode = mode;
	}
	// The session's algorithm once connected: CSecretServiceCrypto::cAlgorithm
	// (or "plain" in the modes not used yet); empty before
	const std::string& GetSessionAlgorithm() const
	{
		return mAlgorithm;
	}

	// A session bus, a provider answering on it, and a default collection.
	// Does not unlock anything.
	bool IsAvailable();

	// The calls that may wait for the user at the provider's prompt (an
	// unlock, a confirmation) take a stop token (ASYNC-HARMONIZATION-PLAN.md
	// rule R3, task H4): a stop requested ends the wait, the prompt
	// dismissed, the call failed as eCancelled.  CSecretStore's calls: no
	// stop.  Virtual for tests (a store that takes its time)
	virtual bool Get(const std::string& key, std::string& value) const;
	virtual bool Set(const std::string& key, const std::string& value);
	virtual bool Remove(const std::string& key);
	virtual bool Get(const std::string& key, std::string& value, std::stop_token stop) const;
	virtual bool Set(const std::string& key, const std::string& value, std::stop_token stop);
	virtual bool Remove(const std::string& key, std::stop_token stop);

	// This application's keys (from the items' attributes); false on error
	bool ListKeys(std::vector<std::string>& keys, std::stop_token stop = std::stop_token());

	// Whether an item exists, without unlocking anything (no prompt): locked
	// items count, when the provider shows them (gnome-keyring does; a
	// locked KeePassXC database shows nothing).  False on error (found is
	// then false).
	bool Exists(const std::string& key, bool& found);

	// Whether the default collection is locked, without unlocking it
	bool IsLocked(bool& locked);
	// Unlocks the default collection with the provider's own prompt: false
	// when dismissed (eCancelled), not answered in time (eTimeout), or on error
	bool UnlockKeyring(std::stop_token stop = std::stop_token());

	// Why the last call failed (eNone after a success, and after a Get that
	// found nothing), and a readable message without secrets
	EError GetLastError() const
	{
		return mError;
	}
	const std::string& GetLastErrorMessage() const
	{
		return mErrorMessage;
	}
	static const char* ErrorName(EError error);

	// The attributes and the label of a key: "type" password (with
	// "account"), oauth2-refresh-token ("provider", "user"),
	// oauth2-client-secret ("provider", "client_id") or store-marker (no
	// other attribute); and back.  Public for tests and tools.
	Attributes KeyAttributes(const std::string& key) const;
	std::string KeyLabel(const std::string& key) const;
	static std::string AttributesKey(const Attributes& attributes);

protected:
	// For subclasses (tests): a failure
	bool Fail(EError error, const std::string& message) const;

private:
	std::string					mApplication;
	int							mCallTimeout;
	int							mPromptTimeout;
	ESessionMode				mSessionMode;
	mutable DBusConnection*		mConnection;
	mutable std::string			mSession;		// the open session's object path
	mutable std::string			mAlgorithm;		// and its algorithm
	mutable std::unique_ptr<CSecretServiceCrypto>	mCrypto;	// its keys, when encrypted
	mutable EError				mError;
	mutable std::string			mErrorMessage;

	// Opens the connection and the session, and finds the default collection
	bool Connect(std::string& collection) const;
	void Disconnect() const;
	bool OpenSession() const;
	bool CallOpenSession(const char* algorithm, const std::vector<unsigned char>* input,
		std::vector<unsigned char>& output, std::string& error_name) const;

	// Items matching the attributes, unlocked first (with the provider's
	// prompt when needed; stop: ends its wait)
	bool FindItems(const Attributes& attributes, std::vector<std::string>& items, std::stop_token stop) const;
	bool Unlock(const std::vector<std::string>& objects, std::stop_token stop) const;
	bool UnlockCollection(const std::string& collection, std::stop_token stop) const;
	bool ReadLocked(const std::string& collection, bool& locked) const;
	bool WaitForPrompt(const std::string& prompt, std::stop_token stop) const;
	bool ReadSecret(const std::string& item, std::string& value, std::stop_token stop) const;
	bool ReadAttributes(const std::string& item, Attributes& attributes) const;

	CSecretServiceStore(const CSecretServiceStore&);
	CSecretServiceStore& operator=(const CSecretServiceStore&);
};

#endif
