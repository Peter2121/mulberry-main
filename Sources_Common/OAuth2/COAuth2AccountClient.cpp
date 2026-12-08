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

#include "COAuth2AccountClient.h"

#include "oauth2/Paths.h"

// The same as CAuthenticatorOAuth2::cAutomatic (preferences)
const char* const COAuth2AccountClient::cAutomatic = "automatic";

namespace
{

std::string DomainOf(const std::string& user)
{
	const std::string::size_type at = user.rfind('@');
	return at == std::string::npos ? std::string() : user.substr(at + 1);
}

} // namespace

std::string COAuth2AccountClient::HostOf(const std::string& server)
{
	std::string host = server;
	std::string::size_type pos = host.find("://");
	if (pos != std::string::npos)
		host.erase(0, pos + 3);
	pos = host.find('/');
	if (pos != std::string::npos)
		host.erase(pos);
	if (!host.empty() && host[0] == '[')
	{
		pos = host.find(']');
		return pos == std::string::npos ? host.substr(1) : host.substr(1, pos - 1);
	}
	pos = host.find(':');
	if (pos != std::string::npos)
		host.erase(pos);
	return host;
}

const oauth2::Provider* COAuth2AccountClient::Resolve(const oauth2::ProviderConfig& config,
	const std::string& provider, const std::string& server, const std::string& user)
{
	if (!provider.empty() && provider != cAutomatic)
		return config.Find(provider);

	const std::string host = HostOf(server);
	const oauth2::Provider* found = host.empty() ? nullptr : config.FindByHost(host);
	if (found == nullptr && !user.empty())
		found = config.FindByEmail(user);
	return found;
}

std::vector<std::pair<std::string, std::string>> COAuth2AccountClient::Choices(
	const oauth2::ProviderConfig& config, const std::string& chosen)
{
	std::vector<std::pair<std::string, std::string>> result;
	result.push_back(std::make_pair(std::string(cAutomatic), std::string("Automatic")));
	bool listed = chosen.empty() || chosen == cAutomatic;
	for (const oauth2::Provider& provider : config.Providers())
	{
		result.push_back(std::make_pair(provider.id, provider.name.empty() ? provider.id : provider.name));
		listed = listed || provider.id == chosen;
	}
	if (!listed)
		result.push_back(std::make_pair(chosen, chosen + " (not in the provider files)"));
	return result;
}

COAuth2AccountClient COAuth2AccountClient::Describe(const oauth2::ProviderConfig& config,
	const Settings& settings, const KeyringLookup& keyring)
{
	COAuth2AccountClient result;
	result.mAutomatic = settings.provider.empty() || settings.provider == cAutomatic;
	if (!config.SystemFileFound())
	{
		result.mProviderState = eNoConfiguration;
		return result;
	}

	result.mProvider = Resolve(config, settings.provider, settings.server, settings.user);
	if (result.mProvider == nullptr)
	{
		result.mProviderState = result.mAutomatic ? eAutomaticNotFound : eProviderUnknown;
		return result;
	}
	result.mProviderState = eProviderFound;
	const oauth2::Provider& provider = *result.mProvider;

	// The client ID
	if (!settings.client_id.empty())
	{
		result.mClientID = settings.client_id;
		result.mClient = eClientOwn;
	}
	else if (!provider.client_id.empty())
	{
		result.mClientID = provider.client_id;
		result.mClientFile = provider.client_id_file;
		result.mClient = provider.client_id_file == config.SystemFile() ? eClientSystemFile : eClientUserFile;
	}
	else
		return result;

	// Its secret: the files' secret belongs to the files' client only
	if (settings.own_secret)
		result.mSecret = eSecretOwn;
	else if (keyring && keyring(provider.id, result.mClientID))
		result.mSecret = eSecretKeyring;
	else if (!provider.client_secret.empty() && provider.client_id == result.mClientID)
	{
		result.mSecret = eSecretFile;
		result.mSecretFile = provider.client_secret_file;
	}
	return result;
}

