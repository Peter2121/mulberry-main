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

// Tests of CKeyringFile, CKeyringStore and CSecretStore (OAUTH2-PLAN.md,
// task 2.3), in a
// temporary folder: "gmake -C Linux check-keyring".  With "--write-sample
// FILE PASSPHRASE" (or "--write-sample-v1"), it only writes the sample
// entries, for keyring-tool-tests.sh.  The old code's writer
// and reader (CPasswordManagerKeyring.cpp before 2026-11-28, with Mulberry's
// base64.cpp) are copied here, to check that files go both ways between the
// old and the new code.

#include "CKeyringFile.h"
#include "CSecretStore.h"
#include "base64.h"

#include <sodium.h>
#include <openssl/md5.h>
#include <openssl/rc4.h>

#include <arpa/inet.h>
#include <dirent.h>
#include <sys/stat.h>
#include <unistd.h>

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iterator>
#include <memory>
#include <sstream>
#include <string>

namespace
{

int sChecks = 0;
int sFailures = 0;

void Check(bool ok, const char* what, int line)
{
	++sChecks;
	if (!ok)
	{
		++sFailures;
		std::printf("FAILED (line %d): %s\n", line, what);
	}
}
#define CHECK(x) Check((x), #x, __LINE__)

std::string ReadAll(const std::string& path)
{
	std::ifstream in(path.c_str(), std::ios::binary);
	return std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
}

void WriteAll(const std::string& path, const std::string& content)
{
	std::ofstream out(path.c_str(), std::ios::binary | std::ios::trunc);
	out << content;
}

bool FileExists(const std::string& path)
{
	struct stat st;
	return ::stat(path.c_str(), &st) == 0;
}

// Temporary files of atomic writes left in the folder
int TemporaryFiles(const std::string& dir)
{
	int count = 0;
	DIR* d = ::opendir(dir.c_str());
	if (!d)
		return -1;
	while (struct dirent* e = ::readdir(d))
		if (std::strstr(e->d_name, ".tmp-"))
			++count;
	::closedir(d);
	return count;
}

bool IsSymlink(const std::string& path)
{
	struct stat st;
	return ::lstat(path.c_str(), &st) == 0 && S_ISLNK(st.st_mode);
}

int FileMode(const std::string& path)
{
	struct stat st;
	return ::stat(path.c_str(), &st) == 0 ? (int) (st.st_mode & 07777) : -1;
}

// ---------------------------------------------------------------------------
// The old code, copied (CPasswordManagerKeyring.cpp, version of 2026-11-27)
// ---------------------------------------------------------------------------

typedef std::map<std::string, std::string> Map;

const char* cOldHeader = "MULBERRY-KEYRING-V2\n";

void OldWriteV2(const std::string& path, const std::string& passphrase, const Map& pswds)
{
	std::ostringstream ostr;
	for (Map::const_iterator iter = pswds.begin(); iter != pswds.end(); iter++)
		ostr << (*iter).first << std::endl << (*iter).second << std::endl;
	std::string data = ostr.str();

	unsigned char salt[crypto_pwhash_SALTBYTES];
	randombytes_buf(salt, sizeof salt);
	unsigned char key[crypto_secretbox_KEYBYTES];
	unsigned long long opslimit = crypto_pwhash_OPSLIMIT_MODERATE;
	size_t memlimit = crypto_pwhash_MEMLIMIT_MODERATE;
	if (crypto_pwhash(key, sizeof key, passphrase.c_str(), passphrase.length(), salt, opslimit, memlimit,
			crypto_pwhash_ALG_ARGON2ID13) != 0)
		return;
	unsigned char nonce[crypto_secretbox_NONCEBYTES];
	randombytes_buf(nonce, sizeof nonce);
	size_t ciphertext_len = data.length() + crypto_secretbox_MACBYTES;
	std::unique_ptr<unsigned char[]> ciphertext(new unsigned char[ciphertext_len]);
	crypto_secretbox_easy(ciphertext.get(), reinterpret_cast<const unsigned char*>(data.c_str()), data.length(),
		nonce, key);
	uint32_t opslimit_n = htonl((uint32_t) opslimit);
	uint32_t memlimit_n = htonl((uint32_t) (memlimit / 1024));
	size_t blob_len = sizeof(salt) + 4 + 4 + sizeof(nonce) + ciphertext_len;
	std::unique_ptr<unsigned char[]> blob(new unsigned char[blob_len]);
	unsigned char* p = blob.get();
	::memcpy(p, salt, sizeof salt); p += sizeof salt;
	::memcpy(p, &opslimit_n, 4); p += 4;
	::memcpy(p, &memlimit_n, 4); p += 4;
	::memcpy(p, nonce, sizeof nonce); p += sizeof nonce;
	::memcpy(p, ciphertext.get(), ciphertext_len);
	std::unique_ptr<char[]> b64(::base64_encode(blob.get(), blob_len));
	std::ofstream fout(path.c_str());
	fout << cOldHeader << b64.get();
}

// The old V2 reader: an empty map for any failure
Map OldReadV2(const std::string& path, const std::string& passphrase)
{
	Map results;
	const std::string content = ReadAll(path);
	if (content.compare(0, 20, cOldHeader) != 0)
		return results;
	size_t blob_len = 0;
	std::unique_ptr<unsigned char[]> blob(::base64_decode(content.substr(20).c_str(), blob_len));
	if (!blob || blob_len < crypto_pwhash_SALTBYTES + 8 + crypto_secretbox_NONCEBYTES + crypto_secretbox_MACBYTES)
		return results;
	const unsigned char* p = blob.get();
	unsigned char salt[crypto_pwhash_SALTBYTES];
	::memcpy(salt, p, sizeof salt); p += sizeof salt;
	uint32_t opslimit_n, memlimit_n;
	::memcpy(&opslimit_n, p, 4); p += 4;
	::memcpy(&memlimit_n, p, 4); p += 4;
	unsigned char nonce[crypto_secretbox_NONCEBYTES];
	::memcpy(nonce, p, sizeof nonce); p += sizeof nonce;
	size_t ciphertext_len = blob_len - (p - blob.get());
	unsigned char key[crypto_secretbox_KEYBYTES];
	if (crypto_pwhash(key, sizeof key, passphrase.c_str(), passphrase.length(), salt, ntohl(opslimit_n),
			(size_t) ntohl(memlimit_n) * 1024, crypto_pwhash_ALG_ARGON2ID13) != 0)
		return results;
	std::unique_ptr<unsigned char[]> plaintext(new unsigned char[ciphertext_len - crypto_secretbox_MACBYTES + 1]);
	if (crypto_secretbox_open_easy(plaintext.get(), p, ciphertext_len, nonce, key) != 0)
		return results;
	plaintext.get()[ciphertext_len - crypto_secretbox_MACBYTES] = 0;
	std::istringstream sin(reinterpret_cast<const char*>(plaintext.get()));
	std::string k, v;
	while (std::getline(sin, k) && std::getline(sin, v))
		if (!k.empty() && !v.empty())
			results[k] = v;
	return results;
}

// A version 1 file: MD5 of the passphrase as RC4 key, base64
void OldWriteV1(const std::string& path, const std::string& passphrase, const Map& pswds)
{
	std::string data;
	for (Map::const_iterator iter = pswds.begin(); iter != pswds.end(); iter++)
		data += iter->first + "\n" + iter->second + "\n";
	unsigned char digest[MD5_DIGEST_LENGTH];
	RC4_KEY rc4key;
	MD5(reinterpret_cast<const unsigned char*>(passphrase.c_str()), passphrase.length(), digest);
	RC4_set_key(&rc4key, MD5_DIGEST_LENGTH, digest);
	std::unique_ptr<unsigned char[]> encrypted(new unsigned char[data.size()]);
	RC4(&rc4key, data.size(), reinterpret_cast<const unsigned char*>(data.data()), encrypted.get());
	std::unique_ptr<char[]> b64(::base64_encode(encrypted.get(), data.size()));
	WriteAll(path, b64.get());
}

// Changes one byte of the encrypted part of a version 2 file
std::string Damage(const std::string& content, size_t offset_from_end)
{
	size_t length = 0;
	std::unique_ptr<unsigned char[]> blob(::base64_decode(content.substr(20).c_str(), length));
	blob.get()[length - offset_from_end] ^= 0x01;
	std::unique_ptr<char[]> b64(::base64_encode(blob.get(), length));
	return std::string(cOldHeader) + b64.get();
}

// A version 2 file whose memlimit field asks for 4 TiB
std::string HugeMemLimit(const std::string& content)
{
	size_t length = 0;
	std::unique_ptr<unsigned char[]> blob(::base64_decode(content.substr(20).c_str(), length));
	const uint32_t huge = htonl(0xFFFFFFFFu);
	::memcpy(blob.get() + crypto_pwhash_SALTBYTES + 4, &huge, 4);
	std::unique_ptr<char[]> b64(::base64_encode(blob.get(), length));
	return std::string(cOldHeader) + b64.get();
}

const std::string cPass = "Correct-Horse-9";
const std::string cWrong = "correct-horse-9";

Map SampleEntries()
{
	Map entries;
	entries["imaps:user@imap.example.org"] = "p@ss w0rd=with;signs";
	entries["https://user@dav.example.org"] = "\xc3\xa9t\xc3\xa9 \xe2\x82\xac";	// UTF-8
	entries["oauth2:google:user@example.org"] = "1//0g-refresh_token.value/+=";
	return entries;
}

void TestFile(const std::string& dir)
{
	const std::string path = dir + "/file.keyring";
	CKeyringFile file(path);
	CKeyringFile::Entries entries;

	// No file, an empty file
	CHECK(!file.Exists());
	CHECK(file.Read(cPass, entries) == CKeyringFile::eNoFile);
	WriteAll(path, "");
	CHECK(file.Exists());
	CHECK(file.Read(cPass, entries) == CKeyringFile::eNoFile);
	::unlink(path.c_str());

	// Line breaks and empty parts refused, nothing written
	CHECK(CKeyringFile::IsValidEntry("k", "v"));
	CHECK(!CKeyringFile::IsValidEntry("", "v") && !CKeyringFile::IsValidEntry("k", ""));
	CHECK(!CKeyringFile::IsValidEntry("k\n", "v") && !CKeyringFile::IsValidEntry("k", "v\nimaps:x@y"));
	CHECK(!CKeyringFile::IsValidEntry("k", "v\r") && !CKeyringFile::IsValidEntry("k\rx", "v"));
	CKeyringFile::Entries bad = SampleEntries();
	bad["oauth2:x:y"] = "token\ninjected-key\ninjected-value";
	CHECK(!file.Write(cPass, bad));
	CHECK(!FileExists(path));

	// Written private, one header line and one base64 line, read back by a
	// new instance (as after a restart)
	CHECK(file.Write(cPass, SampleEntries()));
	CHECK(FileMode(path) == 0600);
	const std::string written = ReadAll(path);
	CHECK(written.compare(0, 20, "MULBERRY-KEYRING-V2\n") == 0);
	CHECK(written.find('\n', 20) == std::string::npos);
	CKeyringFile again(path);
	CHECK(again.Read(cPass, entries) == CKeyringFile::eRead && entries == SampleEntries());

	// Wrong passphrase: unreadable, entries and file unchanged
	CKeyringFile::Entries kept;
	kept["sentinel"] = "unchanged";
	CHECK(again.Read(cWrong, kept) == CKeyringFile::eUnreadable);
	CHECK(kept.size() == 1 && kept["sentinel"] == "unchanged");
	CHECK(ReadAll(path) == written);

	// Damaged files
	WriteAll(path, Damage(written, 1));			// the MAC
	CHECK(file.Read(cPass, entries) == CKeyringFile::eUnreadable);
	WriteAll(path, Damage(written, 40));		// the ciphertext
	CHECK(file.Read(cPass, entries) == CKeyringFile::eUnreadable);
	WriteAll(path, written.substr(0, written.size() / 2));	// truncated
	CHECK(file.Read(cPass, entries) == CKeyringFile::eUnreadable);
	WriteAll(path, std::string(cOldHeader) + "!!!! not base64 !!!!");
	CHECK(file.Read(cPass, entries) == CKeyringFile::eUnreadable);
	WriteAll(path, std::string(cOldHeader) + "QUJD");	// too short
	CHECK(file.Read(cPass, entries) == CKeyringFile::eUnreadable);
	const auto start = std::chrono::steady_clock::now();
	WriteAll(path, HugeMemLimit(written));
	CHECK(file.Read(cPass, entries) == CKeyringFile::eUnreadable);
	CHECK(std::chrono::steady_clock::now() - start < std::chrono::seconds(2));

	// The old code's file is read; the new file is read by the old code
	OldWriteV2(path, cPass, SampleEntries());
	CHECK(file.Read(cPass, entries) == CKeyringFile::eRead && entries == SampleEntries());
	CHECK(file.Write(cPass, SampleEntries()));
	CHECK(OldReadV2(path, cPass) == SampleEntries());

	// Version 1: converted, the old file kept as .v1.bak
	::unlink(path.c_str());
	OldWriteV1(path, cPass, SampleEntries());
	const std::string v1 = ReadAll(path);
	CHECK(file.Read(cWrong, entries) == CKeyringFile::eUnreadable);	// RC4 with a wrong key: noise
	CHECK(ReadAll(path) == v1 && !FileExists(path + ".v1.bak"));
	CHECK(file.IsVersion1());
	CHECK(file.Read(cPass, entries, false) == CKeyringFile::eRead && entries == SampleEntries());
	CHECK(ReadAll(path) == v1 && !FileExists(path + ".v1.bak") && file.IsVersion1());	// inspection only
	CHECK(file.Read(cPass, entries) == CKeyringFile::eRead && entries == SampleEntries());
	CHECK(ReadAll(path + ".v1.bak") == v1);
	CHECK(ReadAll(path).compare(0, 20, "MULBERRY-KEYRING-V2\n") == 0 && !file.IsVersion1());
	CHECK(file.Read(cPass, entries) == CKeyringFile::eRead && entries == SampleEntries());
	::unlink((path + ".v1.bak").c_str());
	::unlink(path.c_str());

	// Atomic write: an open keyring becomes 0600, no temporary file is left
	CHECK(file.Write(cPass, SampleEntries()));
	::chmod(path.c_str(), 0644);
	CHECK(file.Write(cPass, SampleEntries()) && FileMode(path) == 0600);
	CHECK(TemporaryFiles(dir) == 0);

	// A folder that cannot be written: false, the old file untouched, no
	// temporary file (not as root, who can write anyway)
	const std::string before = ReadAll(path);
	::chmod(dir.c_str(), 0500);
	if (::access(dir.c_str(), W_OK) != 0)
	{
		CKeyringFile::Entries changed = SampleEntries();
		changed["imaps:user@imap.example.org"] = "changed";
		CHECK(!file.Write(cPass, changed));
		CHECK(ReadAll(path) == before && TemporaryFiles(dir) == 0);
	}
	::chmod(dir.c_str(), 0700);

	// A symbolic link stays a link; its target is replaced
	const std::string real_dir = dir + "/elsewhere";
	const std::string real = real_dir + "/real.keyring";
	::mkdir(real_dir.c_str(), 0700);
	CKeyringFile(real).Write(cPass, SampleEntries());
	const std::string link = dir + "/link.keyring";
	CHECK(::symlink(real.c_str(), link.c_str()) == 0);
	CKeyringFile linked(link);
	CKeyringFile::Entries one;
	one["k"] = "v";
	CHECK(linked.Write(cPass, one));
	CHECK(IsSymlink(link) && CKeyringFile(real).Read(cPass, entries) == CKeyringFile::eRead && entries == one);
	CHECK(TemporaryFiles(real_dir) == 0 && TemporaryFiles(dir) == 0);
	// A link to nowhere: refused, not replaced by a file
	::unlink(real.c_str());
	CHECK(!linked.Write(cPass, one) && IsSymlink(link) && !FileExists(real));
	::unlink(link.c_str());
	::rmdir(real_dir.c_str());
	::unlink(path.c_str());

	// Wipe
	std::string secret = "S3CR3T";
	CKeyringFile::Wipe(secret);
	CHECK(secret.empty());
}

void TestStore(const std::string& dir)
{
	const std::string path = dir + "/store.keyring";

	// Not opened: nothing found, nothing written
	{
		CKeyringStore store(path);
		std::string value;
		CHECK(store.GetState() == CKeyringStore::eClosed);
		CHECK(!store.Get("k", value) && !store.Set("k", "v"));
		CHECK(!FileExists(path));
	}

	// No file yet: open and empty; the first value creates the file
	{
		CKeyringStore store(path);
		std::string value;
		CHECK(store.Open(cPass) && store.GetState() == CKeyringStore::eOpen);
		CHECK(!store.Get("imaps:u@h", value));
		CHECK(store.Set("imaps:u@h", "first") && store.GetWriteCount() == 1);
		CHECK(FileMode(path) == 0600);

		// The same value: nothing written
		const std::string before = ReadAll(path);
		CHECK(store.Set("imaps:u@h", "first") && store.GetWriteCount() == 1);
		CHECK(ReadAll(path) == before);

		// A change: written; a line break: refused, nothing changed
		CHECK(store.Set("imaps:u@h", "second") && store.GetWriteCount() == 2);
		CHECK(!store.Set("imaps:u@h", "third\nimaps:x@y") && store.GetWriteCount() == 2);
		CHECK(!store.Set("bad\nkey", "v") && store.GetWriteCount() == 2);
		CHECK(store.Get("imaps:u@h", value) && value == "second");
		CHECK(store.Set("oauth2:google:u@example.org", "token") && store.GetWriteCount() == 3);
	}

	// After a "restart": read once, then served from memory
	{
		CKeyringStore store(path);
		std::string value;
		CHECK(store.Open(cPass));
		CHECK(store.Get("imaps:u@h", value) && value == "second");
		CHECK(store.Get("oauth2:google:u@example.org", value) && value == "token");
		::unlink(path.c_str());
		CHECK(store.Get("imaps:u@h", value) && value == "second");	// from memory
		CHECK(store.Set("imaps:u@h", "third") && store.GetWriteCount() == 1);	// the file is recreated whole
		CKeyringStore other(path);
		CHECK(other.Open(cPass) && other.Get("oauth2:google:u@example.org", value) && value == "token");
	}

	// Wrong passphrase: locked for the session, the file never written
	{
		const std::string before = ReadAll(path);
		CKeyringStore store(path);
		std::string value;
		CHECK(!store.Open(cWrong) && store.GetState() == CKeyringStore::eLocked);
		CHECK(!store.Get("imaps:u@h", value));
		CHECK(!store.Set("imaps:u@h", "lost?") && !store.Set("new:key", "v"));
		CHECK(store.GetWriteCount() == 0 && ReadAll(path) == before);

		// Opened again with the right passphrase (task 2.5 asks again)
		CHECK(store.Open(cPass) && store.Get("imaps:u@h", value) && value == "third");
	}

	// Damaged file: locked as well
	{
		const std::string good = ReadAll(path);
		WriteAll(path, Damage(good, 3));
		const std::string damaged = ReadAll(path);
		CKeyringStore store(path);
		CHECK(!store.Open(cPass) && store.GetState() == CKeyringStore::eLocked);
		CHECK(!store.Set("imaps:u@h", "x") && ReadAll(path) == damaged);
		WriteAll(path, good);
	}

	// The file cannot be written (a read-only folder: a read-only file is
	// replaced by the rename): false, memory and file unchanged
	{
		CKeyringStore store(path);
		std::string value;
		CHECK(store.Open(cPass));
		const std::string before = ReadAll(path);
		::chmod(dir.c_str(), 0500);
		if (::access(dir.c_str(), W_OK) != 0)		// not as root
		{
			CHECK(!store.Set("imaps:u@h", "unsaved") && store.GetWriteCount() == 0);
			CHECK(store.Get("imaps:u@h", value) && value == "third");
			CHECK(ReadAll(path) == before);
		}
		::chmod(dir.c_str(), 0700);
	}
	::unlink(path.c_str());
	::unlink(path.c_str());

	// Create (task 2.5): a new, empty file at once, mode 0600, open
	{
		CKeyringStore store(path);
		std::string value;
		CHECK(!store.Create(""));							// no empty passphrase
		CHECK(!FileExists(path));
		CHECK(store.Create(cPass) && store.GetState() == CKeyringStore::eOpen);
		CHECK(FileExists(path) && FileMode(path) == 0600 && store.GetWriteCount() == 1);
		CHECK(!store.Get("k", value));
		CHECK(store.Set("imaps:u@h", "created") && store.Get("imaps:u@h", value) && value == "created");
	}
	{
		// Opened again with its passphrase; never created over an existing file
		CKeyringStore store(path);
		std::string value;
		CHECK(!store.Create("Other-Pass-1") && store.GetState() == CKeyringStore::eClosed);
		CHECK(store.Open(cPass) && store.Get("imaps:u@h", value) && value == "created");
		CKeyringStore wrong(path);
		CHECK(!wrong.Open("Other-Pass-1") && wrong.GetState() == CKeyringStore::eLocked);
	}
	::unlink(path.c_str());

	// ChangePassphrase (task 2.5c): the entries written again with the new
	// passphrase; the old one no longer opens it
	{
		CKeyringStore store(path);
		std::string value;
		CHECK(!store.ChangePassphrase("New-Pass-123"));		// not open
		CHECK(store.Create("abc") && store.Set("imaps:u@h", "kept") && store.Set("oauth2:google:a@b", "token"));
		const unsigned long writes = store.GetWriteCount();
		CHECK(!store.ChangePassphrase(""));
		CHECK(store.ChangePassphrase("New-Pass-123") && store.GetWriteCount() == writes + 1);
		CHECK(FileMode(path) == 0600);
		CHECK(store.Set("imaps:v@h", "after") && store.Get("imaps:u@h", value) && value == "kept");
	}
	{
		CKeyringStore old_pass(path);
		CHECK(!old_pass.Open("abc") && old_pass.GetState() == CKeyringStore::eLocked);
		CKeyringStore store(path);
		std::string value;
		CHECK(store.Open("New-Pass-123"));
		CHECK(store.Get("imaps:u@h", value) && value == "kept");
		CHECK(store.Get("oauth2:google:a@b", value) && value == "token");
		CHECK(store.Get("imaps:v@h", value) && value == "after");
	}
	{
		// Not written (folder read-only): the old passphrase and file stay
		CKeyringStore store(path);
		std::string value;
		CHECK(store.Open("New-Pass-123"));
		const std::string before = ReadAll(path);
		::chmod(dir.c_str(), 0500);
		if (::access(dir.c_str(), W_OK) != 0)		// not as root
		{
			CHECK(!store.ChangePassphrase("Other-Pass-9"));
			CHECK(ReadAll(path) == before);
		}
		::chmod(dir.c_str(), 0700);
		CKeyringStore again(path);
		CHECK(again.Open("New-Pass-123"));
	}
	::unlink(path.c_str());
}

// The same behaviour from every store, through the interface
void CheckStoreBehaviour(CSecretStore& store, const char* name)
{
	std::string value;
	const std::string token_key = secretkeys::RefreshToken("google", "jane@gmail.com");
	const std::string secret_key = secretkeys::ClientSecret("google", "123-abc.apps.googleusercontent.com");
	CHECK(!store.Get(token_key, value));
	CHECK(store.Set(token_key, "1//token-one") && store.Get(token_key, value) && value == "1//token-one");
	CHECK(store.Set(token_key, "1//token-two") && store.Get(token_key, value) && value == "1//token-two");
	CHECK(store.Set(secret_key, "GOCSPX-secret") && store.Set("imaps:jane@imap.example.org", "pw"));
	// Refused: empty parts, line breaks, the empty key of a builder
	CHECK(!store.Set("", "v") && !store.Set("k", "") && !store.Set("k", "a\nb") && !store.Set("a\rb", "v"));
	CHECK(!store.Set(secretkeys::RefreshToken("google", ""), "v"));
	// Remove: present, then absent
	CHECK(store.Remove(token_key) && !store.Get(token_key, value));
	CHECK(store.Remove(token_key) && store.Remove("never:there"));
	CHECK(store.Get(secret_key, value) && value == "GOCSPX-secret");
	CHECK(store.Get("imaps:jane@imap.example.org", value) && value == "pw");
	(void) name;
}

void TestSecretStores(const std::string& dir)
{
	// Keys
	CHECK(secretkeys::RefreshToken("google", "Jane.Doe@Gmail.COM") == "oauth2:google:jane.doe@gmail.com");
	CHECK(secretkeys::RefreshToken("microsoft", "u@outlook.com") == "oauth2:microsoft:u@outlook.com");
	CHECK(secretkeys::ClientSecret("google", "910-AbC.apps.googleusercontent.com") ==
		"oauth2-client-secret:google:910-AbC.apps.googleusercontent.com");	// client ID case kept
	CHECK(secretkeys::RefreshToken("", "u").empty() && secretkeys::RefreshToken("p", "").empty());
	CHECK(secretkeys::ClientSecret("p", "").empty() && secretkeys::ClientSecret("p", "a\nb").empty());
	CHECK(secretkeys::RefreshToken("p\r", "u").empty());
	// Never the beginning of an account URL (CPasswordManager::PasswordKey)
	const char* const schemes[] = { "imap:", "imaps:", "pop3:", "pop3s:", "smtp:", "smtps:", "imsp:", "imsps:",
		"acap:", "acaps:", "ldap:", "ldaps:", "managesieve:", "managesieves:", "http://", "https://", "unknown:" };
	for (const char* scheme : schemes)
	{
		CHECK(secretkeys::RefreshToken("google", "u@x").compare(0, std::strlen(scheme), scheme) != 0);
		CHECK(secretkeys::ClientSecret("google", "c").compare(0, std::strlen(scheme), scheme) != 0);
	}

	// The memory store
	{
		CMemorySecretStore memory;
		CheckStoreBehaviour(memory, "memory");
		CHECK(memory.Size() == 2);
	}

	// The keyring store: the same behaviour, written to the file
	const std::string path = dir + "/secrets.keyring";
	{
		CKeyringStore store(path);
		CHECK(store.Open(cPass));
		CheckStoreBehaviour(store, "keyring");
		// Writes: token one, token two, secret, password, token removed (the
		// second Remove and the absent key write nothing)
		CHECK(store.GetWriteCount() == 5);
	}
	{
		// After a restart: the removed token is gone, the others are there
		CKeyringStore store(path);
		std::string value;
		CHECK(store.Open(cPass));
		CHECK(!store.Get(secretkeys::RefreshToken("google", "jane@gmail.com"), value));
		CHECK(store.Get(secretkeys::ClientSecret("google", "123-abc.apps.googleusercontent.com"), value) &&
			value == "GOCSPX-secret");
		CHECK(store.Get("imaps:jane@imap.example.org", value) && value == "pw");
	}
	{
		// Locked or not opened: Remove refused, the file untouched
		const std::string before = ReadAll(path);
		CKeyringStore locked(path);
		CHECK(!locked.Open(cWrong) && !locked.Remove("imaps:jane@imap.example.org"));
		CKeyringStore closed(path);
		CHECK(!closed.Remove("imaps:jane@imap.example.org"));
		CHECK(ReadAll(path) == before);

		// A Remove that cannot be written: false, the entry kept in memory
		CKeyringStore store(path);
		std::string value;
		CHECK(store.Open(cPass));
		::chmod(dir.c_str(), 0500);
		if (::access(dir.c_str(), W_OK) != 0)
		{
			CHECK(!store.Remove("imaps:jane@imap.example.org"));
			CHECK(store.Get("imaps:jane@imap.example.org", value) && ReadAll(path) == before);
		}
		::chmod(dir.c_str(), 0700);
	}
	::unlink(path.c_str());
}

} // namespace

int main(int argc, char* argv[])
{
	if (sodium_init() < 0)
	{
		std::printf("keyring-test: libsodium could not start\n");
		return 1;
	}
	if (argc == 4 && (std::string(argv[1]) == "--write-sample" || std::string(argv[1]) == "--write-sample-v1"))
	{
		if (std::string(argv[1]) == "--write-sample-v1")
			OldWriteV1(argv[2], argv[3], SampleEntries());
		else if (!CKeyringFile(argv[2]).Write(argv[3], SampleEntries()))
			return 1;
		return 0;
	}
	std::string base = argc > 1 ? argv[1] : (std::getenv("TMPDIR") ? std::getenv("TMPDIR") : "/tmp");
	std::string templ = base + "/keyring-test.XXXXXX";
	if (!::mkdtemp(&templ[0]))
	{
		std::printf("keyring-test: no temporary folder in %s\n", base.c_str());
		return 1;
	}

	TestFile(templ);
	TestStore(templ);
	TestSecretStores(templ);
	::rmdir(templ.c_str());

	if (sFailures)
	{
		std::printf("keyring-test: %d of %d checks failed\n", sFailures, sChecks);
		return 1;
	}
	std::printf("keyring-test: all %d checks passed\n", sChecks);
	return 0;
}
