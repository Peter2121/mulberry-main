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

#include "COAuth2ClientSecrets.h"

#include "CSecretStore.h"

#include <map>

namespace
{

// Why the account's secret has no key
std::string NoKeyReason(const oauth2::ProviderConfig& config, const COAuth2AccountClient::Settings& settings)
{
	const COAuth2AccountClient client = COAuth2AccountClient::Describe(config, settings);
	switch (client.mProviderState)
	{
	case COAuth2AccountClient::eNoConfiguration:
		return "there is no OAuth2 provider configuration";
	case COAuth2AccountClient::eProviderUnknown:
		return "the provider \"" + settings.provider + "\" is not in the provider files";
	case COAuth2AccountClient::eAutomaticNotFound:
		return "no provider is found for its server or e-mail domain: choose one";
	case COAuth2AccountClient::eProviderFound:
		break;
	}
	return "it has no client ID";
}

} // namespace

std::string COAuth2ClientSecrets::KeyOf(const oauth2::ProviderConfig& config,
	const COAuth2AccountClient::Settings& settings)
{
	if (!config.SystemFileFound())
		return std::string();
	const oauth2::Provider* provider = COAuth2AccountClient::Resolve(config, settings.provider,
		settings.server, settings.user);
	if (provider == nullptr)
		return std::string();
	const std::string client_id = settings.client_id.empty() ? provider->client_id : settings.client_id;
	if (client_id.empty())
		return std::string();
	return secretkeys::ClientSecret(provider->id, client_id);
}

std::set<std::string> COAuth2ClientSecrets::KeysInUse(const oauth2::ProviderConfig& config,
	const std::vector<Account>& accounts)
{
	std::set<std::string> keys;
	for (const Account& account : accounts)
	{
		const std::string key = KeyOf(config, account.settings);
		if (!key.empty())
			keys.insert(key);
	}
	return keys;
}

COAuth2ClientSecrets::Plan COAuth2ClientSecrets::Decide(const oauth2::ProviderConfig& config,
	const std::set<std::string>& before, const std::vector<Account>& after)
{
	Plan plan;

	// The secrets typed, by key; a key with two different secrets is refused
	std::map<std::string, Store> typed;
	std::set<std::string> conflicts;
	for (size_t i = 0; i < after.size(); ++i)
	{
		const Account& account = after[i];
		if (account.typed_secret.empty())
			continue;
		const std::string key = KeyOf(config, account.settings);
		if (key.empty())
		{
			plan.refused.push_back(account.name + ": the client secret was not stored: " +
				NoKeyReason(config, account.settings) + ".");
			continue;
		}
		Store& entry = typed[key];
		if (entry.accounts.empty())
		{
			entry.key = key;
			entry.secret = account.typed_secret;
		}
		else if (entry.secret != account.typed_secret)
			conflicts.insert(key);
		entry.accounts.push_back(i);
	}
	for (std::map<std::string, Store>::iterator it = typed.begin(); it != typed.end(); ++it)
	{
		if (conflicts.count(it->first) == 0)
		{
			plan.store.push_back(it->second);
			continue;
		}
		std::string names;
		for (size_t index : it->second.accounts)
			names += (names.empty() ? "" : ", ") + after[index].name;
		const COAuth2AccountClient::Settings& settings = after[it->second.accounts.front()].settings;
		const oauth2::Provider* provider = COAuth2AccountClient::Resolve(config, settings.provider,
			settings.server, settings.user);
		const std::string client_id = settings.client_id.empty() && provider != nullptr ?
			provider->client_id : settings.client_id;
		plan.refused.push_back(names + ": different client secrets for the client " + client_id +
			(provider != nullptr ? " of " + (provider->name.empty() ? provider->id : provider->name) : std::string()) +
			": none was stored.");
	}

	// Removed: used before, not after, and not a provider file's client
	std::set<std::string> kept = KeysInUse(config, after);
	for (const oauth2::Provider& provider : config.Providers())
	{
		if (!provider.client_id.empty())
			kept.insert(secretkeys::ClientSecret(provider.id, provider.client_id));
	}
	for (const std::string& key : before)
	{
		if (kept.count(key) == 0)
			plan.remove.push_back(key);
	}
	return plan;
}
