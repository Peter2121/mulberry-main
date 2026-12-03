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

// Tests of COAuth2SecretMove (OAUTH2-PLAN.md, task 3.6): when a client
// secret can be moved from the user provider file to the keyring, and the
// move itself in a temporary folder (the file's other bytes, the copy,
// modes, a symbolic link, the refusals).  The keyring is a map; no GUI.
//
//   oauth2-secret-move-test <system provider file of the source tree>

#include "COAuth2SecretMove.h"

#include "COAuth2Providers.h"

#include <sys/stat.h>
#include <unistd.h>

#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <map>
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
		std::fprintf(stderr, "FAILED line %d: %s\n", line, what);
	}
}

#define CHECK(x) Check((x), #x, __LINE__)

bool Contains(const std::string& text, const std::string& part)
{
	return text.find(part) != std::string::npos;
}

std::string Read(const std::string& path)
{
	std::string text;
	return COAuth2Providers::ReadText(path, text) ? text : std::string("(unreadable)");
}

void Write(const std::string& path, const std::string& text)
{
	std::ofstream out(path.c_str(), std::ios::binary | std::ios::trunc);
	out << text;
}

int Mode(const std::string& path)
{
	struct stat info;
	return ::stat(path.c_str(), &info) == 0 ? static_cast<int>(info.st_mode & 07777) : -1;
}

bool IsLink(const std::string& path)
{
	struct stat info;
	return ::lstat(path.c_str(), &info) == 0 && S_ISLNK(info.st_mode);
}

// Google's client with its secret, hand-written: spacing and a comment kept
const char* cUserText =
	"{\n"
	"  \"version\": 1,\n"
	"  \"_comment\": \"my registrations\",\n"
	"  \"providers\": {\n"
	"    \"google\":  { \"client_id\": \"g-client\",  \"client_secret\": \"g-secret\" },\n"
	"    \"microsoft\": { \"client_id\": \"00000000-0000-0000-0000-000000000000\" }\n"
	"  }\n"
	"}\n";

const char* cMovedText =
	"{\n"
	"  \"version\": 1,\n"
	"  \"_comment\": \"my registrations\",\n"
	"  \"providers\": {\n"
	"    \"google\":  { \"client_id\": \"g-client\",  \"client_secret\": \"\" },\n"
	"    \"microsoft\": { \"client_id\": \"00000000-0000-0000-0000-000000000000\" }\n"
	"  }\n"
	"}\n";

const char* cKey = "oauth2-client-secret:google:g-client";

struct Keyring
{
	std::map<std::string, std::string>	entries;
	bool								refuse = false;		// Set fails
	bool								garble = false;		// Get returns another value
};

COAuth2SecretMove::Backend MakeBackend(Keyring& keyring)
{
	COAuth2SecretMove::Backend backend;
	backend.set_secret = [&keyring](const std::string& key, const std::string& value)
	{
		if (keyring.refuse)
			return false;
		keyring.entries[key] = value;
		return true;
	};
	backend.get_secret = [&keyring](const std::string& key, std::string& value)
	{
		std::map<std::string, std::string>::const_iterator found = keyring.entries.find(key);
		if (found == keyring.entries.end())
			return false;
		value = keyring.garble ? std::string("other") : found->second;
		return true;
	};
	backend.now = []() { return std::time_t(1764800000); };
	return backend;
}

COAuth2AccountClient::Settings Account(const std::string& provider, const std::string& server,
	const std::string& user, const std::string& client_id = "")
{
	COAuth2AccountClient::Settings settings;
	settings.provider = provider;
	settings.server = server;
	settings.user = user;
	settings.client_id = client_id;
	return settings;
}

} // namespace

