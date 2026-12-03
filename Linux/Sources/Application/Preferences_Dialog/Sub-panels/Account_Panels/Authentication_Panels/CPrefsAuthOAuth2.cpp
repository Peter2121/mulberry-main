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
#include "COAuth2AccountClient.h"
#include "COAuth2Providers.h"
#include "CPasswordManager.h"
#include "CTextField.h"

#include "TPopupMenu.h"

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

	BuildProviderPopup(COAuth2AccountClient::cAutomatic);

	ListenTo(mUser);
	ListenTo(mProviderPopup);
	ListenTo(mClientBtn);
}

void CPrefsAuthOAuth2::SetServer(const cdstring& server)
{
	mServer = server;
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
	user.trimspace();
	oauth2->SetUID(user);
	oauth2->SetProvider(CurrentProvider().c_str());
	oauth2->SetClientID(mClient.mClientID);
	oauth2->SetClientSecret(mClient.mClientSecret);
	oauth2->SetTenant(mClient.mTenant);
}

void CPrefsAuthOAuth2::UpdateItems(bool enable)
{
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
	user.trimspace();
	settings.user = user.c_str();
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

	if (CPrefsOAuth2ClientDialog::PoseDialog(client.mProvider, mClient,
			client.mSecret == COAuth2AccountClient::eSecretKeyring))
		Refresh();
}
