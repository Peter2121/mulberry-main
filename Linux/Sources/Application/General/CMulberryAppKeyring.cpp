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

// Choosing the secret store at start (OAUTH2-PLAN.md, task 2.5b): the
// dialogs of the sequence run by secretstore::ChooseStore()
// (CSecretStoreChoice.h), and what each outcome does.

#include "CMulberryApp.h"

#include "CAppIdentity.h"
#include "CErrorDialog.h"
#include "CErrorHandler.h"
#include "CKeyringPassphraseDialog.h"
#include "CPasswordManagerKeyring.h"
#include "CPasswordManagerMemory.h"
#include "CPreferences.h"
#include "CPreferencesFile.h"
#include "CSecretStoreChoice.h"
#ifdef HAVE_SECRET_SERVICE
#include "CPasswordManagerSecretService.h"
#endif

#include <cstdio>
#include <cstring>
#include <memory>

namespace
{

cdstring AppName()
{
	return CAppIdentity::Get().name.c_str();
}

void WipeText(cdstring& text)
{
	if (text.length())
		::memset(text.c_str_mod(), 0, text.length());
	text = cdstring::null_str;
}

// The facts and the dialogs of one run of the sequence
class StartChoice : public secretstore::ChoiceFacts, public secretstore::ChoiceDialogs
{
public:
	StartChoice() : mLast(secretstore::SystemState::NotSupported) {}

#ifdef HAVE_SECRET_SERVICE
	// The system keyring's manager, created by the first probe
	std::unique_ptr<CPasswordManagerSecretService> mSystem;
#endif

	virtual bool KeyringFileExists()
	{
		return CPasswordManagerKeyring::KeyringFileExists();
	}

	virtual secretstore::SystemState ProbeSystem()
	{
#ifdef HAVE_SECRET_SERVICE
		if (!mSystem)
			mSystem.reset(new CPasswordManagerSecretService);
		mLast = mSystem->Probe(mReason);
#else
		mLast = secretstore::SystemState::NotSupported;
#endif
		return mLast;
	}

	virtual secretstore::FirstStartAnswer AskFirstStart()
	{
		const cdstring name = AppName();
		cdstring text = cdstring("Where should ") + name + " store passwords and tokens?\n\n"
			"In the system keyring (gnome-keyring, KWallet, KeePassXC...), or in a " + name +
			" keyring protected by a passphrase.  Without a keyring, passwords are asked again at each start.";
		const cdstring keyring = name + " Keyring";
		switch (CErrorDialog::PoseDialogTxt(CErrorDialog::eErrDialog_Caution, "System Keyring",
			"Continue Without Keyring", keyring, NULL, text))
		{
		case CErrorDialog::eBtn1:
			return secretstore::FirstStartAnswer::SystemKeyring;
		case CErrorDialog::eBtn3:
			return secretstore::FirstStartAnswer::AppKeyring;
		default:
			return secretstore::FirstStartAnswer::NoKeyring;
		}
	}

	virtual secretstore::KeyringAnswer AskAppKeyringOrNone()
	{
		const cdstring name = AppName();
		cdstring text;
		if (mLast == secretstore::SystemState::Locked)
			text = cdstring("The system keyring stays locked.  Store passwords and tokens in a ") + name +
				" keyring protected by a passphrase instead?\n\nIf the system keyring holds " + name +
				"'s passwords, continue without keyring, then unlock it and start " + name + " again.";
		else
			text = cdstring("This ") + name + " is built without the system keyring.  Store passwords and tokens in a " +
				name + " keyring protected by a passphrase?";
		const cdstring keyring = name + " Keyring";
		return CErrorDialog::PoseDialogTxt(CErrorDialog::eErrDialog_Caution, keyring, "Continue Without Keyring",
			NULL, NULL, text) == CErrorDialog::eBtn1 ? secretstore::KeyringAnswer::AppKeyring :
			secretstore::KeyringAnswer::NoKeyring;
	}

	virtual secretstore::NotAnsweringAnswer AskSystemNotAnswering()
	{
		const cdstring name = AppName();
		cdstring text = "No system keyring is answering";
		if (mReason.length())
			text += cdstring(" (") + mReason + ")";
		text += cdstring(".\n\nIf you keep ") + name + "'s passwords in one (KeePassXC...), start it and choose Retry.";
		const cdstring keyring = name + " Keyring";
		switch (CErrorDialog::PoseDialogTxt(CErrorDialog::eErrDialog_Caution, "Retry", "Continue Without Keyring",
			keyring, NULL, text))
		{
		case CErrorDialog::eBtn1:
			return secretstore::NotAnsweringAnswer::Retry;
		case CErrorDialog::eBtn3:
			return secretstore::NotAnsweringAnswer::AppKeyring;
		default:
			return secretstore::NotAnsweringAnswer::NoKeyring;
		}
	}

