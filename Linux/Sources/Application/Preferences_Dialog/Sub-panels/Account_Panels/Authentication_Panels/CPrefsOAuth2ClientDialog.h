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

// The account's own OAuth2 client (OAUTH2-PLAN.md, task 3.2b), opened by
// Client Settings... in the OAuth2 panel: client ID, client secret, tenant.
// Empty fields use the provider files.  OK only changes the panel: the
// account changes with the preferences dialog's OK.  The client ID is
// checked against the provider's form (Microsoft: a UUID) as it is typed.

#ifndef __CPREFSOAUTH2CLIENTDIALOG__MULBERRY__
#define __CPREFSOAUTH2CLIENTDIALOG__MULBERRY__

#include "CDialogDirector.h"

#include "cdstring.h"

template <class T> class CInputField;
class JXInputField;
class JXPasswordInput;
class JXStaticText;
class JXTextButton;

namespace oauth2
{
struct Provider;
}

class CPrefsOAuth2ClientDialog : public CDialogDirector
{
public:
	struct SClient
	{
		cdstring	mClientID;
		cdstring	mClientSecret;
		cdstring	mTenant;
	};

	CPrefsOAuth2ClientDialog(JXDirector* supervisor, const oauth2::Provider* provider, bool secret_stored);

	// provider: the account's provider, NULL when unknown; secret_stored: the
	// keyring holds the secret of the account's client (task 3.2c).  True
	// with the new values: OK.
	static bool PoseDialog(const oauth2::Provider* provider, SClient& client, bool secret_stored);

protected:
	const oauth2::Provider*			mProvider;
	bool							mSecretStored;
	CInputField<JXInputField>*		mClientID;
	CInputField<JXPasswordInput>*	mClientSecret;
	CInputField<JXInputField>*		mTenant;
	JXStaticText*					mHint;
	JXTextButton*					mOKBtn;
	JXTextButton*					mCancelBtn;

	virtual void OnCreate();
	void SetClient(const SClient& client);
	virtual void Receive(JBroadcaster* sender, const Message& message);

	void GetClient(SClient& client) const;
	void Check();
};

#endif
