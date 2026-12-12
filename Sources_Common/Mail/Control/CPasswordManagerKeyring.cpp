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

// CPasswordManagerKeyring.cpp

#include "CPasswordManagerKeyring.h"

#include "CSecretForms.h"

#include "CAppIdentity.h"
#include "CConnectionManager.h"
#include "CLocalCommon.h"

#if __dest_os == __win32_os
const char* cKeyRing = "keyring";
#else
const char* cKeyRing = ".keyring";
#endif

// The file format and the session cache are in CKeyringFile (task 2.3)
CPasswordManagerKeyring::CPasswordManagerKeyring()
{
	mStore.reset(new CKeyringStore(KeyringPath().c_str()));
}

cdstring CPasswordManagerKeyring::KeyringPath()
{
	cdstring path = CConnectionManager::sConnectionManager.GetUserCWD();
	::addtopath(path, cKeyRing);
	return path;
}

bool CPasswordManagerKeyring::KeyringFileExists()
{
	return CKeyringFile(KeyringPath().c_str()).Exists();
}

CPasswordManagerKeyring::~CPasswordManagerKeyring()
{
}

void CPasswordManagerKeyring::MakePasswordManagerKeyring()
{
	if (sPasswordManager == NULL)
		sPasswordManager = new CPasswordManagerKeyring();
}

bool CPasswordManagerKeyring::CreateKeyring(const cdstring& passphrase)
{
	if (sPasswordManager != NULL)
		return false;
	CPasswordManagerKeyring* manager = new CPasswordManagerKeyring();
	std::string text(passphrase.c_str());
	const bool created = manager->mStore->Create(text);
	CKeyringFile::Wipe(text);
	if (!created)
	{
		delete manager;
		return false;
	}
	sPasswordManager = manager;
	return true;
}

cdstring CPasswordManagerKeyring::Description() const
{
	cdstring name = CAppIdentity::Get().name.c_str();
	std::unique_lock<std::mutex> lock = LockStore();
	if (mStore->GetState() != CKeyringStore::eOpen)
		name += " (locked)";
	return name;
}

bool CPasswordManagerKeyring::KeyringExists() const
{
	std::unique_lock<std::mutex> lock = LockStore();
	return mStore->FileExists();
}

bool CPasswordManagerKeyring::SetPassphrase(const cdstring& passphrase)
{
	secretforms::Remember(passphrase);		// never written in the preferences (task 2.9a)
	std::string text(passphrase.c_str());
	std::unique_lock<std::mutex> lock = LockStore();
	const bool opened = mStore->Open(text);
	CKeyringFile::Wipe(text);
	return opened;
}

bool CPasswordManagerKeyring::ChangePassphrase(const cdstring& passphrase)
{
	secretforms::Remember(passphrase);
	std::string text(passphrase.c_str());
	std::unique_lock<std::mutex> lock = LockStore();
	const bool changed = mStore->ChangePassphrase(text);
	CKeyringFile::Wipe(text);
	return changed;
}

bool CPasswordManagerKeyring::IsLocked() const
{
	std::unique_lock<std::mutex> lock = LockStore();
	return mStore->GetState() == CKeyringStore::eLocked;
}
