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

#include "CPrefsAuthOAuth2.h"

#include "CAuthenticator.h"
#include "CErrorDialog.h"
#include "CINETAccount.h"
#include "COAuth2AccountClient.h"
#include "CMulberryApp.h"
#include "COAuth2Providers.h"
#include "COAuth2SecretMove.h"
#include "COAuth2Tokens.h"
#include "CPreferencesDialog.h"
#include "CPasswordManager.h"
#include "CTextField.h"
#include "CTextInput.h"

#include "TPopupMenu.h"

#include "oauth2/Paths.h"

#include <JXStaticText.h>
#include <JXTextButton.h>

#include <cassert>
#include <cstring>

namespace
{

// A menu item's text: the menu syntax characters of JXTextMenu removed
std::string MenuText(const std::string& text)
{
	std::string result = text;
	for (char& c : result)
	{
		if (c == '|' || c == '%')
			c = ' ';
	}
	return result;
}

} // namespace

void CPrefsAuthOAuth2::OnCreate()
{
	JXStaticText* label = new JXStaticText("E-mail:", this,
		JXWidget::kHElastic, JXWidget::kVElastic, 10,7, 65,20);
	assert(label != NULL);

	mUser = new CTextInputField(this,
		JXWidget::kHElastic, JXWidget::kVElastic, 80,5, 340,20);
	assert(mUser != NULL);
	mUser->ShouldBroadcastAllTextChanged(kTrue);

	label = new JXStaticText("Provider:", this,
		JXWidget::kHElastic, JXWidget::kVElastic, 10,35, 65,20);
	assert(label != NULL);

	mProviderPopup = new HPopupMenu("", this,
		JXWidget::kHElastic, JXWidget::kVElastic, 80,32, 150,20);
	assert(mProviderPopup != NULL);

	// Which provider Automatic chose
	mChosen = new JXStaticText("", this,
		JXWidget::kHElastic, JXWidget::kVElastic, 240,35, 180,20);
	assert(mChosen != NULL);

	// Where the client and its secret come from
	mClientInfo = new JXStaticText("", kTrue, kFalse, NULL, this,
		JXWidget::kHElastic, JXWidget::kVElastic, 10,62, 410,100);
	assert(mClientInfo != NULL);

	mClientBtn = new JXTextButton("Client Settings...", this,
		JXWidget::kFixedLeft, JXWidget::kFixedTop, 10,168, 150,25);
	assert(mClientBtn != NULL);

	// The sign-in in the browser, without connecting to the account's
	// server (task 3.4)
	mSignInBtn = new JXTextButton("Sign In Now", this,
		JXWidget::kFixedLeft, JXWidget::kFixedTop, 170,168, 150,25);
	assert(mSignInBtn != NULL);

	// The refresh token removed, and revoked where the provider can (task 6.5)
	mSignOutBtn = new JXTextButton("Sign Out", this,
		JXWidget::kFixedLeft, JXWidget::kFixedTop, 330,168, 90,25);
	assert(mSignOutBtn != NULL);

	BuildProviderPopup(COAuth2AccountClient::cAutomatic);

	ListenTo(mUser);
	ListenTo(mProviderPopup);
	ListenTo(mClientBtn);
	ListenTo(mSignInBtn);
	ListenTo(mSignOutBtn);
}

CPrefsAuthOAuth2::~CPrefsAuthOAuth2()
{
	// A sign-in still waited for: its answer is no longer wanted
	*mSelf = NULL;
	mSignInStop.request_stop();
}

void CPrefsAuthOAuth2::SetAccount(const CINETAccount* account)
{
	mServer = account->GetServerIP();
	mGroups = COAuth2Tokens::ScopeGroups(account);
}

