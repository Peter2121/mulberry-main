/*
    Copyright (c) 2007 Cyrus Daboo. All rights reserved.
    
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


// Source for CPrefsAccountAuth class

#include "CPrefsAccountAuth.h"

#include "CAuthPlugin.h"
#include "CErrorHandler.h"
#include "CCertificateManager.h"
#include "CINETAccount.h"
#include "CPluginManager.h"
#include "CPreferences.h"
#include "CPreferencesDialog.h"
#include "CPrefsAuthPanel.h"
#include "CPrefsAuthPlainText.h"
#include "CPrefsAuthKerberos.h"
#include "CPrefsAuthAnonymous.h"
#include "CPrefsAuthOAuth2.h"

#include "TPopupMenu.h"

#include <JXCardFile.h>
#include <JXDownRect.h>
#include <JXStaticText.h>
#include <JXTextCheckbox.h>

#include <algorithm>

// C O N S T R U C T I O N / D E S T R U C T I O N  M E T H O D S

// O T H E R  M E T H O D S ____________________________________________________________________________

// Get details of sub-panes
void CPrefsAccountAuth::OnCreate()
{
// begin JXLayout1

    JXDownRect* obj1 =
        new JXDownRect(this,
                    JXWidget::kHElastic, JXWidget::kVElastic, 10,253, 440,52);
    assert( obj1 != NULL );

    JXDownRect* obj2 =
        new JXDownRect(this,
                    JXWidget::kHElastic, JXWidget::kVElastic, 10,15, 440,222);
    assert( obj2 != NULL );

    JXStaticText* obj3 =
        new JXStaticText("Method:", this,
                    JXWidget::kHElastic, JXWidget::kVElastic, 20,8, 55,20);
    assert( obj3 != NULL );

    mAuthPopup =
        new HPopupMenu("",this,
                    JXWidget::kHElastic, JXWidget::kVElastic, 75,5, 180,20);
    assert( mAuthPopup != NULL );

    mAuthSubPanel =
        new JXCardFile(obj2,
                    JXWidget::kHElastic, JXWidget::kVElastic, 5,15, 430,200);
    assert( mAuthSubPanel != NULL );

    mTLSPopupTitle =
        new JXStaticText("Secure:", this,
                    JXWidget::kHElastic, JXWidget::kVElastic, 20,245, 55,20);
    assert( mTLSPopupTitle != NULL );

    mTLSPopup =
        new HPopupMenu("",this,
                    JXWidget::kHElastic, JXWidget::kVElastic, 75,242, 180,20);
    assert( mTLSPopup != NULL );

    mUseTLSClientCert =
        new JXTextCheckbox("Use Client Certificate", obj1,
                    JXWidget::kFixedLeft, JXWidget::kFixedTop, 5,17, 145,20);
    assert( mUseTLSClientCert != NULL );

    mTLSClientCert =
        new HPopupMenu("",obj1,
                    JXWidget::kHElastic, JXWidget::kVElastic, 150,17, 180,20);
    assert( mTLSClientCert != NULL );

// end JXLayout1

	BuildCertPopup();

	// Initialise the panels
	AddPanel(new CPrefsAuthPlainText(mAuthSubPanel, JXWidget::kFixedLeft, JXWidget::kFixedTop, 0, 0, 430, 200));
	AddPanel(new CPrefsAuthKerberos(mAuthSubPanel, JXWidget::kFixedLeft, JXWidget::kFixedTop, 0, 0, 430, 200));
	AddPanel(new CPrefsAuthAnonymous(mAuthSubPanel, JXWidget::kFixedLeft, JXWidget::kFixedTop, 0, 0, 430, 200));
	mOAuth2Panel = new CPrefsAuthOAuth2(mAuthSubPanel, JXWidget::kFixedLeft, JXWidget::kFixedTop, 0, 0, 430, 200);
	AddPanel(mOAuth2Panel);

	// Start listening
	ListenTo(mAuthPopup);
	ListenTo(mTLSPopup);
	ListenTo(mUseTLSClientCert);
}

void CPrefsAccountAuth::AddPanel(CPrefsAuthPanel* panel)
{
	panel->OnCreate();
	mAuthSubPanel->AppendCard(panel);
}

// Handle buttons
void CPrefsAccountAuth::Receive(JBroadcaster* sender, const Message& message)
{
	if (message.Is(JXMenu::kItemSelected))
	{
		const JXMenu::ItemSelected* menu_sel = dynamic_cast<const JXMenu::ItemSelected*>(&message);
		if (!menu_sel) return;
    	if (sender == mAuthPopup)
    	{
			OnAuthPopup();
			return;
		}
    	else if (sender == mTLSPopup)
    	{
			if (mTLSPopup->GetValue() == 1)
			{
				if (CErrorHandler::PutCautionAlertRsrc(true, "Alerts::General::NoEncryption") == CErrorHandler::Cancel)
				{
					mTLSPopup->SetValue(2);
				}
			}
			TLSItemsState();
			return;
		}
	}
	else if (message.Is(JXCheckbox::kPushed))
	{
    	if (sender == mUseTLSClientCert)
    	{
			TLSItemsState();
			return;
		}
	}
	
	CTabPanel::Receive(sender, message);
}

// Set prefs
void CPrefsAccountAuth::SetData(void* data)
{
	CINETAccount* account = (CINETAccount*) data;

	// The OAuth2 panel's Automatic uses the server, Sign In Now the service
	mOAuth2Panel->SetAccount(account);

	// Build popup from panel
	BuildAuthPopup(account);

	if (mCurrentPanel)
		mCurrentPanel->SetAuth(account->GetAuthenticator().GetAuthenticator());

	// Another method: the OAuth2 panel starts empty for this account (not
	// with the previous account's values), its user taken from a user ID
	if (account->GetAuthenticatorType() != CAuthenticator::eOAuth2)
	{
		CAuthenticatorOAuth2 fresh;
		const CAuthenticatorUserPswd* user_pswd =
			dynamic_cast<const CAuthenticatorUserPswd*>(account->GetAuthenticator().GetAuthenticator());
		if (user_pswd != NULL)
			fresh.SetUID(user_pswd->GetUID());
		mOAuth2Panel->SetAuth(&fresh);
	}

	InitTLSPopup(account);
	// Map 5-value enum to 3-item popup:
	// eNoTLS(0)→1, eSSL(1)/eSSLv3(2)→2, eTLS(3)/eTLSBroken(4)→3
	switch(account->GetTLSType())
	{
	case CINETAccount::eNoTLS:
	default:
		mTLSPopup->SetValue(1);
		break;
	case CINETAccount::eSSL:
	case CINETAccount::eSSLv3:
		mTLSPopup->SetValue(2);
		break;
	case CINETAccount::eTLS:
	case CINETAccount::eTLSBroken:
		mTLSPopup->SetValue(3);
		break;
	}
	mUseTLSClientCert->SetState(JBoolean(account->GetUseTLSClientCert()));

	// Match fingerprint in list
	for(cdstrvect::const_iterator iter = mCertFingerprints.begin(); iter != mCertFingerprints.end(); iter++)
	{
		if (account->GetTLSClientCert() == *iter)
		{
			mTLSClientCert->SetPopupByName(mCertSubjects.at(iter - mCertFingerprints.begin()));
			break;
		}
	}

	TLSItemsState();
}

// Force update of prefs
bool CPrefsAccountAuth::UpdateData(void* data)
{
	CINETAccount* account = (CINETAccount*) data;

	// Copy info from panel into prefs
	cdstring temp(mAuthPopup->GetCurrentItemText());
	
	// Special for anonymous
	if (mAuthPopup->GetValue() == mAuthPopup->GetItemCount() - 1)
		temp = "None";

	account->GetAuthenticator().SetDescriptor(temp);

	if (mCurrentPanel)
		mCurrentPanel->UpdateAuth(account->GetAuthenticator().GetAuthenticator());

	// Map 3-item popup back to enum: 1→eNoTLS, 2→eSSL, 3→eTLS
	{
		static const CINETAccount::ETLSType kPopupToTLS[] =
			{ CINETAccount::eNoTLS, CINETAccount::eSSL, CINETAccount::eTLS };
		int idx = mTLSPopup->GetValue() - 1;
		if (idx >= 0 && idx < 3)
			account->SetTLSType(kPopupToTLS[idx]);
	}
	
	account->SetUseTLSClientCert(mUseTLSClientCert->IsChecked());

	if (mCertFingerprints.size())
		account->SetTLSClientCert(mCertFingerprints.at(mTLSClientCert->GetValue() - 1));
	else
		account->SetTLSClientCert(cdstring::null_str);
	return true;
}

// Set auth panel
void CPrefsAccountAuth::SetAuthPanel(const cdstring& auth_type)
{
	// OAuth2 (OAUTH2-PLAN.md, task 3.2b): not a plugin
	if (auth_type == cOAuth2Descriptor)
	{
		if (mAuthType != auth_type)
		{
			mAuthType = auth_type;
			mAuthSubPanel->ShowCard(4);
			mCurrentPanel = static_cast<CPrefsAuthPanel*>(mAuthSubPanel->GetCurrentCard());
		}
		return;
	}

	// Find matching auth plugin
	CAuthPlugin* plugin = CPluginManager::sPluginManager.GetAuthPlugin(auth_type);

	CAuthPlugin::EAuthPluginUIType ui_type = plugin ? plugin->GetAuthUIType() :
												(auth_type == "Plain Text" ? CAuthPlugin::eAuthUserPswd : CAuthPlugin::eAuthAnonymous);

	int panel;
	switch(ui_type)
	{
	case CAuthPlugin::eAuthUserPswd:
		panel = 1;
		break;
	case CAuthPlugin::eAuthKerberos:
		panel = 2;
		break;
	case CAuthPlugin::eAuthAnonymous:
		panel = 3;
		break;
	}

	if (mAuthType != auth_type)
	{
		mAuthType = auth_type;
		mAuthSubPanel->ShowCard(panel);
		mCurrentPanel = static_cast<CPrefsAuthPanel*>(mAuthSubPanel->GetCurrentCard());
	}
}

// The account types offering OAuth2 (OAUTH2-PLAN.md, task 3.2b)
bool CPrefsAccountAuth::SupportsOAuth2(const CINETAccount* account)
{
	switch(account->GetServerType())
	{
	case CINETAccount::eIMAP:
	case CINETAccount::ePOP3:
	case CINETAccount::eSMTP:
	case CINETAccount::eManageSIEVE:
	case CINETAccount::eCalDAVCalendar:
	case CINETAccount::eCardDAVAdbk:
		return true;
	default:
		return false;
	}
}

void CPrefsAccountAuth::BuildAuthPopup(CINETAccount* account)
{
	// Copy info
	cdstring set_name;
	short set_value = 0;
	const CAuthenticator::EAuthenticators auth_type = account->GetAuthenticatorType();
	switch(auth_type)
	{
	case CAuthenticator::eNone:
		set_value = 0;
		break;
	case CAuthenticator::ePlainText:
		set_value = 1;
		break;
	case CAuthenticator::eSSL:
		// SSL Client Certificate is the last menu item; selected after the menu is built
		break;
	case CAuthenticator::ePlugin:
	case CAuthenticator::eOAuth2:
		set_name = account->GetAuthenticator().GetDescriptor();
		break;
	default:;
	}

	// Remove any existing plugin items from main menu
	mAuthPopup->RemoveAllItems();
	cdstring menu_items = "Plain Text %r";

	cdstrvect plugin_names;
	CPluginManager::sPluginManager.GetAuthPlugins(plugin_names);
	std::sort(plugin_names.begin(), plugin_names.end());
	short index = 2;
	for(cdstrvect::const_iterator iter = plugin_names.begin(); iter != plugin_names.end(); iter++, index++)
	{
		menu_items += " |";
		menu_items += *iter;
		menu_items += " %r";

		if (*iter == set_name)
			set_value = index;
	}

	// OAuth2 (OAUTH2-PLAN.md, task 3.2b) for the protocols that will use
	// it; also for any account that already has it (hand-edited), so OK
	// does not turn it into Anonymous
	if (SupportsOAuth2(account) || auth_type == CAuthenticator::eOAuth2)
	{
		menu_items += " |";
		menu_items += cOAuth2Descriptor;
		menu_items += " %r";
		if (auth_type == CAuthenticator::eOAuth2)
			set_value = index;
		index++;
	}
	menu_items += " %l |Anonymous %r |SSL Client Certificate %r";
	mAuthPopup->SetMenuItems(menu_items);

	// Force max/min update
	mAuthPopup->SetUpdateAction(JXMenu::kDisableNone);
	
	// Set value
	{
		StStopListening _no_listen(this);
		if (auth_type == CAuthenticator::eSSL)
			mAuthPopup->SetValue(mAuthPopup->GetItemCount());	// SSL Client Certificate is the last item
		else
			mAuthPopup->SetValue(set_value ? set_value : index);	// index is the Anonymous item
	}
	cdstring title(mAuthPopup->GetCurrentItemText());
	SetAuthPanel(title);
}

void CPrefsAccountAuth::InitTLSPopup(CINETAccount* account)
{
	mTLSPopup->SetMenuItems("None %r | SSL/TLS %r | STARTTLS %r");
	mTLSPopup->SetUpdateAction(JXMenu::kDisableNone);
	mTLSPopup->SetToPopupChoice(kTrue, 1);

	// Three items map to the five enum values:
	//   1 = eNoTLS (0)
	//   2 = eSSL (1)      — also covers legacy eSSLv3 (2)
	//   3 = eTLS (3)      — also covers legacy eTLSBroken (4)
	bool enabled = false;
	if (account->SupportsTLSType(CINETAccount::eNoTLS))
	{
		mTLSPopup->EnableItem(1);
		enabled = true;
	}
	else
		mTLSPopup->DisableItem(1);
	if (account->SupportsTLSType(CINETAccount::eSSL))
	{
		mTLSPopup->EnableItem(2);
		enabled = true;
	}
	else
		mTLSPopup->DisableItem(2);
	if (account->SupportsTLSType(CINETAccount::eTLS))
	{
		mTLSPopup->EnableItem(3);
		enabled = true;
	}
	else
		mTLSPopup->DisableItem(3);
	
	// Hide if no plugin present or none enabled
	if (enabled && CPluginManager::sPluginManager.HasSSL())
	{
		mTLSPopup->Show();
		mTLSPopupTitle->Show();
	}
	else
	{
		mTLSPopup->Hide();
		mTLSPopupTitle->Hide();

		// Disable the auth item
		mAuthPopup->DisableItem(mAuthPopup->GetItemCount());
	}
}

void CPrefsAccountAuth::BuildCertPopup()
{
	// Only if certs are available
	if (CCertificateManager::HasCertificateManager())
	{
		// Get list of private certificates
		CCertificateManager::sCertificateManager->GetPrivateCertificates(mCertSubjects, mCertFingerprints);

		// Remove any existing items from main menu
		mTLSClientCert->RemoveAllItems();

		cdstring menu_items;
		for(cdstrvect::const_iterator iter = mCertSubjects.begin(); iter != mCertSubjects.end(); iter++)
		{
			if (iter != mCertSubjects.begin())
				menu_items += " |";
			menu_items += *iter;
			menu_items += " %r";
		}
		mTLSClientCert->SetMenuItems(menu_items);
		if (!menu_items.empty())
			mTLSClientCert->SetValue(1);
	}	
}

void CPrefsAccountAuth::OnAuthPopup()
{
	cdstring title(mAuthPopup->GetCurrentItemText());
	SetAuthPanel(title);
}

void CPrefsAccountAuth::TLSItemsState()
{
	// TLS popup
	if (mTLSPopup->GetValue() - 1 == CINETAccount::eNoTLS)
	{
		mUseTLSClientCert->Deactivate();
		mTLSClientCert->Deactivate();
		if (mAuthPopup->GetValue() == mAuthPopup->GetItemCount())
		{
			mAuthPopup->SetValue(1);
			OnAuthPopup();
		}
		mAuthPopup->DisableItem(mAuthPopup->GetItemCount());
	}
	else
	{
		mUseTLSClientCert->Activate();

		if (mUseTLSClientCert->IsChecked())
		{
			mTLSClientCert->Activate();
			mAuthPopup->EnableItem(mAuthPopup->GetItemCount());
		}
		else
		{
			mTLSClientCert->Deactivate();
			if (mAuthPopup->GetValue() == mAuthPopup->GetItemCount())
			{
				mAuthPopup->SetValue(1);
				OnAuthPopup();
			}
			mAuthPopup->DisableItem(mAuthPopup->GetItemCount());
		}
	}
}
