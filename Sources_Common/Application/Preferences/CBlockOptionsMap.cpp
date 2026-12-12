/*
    Copyright (c) 2007-2009 Cyrus Daboo. All rights reserved.
    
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


// Source for CBlockOptionsMap class

#include "CBlockOptionsMap.h"

#include <cstring>
#include <string>

#include "CMulberryApp.h"
#if __dest_os == __mac_os || __dest_os == __mac_os_x
#include "CMulberryCommon.h"
#endif

// __________________________________________________________________________________________________
// C L A S S __ C D E F A U L T O P T I O N S M A P
// __________________________________________________________________________________________________

// C O N S T R U C T I O N / D E S T R U C T I O N  M E T H O D S

// Copy from raw list
CBlockOptionsMap::CBlockOptionsMap()
{
}

// Default destructor
CBlockOptionsMap::~CBlockOptionsMap(void)
{
}

// O T H E R  M E T H O D S ____________________________________________________________________________

// Look for values under a key
bool CBlockOptionsMap::EnumValue(int num, cdstring& key)
{
	size_t len_comp = ::strlen(mSection);

	for(cdstrmap::const_iterator iter = mMap.begin(); iter != mMap.end(); iter++)
	{
		// Partial compare
		if ((::strncmp((*iter).first, mSection, len_comp) == 0) &&
			((*iter).first[len_comp] == mSeparator[(cdstring::size_type)0]) &&
			(::strchr(((const char*) (*iter).first) + len_comp + 1, mSeparator[(cdstring::size_type)0]) == NULL) &&
			(num-- < 1))
		{
			cdstring full_key = (*iter).first;
			key = &full_key[len_comp + 1];
			return true;
		}
	}

	return false;
}

// Look for keys under a key
bool CBlockOptionsMap::EnumKey(int num, cdstring& key)
{
	size_t len_comp = ::strlen(mSection);

	cdstring last_key;
	for(cdstrmap::const_iterator iter = mMap.begin(); iter != mMap.end(); iter++)
	{
		// Partial compare
		cdstring match = (*iter).first;
		if ((::strncmp(match, mSection, len_comp) == 0) &&
			(match[len_comp] == mSeparator[(cdstring::size_type)0]) &&
			(::strchr(((const char*) match) + len_comp + 1, mSeparator[(cdstring::size_type)0]) != NULL))
		{
			// Extract key
			cdstring test_key = &match[len_comp + 1];
			*::strchr(test_key.c_str_mod(), mSeparator[(cdstring::size_type)0]) = 0;

			// Compare with last one
			if ((last_key != test_key) && (num-- < 1))
			{
				key = test_key;
				return true;
			}
			last_key = test_key;
		}
	}

	return false;
}

// Look for keys under a key
bool CBlockOptionsMap::EnumKeys(cdstrvect& found)
{
	size_t len_comp = ::strlen(mSection);

	for(cdstrmap::const_iterator iter = mMap.begin(); iter != mMap.end(); iter++)
	{
		// Partial compare
		cdstring match = (*iter).first;
		if (!::strncmp(match, mSection, len_comp) &&
			(match[len_comp] == mSeparator[(cdstring::size_type)0]))
		{
			// Add to found list
			found.push_back(&match.c_str()[len_comp + 1]);
		}
	}

	return found.size();
}

// Remove whole section
void CBlockOptionsMap::ClearSection(void)
{
	// Do nothing as file is always rewritten from scratch
}

// Write key/value
namespace
{

// The account whose entry holds offset, in an account list: the name that
// begins its entry, '("name" ...'
cdstring AccountBefore(const std::string& value, std::size_t offset)
{
	std::size_t at = offset;
	while (at > 0)
	{
		const std::size_t open = value.rfind("(\"", at - 1);
		if (open == std::string::npos)
			break;
		const std::size_t close = value.find('"', open + 2);
		if (close != std::string::npos && close < offset)
			return cdstring(value.substr(open + 2, close - open - 2).c_str());
		at = open;
	}
	return cdstring();
}

} // namespace

void CBlockOptionsMap::StartSecretCheck()
{
	mSecretCheck = true;
	mSecretFindings.clear();
}

void CBlockOptionsMap::StopSecretCheck()
{
	mSecretCheck = false;
}

void CBlockOptionsMap::RemoveSecrets(bool shapes)
{
	std::vector<SecretFinding> kept;
	for (SecretFinding& found : mSecretFindings)
	{
		cdstrmap::iterator entry = mMap.find(found.key);
		if (entry == mMap.end())
			continue;
		std::vector<secretscan::Finding> remove;
		std::vector<secretscan::Finding> keep;
		for (const secretscan::Finding& finding : found.findings)
			(shapes || !finding.IsShape() ? remove : keep).push_back(finding);
		std::string text((*entry).second.c_str(), (*entry).second.length());
		const std::string cleaned = secretscan::Remove(text, remove);
		secretscan::Wipe(text);
		if ((*entry).second.length())
			::memset((*entry).second.c_str_mod(), 0, (*entry).second.length());
		(*entry).second = cdstring(cleaned.c_str(), cleaned.length());
		if (!keep.empty())
		{
			// The offsets of what is kept, after what was removed before it
			for (secretscan::Finding& finding : keep)
			{
				std::size_t shift = 0;
				for (const secretscan::Finding& removed : remove)
					if (removed.offset < finding.offset)
						shift += removed.length;
				finding.offset -= shift;
			}
			SecretFinding rest = found;
			rest.findings = keep;
			kept.push_back(rest);
		}
	}
	mSecretFindings.swap(kept);
}

bool CBlockOptionsMap::WriteKeyValue(const cdstring& key, const cdstring& value)
{
	// Catenate section and key
	cdstring full_key = mSection;
	if (!full_key.empty())
		full_key += mSeparator;
	full_key += key;

	// Secrets in it (task 2.9c): found now, decided before the map is written
	if (mSecretCheck && value.length())
	{
		const std::string text(value.c_str(), value.length());
		SecretFinding found;
		found.findings = secretscan::FindAll(secretscan::Registry::Get(), text);
		// A key written again replaces its earlier findings
		for (std::vector<SecretFinding>::iterator it = mSecretFindings.begin(); it != mSecretFindings.end(); ++it)
			if ((*it).key == full_key)
			{
				mSecretFindings.erase(it);
				break;
			}
		if (!found.findings.empty())
		{
			found.key = full_key;
			if (::strstr(full_key.c_str(), "Account") != NULL)
				found.account = AccountBefore(text, found.findings.front().offset);
			mSecretFindings.push_back(found);
		}
	}

	// Insert
	std::pair<cdstrmap::iterator, bool> result = mMap.insert(cdstrmap::value_type(full_key, value));

	// Does it exist already
	if (!result.second)
		// Replace existing
		(*result.first).second = value;

	return true;
}

// Read value from key
bool CBlockOptionsMap::ReadKeyValue(const cdstring& key, cdstring& value)
{
	// Catenate section and key
	cdstring full_key = mSection;
	if (!full_key.empty())
		full_key += mSeparator;
	full_key += key;

	// Find key
	cdstrmap::iterator found = mMap.find(full_key);

	// Return result if found
	if (found == mMap.end())
		return false;
	else
	{
		value = (*found).second;
		return true;
	}
}

// Remove key/value
bool CBlockOptionsMap::RemoveKeyValue(const cdstring& key)
{
	// Catenate section and key
	cdstring full_key = mSection;
	if (!full_key.empty())
		full_key += mSeparator;
	full_key += key;

	// erase element
	return mMap.erase(full_key);
}