void CPrefsAuthOAuth2::SetAuth(CAuthenticator* auth)
{
	// Called for the OAuth2 panel only (CPrefsAccountAuth::SetAuthPanel)
	CAuthenticatorOAuth2* oauth2 = dynamic_cast<CAuthenticatorOAuth2*>(auth);
	if (oauth2 == NULL)
		return;

	{
		StStopListening _no_listen(this);
		mUser->SetText(oauth2->GetUID());
		BuildProviderPopup(oauth2->GetProvider().c_str());
	}
	mClient.mClientID = oauth2->GetClientID();
	mClient.mClientSecret = oauth2->GetClientSecret();
	mClient.mTenant = oauth2->GetTenant();
	mInKeyring.clear();		// looked up again: OK may have stored or removed some
	Refresh();
}

void CPrefsAuthOAuth2::UpdateAuth(CAuthenticator* auth)
{
	CAuthenticatorOAuth2* oauth2 = dynamic_cast<CAuthenticatorOAuth2*>(auth);
	if (oauth2 == NULL)
		return;

	cdstring user(mUser->GetText());
	oauth2->SetUID(user);		// cleaned by the authenticator
	oauth2->SetProvider(CurrentProvider().c_str());
	oauth2->SetClientID(mClient.mClientID);
	oauth2->SetClientSecret(mClient.mClientSecret);
	oauth2->SetTenant(mClient.mTenant);
}

void CPrefsAuthOAuth2::UpdateItems(bool enable)
{
	mEnabled = enable;
	if (enable)
	{
		mUser->Activate();
		mProviderPopup->Activate();
		mClientBtn->Activate();
	}
	else
	{
		mUser->Deactivate();
		mProviderPopup->Deactivate();
		mClientBtn->Deactivate();
	}
	UpdateSignInButton();
}

void CPrefsAuthOAuth2::UpdateSignInButton()
{
	if (mEnabled && !mSigningIn)
	{
		mSignInBtn->Activate();
		mSignOutBtn->Activate();
	}
	else
	{
		mSignInBtn->Deactivate();
		mSignOutBtn->Deactivate();
	}
}

void CPrefsAuthOAuth2::Receive(JBroadcaster* sender, const Message& message)
{
	if ((sender == mUser && message.Is(JTextEditor::kTextChanged)) ||
		(sender == mProviderPopup && message.Is(JXMenu::kItemSelected)))
	{
		Refresh();
		return;
	}
	if (sender == mClientBtn && message.Is(JXButton::kPushed))
	{
		OnClientSettings();
		return;
	}
	if (sender == mSignInBtn && message.Is(JXButton::kPushed))
	{
		OnSignInNow();
		return;
	}
	if (sender == mSignOutBtn && message.Is(JXButton::kPushed))
	{
		OnSignOut();
		return;
	}
	CPrefsAuthPanel::Receive(sender, message);
}

void CPrefsAuthOAuth2::BuildProviderPopup(const std::string& chosen)
{
	mChoices = COAuth2AccountClient::Choices(COAuth2Providers::Get(), chosen);

	cdstring items;
	JIndex value = 1;
	for (size_t i = 0; i < mChoices.size(); ++i)
	{
		if (i != 0)
			items += " |";
		items += MenuText(mChoices[i].second).c_str();
		items += " %r";
		if (mChoices[i].first == chosen)
			value = i + 1;
	}
	mProviderPopup->RemoveAllItems();
	mProviderPopup->SetMenuItems(items);
	mProviderPopup->SetUpdateAction(JXMenu::kDisableNone);
	mProviderPopup->SetValue(value);
}

std::string CPrefsAuthOAuth2::CurrentProvider() const
{
	const JIndex value = mProviderPopup->GetValue();
	if (value >= 1 && value <= mChoices.size())
		return mChoices[value - 1].first;
	return COAuth2AccountClient::cAutomatic;
}

void CPrefsAuthOAuth2::GetSettings(COAuth2AccountClient::Settings& settings) const
{
	settings.provider = CurrentProvider();
	settings.client_id = mClient.mClientID.c_str();
	settings.tenant = mClient.mTenant.c_str();
	settings.own_secret = !mClient.mClientSecret.empty();
	settings.server = mServer.c_str();
	cdstring user(mUser->GetText());
	settings.user = textinput::SingleLine(user.c_str());
}

