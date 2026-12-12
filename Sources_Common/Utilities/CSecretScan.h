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

// Secrets found in text about to be written (OAUTH2-PLAN.md, tasks 2.9a and
// 2.9b).  No GUI, no cdstring: std::string and libsodium only.
//
// The registry holds the secrets the application has seen (passwords, client
// secrets, tokens), each in every form it can be written in (given by the
// caller: raw, escaped, percent-encoded...), without their text: for each
// form its first byte, its length and a keyed BLAKE2b hash (a random key per
// run).  A text is searched only at the positions holding the first byte of
// a registered form, and there only the lengths registered for that byte are
// hashed.
//
// The shapes are credentials recognised without having been seen: the
// password of "scheme://user:password@host", the values of credential-named
// query parameters, private key blocks.
//
// A finding gives where (offset, length) and what kind, never the text; for
// a URL, its host (not secret) to say where it was.

#ifndef __CSECRETSCAN__MULBERRY__
#define __CSECRETSCAN__MULBERRY__

#include <array>
#include <cstddef>
#include <map>
#include <mutex>
#include <set>
#include <string>
#include <vector>

namespace secretscan
{

struct Finding
{
	enum EKind
	{
		eKnownSecret,		// a secret of the registry
		eURLPassword,		// the password of scheme://user:password@host
		eURLParameter,		// the value of a credential-named query parameter
		ePrivateKey			// a "-----BEGIN ... PRIVATE KEY-----" block
	};

	EKind			kind = eKnownSecret;
	std::size_t		offset = 0;
	std::size_t		length = 0;
	std::string		host;		// URL shapes: the URL's host, when there is one
	std::string		parameter;	// eURLParameter: the parameter's name

	// A shape can be kept by the user (a false alarm: a public API key...);
	// a known secret cannot
	bool IsShape() const
		{ return kind != eKnownSecret; }
};

// "a password the application knows", "a password in an address"...
const char* KindText(Finding::EKind kind);

// Secrets shorter than this are not registered: a short password would
// match ordinary fields
const std::size_t cMinimumLength = 6;

class Registry
{
public:
	// The application's registry
	static Registry& Get();

	Registry();
	~Registry();
	Registry(const Registry&) = delete;
	Registry& operator=(const Registry&) = delete;

	// One secret, in each of the forms it can be written in (the first is
	// the raw secret: under cMinimumLength, nothing is registered).  The
	// caller wipes its copies.
	void Add(const std::vector<std::string>& forms);

	// Registered forms (for the tests)
	std::size_t Size() const;

	// The registered secrets in text
	std::vector<Finding> Find(const std::string& text) const;

private:
	typedef std::array<unsigned char, 16> Hash;

	mutable std::mutex								mLock;
	unsigned char									mKey[32];
	std::array<std::map<std::size_t, std::set<Hash>>, 256>	mByFirst;	// first byte → length → hashes
	std::size_t										mSize = 0;

	Hash HashOf(const char* data, std::size_t length) const;
};

// The credential shapes in text
std::vector<Finding> FindShapes(const std::string& text);

// Both, sorted by offset, overlapping findings merged (the known secret's
// kind wins: it cannot be kept)
std::vector<Finding> FindAll(const Registry& registry, const std::string& text);

// text with the findings' parts removed
std::string Remove(const std::string& text, const std::vector<Finding>& findings);

// Task 2.9d: the credentials of an address taken out of it.  The user
// information of "scheme://user:password@host/..." (or "user:password@host"
// in a server field without a scheme): true when there was one; url then
// has none, user and password are percent-decoded (password empty for
// "user@host").  The rest of the address is unchanged.
bool SplitUserInfo(std::string& url, std::string& user, std::string& password);

// The names of the address's credential-named query parameters (a warning:
// the server needs them, they are not removed)
std::vector<std::string> CredentialParameters(const std::string& url);

// Wipes a string's characters (libsodium), then empties it
void Wipe(std::string& text);

} // namespace secretscan

#endif
