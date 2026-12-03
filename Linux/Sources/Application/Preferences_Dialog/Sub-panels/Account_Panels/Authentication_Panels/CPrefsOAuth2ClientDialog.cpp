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

#include "CPrefsOAuth2ClientDialog.h"

#include "CHintArea.h"
#include "CInputField.h"

#include "oauth2/Provider.h"

#include <JXInputField.h>
#include <JXPasswordInput.h>
#include <JXStaticText.h>
#include <JXTextButton.h>
#include <JXUpRect.h>
#include <JXWindow.h>
#include <jXGlobals.h>

#include <cassert>
#include <cctype>
#include <cstring>
#include <string>

namespace
{

cdstring FieldText(const JXInputField* field)
{
	cdstring text;
	text = field->GetText();
	return text;
}

} // namespace

CPrefsOAuth2ClientDialog::CPrefsOAuth2ClientDialog(JXDirector* supervisor, const oauth2::Provider* provider,
	bool secret_stored, const SMove& move)
	: CDialogDirector(supervisor), mProvider(provider), mSecretStored(secret_stored), mMove(move), mMoved(NULL),
	  mIntro(NULL), mMoveBtn(NULL), mClientID(NULL), mClientSecret(NULL), mTenant(NULL),
	  mHint(NULL), mOKBtn(NULL), mCancelBtn(NULL)
{
}

// What the fields are for, and what empty fields use
std::string CPrefsOAuth2ClientDialog::IntroText() const
{
	std::string text;
	if (mProvider != NULL)
	{
		const std::string name = mProvider->name.empty() ? mProvider->id : mProvider->name;
		text = "Fill these in only when this account has its own client registration with " + name +
			". Empty fields use the provider files: client ID " +
			(mProvider->client_id.empty() ? std::string("none") : mProvider->client_id);
		if (mProvider->UsesTenant())
			text += ", tenant " + mProvider->tenant;
		text += ".";
	}
	else
		text = "Fill these in only when this account has its own client registration with its provider. "
			"Empty fields use the provider files.";
	if (mSecretStored)
		text += " The keyring holds this client's secret: type one only to replace it, for every account "
			"using this client.";
	else
		text += " A secret is stored in the keyring at OK, for every account using this client.";
	return text;
}

void CPrefsOAuth2ClientDialog::OnCreate()
{
	const int width = 520;
	const int height = 330;

	JXWindow* window = new JXWindow(this, width, height, "");
	assert(window != NULL);
	SetWindow(window);

	JXUpRect* frame = new JXUpRect(window, JXWidget::kHElastic, JXWidget::kVElastic, 0, 0, width, height);
	assert(frame != NULL);

	mIntro = new JXStaticText(IntroText().c_str(), kTrue, kFalse, NULL, frame,
		JXWidget::kHElastic, JXWidget::kFixedTop, 15, 10, width - 30, 115);
	assert(mIntro != NULL);

	int y = 135;
	JXStaticText* label = new JXStaticText("Client ID:", frame,
		JXWidget::kFixedLeft, JXWidget::kFixedTop, 15, y + 2, 95, 20);
	assert(label != NULL);
	mClientID = new CInputField<JXInputField>(frame,
		JXWidget::kHElastic, JXWidget::kFixedTop, 110, y, width - 125, 22);
	assert(mClientID != NULL);
	mClientID->SetIsRequired(kFalse);
	mClientID->ShouldBroadcastAllTextChanged(kTrue);
	ListenTo(mClientID);

	y += 30;
	label = new JXStaticText("Client secret:", frame,
		JXWidget::kFixedLeft, JXWidget::kFixedTop, 15, y + 2, 95, 20);
	assert(label != NULL);
	mClientSecret = new CInputField<JXPasswordInput>(frame,
		JXWidget::kHElastic, JXWidget::kFixedTop, 110, y, width - 125, 22);
	assert(mClientSecret != NULL);
	mClientSecret->SetIsRequired(kFalse);

	y += 30;
	label = new JXStaticText("Tenant:", frame,
		JXWidget::kFixedLeft, JXWidget::kFixedTop, 15, y + 2, 95, 20);
	assert(label != NULL);
	mTenant = new CInputField<JXInputField>(frame,
		JXWidget::kHElastic, JXWidget::kFixedTop, 110, y, width - 125, 22);
	assert(mTenant != NULL);
	mTenant->SetIsRequired(kFalse);

	// A client ID not in the provider's form
	y += 30;
	mHint = new JXStaticText("", kTrue, kFalse, NULL, frame,
		JXWidget::kHElastic, JXWidget::kFixedTop, 15, y, width - 30, 50);
	assert(mHint != NULL);

	mOKBtn = new JXTextButton("OK", frame, JXWidget::kFixedRight, JXWidget::kFixedBottom,
		width - 85, height - 35, 70, 25);
	assert(mOKBtn != NULL);
	mOKBtn->SetShortcuts("^M");
	mCancelBtn = new JXTextButton("Cancel", frame, JXWidget::kFixedRight, JXWidget::kFixedBottom,
		width - 175, height - 35, 70, 25);
	assert(mCancelBtn != NULL);
	mCancelBtn->SetShortcuts("^[");

	// The provider files' secret to the keyring (task 3.6): done at once
	mMoveBtn = new JXTextButton("Move Client Secret to Keyring...", frame, JXWidget::kFixedLeft,
		JXWidget::kFixedBottom, 15, height - 35, 240, 25);
	assert(mMoveBtn != NULL);
	ListenTo(mMoveBtn);
	if (!mMove.mPossible)
	{
		mMoveBtn->Deactivate();
		if (!mMove.mReason.empty())
			new CHintArea(mMoveBtn, mMove.mReason.c_str());
	}

	window->SetTitle("OAuth2 Client");
	SetButtons(mOKBtn, mCancelBtn);
}

