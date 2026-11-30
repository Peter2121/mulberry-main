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

#include "CKeyringPassphraseDialog.h"

#include "CAppIdentity.h"
#include "CInputField.h"
#include "CSecretStoreChoice.h"

#include <JXPasswordInput.h>
#include <JXStaticText.h>
#include <JXTextButton.h>
#include <JXUpRect.h>
#include <JXWindow.h>
#include <jXGlobals.h>

#include <cassert>
#include <cstring>

namespace
{

// Overwrites a copy of a passphrase
void WipeText(cdstring& text)
{
	if (text.length())
		::memset(text.c_str_mod(), 0, text.length());
}

} // namespace

CKeyringPassphraseDialog::CKeyringPassphraseDialog(JXDirector* supervisor, EMode mode)
	: CDialogDirector(supervisor), mMode(mode), mPassphrase1(NULL), mPassphrase2(NULL), mHint(NULL),
	  mOKBtn(NULL), mCancelBtn(NULL)
{
}

void CKeyringPassphraseDialog::OnCreate()
{
	const cdstring name = CAppIdentity::Get().name.c_str();
	const bool create = mMode != eOpen;		// a new passphrase, typed twice
	const int height = create ? 210 : 150;
	const int buttons = height - 40;

	JXWindow* window = new JXWindow(this, 420, height, "");
	assert(window != NULL);
	SetWindow(window);

	JXUpRect* frame = new JXUpRect(window, JXWidget::kHElastic, JXWidget::kVElastic, 0, 0, 420, height);
	assert(frame != NULL);

	// What is asked
	cdstring text;
	if (mMode == eChange)
	{
		text = "Choose a new passphrase for the ";
		text += name;
		text += " keyring: at least ";
		text += cdstring((unsigned long) secretstore::cPassphraseMinLength);
		text += " characters, with a lowercase letter, an uppercase letter and a digit. "
				"It cannot be recovered if it is forgotten.";
	}
	else if (create)
	{
		text = "Choose a passphrase for the new ";
		text += name;
		text += " keyring: at least ";
		text += cdstring((unsigned long) secretstore::cPassphraseMinLength);
		text += " characters, with a lowercase letter, an uppercase letter and a digit. "
				"It cannot be recovered if it is forgotten.";
	}
	else
	{
		text = "Enter the passphrase of the ";
		text += name;
		text += " keyring.\nIf it cannot be opened (forgotten passphrase, damaged file), quit and start ";
		text += name;
		text += " with --no-keyring.";
	}
	JXStaticText* message = new JXStaticText(text.c_str(), kTrue, kFalse, NULL, frame,
		JXWidget::kHElastic, JXWidget::kFixedTop, 15, 10, 390, create ? 60 : 50);
	assert(message != NULL);

	const int first = create ? 80 : 70;
	JXStaticText* label1 = new JXStaticText("Passphrase:", frame,
		JXWidget::kFixedLeft, JXWidget::kFixedTop, 15, first + 2, 85, 20);
	assert(label1 != NULL);
	mPassphrase1 = new CInputField<JXPasswordInput>(frame,
		JXWidget::kHElastic, JXWidget::kFixedTop, 100, first, 305, 22);
	assert(mPassphrase1 != NULL);
	mPassphrase1->SetIsRequired(kFalse);
	mPassphrase1->ShouldBroadcastAllTextChanged(kTrue);
	ListenTo(mPassphrase1);

	if (create)
	{
		JXStaticText* label2 = new JXStaticText("Again:", frame,
			JXWidget::kFixedLeft, JXWidget::kFixedTop, 15, first + 32, 85, 20);
		assert(label2 != NULL);
		mPassphrase2 = new CInputField<JXPasswordInput>(frame,
			JXWidget::kHElastic, JXWidget::kFixedTop, 100, first + 30, 305, 22);
		assert(mPassphrase2 != NULL);
		mPassphrase2->SetIsRequired(kFalse);
		mPassphrase2->ShouldBroadcastAllTextChanged(kTrue);
		ListenTo(mPassphrase2);

		// What is still missing, as the passphrase is typed
		mHint = new JXStaticText("", kTrue, kFalse, NULL, frame,
			JXWidget::kHElastic, JXWidget::kFixedTop, 15, first + 60, 390, 20);
		assert(mHint != NULL);
	}

	mOKBtn = new JXTextButton("OK", frame, JXWidget::kFixedRight, JXWidget::kFixedBottom, 335, buttons, 70, 25);
	assert(mOKBtn != NULL);
	mOKBtn->SetShortcuts("^M");
	mCancelBtn = new JXTextButton(create ? "Cancel" : "Quit", frame,
		JXWidget::kFixedRight, JXWidget::kFixedBottom, 245, buttons, 70, 25);
	assert(mCancelBtn != NULL);
	mCancelBtn->SetShortcuts("^[");

	cdstring title = mMode == eCreate ? "New " : "";
	title += name;
	title += mMode == eChange ? " Keyring: New Passphrase" : " Keyring";
	window->SetTitle(title.c_str());
	SetButtons(mOKBtn, mCancelBtn);
	mOKBtn->Deactivate();
}

cdstring CKeyringPassphraseDialog::GetPassphrase(int which) const
{
	// As the passphrase dialog always did: the keyring's passphrase bytes
	cdstring text;
	text = (which == 2 ? mPassphrase2 : mPassphrase1)->GetText();
	text.ConvertFromOS();
	return text;
}

void CKeyringPassphraseDialog::Check()
{
	cdstring first = GetPassphrase(1);
	bool ok = first.length() != 0;
	if (mMode != eOpen)
	{
		cdstring second = GetPassphrase(2);
		const unsigned missing = secretstore::CheckPassphrase(first.c_str());
		std::string hint;
		if (first.length() == 0)
			hint = "";
		else if (missing != 0)
			hint = secretstore::PassphraseMessage(missing);
		else if (second.length() == 0)
			hint = "Type the passphrase again.";
		else if (second != first)
			hint = "The two passphrases differ.";
		mHint->SetText(hint.c_str());
		ok = ok && missing == 0 && second == first;
		WipeText(second);
	}
	WipeText(first);
	if (ok)
		mOKBtn->Activate();
	else
		mOKBtn->Deactivate();
}

void CKeyringPassphraseDialog::Receive(JBroadcaster* sender, const Message& message)
{
	if (message.Is(JTextEditor::kTextChanged) && (sender == mPassphrase1 || sender == mPassphrase2))
	{
		Check();
		return;
	}
	CDialogDirector::Receive(sender, message);
}

bool CKeyringPassphraseDialog::PoseDialog(EMode mode, cdstring& passphrase)
{
	CKeyringPassphraseDialog* dlog = new CKeyringPassphraseDialog(JXGetApplication(), mode);
	dlog->OnCreate();
	if (dlog->DoModal(false) == kDialogClosed_OK)
	{
		passphrase = dlog->GetPassphrase(1);
		dlog->Close();
		return true;
	}
	return false;
}
