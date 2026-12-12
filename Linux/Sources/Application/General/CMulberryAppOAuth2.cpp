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
//
// The accounts' own client secrets at the preferences dialog's OK (task
// 3.2c): COAuth2ClientSecrets decides, the password manager stores.

#include "CMulberryApp.h"

#include "CAppIdentity.h"
#include "CAuthenticator.h"
#include "CErrorDialog.h"
#include "COAuth2ClientSecrets.h"
#include "COAuth2Providers.h"
#include "COAuth2SignInDialog.h"
#include "COAuth2Tokens.h"
#include "CPasswordManagerKeyring.h"
#include "CPreferences.h"
#include "CPreferencesFile.h"
#include "CSecretStore.h"

#include "MainLoop.h"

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

// The OAuth2 accounts of a list, with their authenticators
template <class T> void CollectOAuth2(const std::vector<T*>& list, std::vector<COAuth2ClientSecrets::Account>& accounts,
	std::vector<CAuthenticatorOAuth2*>& authenticators)
{
	for (T* acct : list)
	{
		if (acct == NULL || acct->GetAuthenticatorType() != CAuthenticator::eOAuth2)
			continue;
		CAuthenticatorOAuth2* oauth2 = dynamic_cast<CAuthenticatorOAuth2*>(acct->GetAuthenticator().GetAuthenticator());
		if (oauth2 == NULL)
			continue;

		COAuth2ClientSecrets::Account account;
		account.name = std::string(acct->GetName().c_str()) + " (" + acct->GetServerTypeString() + ")";
		account.settings.provider = oauth2->GetProvider().c_str();
		account.settings.client_id = oauth2->GetClientID().c_str();
		account.settings.tenant = oauth2->GetTenant().c_str();
		account.settings.server = acct->GetServerIP().c_str();
		account.settings.user = oauth2->GetUID().c_str();
		account.typed_secret = oauth2->GetClientSecret().c_str();
		accounts.push_back(account);
		authenticators.push_back(oauth2);
	}
}

void CollectOAuth2(CPreferences& prefs, std::vector<COAuth2ClientSecrets::Account>& accounts,
	std::vector<CAuthenticatorOAuth2*>& authenticators)
{
	CollectOAuth2(prefs.mMailAccounts.GetValue(), accounts, authenticators);
	CollectOAuth2(prefs.mSMTPAccounts.GetValue(), accounts, authenticators);
	CollectOAuth2(prefs.mRemoteAccounts.GetValue(), accounts, authenticators);
	CollectOAuth2(prefs.mSIEVEAccounts.GetValue(), accounts, authenticators);
	CollectOAuth2(prefs.mAddressAccounts.GetValue(), accounts, authenticators);
	CollectOAuth2(prefs.mCalendarAccounts.GetValue(), accounts, authenticators);
}

void WipeAccounts(std::vector<COAuth2ClientSecrets::Account>& accounts)
{
	for (COAuth2ClientSecrets::Account& account : accounts)
		CSecretStore::Wipe(account.typed_secret);
}

} // namespace

// Secrets found in the preferences about to be saved (OAUTH2-PLAN.md, task
// 2.9c): explained (where and what, never the value), then Remove and Save,
// Edit (the save given up, when not quitting) and, for credential shapes
// only (a false alarm is possible), Keep
void CMulberryApp::InstallSecretsCheck()
{
	CPreferencesFile::SetSecretsHandler([](const cdstring& text, bool can_edit, bool can_keep)
	{
		cdstring question = text;
		question += "\n\nRemove and Save takes these parts out of the preferences saved; the rest is saved.";
		if (can_edit)
			question += " Edit saves nothing now: correct the settings in Preferences, then save again "
				"(they are checked again).";
		if (can_keep)
			question += " Keep saves them as they are (only if they are not secrets).";
		const char* buttons[3] = { "Remove and Save", NULL, NULL };
		int index = 1;
		int edit = -1;
		int keep = -1;
		if (can_edit)
		{
			edit = index;
			buttons[index++] = "Edit";
		}
		if (can_keep)
		{
			keep = index;
			buttons[index++] = "Keep";
		}
		const int chosen = CErrorDialog::PoseDialogTxt(CErrorDialog::eErrDialog_Caution, buttons[0], buttons[1],
			buttons[2], NULL, question.c_str(), can_edit ? 2 : 1);
		if (chosen == edit)
			return CPreferencesFile::eSecretsEdit;
		if (chosen == keep)
			return CPreferencesFile::eSecretsKeep;
		return CPreferencesFile::eSecretsRemove;
	});
}

