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

// CKeyringFile.cpp: the format moved from CPasswordManagerKeyring.cpp
// (2026), with the decryption failures reported instead of read as an empty
// keyring

#include "CKeyringFile.h"

#include <sodium.h>

// Version 1 (MD5 + RC4): read for the conversion only
#include <openssl/md5.h>
#include <openssl/rc4.h>

#ifdef _WIN32
#include <winsock.h>
#else
#include <arpa/inet.h>
#include <sys/stat.h>
#endif

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iterator>
#include <sstream>
#include <vector>

namespace
{

const char* const cHeaderV2 = "MULBERRY-KEYRING-V2\n";
const size_t cHeaderV2Length = 20;

// Limits of the key derivation parameters read from a file: a damaged file
// must not ask for absurd amounts of memory or time.  Mulberry writes
// crypto_pwhash_OPSLIMIT_MODERATE and crypto_pwhash_MEMLIMIT_MODERATE.
const unsigned long long cMaxOpsLimit = 16;
const size_t cMaxMemLimit = 1024UL * 1024UL * 1024UL;	// 1 GiB

void WipeBuffer(std::vector<unsigned char>& buffer)
{
	if (!buffer.empty())
		sodium_memzero(buffer.data(), buffer.size());
	buffer.clear();
}

// Lines key, value, key, value...; pairs with an empty part are skipped (as
// before)
void ParsePlaintext(const std::string& plaintext, CKeyringFile::Entries& entries)
{
	std::istringstream in(plaintext);
	std::string key;
	std::string value;
	while (std::getline(in, key) && std::getline(in, value))
	{
		if (!key.empty() && !value.empty())
			entries[key] = value;
		CKeyringFile::Wipe(value);
	}
	CKeyringFile::Wipe(key);
}

// Standard base64 with padding; spaces and line breaks are ignored
bool DecodeBase64(const std::string& text, std::vector<unsigned char>& data)
{
	data.assign(text.size() * 3 / 4 + 3, 0);
	size_t length = 0;
	const char* end = nullptr;
	if (sodium_base642bin(data.data(), data.size(), text.c_str(), text.size(), " \r\n", &length, &end,
			sodium_base64_VARIANT_ORIGINAL) != 0 || end != text.c_str() + text.size())
	{
		WipeBuffer(data);
		return false;
	}
	data.resize(length);
	return true;
}

std::string EncodeBase64(const unsigned char* data, size_t length)
{
	std::vector<char> text(sodium_base64_ENCODED_LEN(length, sodium_base64_VARIANT_ORIGINAL));
	sodium_bin2base64(text.data(), text.size(), data, length, sodium_base64_VARIANT_ORIGINAL);
	return std::string(text.data());
}

CKeyringFile::EReadResult ReadV2(const std::string& body, const std::string& passphrase,
	CKeyringFile::Entries& entries)
{
	std::vector<unsigned char> blob;
	if (!DecodeBase64(body, blob))
		return CKeyringFile::eUnreadable;

	// Salt, opslimit, memlimit, nonce, then at least the MAC
	const size_t header = crypto_pwhash_SALTBYTES + 4 + 4 + crypto_secretbox_NONCEBYTES;
	if (blob.size() < header + crypto_secretbox_MACBYTES)
		return CKeyringFile::eUnreadable;

	const unsigned char* p = blob.data();
	const unsigned char* salt = p;
	p += crypto_pwhash_SALTBYTES;
	uint32_t opslimit_n;
	uint32_t memlimit_n;
	::memcpy(&opslimit_n, p, 4);
	p += 4;
	::memcpy(&memlimit_n, p, 4);
	p += 4;
	const unsigned long long opslimit = ntohl(opslimit_n);
	const size_t memlimit = (size_t) ntohl(memlimit_n) * 1024;
	const unsigned char* nonce = p;
	p += crypto_secretbox_NONCEBYTES;
	if (opslimit < crypto_pwhash_OPSLIMIT_MIN || opslimit > cMaxOpsLimit ||
		memlimit < crypto_pwhash_MEMLIMIT_MIN || memlimit > cMaxMemLimit)
		return CKeyringFile::eUnreadable;

	unsigned char key[crypto_secretbox_KEYBYTES];
	if (crypto_pwhash(key, sizeof key, passphrase.c_str(), passphrase.length(), salt, opslimit, memlimit,
			crypto_pwhash_ALG_ARGON2ID13) != 0)
	{
		sodium_memzero(key, sizeof key);
		return CKeyringFile::eUnreadable;
	}

	const size_t ciphertext_length = blob.size() - header;
	std::vector<unsigned char> plaintext(ciphertext_length - crypto_secretbox_MACBYTES + 1, 0);
	const bool opened = crypto_secretbox_open_easy(plaintext.data(), p, ciphertext_length, nonce, key) == 0;
	sodium_memzero(key, sizeof key);
	if (!opened)
	{
		// Wrong passphrase, or the file was changed
		WipeBuffer(plaintext);
		return CKeyringFile::eUnreadable;
	}

	std::string text(reinterpret_cast<const char*>(plaintext.data()), plaintext.size() - 1);
	WipeBuffer(plaintext);
	ParsePlaintext(text, entries);
	CKeyringFile::Wipe(text);
	return CKeyringFile::eRead;
}

// Version 1 has no integrity check: a wrong passphrase gives random bytes.
// Text written by Mulberry has only line feeds and printable characters
// (UTF-8 included), which random bytes almost never are.
bool IsPlausibleV1Text(const std::vector<unsigned char>& text)
{
	for (unsigned char c : text)
		if (c != '\n' && (c < 0x20 || c == 0x7f))
			return false;
	return true;
}

CKeyringFile::EReadResult ReadV1(const std::string& content, const std::string& passphrase,
	CKeyringFile::Entries& entries)
{
	std::vector<unsigned char> encrypted;
	if (!DecodeBase64(content, encrypted) || encrypted.empty())
		return CKeyringFile::eUnreadable;

	unsigned char digest[MD5_DIGEST_LENGTH];
	RC4_KEY rc4key;
	std::vector<unsigned char> decrypted(encrypted.size(), 0);
	MD5(reinterpret_cast<const unsigned char*>(passphrase.c_str()), passphrase.length(), digest);
	RC4_set_key(&rc4key, MD5_DIGEST_LENGTH, digest);
	RC4(&rc4key, encrypted.size(), encrypted.data(), decrypted.data());
	sodium_memzero(digest, sizeof digest);
	sodium_memzero(&rc4key, sizeof rc4key);

	if (!IsPlausibleV1Text(decrypted))
	{
		WipeBuffer(decrypted);
		return CKeyringFile::eUnreadable;
	}
	std::string text(reinterpret_cast<const char*>(decrypted.data()), decrypted.size());
	WipeBuffer(decrypted);
	ParsePlaintext(text, entries);
	CKeyringFile::Wipe(text);
	return CKeyringFile::eRead;
}

} // namespace

