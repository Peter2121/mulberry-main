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

// Tests of COAuth2Providers (OAUTH2-PLAN.md, task 3.2a): the files' places,
// the permission checks and fixes, and loading, in a temporary folder used
// as the home folder.  No GUI.
//
//   oauth2-providers-test <system provider file of the source tree>

#include "COAuth2Providers.h"

#include <sys/stat.h>
#include <unistd.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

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

std::string ReadText(const std::string& path)
{
	std::ifstream in(path.c_str());
	std::ostringstream text;
	text << in.rdbuf();
	return text.str();
}

void WriteText(const std::string& path, const std::string& text, mode_t mode)
{
	std::ofstream out(path.c_str(), std::ios::trunc);
	out << text;
	out.close();
	::chmod(path.c_str(), mode);
}

mode_t Mode(const std::string& path)
{
	struct stat info;
	return ::stat(path.c_str(), &info) == 0 ? (info.st_mode & 07777) : 0;
}

bool Contains(const std::string& text, const std::string& part)
{
	return text.find(part) != std::string::npos;
}

const char* cUserFile =
	"{\n"
	"  \"version\": 1,\n"
	"  \"providers\": {\n"
	"    \"google\": { \"client_id\": \"test-client.apps.googleusercontent.com\" }\n"
	"  }\n"
	"}\n";

// An unknown key on line 4, column 17
const char* cBadUserFile =
	"{\n"
	"  \"version\": 1,\n"
	"  \"providers\": {\n"
	"    \"google\": { \"clientid\": \"x\" }\n"
	"  }\n"
	"}\n";

} // namespace

