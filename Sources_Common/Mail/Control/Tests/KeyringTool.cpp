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

// keyring-tool: creates and inspects Mulberry's application keyring
// (OAUTH2-PLAN.md, task 2.3), for tests and audits until Mulberry creates
// keyrings itself (task 2.5).  Never installed.  It never prints a secret:
// "keys" shows each key with the length of its value.
//
//   keyring-tool create FILE   a new, empty keyring (mode 0600)
//   keyring-tool keys FILE     the keys, and the length of each value
//
// The passphrase is read from the terminal without echo, or from standard
// input (one per line) when it is not a terminal.

#include "CKeyringFile.h"

#include <sodium.h>

#include <fcntl.h>
#include <sys/stat.h>
#include <termios.h>
#include <unistd.h>

#include <cstdio>
#include <iostream>
#include <string>

namespace
{

const char* const cName = "keyring-tool";

enum
{
	eExitOK = 0,
	eExitFailed = 1,
	eExitUsage = 2
};

void Usage()
{
	std::fprintf(stderr,
		"Usage: %s create FILE   create a new, empty keyring (mode 0600)\n"
		"       %s keys FILE     list the keys and the length of each value\n"
		"The passphrase is read from the terminal without echo (or from standard input).\n",
		cName, cName);
}

// One line from the terminal without echo, or from standard input
bool ReadPassphrase(const char* prompt, std::string& passphrase)
{
	passphrase.clear();
	if (!::isatty(STDIN_FILENO))
		return static_cast<bool>(std::getline(std::cin, passphrase));

	std::fprintf(stderr, "%s", prompt);
	std::fflush(stderr);
	struct termios saved;
	const bool terminal = ::tcgetattr(STDIN_FILENO, &saved) == 0;
	if (terminal)
	{
		struct termios silent = saved;
		silent.c_lflag &= ~(ECHO | ECHONL);
		::tcsetattr(STDIN_FILENO, TCSAFLUSH, &silent);
	}
	const bool read = static_cast<bool>(std::getline(std::cin, passphrase));
	if (terminal)
		::tcsetattr(STDIN_FILENO, TCSAFLUSH, &saved);
	std::fprintf(stderr, "\n");
	return read;
}

int Create(const std::string& path)
{
	CKeyringFile file(path);
	if (file.Exists())
	{
		std::fprintf(stderr, "%s: %s exists: not overwritten\n", cName, path.c_str());
		return eExitFailed;
	}
	std::string passphrase;
	std::string again;
	if (!ReadPassphrase("New passphrase: ", passphrase) || !ReadPassphrase("Passphrase again: ", again))
	{
		std::fprintf(stderr, "%s: no passphrase given\n", cName);
		return eExitFailed;
	}
	const bool same = passphrase == again;
	CKeyringFile::Wipe(again);
	if (!same || passphrase.empty())
	{
		CKeyringFile::Wipe(passphrase);
		std::fprintf(stderr, "%s: %s\n", cName, same ? "the passphrase is empty" : "the passphrases differ");
		return eExitFailed;
	}
	const bool written = file.Write(passphrase, CKeyringFile::Entries());
	CKeyringFile::Wipe(passphrase);
	if (!written)
	{
		std::fprintf(stderr, "%s: %s could not be written\n", cName, path.c_str());
		return eExitFailed;
	}
	std::printf("created %s (empty keyring, mode 0600)\n", path.c_str());
	return eExitOK;
}

int Keys(const std::string& path)
{
	CKeyringFile file(path);
	if (!file.Exists())
	{
		std::fprintf(stderr, "%s: %s does not exist\n", cName, path.c_str());
		return eExitFailed;
	}
	std::string passphrase;
	if (!ReadPassphrase("Passphrase: ", passphrase))
	{
		std::fprintf(stderr, "%s: no passphrase given\n", cName);
		return eExitFailed;
	}
	CKeyringFile::Entries entries;
	// Inspection only: a version 1 file is not converted
	const CKeyringFile::EReadResult result = file.Read(passphrase, entries, false);
	CKeyringFile::Wipe(passphrase);
	if (result == CKeyringFile::eUnreadable)
	{
		std::fprintf(stderr, "%s: %s cannot be decrypted (wrong passphrase, or damaged file)\n", cName,
			path.c_str());
		return eExitFailed;
	}

	struct stat st;
	const int mode = ::stat(path.c_str(), &st) == 0 ? (int) (st.st_mode & 07777) : -1;
	std::printf("%s: version %d, mode %04o, %zu %s\n", path.c_str(), file.IsVersion1() ? 1 : 2, mode,
		entries.size(), entries.size() == 1 ? "entry" : "entries");
	for (CKeyringFile::Entries::const_iterator it = entries.begin(); it != entries.end(); ++it)
		std::printf("  %s  (%zu bytes)\n", it->first.c_str(), it->second.size());
	if (mode >= 0 && (mode & 077) != 0)
		std::printf("warning: readable or writable by group or others (mode %04o): chmod 600 %s\n", mode,
			path.c_str());
	CKeyringFile::Wipe(entries);
	return eExitOK;
}

} // namespace

int main(int argc, char* argv[])
{
	if (argc != 3)
	{
		Usage();
		return eExitUsage;
	}
	if (sodium_init() < 0)
	{
		std::fprintf(stderr, "%s: libsodium could not start\n", cName);
		return eExitFailed;
	}
	const std::string command = argv[1];
	if (command == "create")
		return Create(argv[2]);
	if (command == "keys")
		return Keys(argv[2]);
	Usage();
	return eExitUsage;
}
