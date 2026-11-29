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

// Secret stores (OAUTH2-PLAN.md, task 2.3), without Mulberry dependencies:
// passwords, OAuth2 refresh tokens and client secrets, each under a text
// key.  The stores: the application keyring (CKeyringStore, CKeyringFile.h),
// the session-only memory store below, and the system keyring (task 2.4).
// CPasswordManager gives them to the rest of Mulberry.

#ifndef __CSECRETSTORE__MULBERRY__
#define __CSECRETSTORE__MULBERRY__

#include <map>
#include <string>

class CSecretStore
{
public:
	virtual ~CSecretStore() {}

	// False when not found, or the store is not usable (not open, locked)
	virtual bool Get(const std::string& key, std::string& value) const = 0;

	// False when the store is not usable, the entry is not valid
	// (IsValidSecret), or it could not be saved
	virtual bool Set(const std::string& key, const std::string& value) = 0;

	// True when removed or not there; false when the store is not usable or
	// the change could not be saved
	virtual bool Remove(const std::string& key) = 0;

	// The same rules in every store (the keyring file holds one key or value
	// per line): key and value not empty, no line break (CR or LF)
	static bool IsValidSecret(const std::string& key, const std::string& value);

	// Overwrites with zeros, then empties
	static void Wipe(std::string& text);
};

// Secrets kept in memory for the session only, never on disk: used when the
// user declines both keyrings (task 2.5).  Wiped when destroyed.
class CMemorySecretStore : public CSecretStore
{
public:
	virtual ~CMemorySecretStore();

	virtual bool Get(const std::string& key, std::string& value) const;
	virtual bool Set(const std::string& key, const std::string& value);
	virtual bool Remove(const std::string& key);

	size_t Size() const
	{
		return mEntries.size();
	}

private:
	std::map<std::string, std::string> mEntries;
};

// The keys of OAuth2 secrets.  They begin with "oauth2:" and
// "oauth2-client-secret:", which no account URL does (those begin with a
// protocol: "imaps:", "smtp:", "https://"...), so they never clash with
// passwords.  Empty (refused by every store) when a part is empty or holds a
// line break.
namespace secretkeys
{

// "oauth2:<provider>:<user>": the refresh token of one user of one
// provider, shared by all the user's accounts (IMAP, SMTP, CalDAV...).  The
// user (an e-mail address) is lowercased (ASCII): providers ignore its case.
std::string RefreshToken(const std::string& provider, const std::string& user);

// "oauth2-client-secret:<provider>:<client ID>": the secret of one client,
// shared by all the accounts using it (OAUTH2-PLAN.md, section 7)
std::string ClientSecret(const std::string& provider, const std::string& client_id);

// "store-marker:": no secret; an item of the system keyring recording that
// this application keeps its secrets there (task 2.5), so the choice is
// found again when the record file is lost
extern const char* const StoreMarker;

} // namespace secretkeys

#endif