int main(int argc, char* argv[])
{
	if (argc != 2)
	{
		std::fprintf(stderr, "usage: %s <system provider file>\n", argv[0]);
		return 2;
	}
	const std::string system_text = ReadText(argv[1]);
	if (system_text.empty())
	{
		std::fprintf(stderr, "%s: cannot read %s\n", argv[0], argv[1]);
		return 2;
	}

	const char* tmpdir = std::getenv("TMPDIR");
	std::string folder_template = std::string(tmpdir && *tmpdir ? tmpdir : "/tmp") + "/oauth2-providers-test.XXXXXX";
	const char* made = ::mkdtemp(&folder_template[0]);
	if (made == NULL)
	{
		std::perror("mkdtemp");
		return 2;
	}
	const std::string home = made;
	::setenv("HOME", home.c_str(), 1);
	::unsetenv("XDG_CONFIG_HOME");

	oauth2::Identity identity;
	identity.id = "mulberry";
	identity.name = "Mulberry";

	// --- Places
	::unsetenv("MULBERRY_OAUTH2_SYSTEM_CONFIG");
	oauth2::ConfigFiles files = COAuth2Providers::DefaultFiles(identity, home + "/etc");
	CHECK(files.system_file == home + "/etc/mulberry/oauth2-providers.conf.json");
	CHECK(!files.system_file_explicit);
	CHECK(files.user_file == home + "/.config/mulberry/oauth2-providers.conf.json");

	::setenv("XDG_CONFIG_HOME", (home + "/xdg").c_str(), 1);
	files = COAuth2Providers::DefaultFiles(identity, home + "/etc");
	CHECK(files.user_file == home + "/xdg/mulberry/oauth2-providers.conf.json");
	::unsetenv("XDG_CONFIG_HOME");

	const std::string explicit_system = home + "/system.json";
	::setenv("MULBERRY_OAUTH2_SYSTEM_CONFIG", explicit_system.c_str(), 1);
	files = COAuth2Providers::DefaultFiles(identity, home + "/etc");
	CHECK(files.system_file == explicit_system);
	CHECK(files.system_file_explicit);

	// --- Nothing there: no findings, loading works without a system file
	std::vector<std::string> secrets;
	secrets.push_back(home + "/.mulberry/.keyring");
	CHECK(COAuth2Providers::CheckPermissions(files, secrets).empty());
	CHECK(!COAuth2Providers::Loaded());
	std::string error;
	CHECK(COAuth2Providers::Load(files, error));
	CHECK(COAuth2Providers::Loaded());
	CHECK(!COAuth2Providers::Get().SystemFileFound());
	CHECK(COAuth2Providers::Get().Find("google") == NULL);

	// --- Files readable by others: the user file and the keyring are
	// fixable; the explicit system file is not checked
	::mkdir((home + "/.config").c_str(), 0700);
	::mkdir((home + "/.config/mulberry").c_str(), 0700);
	::mkdir((home + "/.mulberry").c_str(), 0755);
	WriteText(explicit_system, system_text, 0644);
	WriteText(files.user_file, cUserFile, 0644);
	WriteText(secrets[0], "not a real keyring", 0644);

	std::vector<oauth2::PermissionIssue> issues = COAuth2Providers::CheckPermissions(files, secrets);
	CHECK(issues.size() == 2);
	CHECK(COAuth2Providers::AnyFixable(issues));
	const std::string text = COAuth2Providers::Describe(issues);
	CHECK(Contains(text, "~/.config/mulberry/oauth2-providers.conf.json: "));
	CHECK(Contains(text, "~/.mulberry/.keyring: "));
	// Shortened in the findings, full in the advice (a command to copy)
	CHECK(!Contains(text, home + "/.config/mulberry/oauth2-providers.conf.json: "));
	CHECK(Contains(text, "chmod"));

	const std::vector<std::string> fix_errors = COAuth2Providers::FixPermissions(files, secrets);
	CHECK(fix_errors.empty());
	CHECK(Mode(files.user_file) == 0600);
	CHECK(Mode(secrets[0]) == 0600);
	CHECK(Mode(explicit_system) == 0644);			// never changed
	CHECK(Mode(home + "/.mulberry") == 0755);		// not writable by others: kept
	CHECK(COAuth2Providers::CheckPermissions(files, secrets).empty());

	// --- A folder writable by others is fixed with its file
	::chmod((home + "/.mulberry").c_str(), 0777);
	issues = COAuth2Providers::CheckPermissions(files, secrets);
	CHECK(issues.size() == 1);
	CHECK(COAuth2Providers::FixPermissions(files, secrets).empty());
	CHECK(Mode(home + "/.mulberry") == 0700);
	CHECK(COAuth2Providers::CheckPermissions(files, secrets).empty());

	// --- A symbolic link cannot be fixed: reported, not changed
	const std::string target = home + "/real-keyring";
	WriteText(target, "x", 0644);
	const std::string link = home + "/.mulberry/link-keyring";
	CHECK(::symlink(target.c_str(), link.c_str()) == 0);
	std::vector<std::string> linked;
	linked.push_back(link);
	issues = COAuth2Providers::CheckPermissions(files, linked);
	if (COAuth2Providers::AnyFixable(issues))
		CHECK(!COAuth2Providers::FixPermissions(files, linked).empty());
	CHECK(Mode(target) == 0644);

	// --- A system file not named explicitly must belong to root
	oauth2::ConfigFiles installed = files;
	installed.system_file_explicit = false;
	issues = COAuth2Providers::CheckPermissions(installed, secrets);
	CHECK(!issues.empty());
	CHECK(!COAuth2Providers::AnyFixable(issues));
	CHECK(COAuth2Providers::FixPermissions(installed, secrets).empty());
	CHECK(Mode(explicit_system) == 0644);

	// --- Loading: the system file, the user's client ID over it
	CHECK(COAuth2Providers::Load(files, error));
	CHECK(COAuth2Providers::Get().SystemFileFound());
	const oauth2::Provider* google = COAuth2Providers::Get().Find("google");
	CHECK(google != NULL);
	CHECK(google && google->client_id == "test-client.apps.googleusercontent.com");
	CHECK(COAuth2Providers::Get().FindByHost("imap.gmail.com") == google);
	CHECK(COAuth2Providers::Get().FindByEmail("someone@gmail.com") == google);
	CHECK(COAuth2Providers::Files().user_file == files.user_file);

	// --- An invalid user file: the message names the file, line and
	// column; the configuration read before is kept
	WriteText(files.user_file, cBadUserFile, 0600);
	error.clear();
	CHECK(!COAuth2Providers::Load(files, error));
	CHECK(Contains(error, "~/.config/mulberry/oauth2-providers.conf.json:4:"));
	CHECK(Contains(error, "clientid"));
	CHECK(COAuth2Providers::Loaded());
	CHECK(COAuth2Providers::Get().Find("google") != NULL);

	// --- An invalid system file is an error too
	WriteText(files.user_file, cUserFile, 0600);
	WriteText(explicit_system, "{ \"version\": 2 }", 0644);
	error.clear();
	CHECK(!COAuth2Providers::Load(files, error));
	CHECK(Contains(error, "~/system.json"));

	// Clean up
	const std::string command = "rm -rf '" + home + "'";
	if (std::system(command.c_str()) != 0)
		std::fprintf(stderr, "could not remove %s\n", home.c_str());

	if (sFailures)
	{
		std::fprintf(stderr, "oauth2-providers-test: %d of %d checks failed\n", sFailures, sChecks);
		return 1;
	}
	std::printf("oauth2-providers-test: all %d checks passed\n", sChecks);
	return 0;
}