bool CKeyringFile::Exists() const
{
	std::ifstream in(mPath.c_str());
	return in.is_open();
}

void CKeyringFile::Wipe(std::string& text)
{
	if (!text.empty())
		sodium_memzero(&text[0], text.size());
	text.clear();
}

void CKeyringFile::Wipe(Entries& entries)
{
	for (Entries::iterator it = entries.begin(); it != entries.end(); ++it)
		Wipe(it->second);
	entries.clear();
}

bool CKeyringFile::IsValidEntry(const std::string& key, const std::string& value)
{
	return !key.empty() && !value.empty() && key.find_first_of("\r\n") == std::string::npos &&
		value.find_first_of("\r\n") == std::string::npos;
}

bool CKeyringFile::IsVersion1() const
{
	std::ifstream in(mPath.c_str(), std::ios::binary);
	char start[20];
	in.read(start, sizeof start);
	const std::streamsize got = in.gcount();
	return got > 0 && (got < (std::streamsize) cHeaderV2Length || ::memcmp(start, cHeaderV2, cHeaderV2Length) != 0);
}

CKeyringFile::EReadResult CKeyringFile::Read(const std::string& passphrase, Entries& entries,
	bool convert_v1) const
{
	std::ifstream in(mPath.c_str(), std::ios::binary);
	if (!in.is_open())
		return eNoFile;
	std::string content((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
	in.close();
	if (content.empty())
		return eNoFile;

	Entries read;
	EReadResult result;
	if (content.compare(0, cHeaderV2Length, cHeaderV2) == 0)
		result = ReadV2(content.substr(cHeaderV2Length), passphrase, read);
	else
	{
		result = ReadV1(content, passphrase, read);
		if (result == eRead && convert_v1)
		{
			// Converted to version 2; the old file is kept beside it
			const std::string backup = mPath + ".v1.bak";
			if (std::rename(mPath.c_str(), backup.c_str()) == 0 && !Write(passphrase, read))
				std::rename(backup.c_str(), mPath.c_str());
		}
	}
	if (result == eRead)
	{
		Wipe(entries);
		entries.swap(read);
	}
	Wipe(read);
	return result;
}

bool CKeyringFile::Write(const std::string& passphrase, const Entries& entries) const
{
	std::string plaintext;
	for (Entries::const_iterator it = entries.begin(); it != entries.end(); ++it)
	{
		if (!IsValidEntry(it->first, it->second))
		{
			Wipe(plaintext);
			return false;
		}
		plaintext += it->first + "\n" + it->second + "\n";
	}

	unsigned char salt[crypto_pwhash_SALTBYTES];
	randombytes_buf(salt, sizeof salt);
	const unsigned long long opslimit = crypto_pwhash_OPSLIMIT_MODERATE;
	const size_t memlimit = crypto_pwhash_MEMLIMIT_MODERATE;
	unsigned char key[crypto_secretbox_KEYBYTES];
	if (crypto_pwhash(key, sizeof key, passphrase.c_str(), passphrase.length(), salt, opslimit, memlimit,
			crypto_pwhash_ALG_ARGON2ID13) != 0)
	{
		sodium_memzero(key, sizeof key);
		Wipe(plaintext);
		return false;
	}
	unsigned char nonce[crypto_secretbox_NONCEBYTES];
	randombytes_buf(nonce, sizeof nonce);

	// salt + opslimit + memlimit in KiB (network order) + nonce + ciphertext
	const size_t ciphertext_length = plaintext.length() + crypto_secretbox_MACBYTES;
	std::vector<unsigned char> blob(sizeof salt + 4 + 4 + sizeof nonce + ciphertext_length);
	unsigned char* p = blob.data();
	const uint32_t opslimit_n = htonl((uint32_t) opslimit);
	const uint32_t memlimit_n = htonl((uint32_t) (memlimit / 1024));
	::memcpy(p, salt, sizeof salt);
	p += sizeof salt;
	::memcpy(p, &opslimit_n, 4);
	p += 4;
	::memcpy(p, &memlimit_n, 4);
	p += 4;
	::memcpy(p, nonce, sizeof nonce);
	p += sizeof nonce;
	crypto_secretbox_easy(p, reinterpret_cast<const unsigned char*>(plaintext.data()), plaintext.length(), nonce,
		key);
	sodium_memzero(key, sizeof key);
	Wipe(plaintext);

	const std::string text = cHeaderV2 + EncodeBase64(blob.data(), blob.size());

	// A new file is created private (umask); an existing one is rewritten in
	// place
#ifndef _WIN32
	const mode_t old_umask = ::umask(077);
#endif
	std::ofstream out(mPath.c_str(), std::ios::binary | std::ios::trunc);
	out << text;
	out.close();
	const bool written = !out.fail();
#ifndef _WIN32
	::umask(old_umask);
#endif
	return written;
}

CKeyringStore::CKeyringStore(const std::string& path)
	: mFile(path), mState(eClosed), mWrites(0)
{
}

CKeyringStore::~CKeyringStore()
{
	Clear();
}

void CKeyringStore::Clear()
{
	CKeyringFile::Wipe(mPassphrase);
	CKeyringFile::Wipe(mEntries);
}

bool CKeyringStore::Open(const std::string& passphrase)
{
	Clear();
	CKeyringFile::Entries entries;
	switch (mFile.Read(passphrase, entries))
	{
	case CKeyringFile::eRead:
	case CKeyringFile::eNoFile:
		mEntries.swap(entries);
		mPassphrase = passphrase;
		mState = eOpen;
		return true;
	default:
		CKeyringFile::Wipe(entries);
		mState = eLocked;
		return false;
	}
}

bool CKeyringStore::Get(const std::string& key, std::string& value) const
{
	if (mState != eOpen)
		return false;
	CKeyringFile::Entries::const_iterator found = mEntries.find(key);
	if (found == mEntries.end())
		return false;
	value = found->second;
	return true;
}

bool CKeyringStore::Set(const std::string& key, const std::string& value)
{
	if (mState != eOpen || !CKeyringFile::IsValidEntry(key, value))
		return false;
	CKeyringFile::Entries::const_iterator found = mEntries.find(key);
	if (found != mEntries.end() && found->second == value)
		return true;

	// Written first: the entries in memory follow the file
	CKeyringFile::Entries updated = mEntries;
	updated[key] = value;
	if (!mFile.Write(mPassphrase, updated))
	{
		CKeyringFile::Wipe(updated);
		return false;
	}
	++mWrites;
	CKeyringFile::Wipe(mEntries);
	mEntries.swap(updated);
	return true;
}
