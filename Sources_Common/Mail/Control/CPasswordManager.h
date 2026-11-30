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

class CINETAccount;
class CSecretStore;

class CPasswordManager
{
public:
	static CPasswordManager* GetManager()
	{
		return sPasswordManager;
	}

	// An account's password, under PasswordKey(acct)
	virtual bool GetPassword(const CINETAccount* acct, cdstring& pswd);
	virtual void AddPassword(const CINETAccount* acct, const cdstring& pswd);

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

	// The store in use, for the status bar after "Keyring: " (task 2.5):
	// "system", "<app>", "<app> (locked)" or "none (this session only)";
	// empty when not known
	virtual cdstring Description() const
	{
		return cdstring();
	}

protected:
	static CPasswordManager* sPasswordManager;

	CPasswordManager() {}
	virtual ~CPasswordManager() {}

	// The store behind the secret calls; none (the default): no secrets
	virtual CSecretStore* GetStore() const
	{
		return NULL;
	}
};


#endif