// Whether the keyring holds the client's secret: looked up once per key
// while the panel shows the account (the system keyring is a D-Bus call)
bool CPrefsAuthOAuth2::InKeyring(const std::string& provider, const std::string& client_id)
{
	const cdstring key = CPasswordManager::ClientSecretKey(provider.c_str(), client_id.c_str());
	const std::map<std::string, bool>::const_iterator found = mInKeyring.find(key.c_str());
	if (found != mInKeyring.end())
		return found->second;

	cdstring secret;
	CPasswordManager* manager = CPasswordManager::GetManager();
	const bool stored = !key.empty() && manager != NULL && manager->GetSecret(key, secret);
	if (secret.length())
		::memset(secret.c_str_mod(), 0, secret.length());
	mInKeyring[key.c_str()] = stored;
	return stored;
}

void CPrefsAuthOAuth2::Refresh()
{
	COAuth2AccountClient::Settings settings;
	GetSettings(settings);
	const COAuth2AccountClient client = COAuth2AccountClient::Describe(COAuth2Providers::Get(), settings,
		[this](const std::string& provider, const std::string& client_id)
		{ return InKeyring(provider, client_id); });
	mChosen->SetText(client.ProviderText().c_str());
	mClientInfo->SetText(client.ClientText(settings, COAuth2Providers::Files().system_file,
		!CPasswordManager::KeyringInUse()).c_str());
}

void CPrefsAuthOAuth2::OnClientSettings()
{
	// Whether a secret of the client is stored already (no secret typed)
	COAuth2AccountClient::Settings settings;
	GetSettings(settings);
	settings.own_secret = false;
	const COAuth2AccountClient client = COAuth2AccountClient::Describe(COAuth2Providers::Get(), settings,
		[this](const std::string& provider, const std::string& client_id)
		{ return InKeyring(provider, client_id); });

	// Moving the provider files' secret to the keyring (task 3.6)
	CPrefsOAuth2ClientDialog::SMove move;
	if (CPasswordManager::SecretsHeld())
		move.mReason = "The keyring is not changed until the passwords still in the preferences file are moved to it.";
	else
		move.mPossible = COAuth2SecretMove::CanMove(COAuth2Providers::Get(), settings,
			COAuth2Providers::Files().user_file, CPasswordManager::KeyringInUse(), move.mReason);
	if (move.mPossible && client.mSecret == COAuth2AccountClient::eSecretKeyring)
	{
		move.mPossible = false;
		move.mReason = "The keyring already holds this client's secret.";
	}
	const oauth2::Provider* provider = client.mProvider;
	if (move.mPossible && provider != NULL)
		move.mAction = [this, provider]() { return MoveClientSecret(*provider); };

	bool moved = false;
	const bool ok = CPrefsOAuth2ClientDialog::PoseDialog(client.mProvider, mClient,
		client.mSecret == COAuth2AccountClient::eSecretKeyring, move, moved);
	if (moved)
		mInKeyring.clear();		// looked up again
	if (ok || moved)
		Refresh();
}

