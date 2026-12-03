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

// The accounts' own OAuth2 client secrets in the keyring (OAUTH2-PLAN.md,
// task 3.2c): what to store and what to remove when the preferences
// dialog's OK applies the changes.  A pure decision, without GUI or
// keyring; the application carries it out (CMulberryAppOAuth2.cpp).
//
// - A secret belongs to a client: it is stored under
//   "oauth2-client-secret:<provider>:<client ID>", one entry shared by every
//   account using that client.  The provider is resolved as the panel shows
//   it ("Automatic": the server, then the user's domain); a secret whose
//   provider or client ID cannot be found is refused, never stored under a
//   wrong key.  Two accounts typing different secrets for one client: both
//   are refused.
// - An entry is removed when the accounts used it before the dialog and no
//   longer use it after it, and no provider file's client uses it.  Only
//   these transitions: an entry this preferences file never used (another
//   preferences file sharing the keyring) is left alone.

#ifndef __COAUTH2CLIENTSECRETS__MULBERRY__
#define __COAUTH2CLIENTSECRETS__MULBERRY__

#include "COAuth2AccountClient.h"

#include <set>
#include <string>
#include <vector>

class COAuth2ClientSecrets
{
public:
	// One OAuth2 account of the preferences
	struct Account
	{
		std::string						name;			// for the messages
		COAuth2AccountClient::Settings	settings;		// own_secret is not used
		std::string						typed_secret;	// typed in the dialog; empty: none
	};

	struct Store
	{
		std::string			key;
		std::string			secret;
		std::vector<size_t>	accounts;	// indexes of the accounts whose secret it is
	};

	struct Plan
	{
		std::vector<Store>			store;
		std::vector<std::string>	remove;		// keys
		std::vector<std::string>	refused;	// one message per refused secret
	};

	// The key of the account's client: empty when its provider or client ID
	// is not found
	static std::string KeyOf(const oauth2::ProviderConfig& config, const COAuth2AccountClient::Settings& settings);

	// The keys used by the accounts
	static std::set<std::string> KeysInUse(const oauth2::ProviderConfig& config, const std::vector<Account>& accounts);

	// before: KeysInUse() of the accounts when the dialog opened; after:
	// the accounts when OK applied it
	static Plan Decide(const oauth2::ProviderConfig& config, const std::set<std::string>& before,
		const std::vector<Account>& after);
};

#endif