// The token manager asks for a sign-in on its own thread: the dialog is
// shown on the main thread, which that thread waits for (pattern 6.2; the
// main thread never waits for the manager, rule R5)
void CMulberryApp::InstallOAuth2SignIn()
{
	COAuth2Tokens::SetSignInHandler([](const COAuth2Manager::Request& request, std::stop_token stop,
		oauth2::TokenResponse& response, oauth2::TokenError& error)
	{
		auto answer = mx::this_thread::sync_wait(mx::schedule(mulberry::async::Main().GetScheduler())
			| mx::then([&request, &stop, &response, &error]()
			{
				// A sign-in offered (task 5.3: the grant does not include the
				// account's service): asked first
				if (!request.sign_in_reason.empty())
				{
					const std::string provider = request.provider.name.empty() ? request.provider.id :
						request.provider.name;
					const std::string text = request.sign_in_reason + "\n\nSign in again, and allow every "
						"access on " + provider + "'s page?";
					if (CErrorDialog::PoseDialogTxt(CErrorDialog::eErrDialog_Caution, "Sign In", "Cancel", NULL,
						NULL, text.c_str(), 2) != CErrorDialog::eBtn1)
					{
						error = oauth2::TokenError();
						error.kind = oauth2::TokenError::Kind::Cancelled;
						error.message = "cancelled";
						return false;
					}
				}
				return COAuth2SignInDialog::PoseDialog(request, stop, response, error);
			}));
		if (!answer)
		{
			// The main loop finished: the application is quitting
			error = oauth2::TokenError();
			error.kind = oauth2::TokenError::Kind::Cancelled;
			error.message = "cancelled";
			return false;
		}
		return std::get<0>(*answer);
	});
}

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

unsigned long CMulberryApp::OAuth2AccountsUsing(const CPreferences& prefs, const std::string& key)
{
	// Read only: the authenticators are not changed
	std::vector<COAuth2ClientSecrets::Account> accounts;
	std::vector<CAuthenticatorOAuth2*> authenticators;
	CollectOAuth2(const_cast<CPreferences&>(prefs), accounts, authenticators);
	unsigned long count = 0;
	for (const COAuth2ClientSecrets::Account& account : accounts)
	{
		if (COAuth2ClientSecrets::KeyOf(COAuth2Providers::Get(), account.settings) == key)
			++count;
	}
	WipeAccounts(accounts);
	return count;
}

std::set<std::string> CMulberryApp::OAuth2ClientKeysInUse(const CPreferences& prefs)
{
	// Read only: the authenticators are not changed
	std::vector<COAuth2ClientSecrets::Account> accounts;
	std::vector<CAuthenticatorOAuth2*> authenticators;
	CollectOAuth2(const_cast<CPreferences&>(prefs), accounts, authenticators);
	const std::set<std::string> keys = COAuth2ClientSecrets::KeysInUse(COAuth2Providers::Get(), accounts);
	WipeAccounts(accounts);
	return keys;
}

void CMulberryApp::ApplyOAuth2ClientSecrets(CPreferences& prefs, const std::set<std::string>& before)
{
	std::vector<COAuth2ClientSecrets::Account> accounts;
	std::vector<CAuthenticatorOAuth2*> authenticators;
	CollectOAuth2(prefs, accounts, authenticators);
	COAuth2ClientSecrets::Plan plan = COAuth2ClientSecrets::Decide(COAuth2Providers::Get(), before, accounts);
	WipeAccounts(accounts);

	CPasswordManager* manager = CPasswordManager::GetManager();
	std::vector<std::string> problems = plan.refused;

	// Stored: the accounts then forget their copy; not stored: they keep it
	// (the panel says it is not stored yet), and the user is told
	for (COAuth2ClientSecrets::Store& entry : plan.store)
	{
		if (manager != NULL && manager->SetSecret(entry.key.c_str(), entry.secret.c_str()))
		{
			for (size_t index : entry.accounts)
				authenticators[index]->SetClientSecret(cdstring::null_str);
		}
		else
		{
			std::string names;
			for (size_t index : entry.accounts)
				names += (names.empty() ? "" : ", ") + accounts[index].name;
			problems.push_back(names + ": the client secret could not be stored in the keyring" +
				(CPasswordManager::SecretsHeld() ?
					" (it is not changed until the passwords of the preferences file are moved to it)" : "") + ".");
		}
		CSecretStore::Wipe(entry.secret);
	}

	// No longer used by any account
	for (const std::string& key : plan.remove)
	{
		if (manager == NULL || !manager->RemoveSecret(key.c_str()))
			std::fprintf(stderr, "%s: warning: the unused client secret %s could not be removed from the keyring\n",
				CAppIdentity::Get().name.c_str(), key.c_str());
	}

	if (!problems.empty())
	{
		std::string text = "OAuth2 client secrets:";
		for (const std::string& problem : problems)
			text += "\n\n" + problem;
		CErrorDialog::PoseDialogTxt(CErrorDialog::eErrDialog_Caution, "OK", NULL, NULL, NULL, text.c_str(), 1);
	}
}