	virtual bool UnlockSystem()
	{
#ifdef HAVE_SECRET_SERVICE
		return mSystem && mSystem->Unlock();
#else
		return false;
#endif
	}

private:
	secretstore::SystemState	mLast;
	cdstring					mReason;
};

} // namespace

// A keyring opened with a passphrase that misses the policy (task 2.5c):
// Continue, or a new passphrase; asked again at each start while weak
void CMulberryApp::WeakPassphrase(CPasswordManagerKeyring& manager, unsigned missing)
{
	const cdstring name = AppName();
	cdstring rules = secretstore::PassphraseMessage(missing).c_str();
	cdstring text = cdstring("The passphrase of the ") + name + " keyring does not meet the current policy: " +
		rules + "\n\nThe keyring can be used as it is, but a stronger passphrase protects your passwords better.";
	if (CErrorDialog::PoseDialogTxt(CErrorDialog::eErrDialog_Caution, "Change Passphrase", "Continue", NULL, NULL,
		text) != CErrorDialog::eBtn1)
		return;

	cdstring passphrase;
	if (!CKeyringPassphraseDialog::PoseDialog(CKeyringPassphraseDialog::eChange, passphrase))
		return;		// cancelled: the old passphrase stays
	const bool changed = manager.ChangePassphrase(passphrase);
	WipeText(passphrase);
	if (changed)
		std::fprintf(stderr, "%s: the %s keyring passphrase was changed\n", name.c_str(), name.c_str());
	else
		CErrorDialog::PoseDialogTxt(CErrorDialog::eErrDialog_Stop, "OK", NULL, NULL, NULL,
			"The keyring file could not be written: its passphrase is unchanged.", 1);
}

// The keyring file's passphrase, asked until it opens: false for Quit
bool CMulberryApp::OpenKeyringFile()
{
	CPasswordManagerKeyring::MakePasswordManagerKeyring();
	CPasswordManagerKeyring* manager = CPasswordManagerKeyring::GetKeyRingManager();
	if (manager == NULL)
		return true;
	for (;;)
	{
		cdstring passphrase;
		if (!CKeyringPassphraseDialog::PoseDialog(CKeyringPassphraseDialog::eOpen, passphrase))
			return false;
		const bool opened = manager->SetPassphrase(passphrase);
		const unsigned missing = secretstore::CheckPassphrase(passphrase.c_str());
		WipeText(passphrase);
		if (opened)
		{
			if (missing != 0)
				WeakPassphrase(*manager, missing);
			return true;
		}
		CErrorHandler::PutStopAlertRsrc("Alerts::General::KeyringUnreadable");
	}
}

