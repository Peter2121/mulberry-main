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

#include "COAuth2Tokens.h"

#include "CAuthenticator.h"
#include "CINETAccount.h"
#include "COAuth2AccountClient.h"
#include "COAuth2Providers.h"
#include "CPasswordManager.h"

#include <memory>
#include <mutex>

namespace
{

std::mutex sLock;
std::unique_ptr<COAuth2Manager> sManager;
bool sStopped = false;

// The keyring of the run (CPasswordManager): none before it is chosen, or
// with --no-keyring the session's memory
bool GetSecret(const std::string& key, std::string& value)
{
	CPasswordManager* manager = CPasswordManager::GetManager();
	cdstring secret;
	if (manager == NULL || !manager->GetSecret(key.c_str(), secret))
		return false;
	value = secret.c_str();
	return true;
}

bool SetSecret(const std::string& key, const std::string& value)
{
	CPasswordManager* manager = CPasswordManager::GetManager();
	return manager != NULL && manager->SetSecret(key.c_str(), value.c_str());
}

bool RemoveSecret(const std::string& key)
{
	CPasswordManager* manager = CPasswordManager::GetManager();
	return manager != NULL && manager->RemoveSecret(key.c_str());
}

} // namespace

COAuth2Manager* COAuth2Tokens::Manager()
{
	std::lock_guard<std::mutex> guard(sLock);
	if (sStopped)
		return NULL;
	if (!sManager)
	{
		COAuth2Manager::Backend backend;
		backend.get_secret = GetSecret;
		backend.set_secret = SetSecret;
		backend.remove_secret = RemoveSecret;
		// No sign-in until task 3.4: eSignInRequired
		sManager.reset(new COAuth2Manager(backend));
	}
	return sManager.get();
}

void COAuth2Tokens::Stop()
{
	std::unique_ptr<COAuth2Manager> manager;
	{
		std::lock_guard<std::mutex> guard(sLock);
		sStopped = true;
		manager.swap(sManager);
	}
	manager.reset();		// outside the lock: it waits for its work
}

std::vector<std::string> COAuth2Tokens::ScopeGroups(const CINETAccount* acct)
{
	switch (acct->GetServerType())
	{
	case CINETAccount::eCalDAVCalendar:
		return std::vector<std::string>(1, oauth2::cScopeCalendar);
	case CINETAccount::eCardDAVAdbk:
		return std::vector<std::string>(1, oauth2::cScopeContacts);
	default:
		return std::vector<std::string>(1, oauth2::cScopeMail);
	}
}

bool COAuth2Tokens::MakeRequest(const CINETAccount* acct, COAuth2Manager::Request& request, std::string& error)
{
	const CAuthenticatorOAuth2* auth = acct == NULL ? NULL :
		dynamic_cast<const CAuthenticatorOAuth2*>(acct->GetAuthenticator().GetAuthenticator());
	if (auth == NULL)
	{
		error = "Internal error: not an OAuth2 account.";
		return false;
	}

	COAuth2AccountClient::Settings settings;
	settings.provider = auth->GetProvider().c_str();
	settings.client_id = auth->GetClientID().c_str();
	settings.tenant = auth->GetTenant().c_str();
	settings.server = acct->GetServerIP().c_str();
	settings.user = auth->GetUID().c_str();

	const COAuth2AccountClient::SecretLookup keyring = [](const std::string& provider, const std::string& client_id,
		std::string& secret)
	{
		return GetSecret(CPasswordManager::ClientSecretKey(provider.c_str(), client_id.c_str()).c_str(), secret);
	};
	return COAuth2AccountClient::MakeRequest(COAuth2Providers::Get(), settings, auth->GetClientSecret().c_str(),
		keyring, ScopeGroups(acct), request, error);
}