int main(int argc, char* argv[])
{
	if (argc != 2)
	{
		std::fprintf(stderr, "usage: %s <system provider file>\n", argv[0]);
		return 2;
	}
	const std::string system_file = argv[1];
	const std::string system_text = Read(system_file);

	const char* tmpdir = std::getenv("TMPDIR");
	std::string folder_template = std::string(tmpdir && *tmpdir ? tmpdir : "/tmp") + "/oauth2-secret-move-test.XXXXXX";
	const char* made = ::mkdtemp(&folder_template[0]);
	if (made == NULL)
	{
		std::perror("mkdtemp");
		return 2;
	}
	const std::string folder = made;
	const std::string user_file = folder + "/oauth2-providers.conf.json";

	// --- When the move is possible
	oauth2::ProviderConfig config;
	oauth2::ConfigError error;
	CHECK(config.LoadTexts(system_file, system_text, user_file, cUserText, error));
	std::string reason;
	CHECK(COAuth2SecretMove::CanMove(config, Account("automatic", "imap.gmail.com", "a@gmail.com"), user_file,
		true, reason));
	CHECK(reason.empty());
	CHECK(COAuth2SecretMove::CanMove(config, Account("google", "", "a@gmail.com", "g-client"), user_file, true, reason));
	CHECK(!COAuth2SecretMove::CanMove(config, Account("google", "", "a@gmail.com"), user_file, false, reason));
	CHECK(Contains(reason, "No keyring is in use"));
	CHECK(!COAuth2SecretMove::CanMove(config, Account("google", "", "a@gmail.com", "own"), user_file, true, reason));
	CHECK(Contains(reason, "its own client"));
	CHECK(!COAuth2SecretMove::CanMove(config, Account("microsoft", "", "a@outlook.com"), user_file, true, reason));
	CHECK(reason == "The provider files hold no secret for this client.");
	CHECK(!COAuth2SecretMove::CanMove(config, Account("yahoo", "", "a@yahoo.com"), user_file, true, reason));
	CHECK(reason == "The account has no client ID.");
	CHECK(!COAuth2SecretMove::CanMove(config, Account("automatic", "mail.example.org", "a@example.org"), user_file,
		true, reason));

	// A secret in the system file (a site installation) is never moved
	oauth2::ProviderConfig site;
	CHECK(site.LoadTexts(system_file, system_text, "", "", error));
	std::string site_system = system_text;
	const std::string old_id = "\"client_id\": \"\"";
	std::string::size_type pos = site_system.find("\"yandex\": {");
	pos = pos == std::string::npos ? pos : site_system.find(old_id, pos);
	CHECK(pos != std::string::npos);
	if (pos != std::string::npos)
		site_system.replace(pos, old_id.size(), "\"client_id\": \"y-client\"");
	const std::string old_secret = "\"client_secret\": \"\"";
	pos = pos == std::string::npos ? pos : site_system.find(old_secret, pos);
	CHECK(pos != std::string::npos);
	if (pos != std::string::npos)
		site_system.replace(pos, old_secret.size(), "\"client_secret\": \"y-secret\"");
	CHECK(site.LoadTexts(system_file, site_system, user_file, "{ \"version\": 1 }", error));
	CHECK(!COAuth2SecretMove::CanMove(site, Account("yandex", "", "a@yandex.ru"), user_file, true, reason));
	CHECK(Contains(reason, "system provider file"));

	// --- The move
	Keyring keyring;
	Write(user_file, cUserText);
	::chmod(user_file.c_str(), 0644);
	COAuth2SecretMove::Result result = COAuth2SecretMove::Move(user_file, cUserText, "google", "g-client",
		MakeBackend(keyring));
	CHECK(result.moved && result.stored);
	CHECK(keyring.entries.size() == 1 && keyring.entries[cKey] == "g-secret");
	CHECK(Read(user_file) == cMovedText && result.new_text == cMovedText);
	CHECK(Mode(user_file) == 0600);
	CHECK(result.backup == COAuth2SecretMove::BackupName(user_file, 1764800000));
	CHECK(Contains(result.backup, user_file + ".bak-20"));
	CHECK(Read(result.backup) == cUserText && Mode(result.backup) == 0600);
	CHECK(Contains(result.message, "now in the keyring") && Contains(result.message, "still holds the secret"));

	// The moved file loads, and the secret now comes from the keyring
	CHECK(config.LoadTexts(system_file, system_text, user_file, Read(user_file), error));
	CHECK(!COAuth2SecretMove::CanMove(config, Account("google", "", "a@gmail.com"), user_file, true, reason));

	// Again: nothing left to move, the file unchanged
	result = COAuth2SecretMove::Move(user_file, cMovedText, "google", "g-client", MakeBackend(keyring));
	CHECK(!result.moved && Contains(result.message, "no client secret") && Read(user_file) == cMovedText);
	::unlink(COAuth2SecretMove::BackupName(user_file, 1764800000).c_str());

	// --- Refused: the file changed since it was read
	Write(user_file, cUserText);
	keyring.entries.clear();
	result = COAuth2SecretMove::Move(user_file, std::string(cUserText) + " ", "google", "g-client",
		MakeBackend(keyring));
	CHECK(!result.moved && !result.stored && Contains(result.message, "was changed since"));
	CHECK(Read(user_file) == cUserText && keyring.entries.empty());

	// Refused: the keyring does not keep it, or gives back another value
	keyring.refuse = true;
	result = COAuth2SecretMove::Move(user_file, cUserText, "google", "g-client", MakeBackend(keyring));
	CHECK(!result.moved && !result.stored && Contains(result.message, "could not be stored"));
	CHECK(Read(user_file) == cUserText && result.backup.empty());
	keyring.refuse = false;
	keyring.garble = true;
	result = COAuth2SecretMove::Move(user_file, cUserText, "google", "g-client", MakeBackend(keyring));
	CHECK(!result.moved && !result.stored && Read(user_file) == cUserText);
	keyring.garble = false;

	// A copy that cannot be made (one already there): the secret is in the
	// keyring, the file unchanged
	const std::string backup = COAuth2SecretMove::BackupName(user_file, 1764800000);
	Write(backup, "older copy");
	result = COAuth2SecretMove::Move(user_file, cUserText, "google", "g-client", MakeBackend(keyring));
	CHECK(!result.moved && result.stored && Contains(result.message, "remove its client_secret by hand"));
	CHECK(Read(user_file) == cUserText && Read(backup) == "older copy");
	::unlink(backup.c_str());

	// --- A symbolic link: kept, its target changed, the copy beside it
	const std::string real_folder = folder + "/real";
	::mkdir(real_folder.c_str(), 0700);
	const std::string real_file = real_folder + "/providers.json";
	::unlink(user_file.c_str());
	Write(real_file, cUserText);
	CHECK(::symlink(real_file.c_str(), user_file.c_str()) == 0);
	result = COAuth2SecretMove::Move(user_file, cUserText, "google", "g-client", MakeBackend(keyring));
	CHECK(result.moved && IsLink(user_file) && Read(real_file) == cMovedText);
	CHECK(result.backup == COAuth2SecretMove::BackupName(real_file, 1764800000) && Read(result.backup) == cUserText);

	// Clean up
	::unlink(result.backup.c_str());
	::unlink(real_file.c_str());
	::unlink(user_file.c_str());
	::rmdir(real_folder.c_str());
	CHECK(::rmdir(folder.c_str()) == 0);		// nothing left behind (no temporary file)

	if (sFailures)
	{
		std::fprintf(stderr, "oauth2-secret-move-test: %d of %d checks failed\n", sFailures, sChecks);
		return 1;
	}
	std::printf("oauth2-secret-move-test: all %d checks passed\n", sChecks);
	return 0;
}