// Passwords read from the preferences file (task 2.7): moved to the keyring
// in use if the user agrees; otherwise used for this session, and the file
// is not written (CPreferencesFile::SavePrefs) so that none is lost.  False
// when the user chose Quit (no keyring in use).
bool CMulberryApp::MigrateStoredPasswords()
{
	if (sCurrentPrefsFile == NULL || sCurrentPrefsFile->PasswordsHeld() == 0)
		return true;
	const unsigned long count = sCurrentPrefsFile->PasswordsHeld();
	const cdstring name = AppName();
	const cdstring explanation = CPasswordManager::StoredPasswordsExplanation(count);

	// No keyring: nothing to move them to; nothing changes in the store for
	// this session either (decided 2026-11-30)
	if (!CPasswordManager::KeyringInUse())
	{
		cdstring text = cdstring("No keyring is in use in this session, so the passwords cannot be moved now.\n\n") +
			explanation;
		CPasswordManager::HoldSecrets(true);
		return CErrorDialog::PoseDialogTxt(CErrorDialog::eErrDialog_Caution, "Continue", "Quit", NULL, NULL, text) ==
			CErrorDialog::eBtn1;
	}

	CPasswordManager* manager = CPasswordManager::GetManager();
	const cdstring where = manager->Description() == "system" ? cdstring("the system keyring") :
		cdstring("the ") + name + " keyring";
	cdstring text = name + " no longer keeps passwords in the preferences file, but " + cdstring(count) +
		" saved passwords are still in it, scrambled, not encrypted. This is a serious security problem, "
		"impacting your accounts.\n\nMove them to " + where + " now? The preferences file is then written again "
		"without them.";
	if (CErrorDialog::PoseDialogTxt(CErrorDialog::eErrDialog_Caution, "Move to Keyring", "Not Now", NULL, NULL, text) ==
		CErrorDialog::eBtn1)
	{
		CPasswordManager::HoldSecrets(false);
		const unsigned long failed = manager->MovePasswords(*sCurrentPrefsFile->GetPrefs());
		if (failed == 0)
		{
			// Written at once when local; a remote file at its next save.
			// A remote save writes only what changed: the account lists are
			// marked changed, so that their old entries (with the
			// passwords) are written again, even by a partial save
			sCurrentPrefsFile->PasswordsMoved();
			if (!sCurrentPrefsFile->IsRemote())
				sCurrentPrefsFile->SavePrefs(false, true);
			else
			{
				CPreferences* prefs = sCurrentPrefsFile->GetPrefs();
				prefs->mMailAccounts.SetDirty();
				prefs->mSMTPAccounts.SetDirty();
				prefs->mRemoteAccounts.SetDirty();
				prefs->mSIEVEAccounts.SetDirty();
				prefs->mAddressAccounts.SetDirty();
				prefs->mCalendarAccounts.SetDirty();
			}
			std::fprintf(stderr, "%s: %lu passwords moved from the preferences file to %s\n", name.c_str(), count,
				where.c_str());
			return true;
		}
		cdstring error = cdstring(failed) + " of the passwords could not be stored in " + where +
			": the preferences file is not changed.";
		CErrorDialog::PoseDialogTxt(CErrorDialog::eErrDialog_Stop, "OK", NULL, NULL, NULL, error, 1);
	}

	// Not now: used for this session, the file not written, and nothing
	// changes in the keyring until the migration (decided 2026-11-30: the
	// passwords used to log in would otherwise be stored there by 2.6)
	CPasswordManager::HoldSecrets(true);
	CErrorDialog::PoseDialogTxt(CErrorDialog::eErrDialog_Caution, "OK", NULL, NULL, NULL, explanation, 1);
	return true;
}

// The sequence of task 2.5 (CSecretStoreChoice.h): false when the user
// chose Quit
bool CMulberryApp::ChooseSecretStore()
{
	const cdstring name = AppName();
	for (;;)
	{
		StartChoice choice;
		const secretstore::Outcome outcome = secretstore::ChooseStore(choice, choice);
		switch (outcome)
		{
		case secretstore::Outcome::UseKeyringFile:
			if (!OpenKeyringFile())
				return false;
			std::fprintf(stderr, "%s: secrets in the %s keyring file\n", name.c_str(), name.c_str());
			return true;

#ifdef HAVE_SECRET_SERVICE
		case secretstore::Outcome::UseSystem:
		case secretstore::Outcome::ChooseSystem:
		{
			if (outcome == secretstore::Outcome::ChooseSystem)
			{
				cdstring reason;
				if (!choice.mSystem->WriteMarker(reason))
				{
					// Used anyway for this session: the question comes again
					// at the next start
					cdstring text = cdstring("The system keyring could not record that ") + name +
						" uses it (" + reason + ").  It is used for this session; the question comes again at the next start.";
					CErrorDialog::PoseDialogTxt(CErrorDialog::eErrDialog_Caution, "OK", NULL, NULL, NULL, text, 1);
				}
			}
			const std::string algorithm = choice.mSystem->GetSessionAlgorithm();
			CPasswordManagerSecretService::Activate(choice.mSystem);
			std::fprintf(stderr, "%s: secrets in the system keyring (encrypted session: %s)\n", name.c_str(),
				algorithm.c_str());
			return true;
		}
#else
		case secretstore::Outcome::UseSystem:
		case secretstore::Outcome::ChooseSystem:
			// Never: the system keyring is not built in
			break;
#endif

		case secretstore::Outcome::CreateKeyringFile:
		{
			cdstring passphrase;
			if (!CKeyringPassphraseDialog::PoseDialog(CKeyringPassphraseDialog::eCreate, passphrase))
				continue;		// cancelled: the choice again
			const bool created = CPasswordManagerKeyring::CreateKeyring(passphrase);
			WipeText(passphrase);
			if (!created)
			{
				CErrorHandler::PutStopAlertRsrc("Alerts::General::KeyringNotCreated");
				continue;
			}
			std::fprintf(stderr, "%s: a new %s keyring file was created\n", name.c_str(), name.c_str());
			return true;
		}

		case secretstore::Outcome::NoKeyring:
			break;
		}

		// No keyring: secrets in memory for this session
		CPasswordManagerMemory::MakePasswordManagerMemory();
		std::fprintf(stderr, "%s: no keyring chosen: secrets are kept in memory for this session only\n",
			name.c_str());
		return true;
	}
}
