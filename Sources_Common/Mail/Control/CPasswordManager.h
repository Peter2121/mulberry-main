/*
    Copyright (c) 2009 Cyrus Daboo. All rights reserved.
    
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

// CPasswordManager.h

/*
	Class to handle a password keychain.

	Secrets (OAUTH2-PLAN.md, task 2.3): passwords, OAuth2 refresh tokens and
	client secrets, each under a text key built by PasswordKey(),
	RefreshTokenKey() or ClientSecretKey().  One manager is active: the
	application keyring (CPasswordManagerKeyring), the session-only memory
	store (CPasswordManagerMemory), later the system keyring (task 2.4); the
	macOS Keychain manager keeps passwords only.
*/

#ifndef __CPASSWORDMANAGER__MULBERRY__
#define __CPASSWORDMANAGER__MULBERRY__

#include "cdstring.h"

#include <mutex>

class CINETAccount;
class CPreferences;
class CSecretStore;

class CPasswordManager
{
public:
	static CPasswordManager* GetManager()
	{
		return sPasswordManager;
	}

	// An account's password, under PasswordKey(acct), only when the account
	// keeps it in the keyring (its "Keep Password in Keyring" box, not
	// forbidden by the administrator lock; task 2.6).  Get: false otherwise.
	// Add (after a successful logon): stored when kept, removed otherwise.
	virtual bool GetPassword(const CINETAccount* acct, cdstring& pswd);
	virtual void AddPassword(const CINETAccount* acct, const cdstring& pswd);
	static bool KeepsPassword(const CINETAccount* acct);

	// Removes the passwords of the accounts that do not keep them (after the
	// preferences dialog, so an unticked box takes effect at once)
	void ForgetPasswords(const CPreferences& prefs);

	// Any secret.  Get: false when not found or the store is not usable.
	// Set: false when not stored (store not usable, empty key or value, a
	// line break, or a disk error).  Remove: true when removed or not there.
	virtual bool GetSecret(const cdstring& key, cdstring& secret);
	virtual bool SetSecret(const cdstring& key, const cdstring& secret);
	virtual bool RemoveSecret(const cdstring& key);

	// The keys.  A password: the account's URL, "imaps:user@server" (the key
	// of the keyrings made before 2026, unchanged).  A refresh token:
	// "oauth2:<provider>:<user>", shared by the user's accounts.  A client
	// secret: "oauth2-client-secret:<provider>:<client ID>", shared by the
	// accounts using the client.  The OAuth2 keys are empty for an empty part.
	static cdstring PasswordKey(const CINETAccount* acct);
	static cdstring RefreshTokenKey(const cdstring& provider, const cdstring& user);
	static cdstring ClientSecretKey(const cdstring& provider, const cdstring& client_id);

	// A keyring in use (the keyring file or the system keyring), not only
	// memory for the session (--no-keyring, or no keyring chosen at start).
	// Without one the "Keep Password in Keyring" box is disabled, with
	// NoKeyringExplanation() as its tooltip (task 2.6).
	static bool KeyringInUse()
	{
		return sPasswordManager != NULL && !sPasswordManager->IsSessionOnly();
	}
	virtual bool IsSessionOnly() const
	{
		return false;
	}
	static cdstring NoKeyringExplanation();

	// Passwords read from an old preferences file (task 2.7): why the file
	// is not written while it still holds them
	static cdstring StoredPasswordsExplanation(unsigned long count);
	// Stores in the keyring the passwords of the accounts that keep them;
	// the number that could not be stored
	unsigned long MovePasswords(const CPreferences& prefs);

	// The migration declined (task 2.7, decided 2026-11-30): nothing changes
	// in the keyring until the passwords are moved, so SetSecret and
	// RemoveSecret (and the calls built on them) change nothing while held
	static void HoldSecrets(bool hold)
	{
		sHoldSecrets = hold;
	}
	static bool SecretsHeld()
	{
		return sHoldSecrets;
	}

	// The store in use, for the status bar after "Keyring: " (task 2.5):
	// "system", "<app>", "<app> (locked)" or "none (this session only)";
	// empty when not known
	virtual cdstring Description() const
	{
		return cdstring();
	}

protected:
	static CPasswordManager* sPasswordManager;
	static bool sHoldSecrets;

	CPasswordManager() {}
	virtual ~CPasswordManager() {}

	// The store behind the secret calls; none (the default): no secrets
	virtual CSecretStore* GetStore() const
	{
		return NULL;
	}

	// One call at a time in the store (task 3.3): the keyring file and the
	// memory store are reached from the protocol threads (mail check, SMTP
	// sending) and the OAuth2 token manager's threads besides the main
	// thread, and have no lock of their own.  The system keyring serialises
	// its calls itself while keeping the user interface alive
	// (CThreadedSecretServiceStore): a lock here would freeze the user
	// interface behind another thread's keyring prompt, and turn a call made
	// while it waits into a deadlock, so it is not locked here.
	virtual bool StoreSerialisesCalls() const
	{
		return false;
	}

	// Locked unless the store serialises its calls; held while the store is
	// used
	std::unique_lock<std::mutex> LockStore() const
	{
		return StoreSerialisesCalls() ? std::unique_lock<std::mutex>(mStoreLock, std::defer_lock) :
			std::unique_lock<std::mutex>(mStoreLock);
	}

private:
	mutable std::mutex mStoreLock;
};


#endif
