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

// The OAuth2 provider files at start (OAUTH2-PLAN.md, section 7, task
// 3.2a): the dialogs around COAuth2Providers.  Permission findings are
// warnings (Fix Permissions, Continue); an invalid file stops the
// application.  Everything shown is also written on standard error.

#include "CMulberryApp.h"

#include "CAppIdentity.h"
#include "CErrorDialog.h"
#include "COAuth2Providers.h"
#include "CPasswordManagerKeyring.h"

#include "oauth2/Paths.h"

#include <cstdio>
#include <string>
#include <vector>

#ifndef MULBERRY_SYSCONFDIR
#error MULBERRY_SYSCONFDIR must be defined by the build (configure --sysconfdir)
#endif

namespace
{

void PrintFindings(const std::vector<oauth2::PermissionIssue>& issues)
{
	for (const oauth2::PermissionIssue& issue : issues)
	{
		std::fprintf(stderr, "%s: warning: %s: %s\n", CAppIdentity::Get().name.c_str(),
			oauth2::DisplayPath(issue.path).c_str(), issue.problem.c_str());
		if (!issue.advice.empty())
			std::fprintf(stderr, "    %s\n", issue.advice.c_str());
	}
}

// The findings, with Fix Permissions when one of them can be fixed: true
// when it was chosen
bool ShowFindings(const std::vector<oauth2::PermissionIssue>& issues, const std::string& intro,
	const std::vector<std::string>& fix_errors)
{
	PrintFindings(issues);

	const std::string name = CAppIdentity::Get().name;
	std::string text = intro + "\n\n" + COAuth2Providers::Describe(issues);
	if (!fix_errors.empty())
	{
		text += "\n\nNot fixed:";
		for (const std::string& error : fix_errors)
			text += "\n    " + error;
	}
	text += "\n\nWhoever can change these files can send " + name +
		"'s sign-ins and tokens to another server, or read the secrets they hold.";

	const bool fixable = COAuth2Providers::AnyFixable(issues);
	return CErrorDialog::PoseDialogTxt(CErrorDialog::eErrDialog_Caution,
		fixable ? "Fix Permissions" : "Continue", fixable ? "Continue" : NULL, NULL, NULL,
		text.c_str(), fixable ? 2 : 1) == CErrorDialog::eBtn1 && fixable;
}

} // namespace

bool CMulberryApp::LoadOAuth2Providers(bool keyring)
{
	// Once per run (OpenUp() runs again after a refused quit)
	if (COAuth2Providers::Loaded())
		return true;

	const oauth2::ConfigFiles files = COAuth2Providers::DefaultFiles(CAppIdentity::Get(), MULBERRY_SYSCONFDIR);
	std::vector<std::string> secret_files;
	if (keyring)
		secret_files.push_back(CPasswordManagerKeyring::KeyringPath().c_str());

	// Permissions: warnings only.  After a fix, what is left is shown once
	// more, then the application continues.
	std::vector<oauth2::PermissionIssue> issues = COAuth2Providers::CheckPermissions(files, secret_files);
	if (!issues.empty() &&
		ShowFindings(issues, "These files have unsafe ownership or permissions:", std::vector<std::string>()))
	{
		const std::vector<std::string> errors = COAuth2Providers::FixPermissions(files, secret_files);
		issues = COAuth2Providers::CheckPermissions(files, secret_files);
		if (!issues.empty())
		{
			// Nothing more to fix here: Continue only
			for (oauth2::PermissionIssue& issue : issues)
				issue.fixable = false;
			ShowFindings(issues, "These problems remain:", errors);
		}
	}

	// The files: an error stops the application (section 7, "Errors")
	std::string error;
	if (!COAuth2Providers::Load(files, error))
	{
		const std::string name = CAppIdentity::Get().name;
		std::fprintf(stderr, "%s: %s\n", name.c_str(), error.c_str());
		const std::string text = name + " cannot start: an OAuth2 provider file is invalid.\n\n" + error +
			"\n\nCorrect the file, or remove it, then start " + name + " again.";
		CErrorDialog::PoseDialogTxt(CErrorDialog::eErrDialog_Stop, "Quit", NULL, NULL, NULL, text.c_str(), 1);
		return false;
	}

	return true;
}
