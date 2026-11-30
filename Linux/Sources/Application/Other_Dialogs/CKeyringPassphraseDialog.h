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

// The passphrase of the application keyring (OAUTH2-PLAN.md, task 2.5b):
// - Open: the passphrase of the existing keyring; buttons OK and Quit;
// - Create: a new passphrase typed twice, checked against the policy
//   (secretstore::CheckPassphrase) as it is typed; OK only when both agree
//   and the policy is met; buttons OK and Cancel;
// - Change: the same, for a new passphrase of the existing keyring (task
//   2.5c).
// The application's name comes from the identity.

#ifndef __CKEYRINGPASSPHRASEDIALOG__MULBERRY__
#define __CKEYRINGPASSPHRASEDIALOG__MULBERRY__

#include "CDialogDirector.h"

#include "cdstring.h"

template <class T> class CInputField;
class JXPasswordInput;
class JXStaticText;
class JXTextButton;

class CKeyringPassphraseDialog : public CDialogDirector
{
public:
	enum EMode
	{
		eOpen,
		eCreate,
		eChange
	};

	CKeyringPassphraseDialog(JXDirector* supervisor, EMode mode);

	// True with the passphrase: OK.  False: Quit (eOpen) or Cancel.
	static bool PoseDialog(EMode mode, cdstring& passphrase);

protected:
	EMode							mMode;
	CInputField<JXPasswordInput>*	mPassphrase1;
	CInputField<JXPasswordInput>*	mPassphrase2;		// eCreate and eChange
	JXStaticText*					mHint;				// eCreate and eChange
	JXTextButton*					mOKBtn;
	JXTextButton*					mCancelBtn;

	void OnCreate();
	virtual void Receive(JBroadcaster* sender, const Message& message);

	cdstring GetPassphrase(int which) const;
	void Check();
};

#endif
