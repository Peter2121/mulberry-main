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

// The OAuth2 authentication panel (OAUTH2-PLAN.md, task 3.2b): the user
// (e-mail address), the provider (Automatic or one of the provider files),
// which provider Automatic chose, and where the client and its secret come
// from.  The account's own client (ID, secret, tenant) is set in the
// Client Settings... dialog (CPrefsOAuth2ClientDialog).  The panel is
// 430x200: the preferences window was enlarged for it.

#ifndef __CPREFSAUTHOAUTH2__MULBERRY__
#define __CPREFSAUTHOAUTH2__MULBERRY__

#include "CPrefsAuthPanel.h"

#include "COAuth2AccountClient.h"
#include "CPrefsOAuth2ClientDialog.h"

#include "HPopupMenu.h"
#include "cdstring.h"

#include <map>
#include <memory>
#include <stop_token>
#include <string>
#include <utility>
#include <vector>

class CINETAccount;
class CTextInputField;
class JXStaticText;
class JXTextButton;

class CPrefsAuthOAuth2 : public CPrefsAuthPanel
{
public:
	CPrefsAuthOAuth2(JXContainer* enclosure,
							 const HSizingOption hSizing, const VSizingOption vSizing,
							 const JCoordinate x, const JCoordinate y,
							 const JCoordinate w, const JCoordinate h)
		: CPrefsAuthPanel(enclosure, hSizing, vSizing, x, y, w, h),
		  mUser(NULL), mProviderPopup(NULL), mChosen(NULL), mClientInfo(NULL), mClientBtn(NULL), mSignInBtn(NULL), mSignOutBtn(NULL),
		  mSelf(std::make_shared<CPrefsAuthOAuth2*>(this)), mEnabled(true), mSigningIn(false) {}
	virtual ~CPrefsAuthOAuth2();

	virtual void OnCreate();

	virtual void	SetAuth(CAuthenticator* auth);
	virtual void	UpdateAuth(CAuthenticator* auth);
	virtual void	UpdateItems(bool enable);

	// The account's server, for Automatic, and its service, for the scopes
	// of Sign In Now: before SetAuth()
	void			SetAccount(const CINETAccount* account);

protected:
	CTextInputField*	mUser;
	HPopupMenu*			mProviderPopup;
	JXStaticText*		mChosen;
	JXStaticText*		mClientInfo;
	JXTextButton*		mClientBtn;
	JXTextButton*		mSignInBtn;
	JXTextButton*		mSignOutBtn;		// task 6.5

	cdstring			mServer;
	std::vector<std::string>			mGroups;	// scope groups of the account's service
	std::vector<std::pair<std::string, std::string> >	mChoices;	// (ID, title) of the popup
	CPrefsOAuth2ClientDialog::SClient	mClient;	// the account's own
	std::map<std::string, bool>			mInKeyring;	// client secret keys looked up (task 3.2c)

	// Sign In Now (task 3.4) and Sign Out (task 6.5): one at a time
	std::shared_ptr<CPrefsAuthOAuth2*>	mSelf;		// NULL once destroyed: for the answer coming late
	std::stop_source					mSignInStop;
	bool								mEnabled;
	bool								mSigningIn;

	virtual void Receive(JBroadcaster* sender, const Message& message);

	void			BuildProviderPopup(const std::string& chosen);
	std::string		CurrentProvider() const;
	void			GetSettings(COAuth2AccountClient::Settings& settings) const;
	bool			InKeyring(const std::string& provider, const std::string& client_id);
	void			Refresh();
	void			OnClientSettings();
	bool			MoveClientSecret(const oauth2::Provider& provider);
	bool			MakeRequest(COAuth2Manager::Request& request);
	void			OnSignInNow();
	void			OnSignOut();
	void			SignOutDone(const COAuth2Manager::Result& result);
	void			SignInDone(const COAuth2Manager::Result& result, const std::string& provider,
						const std::string& user);
	void			UpdateSignInButton();
};

#endif