bool COAuth2AccountClient::MakeRequest(const oauth2::ProviderConfig& config, const Settings& settings,
	const std::string& typed_secret, const SecretLookup& keyring, const std::vector<std::string>& groups,
	COAuth2Manager::Request& request, std::string& error)
{
	const COAuth2AccountClient client = Describe(config, settings);
	if (client.mProviderState != eProviderFound || client.mClient == eClientNone)
	{
		error = client.ClientText(settings, config.SystemFile());
		return false;
	}

	oauth2::AccountSettings account;
	account.client_id = settings.client_id;
	account.tenant = settings.tenant;
	account.client_secret = typed_secret;
	if (account.client_secret.empty() && keyring)
	{
		std::string stored;
		if (keyring(client.mProvider->id, client.mClientID, stored))
			account.client_secret = stored;
	}

	request.provider = oauth2::WithAccountSettings(*client.mProvider, account);
	request.user = settings.user;
	request.scopes = request.provider.ScopesFor(groups);

	// One consent for every service of the provider (task 5.3): a sign-in
	// asks for every scope group (Google: mail, calendar, contacts;
	// Microsoft: mail only), and the grant must include the account's own
	std::vector<std::string> every_group;
	for (const auto& group : request.provider.scopes)
	{
		if (group.first != oauth2::cScopeAlways)
			every_group.push_back(group.first);
	}
	request.sign_in_scopes = request.provider.ScopesFor(every_group);
	request.required_scopes.clear();
	for (const std::string& group : groups)
	{
		const auto found = request.provider.scopes.find(group);
		if (found != request.provider.scopes.end())
			request.required_scopes.insert(request.required_scopes.end(), found->second.begin(), found->second.end());
	}
	request.service = groups.empty() ? std::string() : groups.front();
	return true;
}

std::string COAuth2AccountClient::ProviderText() const
{
	if (!mAutomatic)
		return std::string();
	if (mProvider != nullptr)
		return "-> " + (mProvider->name.empty() ? mProvider->id : mProvider->name);
	return "-> none found";
}

std::string COAuth2AccountClient::ClientText(const Settings& settings, const std::string& system_file,
	bool session_only) const
{
	switch (mProviderState)
	{
	case eNoConfiguration:
		return "OAuth2 provider configuration not found (expected at " + oauth2::DisplayPath(system_file) + ").";
	case eProviderUnknown:
		return "The provider \"" + settings.provider + "\" is not in the provider files.";
	case eAutomaticNotFound:
	{
		const std::string host = HostOf(settings.server);
		const std::string domain = DomainOf(settings.user);
		std::string text = "No provider lists ";
		if (!host.empty())
			text += "the server " + host;
		if (!host.empty() && !domain.empty())
			text += " or ";
		if (!domain.empty())
			text += "the domain " + domain;
		if (host.empty() && domain.empty())
			text += "this account";
		return text + ": choose one.";
	}
	case eProviderFound:
		break;
	}

	std::string text;
	switch (mClient)
	{
	case eClientNone:
		return "No client ID: enter one with Client Settings, or in the user provider file.";
	case eClientOwn:
		text = "This account's own client";
		break;
	case eClientUserFile:
	case eClientSystemFile:
		text = "Client from " + oauth2::DisplayPath(mClientFile);
		break;
	}

	switch (mSecret)
	{
	case eSecretNone:
		text += "; no secret (public client).";
		break;
	case eSecretOwn:
		text += session_only ? "; new secret, kept for this session at OK." : "; new secret, stored in the keyring at OK.";
		break;
	case eSecretKeyring:
		text += session_only ? "; secret kept for this session only." : "; secret in the keyring.";
		break;
	case eSecretFile:
		if (mSecretFile == mClientFile)
			text += "; secret in that file.";
		else
			text += "; secret in " + oauth2::DisplayPath(mSecretFile) + ".";
		break;
	}
	return text;
}
