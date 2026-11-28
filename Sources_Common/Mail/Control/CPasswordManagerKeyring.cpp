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

#include "CConnectionManager.h"
#include "CINETAccount.h"
#include "CLocalCommon.h"

#if __dest_os == __win32_os
const char* cKeyRing = "keyring";
#else
const char* cKeyRing = ".keyring";
#endif

// The file format and the session cache are in CKeyringFile (task 2.3)
CPasswordManagerKeyring::CPasswordManagerKeyring()
{
	cdstring path = CConnectionManager::sConnectionManager.GetUserCWD();
	::addtopath(path, cKeyRing);
	mStore.reset(new CKeyringStore(path.c_str()));
}

CPasswordManagerKeyring::~CPasswordManagerKeyring()
{
}

void CPasswordManagerKeyring::MakePasswordManagerKeyring()
{
	if (sPasswordManager == NULL)
		sPasswordManager = new CPasswordManagerKeyring();
}

bool CPasswordManagerKeyring::KeyringExists() const
{
	return mStore->FileExists();
}

bool CPasswordManagerKeyring::SetPassphrase(const cdstring& passphrase)
{
	std::string text(passphrase.c_str());
	const bool opened = mStore->Open(text);
	CKeyringFile::Wipe(text);
	return opened;
}

bool CPasswordManagerKeyring::IsLocked() const
{
	return mStore->GetState() == CKeyringStore::eLocked;
}

cdstring CPasswordManagerKeyring::GetAccountURL(const CINETAccount* acct) const
{
	cdstring server = acct->GetServerIP();

	cdstring user = acct->GetName();
	if (acct->GetAuthenticator().RequiresUserPswd())
		user = acct->GetAuthenticatorUserPswd()->GetUID();

	cdstring scheme;
	switch(acct->GetServerType())
	{
	case CINETAccount::eIMAP:
		if ((acct->GetTLSType() == CINETAccount::eSSL) ||
			(acct->GetTLSType() == CINETAccount::eSSLv3))
			scheme = "imaps:";
		else
			scheme = "imap:";
		break;
	case CINETAccount::ePOP3:
		if ((acct->GetTLSType() == CINETAccount::eSSL) ||
			(acct->GetTLSType() == CINETAccount::eSSLv3))
			scheme = "pop3s:";
		else
			scheme = "pop3:";
		break;
	case CINETAccount::eSMTP:
		if ((acct->GetTLSType() == CINETAccount::eSSL) ||
			(acct->GetTLSType() == CINETAccount::eSSLv3))
			scheme = "smtps:";
		else
			scheme = "smtp:";
		break;
	case CINETAccount::eIMSP:
		if ((acct->GetTLSType() == CINETAccount::eSSL) ||
			(acct->GetTLSType() == CINETAccount::eSSLv3))
			scheme = "imsps:";
		else
			scheme = "imsp:";
		break;
	case CINETAccount::eACAP:
		if ((acct->GetTLSType() == CINETAccount::eSSL) ||
			(acct->GetTLSType() == CINETAccount::eSSLv3))
			scheme = "acaps:";
		else
			scheme = "acap:";
		break;
	case CINETAccount::eLDAP:
		if ((acct->GetTLSType() == CINETAccount::eSSL) ||
			(acct->GetTLSType() == CINETAccount::eSSLv3))
			scheme = "ldaps:";
		else
			scheme = "ldap:";
		break;
	case CINETAccount::eManageSIEVE:
		if ((acct->GetTLSType() == CINETAccount::eSSL) ||
			(acct->GetTLSType() == CINETAccount::eSSLv3))
			scheme = "managesieves:";
		else
			scheme = "managesieve:";
		break;
	case CINETAccount::eWebDAVPrefs:
	case CINETAccount::eHTTPCalendar:
	case CINETAccount::eWebDAVCalendar:
	case CINETAccount::eCalDAVCalendar:
	case CINETAccount::eCardDAVAdbk:
		if ((acct->GetTLSType() == CINETAccount::eSSL) ||
			(acct->GetTLSType() == CINETAccount::eSSLv3))
			scheme = "https://";
		else
			scheme = "http://";
		break;
	default:
		scheme = "unknown:";
	}

	return scheme + user + "@" + server;
}

bool CPasswordManagerKeyring::GetPassword(const CINETAccount* acct, cdstring& pswd)
{
	std::string value;
	if (!mStore->Get(GetAccountURL(acct).c_str(), value))
		return false;
	pswd = value.c_str();
	CKeyringFile::Wipe(value);
	return true;
}

void CPasswordManagerKeyring::AddPassword(const CINETAccount* acct, const cdstring& pswd)
{
	// Not stored when the keyring is not open, the password holds a line
	// break, or it is unchanged (then nothing is written)
	std::string value(pswd.c_str());
	mStore->Set(GetAccountURL(acct).c_str(), value);
	CKeyringFile::Wipe(value);
}