// Asks, moves, reports; true when the keyring holds the secret afterwards
bool CPrefsAuthOAuth2::MoveClientSecret(const oauth2::Provider& provider)
{
	const std::string name = provider.name.empty() ? provider.id : provider.name;
	const std::string& user_file = COAuth2Providers::Files().user_file;
	const std::string key = CPasswordManager::ClientSecretKey(provider.id.c_str(), provider.client_id.c_str()).c_str();

	// The secret belongs to the client: every account using it is concerned
	unsigned long accounts = 0;
	if (CPreferencesDialog::sPrefsDlog != NULL && CPreferencesDialog::sPrefsDlog->GetCopyPrefs() != NULL)
		accounts = CMulberryApp::OAuth2AccountsUsing(*CPreferencesDialog::sPrefsDlog->GetCopyPrefs(), key);
	std::string users = accounts > 1 ? "the " + std::to_string(accounts) + " accounts using this client" :
		std::string("every account using this client");
	std::string text = "Move the secret of the client " + provider.client_id + " of " + name + " from " +
		oauth2::DisplayPath(user_file) + " to the keyring?\n\n"
		"The secret belongs to the client, not to this account: " + users +
		" will all read it from the keyring. This is done at once, not at OK. A copy of the file is saved "
		"first; in the file, only the secret's value is emptied.";
	if (CErrorDialog::PoseDialogTxt(CErrorDialog::eErrDialog_Caution, "Move", "Cancel", NULL, NULL,
			text.c_str(), 2) != CErrorDialog::eBtn1)
		return false;

	COAuth2SecretMove::Backend backend;
	backend.set_secret = [](const std::string& secret_key, const std::string& value)
	{
		CPasswordManager* manager = CPasswordManager::GetManager();
		return manager != NULL && manager->SetSecret(secret_key.c_str(), value.c_str());
	};
	backend.get_secret = [](const std::string& secret_key, std::string& value)
	{
		CPasswordManager* manager = CPasswordManager::GetManager();
		cdstring stored;
		if (manager == NULL || !manager->GetSecret(secret_key.c_str(), stored))
			return false;
		value = stored.c_str();
		if (stored.length())
			::memset(stored.c_str_mod(), 0, stored.length());
		return true;
	};
	const COAuth2SecretMove::Result result = COAuth2SecretMove::Move(user_file, COAuth2Providers::UserText(),
		provider.id, provider.client_id, backend);
	if (result.moved)
		COAuth2Providers::SetUserText(result.new_text);
	CErrorDialog::PoseDialogTxt(result.moved ? CErrorDialog::eErrDialog_Note : CErrorDialog::eErrDialog_Caution,
		"OK", NULL, NULL, NULL, result.message.c_str(), 1, !result.moved);
	return result.stored;
}

// The settings shown, not yet saved, are used: the refresh token is stored
// at once (it belongs to the provider and the user, not to the preferences)
// The request of the settings shown (not yet saved): false, after saying
// why, when there is none
bool CPrefsAuthOAuth2::MakeRequest(COAuth2Manager::Request& request)
{
	COAuth2AccountClient::Settings settings;
	GetSettings(settings);
	if (settings.user.empty())
	{
		CErrorDialog::PoseDialogTxt(CErrorDialog::eErrDialog_Caution, "OK", NULL, NULL, NULL,
			"Enter the account's e-mail address first.", 1);
		return false;
	}

	const COAuth2AccountClient::SecretLookup keyring = [](const std::string& provider, const std::string& client_id,
		std::string& secret)
	{
		CPasswordManager* manager = CPasswordManager::GetManager();
		cdstring stored;
		if (manager == NULL || !manager->GetSecret(CPasswordManager::ClientSecretKey(provider.c_str(),
				client_id.c_str()), stored))
			return false;
		secret = stored.c_str();
		if (stored.length())
			::memset(stored.c_str_mod(), 0, stored.length());
		return true;
	};
	std::string error;
	if (!COAuth2AccountClient::MakeRequest(COAuth2Providers::Get(), settings, mClient.mClientSecret.c_str(), keyring,
			mGroups, request, error))
	{
		CErrorDialog::PoseDialogTxt(CErrorDialog::eErrDialog_Caution, "OK", NULL, NULL, NULL, error.c_str(), 1);
		return false;
	}
	return true;
}

void CPrefsAuthOAuth2::OnSignInNow()
{
	if (mSigningIn)
		return;

	COAuth2Manager::Request request;
	if (!MakeRequest(request))
		return;

	const std::string provider = request.provider.name.empty() ? request.provider.id : request.provider.name;
	const std::string user = request.user;
	const std::shared_ptr<CPrefsAuthOAuth2*> self = mSelf;
	mSignInStop = std::stop_source();
	if (!COAuth2Tokens::GetAccessTokenAsync(request, true, mSignInStop.get_token(),
			[self, provider, user](const COAuth2Manager::Result& result)
			{
				if (*self != NULL)
					(*self)->SignInDone(result, provider, user);
			}))
		return;
	mSigningIn = true;
	UpdateSignInButton();
}

