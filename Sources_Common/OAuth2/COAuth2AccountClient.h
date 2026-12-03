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

// The OAuth2 client of an account (OAUTH2-PLAN.md, task 3.2b): which
// provider "Automatic" chooses, and where the client ID and its secret come
// from.  No GUI and no cdstring: the preferences panel shows the texts, and
// task 3.2c uses the same resolution to store a typed secret.
//
// The rules (section 7):
// - the provider: the one chosen, or with "automatic" the provider listing
//   the account's server, then the one listing the domain of its user;
// - the client ID: the account's own, else the provider files' (the user
//   file over the system file);
// - the secret belongs to a (provider, client ID): the account's own when
//   one was typed (stored in the keyring at the dialog's OK), else the
//   keyring's, else the provider files' when the
//   files' client is the one in use, else none (a public client).

#ifndef __COAUTH2ACCOUNTCLIENT__MULBERRY__
#define __COAUTH2ACCOUNTCLIENT__MULBERRY__

#include "COAuth2Manager.h"

#include "oauth2/ProviderConfig.h"

#include <functional>
#include <string>
#include <utility>
#include <vector>

class COAuth2AccountClient
{
public:
	// What the account's preferences say
	struct Settings
	{
		std::string provider;		// a provider ID, or "automatic"
		std::string client_id;		// empty: the provider files'
		std::string tenant;			// empty: the provider files'
		bool own_secret = false;	// a client secret was typed for the account
		std::string server;			// the account's server: "host" or "host:port"
		std::string user;			// the account's user (an e-mail address)
	};

	enum EProvider
	{
		eProviderFound,
		eNoConfiguration,			// no system provider file
		eProviderUnknown,			// chosen, but not in the provider files
		eAutomaticNotFound			// no provider lists the server or the domain
	};

	enum EClient
	{
		eClientNone,				// no client ID anywhere
		eClientOwn,					// the account's own
		eClientUserFile,
		eClientSystemFile
	};

	enum ESecret
	{
		eSecretNone,				// a public client
		eSecretOwn,					// typed for the account, stored at OK (task 3.2c)
		eSecretKeyring,				// stored for (provider, client ID)
		eSecretFile
	};

	// Whether the keyring has a secret for (provider ID, client ID); empty:
	// no lookup (until tasks 3.2c and 3.6)
	typedef std::function<bool(const std::string&, const std::string&)> KeyringLookup;

	static const char* const cAutomatic;	// "automatic"

	// The provider of the settings, or NULL
	static const oauth2::Provider* Resolve(const oauth2::ProviderConfig& config, const std::string& provider,
		const std::string& server, const std::string& user);

	// The server name alone: no scheme, port, path or IPv6 brackets
	static std::string HostOf(const std::string& server);

	// The provider popup's choices: (ID, title), "Automatic" first, then the
	// providers of the files in their order, then the chosen ID when the
	// files lack it ("<id> (not in the provider files)")
	static std::vector<std::pair<std::string, std::string>> Choices(const oauth2::ProviderConfig& config,
		const std::string& chosen);

	static COAuth2AccountClient Describe(const oauth2::ProviderConfig& config, const Settings& settings,
		const KeyringLookup& keyring = KeyringLookup());

	// The keyring's secret for (provider ID, client ID); false: none
	typedef std::function<bool(const std::string&, const std::string&, std::string&)> SecretLookup;

	// What the token manager needs for the account (task 3.3): the provider
	// with the account's client ID and tenant applied, the client secret
	// (the one typed for the account and not yet stored, else the
	// keyring's, else the provider files' for their own client), and the
	// scopes of the groups (the account's service).  False, with
	// ClientText()'s message, when the provider or the client ID is not
	// found.
	static bool MakeRequest(const oauth2::ProviderConfig& config, const Settings& settings,
		const std::string& typed_secret, const SecretLookup& keyring, const std::vector<std::string>& groups,
		COAuth2Manager::Request& request, std::string& error);

	EProvider			mProviderState = eNoConfiguration;
	const oauth2::Provider* mProvider = nullptr;	// in the configuration, when found
	bool				mAutomatic = false;
	std::string			mClientID;			// in effect
	EClient				mClient = eClientNone;
	std::string			mClientFile;		// eClientUserFile, eClientSystemFile
	ESecret				mSecret = eSecretNone;
	std::string			mSecretFile;		// eSecretFile

	// Short, beside the provider popup: "-> Google", "-> none found"; empty
	// when a provider is chosen and found
	std::string ProviderText() const;

	// The client and its secret, a sentence or two ("Client from
	// ~/.config/...; secret in that file."); system_file is the file
	// expected when there is none (eNoConfiguration); session_only: the
	// secrets are kept in memory, not in a keyring
	std::string ClientText(const Settings& settings, const std::string& system_file,
		bool session_only = false) const;
};

#endif
