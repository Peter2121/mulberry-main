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

// The application keyring (~/.mulberry/.keyring), without Mulberry
// dependencies so that it can be tested on its own (OAUTH2-PLAN.md, task
// 2.3): the standard library, libsodium, and OpenSSL for the old format.
//
// CKeyringFile is the file format; CKeyringStore keeps it for a session.

#ifndef __CKEYRINGFILE__MULBERRY__
#define __CKEYRINGFILE__MULBERRY__

#include "CSecretStore.h"

#include <map>
#include <string>

// The encrypted file: key/value pairs (keys are account URLs such as
// "imaps:user@host").
//
// Version 2: the line "MULBERRY-KEYRING-V2", then base64 (standard, with
// padding, no line break) of: salt, Argon2id opslimit and memlimit in KiB
// (32 bits each, network order), nonce, then the pairs encrypted with
// crypto_secretbox (XSalsa20-Poly1305).  Decrypted, the pairs are lines:
// key, value, key, value...  Version 1 (MD5 + RC4, no integrity check) is
// only read, and converted.
class CKeyringFile
{
public:
	typedef std::map<std::string, std::string> Entries;

	enum EReadResult
	{
		eRead,			// decrypted (the entries may be empty)
		eNoFile,		// no file, or an empty one
		eUnreadable		// wrong passphrase or damaged file: it must not be overwritten
	};

	explicit CKeyringFile(const std::string& path) : mPath(path) {}

	const std::string& GetPath() const
	{
		return mPath;
	}
	bool Exists() const;

	// Decrypts the file.  A version 1 file is converted, unless
	// convert_v1 is false (inspection): renamed to PATH.v1.bak and written
	// again as version 2 (renamed back if that fails).  entries is unchanged
	// unless eRead.
	EReadResult Read(const std::string& passphrase, Entries& entries, bool convert_v1 = true) const;

	// Whether the file is in version 1 (MD5 + RC4)
	bool IsVersion1() const;

	// Encrypts and writes all entries as version 2, atomically: a temporary
	// file beside the keyring, flushed to disk, renamed over it, so a crash
	// leaves the old or the new keyring; the file is then mode 0600.  A
	// symbolic link stays a link (its target is replaced).  False, without
	// writing, when an entry is not valid (IsValidEntry); false, with the old
	// file untouched, when it cannot be written.
	bool Write(const std::string& passphrase, const Entries& entries) const;

	// The file holds one key or value per line: neither may be empty or
	// contain a line break (CR or LF); the rule of every store
	// (CSecretStore::IsValidSecret)
	static bool IsValidEntry(const std::string& key, const std::string& value)
	{
		return CSecretStore::IsValidSecret(key, value);
	}

	// Overwrites the text with zeros, then empties it
	static void Wipe(std::string& text)
	{
		CSecretStore::Wipe(text);
	}
	static void Wipe(Entries& entries);

private:
	std::string mPath;
};

// The keyring for one session: the file is decrypted once (Open), the
// entries are then kept in memory, and the file is rewritten only when a
// value changes.  A file that cannot be decrypted locks the store for the
// session: nothing is found and nothing is written, so the file stays as it
// is.
class CKeyringStore : public CSecretStore
{
public:
	enum EState
	{
		eClosed,		// no passphrase given yet
		eOpen,			// decrypted, or no file yet (empty)
		eLocked			// the file could not be decrypted
	};

	explicit CKeyringStore(const std::string& path);
	virtual ~CKeyringStore();

	bool FileExists() const
	{
		return mFile.Exists();
	}
	EState GetState() const
	{
		return mState;
	}

	// Decrypts the file with the passphrase: true and open, or false and
	// locked.  May be called again (another passphrase): the entries are
	// read again.
	bool Open(const std::string& passphrase);

	// A new, empty keyring file with this passphrase (task 2.5): refused when
	// the file exists already.  True: written, and the store open.
	bool Create(const std::string& passphrase);

	// A new passphrase for the open keyring (task 2.5c): the entries are
	// written again with it (a new file, then renamed).  False when not
	// open, the passphrase is empty, or the file cannot be written (the old
	// file and passphrase then stay).
	bool ChangePassphrase(const std::string& passphrase);

	// False when not open or not found
	virtual bool Get(const std::string& key, std::string& value) const;

	// Stores the value: the file is rewritten only when it differs from the
	// stored one.  False when not open, the entry is not valid, or the file
	// cannot be written (the entries in memory are then unchanged).
	virtual bool Set(const std::string& key, const std::string& value);

	// Removes the entry: the file is rewritten only when it was there.  True
	// when removed or not there; false when not open, or the file cannot be
	// written (the entries in memory are then unchanged).
	virtual bool Remove(const std::string& key);

	// Number of times the file was written by this store (tests)
	unsigned long GetWriteCount() const
	{
		return mWrites;
	}

private:
	CKeyringFile			mFile;
	std::string				mPassphrase;
	CKeyringFile::Entries	mEntries;
	EState					mState;
	unsigned long			mWrites;

	void Clear();
};

#endif