void CPrefsAuthOAuth2::SignInDone(const COAuth2Manager::Result& result, const std::string& provider,
	const std::string& user)
{
	mSigningIn = false;
	UpdateSignInButton();

	switch (result.status)
	{
	case COAuth2Manager::eOK:
	{
		const std::string text = "Signed in to " + provider + " as " + user + ".";
		CErrorDialog::PoseDialogTxt(CErrorDialog::eErrDialog_Note, "OK", NULL, NULL, NULL, text.c_str(), 1, false);
		break;
	}
	case COAuth2Manager::eCancelled:
		break;
	default:
		CErrorDialog::PoseDialogTxt(CErrorDialog::eErrDialog_Caution, "OK", NULL, NULL, NULL,
			result.message.c_str(), 1);
		break;
	}
}

// Sign Out (task 6.5): asked first (where the provider can revoke the grant:
// on this computer only, or also revoked), then done by the token manager on an
// I/O thread (it may wait for a refresh in progress, and the revocation is
// a request); its answer is shown
void CPrefsAuthOAuth2::OnSignOut()
{
	if (mSigningIn)
		return;

	COAuth2Manager::Request request;
	if (!MakeRequest(request))
		return;

	const std::string provider = request.provider.name.empty() ? request.provider.id : request.provider.name;
	const bool can_revoke = !request.provider.revocation_endpoint.empty();
	std::string question = "Sign out " + request.user + " from " + provider + "?\n\n";
	if (can_revoke)
		question += "Sign Out removes the authorization from this computer only: it stays granted at " + provider +
			". Sign Out and Revoke also revokes it at " + provider + ".";
	else
		question += "The authorization is removed from this computer.";
	question += " Every account of " + request.user + " at " + provider + " asks to sign in again at its next connection.";
	bool revoke = false;
	if (can_revoke)
	{
		switch (CErrorDialog::PoseDialogTxt(CErrorDialog::eErrDialog_Caution, "Sign Out", "Sign Out and Revoke",
				"Cancel", NULL, question.c_str(), 3))
		{
		case CErrorDialog::eBtn1:
			break;
		case CErrorDialog::eBtn2:
			revoke = true;
			break;
		default:
			return;
		}
	}
	else if (CErrorDialog::PoseDialogTxt(CErrorDialog::eErrDialog_Caution, "Sign Out", "Cancel", NULL, NULL,
			question.c_str(), 2) != CErrorDialog::eBtn1)
		return;

	const std::shared_ptr<CPrefsAuthOAuth2*> self = mSelf;
	mSignInStop = std::stop_source();
	if (!COAuth2Tokens::SignOutAsync(request, revoke, mSignInStop.get_token(),
			[self](const COAuth2Manager::Result& result)
			{
				if (*self != NULL)
					(*self)->SignOutDone(result);
			}))
		return;
	mSigningIn = true;
	UpdateSignInButton();
}

void CPrefsAuthOAuth2::SignOutDone(const COAuth2Manager::Result& result)
{
	mSigningIn = false;
	UpdateSignInButton();

	switch (result.status)
	{
	case COAuth2Manager::eOK:
		CErrorDialog::PoseDialogTxt(CErrorDialog::eErrDialog_Note, "OK", NULL, NULL, NULL, result.message.c_str(), 1,
			false);
		break;
	case COAuth2Manager::eCancelled:
		break;
	default:
		CErrorDialog::PoseDialogTxt(CErrorDialog::eErrDialog_Caution, "OK", NULL, NULL, NULL,
			result.message.c_str(), 1);
		break;
	}
}
