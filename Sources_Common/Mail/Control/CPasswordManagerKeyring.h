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
	Class to handle a password keyring file.
*/

#ifndef __CPASSWORDMANAGERKEYRING__MULBERRY__
#define __CPASSWORDMANAGERKEYRING__MULBERRY__

#include "CPasswordManager.h"

#include "CKeyringFile.h"

#include <memory>

class CINETAccount;

class CPasswordManagerKeyring : public CPasswordManager
{
public:
	// The active manager when it is the keyring file's; NULL otherwise (the
	// system keyring or the memory store is active)
	static CPasswordManagerKeyring* GetKeyRingManager()
	{
		return dynamic_cast<CPasswordManagerKeyring*>(sPasswordManager);
	}

	static void MakePasswordManagerKeyring();

	// Whether the keyring file exists, without a manager (task 2.5)
	static bool KeyringFileExists();

	// The keyring file (its permissions are checked at start, task 3.2a)
	static cdstring KeyringPath();

	// A new, empty keyring file with this passphrase, made the active
	// manager (task 2.5).  False when one is active already, the file
	// exists, or it cannot be written.
	static bool CreateKeyring(const cdstring& passphrase);

	// Decrypts the keyring once for the session.  False when it cannot be
	// decrypted (wrong passphrase, damaged file): the keyring is then locked
	// for the session, and its file is left unchanged.
	bool SetPassphrase(const cdstring& passphrase);

	// A new passphrase for the open keyring (task 2.5c): false when it could
	// not be written (the old passphrase stays)
	bool ChangePassphrase(const cdstring& passphrase);
	bool KeyringExists() const;
	bool IsLocked() const;

	// "<app>", or "<app> (locked)" when not opened
	virtual cdstring Description() const;

protected:
	virtual CSecretStore* GetStore() const
	{
		return mStore.get();
	}

private:
	std::unique_ptr<CKeyringStore>	mStore;

	CPasswordManagerKeyring();
	virtual ~CPasswordManagerKeyring();

};


#endif
