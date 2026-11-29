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

// secret-service-tool: checks and inspects an application's items in the
// system keyring (Secret Service: gnome-keyring, KeePassXC), for tests and
// audits (OAUTH2-PLAN.md, task 2.4a).  Never installed.  It never prints a
// secret: "keys" shows each key with the length of its value.
//
//   secret-service-tool [--application NAME] available
//   secret-service-tool [--application NAME] keys
//   secret-service-tool [--application NAME] set KEY      (value read without echo)
//   secret-service-tool [--application NAME] remove KEY
//
// NAME: the items' "application" attribute (default "Mulberry").  Secrets
// travel only in an encrypted session, as in Mulberry.

#include "CSecretServiceStore.h"

#include <termios.h>
#include <unistd.h>

#include <cstdio>
#include <iostream>
#include <string>
#include <vector>

namespace
{

const char* const cName = "secret-service-tool";

enum
{
	eExitOK = 0,
	eExitFailed = 1,
	eExitUsage = 2
};

void Usage()
{
	std::fprintf(stderr,
		"Usage: %s [--application NAME] available     the provider, and the session's encryption\n"
		"       %s [--application NAME] keys          the keys, and the length of each value\n"
		"       %s [--application NAME] set KEY       the value is read without echo\n"
		"       %s [--application NAME] remove KEY\n"
		"NAME: the items' \"application\" attribute (default \"Mulberry\").\n"
		"Secrets travel only in an encrypted session.\n",
		cName, cName, cName, cName);
}

// One line from the terminal without echo, or from standard input
bool ReadSecret(const char* prompt, std::string& value)
{
	value.clear();
	if (!::isatty(STDIN_FILENO))
		return static_cast<bool>(std::getline(std::cin, value));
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
	const bool read = static_cast<bool>(std::getline(std::cin, value));
	if (terminal)
		::tcsetattr(STDIN_FILENO, TCSAFLUSH, &saved);
	std::fprintf(stderr, "\n");
	return read;
}

int Failed(const CSecretServiceStore& store, const char* what)
{
	std::fprintf(stderr, "%s: %s: %s (%s)\n", cName, what, CSecretServiceStore::ErrorName(store.GetLastError()),
		store.GetLastErrorMessage().c_str());
	return eExitFailed;
}

} // namespace

int main(int argc, char* argv[])
{
	std::string application = "Mulberry";
	std::vector<std::string> args;
	for (int i = 1; i < argc; ++i)
	{
		const std::string arg = argv[i];
		if (arg == "--application" && i + 1 < argc)
			application = argv[++i];
		else
			args.push_back(arg);
	}
	if (args.empty() || application.empty())
	{
		Usage();
		return eExitUsage;
	}

	CSecretServiceStore store(application);
	const std::string& command = args[0];
	if (command == "available" && args.size() == 1)
	{
		if (!store.IsAvailable())
			return Failed(store, "not available");
		std::printf("available: a Secret Service provider with a default collection\n");
		std::printf("session: %s (secrets encrypted on the bus)\n", store.GetSessionAlgorithm().c_str());
		return eExitOK;
	}
	if (command == "keys" && args.size() == 1)
	{
		std::vector<std::string> keys;
		if (!store.ListKeys(keys))
			return Failed(store, "keys");
		std::printf("%zu %s of application \"%s\"\n", keys.size(), keys.size() == 1 ? "item" : "items",
			application.c_str());
		for (const std::string& key : keys)
		{
			std::string value;
			if (store.Get(key, value))
				std::printf("  %s  (%zu bytes)\n", key.c_str(), value.size());
			else
				std::printf("  %s  (not readable: %s)\n", key.c_str(),
					CSecretServiceStore::ErrorName(store.GetLastError()));
			CSecretStore::Wipe(value);
		}
		return eExitOK;
	}
	if (command == "set" && args.size() == 2)
	{
		std::string value;
		if (!ReadSecret("Value: ", value))
		{
			std::fprintf(stderr, "%s: no value given\n", cName);
			return eExitFailed;
		}
		const bool stored = store.Set(args[1], value);
		CSecretStore::Wipe(value);
		if (!stored)
			return Failed(store, "set");
		std::printf("stored: %s\n", store.KeyLabel(args[1]).c_str());
		return eExitOK;
	}
	if (command == "remove" && args.size() == 2)
	{
		if (!store.Remove(args[1]))
			return Failed(store, "remove");
		std::printf("removed (or not there): %s\n", args[1].c_str());
		return eExitOK;
	}
	Usage();
	return eExitUsage;
}
