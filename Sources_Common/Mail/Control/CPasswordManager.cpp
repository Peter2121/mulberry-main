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

// CPasswordManager.cpp

#include "CPasswordManager.h"

#include "CINETAccount.h"
#include "CSecretStore.h"

#include <string>

CPasswordManager* CPasswordManager::sPasswordManager = NULL;

namespace
{

// cdstring and std::string copies of secrets are wiped after use
std::string ToStd(const cdstring& text)
{
	return std::string(text.c_str(), text.length());
}

} // namespace

bool CPasswordManager::GetPassword(const CINETAccount* acct, cdstring& pswd)
{
	return GetSecret(PasswordKey(acct), pswd);
}

void CPasswordManager::AddPassword(const CINETAccount* acct, const cdstring& pswd)
{
	// Not stored when the store is not usable, the password holds a line
	// break, or it is unchanged (then nothing is written)
	SetSecret(PasswordKey(acct), pswd);
}

bool CPasswordManager::GetSecret(const cdstring& key, cdstring& secret)
{
	CSecretStore* store = GetStore();
	if (store == NULL)
		return false;
	std::string value;
	if (!store->Get(ToStd(key), value))
		return false;
	secret.assign(value.c_str(), value.length());
	CSecretStore::Wipe(value);
	return true;
}

bool CPasswordManager::SetSecret(const cdstring& key, const cdstring& secret)
{
	CSecretStore* store = GetStore();
	if (store == NULL)
		return false;
	std::string value = ToStd(secret);
	const bool stored = store->Set(ToStd(key), value);
	CSecretStore::Wipe(value);
	return stored;
}

bool CPasswordManager::RemoveSecret(const cdstring& key)
{
	CSecretStore* store = GetStore();
	return store != NULL && store->Remove(ToStd(key));
}

cdstring CPasswordManager::RefreshTokenKey(const cdstring& provider, const cdstring& user)
{
	return secretkeys::RefreshToken(ToStd(provider), ToStd(user)).c_str();
}

cdstring CPasswordManager::ClientSecretKey(const cdstring& provider, const cdstring& client_id)
{
	return secretkeys::ClientSecret(ToStd(provider), ToStd(client_id)).c_str();
}

// The account's URL, as the keyring has always keyed passwords (moved
// unchanged from CPasswordManagerKeyring::GetAccountURL)
cdstring CPasswordManager::PasswordKey(const CINETAccount* acct)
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
