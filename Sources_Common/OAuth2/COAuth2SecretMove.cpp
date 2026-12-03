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

#include "COAuth2SecretMove.h"

#include "COAuth2Providers.h"
#include "CSecretStore.h"

#include "oauth2/Paths.h"

#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include <cerrno>
#include <climits>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace
{

std::string SystemError(const std::string& what, const std::string& path)
{
	return what + " " + oauth2::DisplayPath(path) + ": " + std::strerror(errno);
}

bool WriteAll(int fd, const std::string& text)
{
	size_t done = 0;
	while (done < text.size())
	{
		const ssize_t written = ::write(fd, text.data() + done, text.size() - done);
		if (written < 0)
		{
			if (errno == EINTR)
				continue;
			return false;
		}
		done += static_cast<size_t>(written);
	}
	return true;
}

// A new file with the text, mode 0600; never replaces an existing one
bool WriteNew(const std::string& path, const std::string& text, std::string& error)
{
	const int fd = ::open(path.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600);
	if (fd < 0)
	{
		error = SystemError("cannot create", path);
		return false;
	}
	const bool ok = WriteAll(fd, text) && ::fsync(fd) == 0;
	if (!ok)
		error = SystemError("cannot write", path);
	::close(fd);
	if (!ok)
		::unlink(path.c_str());
	return ok;
}

// The text replaces the file's at once: a new file beside it, flushed,
// renamed over it
bool ReplaceAtomically(const std::string& path, const std::string& text, std::string& error)
{
	std::string temp = path + ".tmp-XXXXXX";
	const int fd = ::mkstemp(&temp[0]);
	if (fd < 0)
	{
		error = SystemError("cannot create a file beside", path);
		return false;
	}
	bool ok = ::fchmod(fd, 0600) == 0 && WriteAll(fd, text) && ::fsync(fd) == 0;
	if (!ok)
		error = SystemError("cannot write", temp);
	::close(fd);
	if (ok && ::rename(temp.c_str(), path.c_str()) != 0)
	{
		error = SystemError("cannot replace", path);
		ok = false;
	}
	if (!ok)
		::unlink(temp.c_str());
	return ok;
}

} // namespace

bool COAuth2SecretMove::CanMove(const oauth2::ProviderConfig& config, const COAuth2AccountClient::Settings& settings,
	const std::string& user_file, bool keyring_in_use, std::string& reason)
{
	COAuth2AccountClient::Settings files_client = settings;
	files_client.own_secret = false;
	const COAuth2AccountClient client = COAuth2AccountClient::Describe(config, files_client);
	if (client.mProviderState != COAuth2AccountClient::eProviderFound)
	{
		reason = "The account's provider is not found.";
		return false;
	}
	const oauth2::Provider& provider = *client.mProvider;
	if (client.mClient == COAuth2AccountClient::eClientNone)
	{
		reason = "The account has no client ID.";
		return false;
	}
	if (client.mClientID != provider.client_id)
	{
		reason = "This account has its own client, whose secret is typed here, not kept in the provider files.";
		return false;
	}
	if (provider.client_secret.empty())
	{
		reason = "The provider files hold no secret for this client.";
		return false;
	}
	if (user_file.empty() || provider.client_secret_file != user_file)
	{
		reason = "The secret is in the system provider file, which Mulberry never changes.";
		return false;
	}
	if (!keyring_in_use)
	{
		reason = "No keyring is in use in this session: the secret would be lost when the application quits.";
		return false;
	}
	reason.clear();
	return true;
}

std::string COAuth2SecretMove::BackupName(const std::string& file, std::time_t when)
{
	struct tm local;
	::localtime_r(&when, &local);
	char stamp[32];
	std::strftime(stamp, sizeof(stamp), "%Y%m%d-%H%M%S", &local);
	return file + ".bak-" + stamp;
}

COAuth2SecretMove::Result COAuth2SecretMove::Move(const std::string& user_file, const std::string& read_text,
	const std::string& provider_id, const std::string& client_id, const Backend& backend)
{
	Result result;
	const std::string shown = oauth2::DisplayPath(user_file);

	// 1. Unchanged since it was read; a link is followed, the target written
	std::string current;
	if (!COAuth2Providers::ReadText(user_file, current))
	{
		result.message = SystemError("Cannot read", user_file) + ".";
		return result;
	}
	if (current != read_text)
	{
		result.message = shown + " was changed since the application read it: nothing was moved. "
			"Restart the application to use the file as it is now.";
		return result;
	}
	std::string target = user_file;
	char resolved[PATH_MAX];
	if (::realpath(user_file.c_str(), resolved) != NULL)
		target = resolved;

	// 2. The new text
	std::string new_text;
	std::string secret;
	oauth2::ConfigError config_error;
	if (!oauth2::ClearClientSecret(user_file, current, provider_id, new_text, secret, config_error))
	{
		result.message = config_error.ToString() + ": nothing was moved.";
		return result;
	}

	// 3. The keyring, read back
	const std::string key = secretkeys::ClientSecret(provider_id, client_id);
	std::string read_back;
	const bool stored = backend.set_secret && backend.set_secret(key, secret) &&
		backend.get_secret && backend.get_secret(key, read_back) && read_back == secret;
	CSecretStore::Wipe(read_back);
	CSecretStore::Wipe(secret);
	if (!stored)
	{
		result.message = "The secret could not be stored in the keyring: " + shown + " was not changed.";
		return result;
	}
	result.stored = true;

	// 4. The copy
	const std::time_t now = backend.now ? backend.now() : std::time(nullptr);
	const std::string backup = BackupName(target, now);
	std::string error;
	if (!WriteNew(backup, current, error))
	{
		result.message = "The secret is in the keyring, but " + shown + " was not changed (" + error +
			"): remove its client_secret by hand.";
		return result;
	}
	result.backup = backup;

	// 5. The file
	if (!ReplaceAtomically(target, new_text, error))
	{
		result.message = "The secret is in the keyring, but " + shown + " was not changed (" + error +
			"): remove its client_secret by hand.";
		return result;
	}

	result.moved = true;
	result.new_text = new_text;
	result.message = "The client secret is now in the keyring, and its value in " + shown +
		" is empty. The previous file is kept as " + oauth2::DisplayPath(backup) +
		", which still holds the secret: delete it once the accounts work.";
	return result;
}
