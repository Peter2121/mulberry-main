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

#include "CSecretStore.h"

#include <sodium.h>

namespace
{

bool HasLineBreak(const std::string& text)
{
	return text.find_first_of("\r\n") != std::string::npos;
}

std::string LowerAscii(std::string text)
{
	for (char& c : text)
		if (c >= 'A' && c <= 'Z')
			c = (char) (c - 'A' + 'a');
	return text;
}

std::string MakeKey(const char* prefix, const std::string& first, const std::string& second)
{
	if (first.empty() || second.empty() || HasLineBreak(first) || HasLineBreak(second))
		return std::string();
	return prefix + first + ":" + second;
}

} // namespace

bool CSecretStore::IsValidSecret(const std::string& key, const std::string& value)
{
	return !key.empty() && !value.empty() && !HasLineBreak(key) && !HasLineBreak(value);
}

void CSecretStore::Wipe(std::string& text)
{
	if (!text.empty())
		sodium_memzero(&text[0], text.size());
	text.clear();
}

CMemorySecretStore::~CMemorySecretStore()
{
	for (std::map<std::string, std::string>::iterator it = mEntries.begin(); it != mEntries.end(); ++it)
		Wipe(it->second);
}

bool CMemorySecretStore::Get(const std::string& key, std::string& value) const
{
	std::map<std::string, std::string>::const_iterator found = mEntries.find(key);
	if (found == mEntries.end())
		return false;
	value = found->second;
	return true;
}

bool CMemorySecretStore::Set(const std::string& key, const std::string& value)
{
	if (!IsValidSecret(key, value))
		return false;
	std::string& stored = mEntries[key];
	Wipe(stored);
	stored = value;
	return true;
}

bool CMemorySecretStore::Remove(const std::string& key)
{
	std::map<std::string, std::string>::iterator found = mEntries.find(key);
	if (found != mEntries.end())
	{
		Wipe(found->second);
		mEntries.erase(found);
	}
	return true;
}

namespace secretkeys
{

std::string RefreshToken(const std::string& provider, const std::string& user)
{
	return MakeKey("oauth2:", provider, LowerAscii(user));
}

std::string ClientSecret(const std::string& provider, const std::string& client_id)
{
	return MakeKey("oauth2-client-secret:", provider, client_id);
}

const char* const StoreMarker = "store-marker:";

} // namespace secretkeys
