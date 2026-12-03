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

// Moving a client secret from the user provider file to the keyring
// (OAUTH2-PLAN.md, task 3.6), without GUI.  The secret belongs to a client
// of the provider files (provider, client ID), not to one account: every
// account using that client reads it from the keyring afterwards, as the
// keyring comes before the files (section 7).
//
// The steps, each stopping the move when it fails:
// 1. the user file must be as it was read at start (a change made since is
//    not overwritten);
// 2. its text with that provider's client_secret emptied, every other byte
//    kept (oauth2::ClearClientSecret);
// 3. the secret stored in the keyring under
//    "oauth2-client-secret:<provider>:<client ID>", and read back;
// 4. a copy of the file, "<file>.bak-<YYYYMMDD-HHMMSS>", mode 0600;
// 5. the new text written atomically (a new file, flushed, renamed over
//    the old one), mode 0600; a symbolic link is kept, its target changed.
// The system provider file is never changed: it holds no user secrets.

#ifndef __COAUTH2SECRETMOVE__MULBERRY__
#define __COAUTH2SECRETMOVE__MULBERRY__

#include "COAuth2AccountClient.h"

#include <ctime>
#include <functional>
#include <string>

class COAuth2SecretMove
{
public:
	// Whether the account's client secret can be moved: its client is the
	// provider files' one, and the user file holds its secret, and a keyring
	// is in use (the session's memory would lose it at quit).  False with
	// the reason, one sentence.
	static bool CanMove(const oauth2::ProviderConfig& config, const COAuth2AccountClient::Settings& settings,
		const std::string& user_file, bool keyring_in_use, std::string& reason);

	struct Backend
	{
		std::function<bool(const std::string& key, const std::string& value)>	set_secret;
		std::function<bool(const std::string& key, std::string& value)>			get_secret;
		std::function<std::time_t()>											now;	// empty: std::time()
	};

	struct Result
	{
		bool		moved = false;
		bool		stored = false;		// in the keyring, even if the file could not be changed
		std::string	message;			// one or two sentences for the user
		std::string	backup;				// the copy's path, when made
		std::string	new_text;			// moved: the file's text now
	};

	// read_text: the user file's text when the configuration was loaded
	// (COAuth2Providers::UserText())
	static Result Move(const std::string& user_file, const std::string& read_text, const std::string& provider_id,
		const std::string& client_id, const Backend& backend);

	// "<file>.bak-20261203-231643"
	static std::string BackupName(const std::string& file, std::time_t when);
};

#endif
