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

#include "CSecretScan.h"

#include <sodium.h>

#include <algorithm>
#include <cctype>
#include <cstring>

namespace secretscan
{

namespace
{

// Query parameters whose value is a credential
const char* const cCredentialParameters[] = {
	"password", "passwd", "pwd", "pass", "token", "access_token", "auth", "key", "apikey", "api_key", "secret", "sig"
};

bool IsCredentialParameter(const std::string& name)
{
	std::string lower = name;
	for (char& c : lower)
		c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
	for (const char* known : cCredentialParameters)
	{
		if (lower == known)
			return true;
	}
	return false;
}

// Where a URL ends in a written value: white space, quotes, angle brackets,
// a backslash (an escaped quote in a quoted field), parentheses (the lists
// of the preferences)
bool EndsURL(char c)
{
	return std::isspace(static_cast<unsigned char>(c)) || c == '"' || c == '\'' || c == '<' || c == '>' ||
		c == '\\' || c == '(' || c == ')' || c == '\0';
}

// The URLs: "scheme://" with a scheme of letters, digits, '+', '-', '.'
void FindURLShapes(const std::string& text, std::vector<Finding>& findings)
{
	std::size_t from = 0;
	while (true)
	{
		const std::size_t mark = text.find("://", from);
		if (mark == std::string::npos)
			return;
		from = mark + 3;

		// The scheme before it
		std::size_t scheme = mark;
		while (scheme > 0 && (std::isalnum(static_cast<unsigned char>(text[scheme - 1])) ||
				text[scheme - 1] == '+' || text[scheme - 1] == '-' || text[scheme - 1] == '.'))
			--scheme;
		if (scheme == mark || !std::isalpha(static_cast<unsigned char>(text[scheme])))
			continue;

		// The URL's end
		std::size_t end = mark + 3;
		while (end < text.size() && !EndsURL(text[end]))
			++end;

		// The authority: up to '/', '?' or '#'
		const std::size_t authority = mark + 3;
		std::size_t authority_end = authority;
		while (authority_end < end && text[authority_end] != '/' && text[authority_end] != '?' &&
				text[authority_end] != '#')
			++authority_end;
		const std::size_t at = text.rfind('@', authority_end == 0 ? 0 : authority_end - 1);
		const bool has_user = at != std::string::npos && at >= authority && at < authority_end;
		std::string host = has_user ? text.substr(at + 1, authority_end - at - 1) :
			text.substr(authority, authority_end - authority);
		// The port is not part of the host said
		const std::size_t port = host.rfind(':');
		if (port != std::string::npos && host.find(']') == std::string::npos)
			host.erase(port);
		if (has_user)
		{
			const std::size_t colon = text.find(':', authority);
			if (colon != std::string::npos && colon < at && at - colon > 1)
			{
				Finding finding;
				finding.kind = Finding::eURLPassword;
				finding.offset = colon + 1;
				finding.length = at - colon - 1;
				finding.host = host;
				findings.push_back(finding);
			}
		}

		// The query
		const std::size_t query = text.find('?', authority_end);
		if (query != std::string::npos && query < end)
		{
			std::size_t query_end = text.find('#', query);
			if (query_end == std::string::npos || query_end > end)
				query_end = end;
			std::size_t part = query + 1;
			while (part < query_end)
			{
				std::size_t part_end = part;
				while (part_end < query_end && text[part_end] != '&' && text[part_end] != ';')
					++part_end;
				const std::size_t equals = text.find('=', part);
				if (equals != std::string::npos && equals < part_end && part_end - equals > 1 &&
						IsCredentialParameter(text.substr(part, equals - part)))
				{
					Finding finding;
					finding.kind = Finding::eURLParameter;
					finding.offset = equals + 1;
					finding.length = part_end - equals - 1;
					finding.host = host;
					finding.parameter = text.substr(part, equals - part);
					findings.push_back(finding);
				}
				part = part_end + 1;
			}
		}
		from = end;
	}
}

void FindPrivateKeys(const std::string& text, std::vector<Finding>& findings)
{
	static const std::string cBegin = "-----BEGIN ";
	static const std::string cKey = "PRIVATE KEY-----";
	static const std::string cEnd = "-----END ";
	std::size_t from = 0;
	while (true)
	{
		const std::size_t begin = text.find(cBegin, from);
		if (begin == std::string::npos)
			return;
		// "PRIVATE KEY-----" in the same header ("-----BEGIN RSA PRIVATE
		// KEY-----", "-----BEGIN ENCRYPTED PRIVATE KEY-----"...)
		const std::size_t key = text.find(cKey, begin);
		if (key == std::string::npos || key - begin > 40)
		{
			from = begin + cBegin.size();
			continue;
		}
		// To the end of the "-----END ... -----" line, else of the text
		std::size_t end = text.find(cEnd, key);
		if (end != std::string::npos)
		{
			const std::size_t close = text.find("-----", end + cEnd.size());
			end = close == std::string::npos ? text.size() : close + 5;
		}
		else
			end = text.size();
		Finding finding;
		finding.kind = Finding::ePrivateKey;
		finding.offset = begin;
		finding.length = end - begin;
		findings.push_back(finding);
		from = end;
	}
}

} // namespace

const char* KindText(Finding::EKind kind)
{
	switch (kind)
	{
	case Finding::eKnownSecret:		return "a password or key the application knows";
	case Finding::eURLPassword:		return "a password in an address";
	case Finding::eURLParameter:	return "a credential in an address's parameters";
	case Finding::ePrivateKey:		return "a private key";
	}
	return "a secret";
}

Registry& Registry::Get()
{
	static Registry sRegistry;
	return sRegistry;
}

Registry::Registry()
{
	// Idempotent; on failure the key is still random enough for a lookup
	// table (never written anywhere)
	const int ready = ::sodium_init();
	(void) ready;
	::randombytes_buf(mKey, sizeof(mKey));
}

Registry::~Registry()
{
	::sodium_memzero(mKey, sizeof(mKey));
}

Registry::Hash Registry::HashOf(const char* data, std::size_t length) const
{
	Hash hash;
	::crypto_generichash(hash.data(), hash.size(), reinterpret_cast<const unsigned char*>(data), length,
		mKey, sizeof(mKey));
	return hash;
}

void Registry::Add(const std::vector<std::string>& forms)
{
	if (forms.empty() || forms.front().size() < cMinimumLength)
		return;
	std::lock_guard<std::mutex> guard(mLock);
	for (const std::string& form : forms)
	{
		if (form.empty())
			continue;
		const Hash hash = HashOf(form.data(), form.size());
		if (mByFirst[static_cast<unsigned char>(form[0])][form.size()].insert(hash).second)
			++mSize;
	}
}

std::size_t Registry::Size() const
{
	std::lock_guard<std::mutex> guard(mLock);
	return mSize;
}

std::vector<Finding> Registry::Find(const std::string& text) const
{
	std::vector<Finding> findings;
	std::lock_guard<std::mutex> guard(mLock);
	if (mSize == 0)
		return findings;
	for (std::size_t i = 0; i < text.size(); ++i)
	{
		const std::map<std::size_t, std::set<Hash>>& lengths = mByFirst[static_cast<unsigned char>(text[i])];
		if (lengths.empty())
			continue;
		// The longest form first: a form may begin another
		for (std::map<std::size_t, std::set<Hash>>::const_reverse_iterator it = lengths.rbegin(); it != lengths.rend(); ++it)
		{
			if (i + it->first > text.size())
				continue;
			if (it->second.count(HashOf(text.data() + i, it->first)))
			{
				Finding finding;
				finding.kind = Finding::eKnownSecret;
				finding.offset = i;
				finding.length = it->first;
				findings.push_back(finding);
				break;
			}
		}
	}
	return findings;
}

std::vector<Finding> FindShapes(const std::string& text)
{
	std::vector<Finding> findings;
	FindURLShapes(text, findings);
	FindPrivateKeys(text, findings);
	return findings;
}

std::vector<Finding> FindAll(const Registry& registry, const std::string& text)
{
	std::vector<Finding> all = registry.Find(text);
	const std::vector<Finding> shapes = FindShapes(text);
	all.insert(all.end(), shapes.begin(), shapes.end());
	std::sort(all.begin(), all.end(), [](const Finding& a, const Finding& b)
		{ return a.offset != b.offset ? a.offset < b.offset : a.length > b.length; });

	// Overlapping findings merged
	std::vector<Finding> merged;
	for (const Finding& finding : all)
	{
		if (!merged.empty() && finding.offset < merged.back().offset + merged.back().length)
		{
			Finding& last = merged.back();
			const std::size_t end = std::max(last.offset + last.length, finding.offset + finding.length);
			last.length = end - last.offset;
			if (finding.kind == Finding::eKnownSecret)
				last.kind = Finding::eKnownSecret;
			if (last.host.empty())
				last.host = finding.host;
			continue;
		}
		merged.push_back(finding);
	}
	return merged;
}

std::string Remove(const std::string& text, const std::vector<Finding>& findings)
{
	std::string result;
	std::size_t from = 0;
	for (const Finding& finding : findings)
	{
		if (finding.offset < from || finding.offset + finding.length > text.size())
			continue;
		result.append(text, from, finding.offset - from);
		from = finding.offset + finding.length;
	}
	result.append(text, from, std::string::npos);
	return result;
}

namespace
{

std::string PercentDecoded(const std::string& text)
{
	std::string result;
	for (std::size_t i = 0; i < text.size(); ++i)
	{
		if (text[i] == '%' && i + 2 < text.size() && std::isxdigit(static_cast<unsigned char>(text[i + 1])) &&
				std::isxdigit(static_cast<unsigned char>(text[i + 2])))
		{
			result += static_cast<char>(std::stoi(text.substr(i + 1, 2), nullptr, 16));
			i += 2;
		}
		else
			result += text[i];
	}
	return result;
}

} // namespace

bool SplitUserInfo(std::string& url, std::string& user, std::string& password)
{
	user.clear();
	password.clear();
	const std::size_t mark = url.find("://");
	const std::size_t authority = mark == std::string::npos ? 0 : mark + 3;
	std::size_t authority_end = url.find_first_of("/?#", authority);
	if (authority_end == std::string::npos)
		authority_end = url.size();
	const std::size_t at = url.rfind('@', authority_end == 0 ? 0 : authority_end - 1);
	if (at == std::string::npos || at < authority || at >= authority_end)
		return false;
	const std::string info = url.substr(authority, at - authority);
	const std::size_t colon = info.find(':');
	user = PercentDecoded(info.substr(0, colon));
	if (colon != std::string::npos)
	{
		std::string raw = info.substr(colon + 1);
		password = PercentDecoded(raw);
		Wipe(raw);
	}
	std::string clean = url.substr(0, authority) + url.substr(at + 1);
	Wipe(url);
	url.swap(clean);
	return true;
}

std::vector<std::string> CredentialParameters(const std::string& url)
{
	std::vector<std::string> names;
	for (const Finding& finding : FindShapes(url))
	{
		if (finding.kind == Finding::eURLParameter)
			names.push_back(finding.parameter);
	}
	return names;
}

void Wipe(std::string& text)
{
	if (!text.empty())
		::sodium_memzero(&text[0], text.size());
	text.clear();
}

} // namespace secretscan
