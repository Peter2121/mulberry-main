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

#include "COAuth2Providers.h"

#include "oauth2/Paths.h"

bool COAuth2Providers::sLoaded = false;
oauth2::ConfigFiles COAuth2Providers::sFiles;
oauth2::ProviderConfig COAuth2Providers::sConfig;

namespace
{

// The user's files: the user provider file and the secret files
std::vector<std::string> UserFiles(const oauth2::ConfigFiles& files, const std::vector<std::string>& secret_files)
{
	std::vector<std::string> result;
	if (!files.user_file.empty())
		result.push_back(files.user_file);
	for (const std::string& file : secret_files)
		if (!file.empty())
			result.push_back(file);
	return result;
}

} // namespace

oauth2::ConfigFiles COAuth2Providers::DefaultFiles(const oauth2::Identity& identity, const std::string& sysconfdir)
{
	return oauth2::DefaultConfigFiles(identity, sysconfdir);
}

std::vector<oauth2::PermissionIssue> COAuth2Providers::CheckPermissions(const oauth2::ConfigFiles& files,
	const std::vector<std::string>& secret_files)
{
	std::vector<oauth2::PermissionIssue> issues;
	for (const std::string& file : UserFiles(files, secret_files))
	{
		const std::vector<oauth2::PermissionIssue> found = oauth2::CheckPermissions(file, oauth2::FileRole::User);
		issues.insert(issues.end(), found.begin(), found.end());
	}
	if (!files.system_file.empty() && !files.system_file_explicit)
	{
		const std::vector<oauth2::PermissionIssue> found =
			oauth2::CheckPermissions(files.system_file, oauth2::FileRole::System);
		issues.insert(issues.end(), found.begin(), found.end());
	}
	return issues;
}

bool COAuth2Providers::AnyFixable(const std::vector<oauth2::PermissionIssue>& issues)
{
	for (const oauth2::PermissionIssue& issue : issues)
		if (issue.fixable)
			return true;
	return false;
}

std::vector<std::string> COAuth2Providers::FixPermissions(const oauth2::ConfigFiles& files,
	const std::vector<std::string>& secret_files)
{
	std::vector<std::string> errors;
	for (const std::string& file : UserFiles(files, secret_files))
	{
		// Only files with something to fix: FixPermissions() refuses a
		// symbolic link even when it is acceptable
		bool fixable = false;
		for (const oauth2::PermissionIssue& issue : oauth2::CheckPermissions(file, oauth2::FileRole::User))
			fixable = fixable || issue.fixable;
		if (!fixable)
			continue;

		std::string error;
		if (!oauth2::FixPermissions(file, error))
			errors.push_back(oauth2::DisplayPath(error));
	}
	return errors;
}

std::string COAuth2Providers::Describe(const std::vector<oauth2::PermissionIssue>& issues)
{
	std::string text;
	for (const oauth2::PermissionIssue& issue : issues)
	{
		if (!text.empty())
			text += "\n\n";
		text += oauth2::DisplayPath(issue.path) + ": " + issue.problem;
		if (!issue.advice.empty())
			text += "\n    " + (issue.fixable ? std::string() : std::string("by hand: ")) + issue.advice;
	}
	return text;
}

bool COAuth2Providers::Load(const oauth2::ConfigFiles& files, std::string& error)
{
	oauth2::ProviderConfig config;
	oauth2::ConfigError config_error;
	if (!config.Load(files, config_error))
	{
		error = config_error.ToString();
		return false;
	}

	sFiles = files;
	sConfig = config;
	sLoaded = true;
	return true;
}
