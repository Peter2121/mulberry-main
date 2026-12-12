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

#include "CSecretForms.h"

#include "CAdminLock.h"
#include "CAppIdentity.h"
#include "CINETAccount.h"
#include "CPreferences.h"
#include "CSecretStore.h"

#include <string>

CPasswordManager* CPasswordManager::sPasswordManager = NULL;
bool CPasswordManager::sHoldSecrets = false;

namespace
{

// cdstring and std::string copies of secrets are wiped after use
std::string ToStd(const cdstring& text)
{
	return std::string(text.c_str(), text.length());
}

} // namespace

cdstring CPasswordManager::NoKeyringExplanation()
{
	const cdstring name = CAppIdentity::Get().name.c_str();
	cdstring text = cdstring("No keyring is in use in this session (started with --no-keyring, or no keyring "
		"chosen at start): passwords are kept in memory until ") + name + " quits.  To keep them, quit and start " +
		name + " again, then choose a keyring.";
	return text;
}

cdstring CPasswordManager::StoredPasswordsExplanation(unsigned long count)
{
	const cdstring name = CAppIdentity::Get().name.c_str();
	cdstring text = name + " no longer keeps passwords in the preferences file, but " + cdstring(count) +
		" saved passwords are still in it, scrambled, not encrypted. This is a serious security problem, "
		"impacting your accounts.\n\n"
		"The passwords will be used for this session, but the preferences cannot be changed until the passwords "
		"are moved to a keyring: writing to the preferences file during this session will not be accepted.\n\n"
		"You will be asked again about the migration at the next start. It is highly recommended to proceed "
		"with this migration as soon as possible.";
	return text;
}

bool CPasswordManager::KeepsPassword(const CINETAccount* acct)
{
	return acct != NULL && acct->GetAuthenticator().RequiresUserPswd() &&
		acct->GetAuthenticatorUserPswd()->GetSavePswd() && !CAdminLock::sAdminLock.mLockSavePswd;
}

bool CPasswordManager::GetPassword(const CINETAccount* acct, cdstring& pswd)
{
	if (!KeepsPassword(acct))
		return false;
	return GetSecret(PasswordKey(acct), pswd);
}

void CPasswordManager::AddPassword(const CINETAccount* acct, const cdstring& pswd)
{
	// Not stored when the store is not usable, the password holds a line
	// break, or it is unchanged (then nothing is written)
	if (KeepsPassword(acct))
		SetSecret(PasswordKey(acct), pswd);
	else if (acct != NULL)
		RemoveSecret(PasswordKey(acct));
}

namespace
{

template <class T> void ForgetIn(CPasswordManager& manager, const std::vector<T*>& accounts)
{
	for (const T* acct : accounts)
		if (acct != NULL && acct->GetAuthenticator().RequiresUserPswd() && !CPasswordManager::KeepsPassword(acct))
			manager.RemoveSecret(CPasswordManager::PasswordKey(acct));
}

} // namespace

namespace
{

template <class T> unsigned long MoveIn(CPasswordManager& manager, const std::vector<T*>& accounts)
{
	unsigned long failed = 0;
	for (const T* acct : accounts)
		if (acct != NULL && acct->GetAuthenticator().RequiresUserPswd() &&
			!acct->GetAuthenticatorUserPswd()->GetPswd().empty() && CPasswordManager::KeepsPassword(acct) &&
			!manager.SetSecret(CPasswordManager::PasswordKey(acct), acct->GetAuthenticatorUserPswd()->GetPswd()))
			++failed;
	return failed;
}

} // namespace

unsigned long CPasswordManager::MovePasswords(const CPreferences& prefs)
{
	return MoveIn(*this, prefs.mMailAccounts.GetValue()) + MoveIn(*this, prefs.mSMTPAccounts.GetValue()) +
		MoveIn(*this, prefs.mRemoteAccounts.GetValue()) + MoveIn(*this, prefs.mSIEVEAccounts.GetValue()) +
		MoveIn(*this, prefs.mAddressAccounts.GetValue()) + MoveIn(*this, prefs.mCalendarAccounts.GetValue());
}

void CPasswordManager::ForgetPasswords(const CPreferences& prefs)
{
	ForgetIn(*this, prefs.mMailAccounts.GetValue());
	ForgetIn(*this, prefs.mSMTPAccounts.GetValue());
	ForgetIn(*this, prefs.mRemoteAccounts.GetValue());
	ForgetIn(*this, prefs.mSIEVEAccounts.GetValue());
	ForgetIn(*this, prefs.mAddressAccounts.GetValue());
	ForgetIn(*this, prefs.mCalendarAccounts.GetValue());
}

bool CPasswordManager::GetSecret(const cdstring& key, cdstring& secret)
{
	CSecretStore* store = GetStore();
	if (store == NULL)
		return false;
	std::string value;
	std::unique_lock<std::mutex> lock = LockStore();
	if (!store->Get(ToStd(key), value))
		return false;
	secret.assign(value.c_str(), value.length());
	CSecretStore::Wipe(value);
	// Never written in the preferences (task 2.9a)
	secretforms::Remember(secret);
	return true;
}

bool CPasswordManager::SetSecret(const cdstring& key, const cdstring& secret)
{
	CSecretStore* store = GetStore();
	// Never written in the preferences (task 2.9a), stored or not
	secretforms::Remember(secret);
	if (store == NULL || sHoldSecrets)
		return false;
	std::string value = ToStd(secret);
	std::unique_lock<std::mutex> lock = LockStore();
	const bool stored = store->Set(ToStd(key), value);
	CSecretStore::Wipe(value);
	return stored;
}

bool CPasswordManager::RemoveSecret(const cdstring& key)
{
	CSecretStore* store = GetStore();
	if (store == NULL || sHoldSecrets)
		return false;
	std::unique_lock<std::mutex> lock = LockStore();
	return store->Remove(ToStd(key));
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