void CPrefsOAuth2ClientDialog::SetClient(const SClient& client)
{
	mClientID->SetText(client.mClientID.c_str());
	mClientSecret->SetText(client.mClientSecret.c_str());
	mTenant->SetText(client.mTenant.c_str());

	// Microsoft only; an existing value stays editable, to be cleared
	if (mProvider != NULL && !mProvider->UsesTenant() && client.mTenant.empty())
		mTenant->Deactivate();
	Check();
}

void CPrefsOAuth2ClientDialog::GetClient(SClient& client) const
{
	client.mClientID = FieldText(mClientID);
	client.mClientID.trimspace();
	client.mClientSecret = FieldText(mClientSecret);
	client.mClientSecret.trimspace();
	client.mTenant = FieldText(mTenant);
	client.mTenant.trimspace();
}

void CPrefsOAuth2ClientDialog::Check()
{
	std::string error;
	if (mProvider != NULL)
	{
		cdstring client_id = FieldText(mClientID);
		client_id.trimspace();
		oauth2::Provider provider = *mProvider;
		provider.client_id = client_id.c_str();
		// "The client ID (12 characters) is not in Microsoft's form ..."
		if (!oauth2::CheckClientIdFormat(provider, error) && !error.empty())
		{
			error[0] = static_cast<char>(std::toupper(static_cast<unsigned char>(error[0])));
			error += ".";
		}
	}
	mHint->SetText(error.c_str());
	if (error.empty())
		mOKBtn->Activate();
	else
		mOKBtn->Deactivate();
}

void CPrefsOAuth2ClientDialog::Receive(JBroadcaster* sender, const Message& message)
{
	if (message.Is(JTextEditor::kTextChanged) && sender == mClientID)
	{
		Check();
		return;
	}
	if (sender == mMoveBtn && message.Is(JXButton::kPushed))
	{
		OnMove();
		return;
	}
	CDialogDirector::Receive(sender, message);
}

void CPrefsOAuth2ClientDialog::OnMove()
{
	if (!mMove.mAction || !mMove.mAction())
		return;

	if (mMoved != NULL)
		*mMoved = true;
	mSecretStored = true;
	mIntro->SetText(IntroText().c_str());
	mMoveBtn->Deactivate();
	new CHintArea(mMoveBtn, "The keyring holds this client's secret.");
}

bool CPrefsOAuth2ClientDialog::PoseDialog(const oauth2::Provider* provider, SClient& client, bool secret_stored,
	const SMove& move, bool& moved)
{
	moved = false;
	CPrefsOAuth2ClientDialog* dlog = new CPrefsOAuth2ClientDialog(JXGetApplication(), provider, secret_stored, move);
	dlog->mMoved = &moved;
	dlog->OnCreate();
	dlog->SetClient(client);
	// Cancel closes (and deletes) the dialog in DoModal()
	if (dlog->DoModal(false) == kDialogClosed_OK)
	{
		dlog->GetClient(client);
		dlog->Close();
		return true;
	}
	return false;
}
