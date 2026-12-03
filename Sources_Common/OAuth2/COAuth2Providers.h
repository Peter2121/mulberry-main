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

// The OAuth2 provider files in Mulberry (OAUTH2-PLAN.md, section 7, task
// 3.2a): read once at start, before any window or account is opened, after
// their permissions are checked.  No GUI here: the application shows the
// findings and the errors (CMulberryAppOAuth2.cpp) and exits on an error.
//
// The files: the system file (<sysconfdir>/<id>/oauth2-providers.conf.json,
// or the file named by MULBERRY_OAUTH2_SYSTEM_CONFIG), then the user's file
// (~/.config/<id>/oauth2-providers.conf.json) over it.  The permission check
// also covers other files of the user holding secrets (the keyring file).

#ifndef __COAUTH2PROVIDERS__MULBERRY__
#define __COAUTH2PROVIDERS__MULBERRY__

#include "oauth2/Identity.h"
#include "oauth2/Permissions.h"
#include "oauth2/ProviderConfig.h"

#include <string>
#include <vector>

class COAuth2Providers
{
public:
	// The files at their usual places; sysconfdir is the build's
	static oauth2::ConfigFiles DefaultFiles(const oauth2::Identity& identity, const std::string& sysconfdir);

	// The ownership and permission findings of the provider files and of
	// secret_files (files of the user: the keyring).  A missing file gives
	// none.  A system file named explicitly (build tree) is not checked: it
	// is not expected to belong to root.
	static std::vector<oauth2::PermissionIssue> CheckPermissions(const oauth2::ConfigFiles& files,
		const std::vector<std::string>& secret_files);

	// Whether FixPermissions() can repair at least one of the findings
	static bool AnyFixable(const std::vector<oauth2::PermissionIssue>& issues);

	// Repairs the user's files (never the system file): mode 0600, folder
	// 0700 when it is writable by others.  Returns what could not be done.
	static std::vector<std::string> FixPermissions(const oauth2::ConfigFiles& files,
		const std::vector<std::string>& secret_files);

	// The findings as text, one paragraph each, paths shortened with "~"
	static std::string Describe(const std::vector<oauth2::PermissionIssue>& issues);

	// Reads both files (strict parsing).  False on an error, with the
	// message "<file>:<line>:<column>: <problem>"; the previous
	// configuration is then kept.  A missing system file is not an error
	// (SystemFileFound() is false; OAuth2 accounts report it when used).
	static bool Load(const oauth2::ConfigFiles& files, std::string& error);

	static bool Loaded()
		{ return sLoaded; }
	static const oauth2::ConfigFiles& Files()
		{ return sFiles; }
	static const oauth2::ProviderConfig& Get()
		{ return sConfig; }

	// The user file's text as Load() read it (empty: no file), so that a
	// change made to the file meanwhile is not overwritten (task 3.6); and
	// the text Mulberry wrote to it since
	static const std::string& UserText()
		{ return sUserText; }
	static void SetUserText(const std::string& text)
		{ sUserText = text; }

	// The whole file; false when it cannot be read (missing included)
	static bool ReadText(const std::string& path, std::string& text);

private:
	static bool						sLoaded;
	static oauth2::ConfigFiles		sFiles;
	static oauth2::ProviderConfig	sConfig;
	static std::string				sUserText;

	COAuth2Providers() = delete;
};

#endif
