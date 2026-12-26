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


// CAuthenticator.cpp

// Header file for class/structs that define address book accounts

#include "CAuthenticator.h"

#include "CTextInput.h"

#include "CAdminLock.h"
#include "CAuthPlugin.h"
#include "CINETAccount.h"
#include "CPluginManager.h"
#include "CXStringResources.h"
#include "char_stream.h"

#include <mutex>
#include <shared_mutex>

extern const char* cSpace;
extern const char* cValueBoolTrue;
extern const char* cValueBoolFalse;

// Classes

#pragma mark ____________________________CAuthenticator

const char* cAuthenticatorDescriptors[] =
	{"None",
	 "Plain Text",
	 "SSL Client Certificate"};

// Not in the table above: the types after eSSL have no fixed descriptor,
// except this one (OAUTH2-PLAN.md, task 3.1)
const char* cOAuth2Descriptor = "OAuth2";

const char* cSASLDescriptors[] =
	{"ANONYMOUS",
	 "PLAIN",
	 "EXTERNAL"};

CAuthenticator::CAuthenticator(bool letter)
{
	mAuthenticator = NULL;
	if (letter)
	{
		mType = eNone;
		mDescriptor = cAuthenticatorDescriptors[eNone];
	}
	else
		ResetAuthenticatorType(ePlainText);
}

CAuthenticator::CAuthenticator(const CAuthenticator& copy)
{
	mType = copy.mType;
	mDescriptor = copy.mDescriptor;
	if (copy.mAuthenticator)
	{
		if (dynamic_cast<CAuthenticatorNone*>(copy.mAuthenticator))
			mAuthenticator = new CAuthenticatorNone(*(CAuthenticatorNone*) copy.mAuthenticator);
		// Before CAuthenticatorUserPswd, its base class
		else if (dynamic_cast<CAuthenticatorOAuth2*>(copy.mAuthenticator))
			mAuthenticator = new CAuthenticatorOAuth2(*(CAuthenticatorOAuth2*) copy.mAuthenticator);
		else if (dynamic_cast<CAuthenticatorUserPswd*>(copy.mAuthenticator))
			mAuthenticator = new CAuthenticatorUserPswd(*(CAuthenticatorUserPswd*) copy.mAuthenticator);
		else if (dynamic_cast<CAuthenticatorKerberos*>(copy.mAuthenticator))
			mAuthenticator = new CAuthenticatorKerberos(*(CAuthenticatorKerberos*) copy.mAuthenticator);
	}
	else
		mAuthenticator = NULL;
}

CAuthenticator::~CAuthenticator()
{
	delete mAuthenticator;
	mAuthenticator = NULL;
}

// Assignment with same type
CAuthenticator& CAuthenticator::operator=(const CAuthenticator& copy)
{
	if (this != &copy)
	{
		mType = copy.mType;
		mDescriptor = copy.mDescriptor;

		// delete existing
		delete mAuthenticator;
		mAuthenticator = NULL;

		if (copy.mAuthenticator)
		{
			if (dynamic_cast<CAuthenticatorNone*>(copy.mAuthenticator))
				mAuthenticator = new CAuthenticatorNone(*(CAuthenticatorNone*) copy.mAuthenticator);
			// Before CAuthenticatorUserPswd, its base class
			else if (dynamic_cast<CAuthenticatorOAuth2*>(copy.mAuthenticator))
				mAuthenticator = new CAuthenticatorOAuth2(*(CAuthenticatorOAuth2*) copy.mAuthenticator);
			else if (dynamic_cast<CAuthenticatorUserPswd*>(copy.mAuthenticator))
				mAuthenticator = new CAuthenticatorUserPswd(*(CAuthenticatorUserPswd*) copy.mAuthenticator);
			else if (dynamic_cast<CAuthenticatorKerberos*>(copy.mAuthenticator))
				mAuthenticator = new CAuthenticatorKerberos(*(CAuthenticatorKerberos*) copy.mAuthenticator);
		}
	}

	return *this;
}

// Compare with same type
int CAuthenticator::operator==(const CAuthenticator& comp) const
{
	int result = 0;
	if ((mType == comp.mType) && (mDescriptor == comp.mDescriptor))
	{
		if (dynamic_cast<CAuthenticatorNone*>(comp.mAuthenticator))
			result = (*(CAuthenticatorNone*) mAuthenticator == *(CAuthenticatorNone*) comp.mAuthenticator);
		// Before CAuthenticatorUserPswd, its base class
		else if (dynamic_cast<CAuthenticatorOAuth2*>(comp.mAuthenticator))
			result = (*(CAuthenticatorOAuth2*) mAuthenticator == *(CAuthenticatorOAuth2*) comp.mAuthenticator);
		else if (dynamic_cast<CAuthenticatorUserPswd*>(comp.mAuthenticator))
			result = (*(CAuthenticatorUserPswd*) mAuthenticator == *(CAuthenticatorUserPswd*) comp.mAuthenticator);
		else if (dynamic_cast<CAuthenticatorKerberos*>(comp.mAuthenticator))
			result = (*(CAuthenticatorKerberos*) mAuthenticator == *(CAuthenticatorKerberos*) comp.mAuthenticator);
	}

	return result;
}

void CAuthenticator::SetAuthenticatorType(EAuthenticators type)
{
	// Delete existing
	delete mAuthenticator;
	mAuthenticator = NULL;

	// Add new
	mType = type;
	if (mType == eOAuth2)
	{
		mAuthenticator = new CAuthenticatorOAuth2;
		mAuthenticator->mDescriptor = mDescriptor;
		return;
	}

	CAuthPlugin::EAuthPluginUIType ui_type = CAuthPlugin::eAuthAnonymous;
	switch(mType)
	{
	case eNone:
		ui_type = CAuthPlugin::eAuthAnonymous;
		break;
	case ePlainText:
	case eSSL:
		ui_type = CAuthPlugin::eAuthUserPswd;
		break;
	case eOAuth2:		// Done above
		break;
	case ePlugin:
#ifdef __MULBERRY
		CAuthPlugin* plugin = GetPlugin();
		if (plugin)
			ui_type = plugin->GetAuthUIType();
#else
		if ((mDescriptor == "CRAM-MD5") ||
			(mDescriptor == "DIGEST-MD5"))
			ui_type = CAuthPlugin::eAuthUserPswd;
		else if (mDescriptor == "Kerberos V4")
			ui_type = CAuthPlugin::eAuthKerberos;
		else if (mDescriptor == "GSSAPI")
			ui_type = CAuthPlugin::eAuthKerberos;
		else
			ui_type = CAuthPlugin::eAuthAnonymous;
#endif
		break;
	}
	switch(ui_type)
	{
	case CAuthPlugin::eAuthUserPswd:
		mAuthenticator = new CAuthenticatorUserPswd;
		break;
	case CAuthPlugin::eAuthKerberos:
		mAuthenticator = new CAuthenticatorKerberos;
		break;
	case CAuthPlugin::eAuthAnonymous:
	default:
		mAuthenticator = new CAuthenticatorNone;
		break;
	}
	mAuthenticator->mDescriptor = mDescriptor;
}

void CAuthenticator::ResetAuthenticatorType(EAuthenticators type)
{
	// Add new
	switch(type)
	{
	case eNone:
	case ePlainText:
	case eSSL:
		SetDescriptor(cAuthenticatorDescriptors[type]);
		break;
	case eOAuth2:
		SetDescriptor(cOAuth2Descriptor);
		break;
	default:;
	}
}

cdstring CAuthenticator::GetSASLID() const
{
#ifdef __MULBERRY
	switch(mType)
	{
	case eNone:
	case ePlainText:
	case eSSL:
		return cSASLDescriptors[mType];
	case eOAuth2:		// The SASL mechanism depends on the server (stage 4)
		break;
	case ePlugin:
		CAuthPlugin* plugin = GetPlugin();
		if (plugin)
			return plugin->GetAuthTypeID();
	}
#endif
	
	return cdstring::null_str;
}

// Set descriptor and type
void CAuthenticator::SetDescriptor(const cdstring& desc)
{
	// Only bother if different
	if (mDescriptor != desc)
	{
		mDescriptor = desc;
		
		// Now set type based on this
		if (mDescriptor == cAuthenticatorDescriptors[eNone])
			mType = eNone;
		else if (mDescriptor == cAuthenticatorDescriptors[ePlainText])
			mType = ePlainText;
		else if (mDescriptor == cAuthenticatorDescriptors[eSSL])
			mType = eSSL;
		else if (mDescriptor == cOAuth2Descriptor)
			mType = eOAuth2;
		else
			mType = ePlugin;
		SetAuthenticatorType(mType);
	}
}

CAuthPlugin* CAuthenticator::GetPlugin() const
{
	switch(mType)
	{
	case eNone:
	case ePlainText:
	case eSSL:
	case eOAuth2:
	default:
		return NULL;
#ifdef __MULBERRY
	case ePlugin:
		return CPluginManager::sPluginManager.GetAuthPlugin(mDescriptor);
#endif
	}
}

cdstring CAuthenticator::GetInfo(void) const
{
	// Create string list of items
	cdstring info;
	cdstring temp = GetDescriptor();
	temp.quote();
	info += temp;
	if (mType != eNone)
	{
		info += cSpace;
		info += mAuthenticator->GetInfo();
	}

	// Got it all
	return info;
}

cdstring CAuthenticator::OAuth2NotSupported(const CINETAccount* acct)
{
	cdstring protocol;
	switch(acct->GetServerType())
	{
	case CINETAccount::eWebDAVCalendar:
	case CINETAccount::eCalDAVCalendar:
		protocol = "CalDAV";
		break;
	case CINETAccount::eCardDAVAdbk:
		protocol = "CardDAV";
		break;
	case CINETAccount::eManageSIEVE:
		protocol = "ManageSieve";
		break;
	case CINETAccount::eWebDAVPrefs:
		protocol = "WebDAV";
		break;
	default:
		protocol = acct->GetServerTypeString();
		break;
	}

	cdstring msg = rsrc::GetString("Error::INET::OAuth2NotSupported");
	msg.Substitute(protocol);
	return msg;
}

bool CAuthenticator::SetInfo(char_stream& txt, NumVersion vers_prefs)
{
	bool result = true;

	char* item = txt.get();
	if (item && *item)
	{
		cdstring temp = item;
		SetDescriptor(temp);

		// Parse actual auth data
		if (mType != eNone)
			result = mAuthenticator->SetInfo(txt, vers_prefs);
	}
	else
		result = false;

	return result;
}

#pragma mark ____________________________CAuthenticatorNone

cdstring CAuthenticatorNone::GetInfo(void) const
{
	return mFuture.GetInfo();
}

bool CAuthenticatorNone::SetInfo(char_stream& txt, NumVersion vers_prefs)
{
	return mFuture.SetInfo(txt, vers_prefs);
}


#pragma mark ____________________________CAuthenticatorUserPswd

unsigned long CAuthenticatorUserPswd::sPasswordsRead = 0;

CAuthenticatorUserPswd::CAuthenticatorUserPswd(const CAuthenticatorUserPswd& copy)
	: CAuthenticator(copy), mFuture(copy.mFuture)
{
	{
		std::shared_lock<std::shared_mutex> lock(copy.mCredentialsLock);
		mUID = copy.mUID;
		mPswd = copy.mPswd;
	}
	mSaveUID = copy.mSaveUID;
	mSavePswd = copy.mSavePswd;
}

cdstring CAuthenticatorUserPswd::GetUID(void) const
{
	std::shared_lock<std::shared_mutex> lock(mCredentialsLock);
	return mUID;
}

void CAuthenticatorUserPswd::SetUID(const cdstring& uid)
{
	std::unique_lock<std::shared_mutex> lock(mCredentialsLock);
	if (mUID != uid)
	{
		mUID = uid;
		mPswd = cdstring::null_str;
	}
}

cdstring CAuthenticatorUserPswd::GetPswd(void) const
{
	std::shared_lock<std::shared_mutex> lock(mCredentialsLock);
	return mPswd;
}

void CAuthenticatorUserPswd::SetPswd(const cdstring& pswd)
{
	{
		std::unique_lock<std::shared_mutex> lock(mCredentialsLock);
		mPswd = pswd;
	}
	secretforms::Remember(pswd);
}

cdstring CAuthenticatorUserPswd::GetInfo(void) const
{
	// Create string list of items
	cdstring info;

	cdstring temp = GetUID();
	temp.quote();
	info += temp;
	info += cSpace;

	// Never the password (OAUTH2-PLAN.md, task 2.6): the field stays, empty,
	// so that older versions still read the file (they ask for the
	// password).  "Save password" now means: kept in the keyring
	// (CPasswordManager).  Passwords of older files are still read below.
	temp = cdstring::null_str;
	temp.quote();
	info += temp;
	info += cSpace;

	info += (mSaveUID ? cValueBoolTrue : cValueBoolFalse);
	info += cSpace;

	info += (mSavePswd ? cValueBoolTrue : cValueBoolFalse);

	info += mFuture.GetInfo();

	return info;
}

bool CAuthenticatorUserPswd::SetInfo(char_stream& txt, NumVersion vers_prefs)
{
	bool result = true;

	cdstring uid;
	cdstring pswd;
	txt.get(uid);
	txt.get(pswd);
	pswd.Decrypt(cdstring::eEncryptSimplemUTF7);

	txt.get(mSaveUID);
	txt.get(mSavePswd);

	if (!mSavePswd)
		pswd = cdstring::null_str;
	CountReadPassword(pswd);
	{
		std::unique_lock<std::shared_mutex> lock(mCredentialsLock);
		mUID = uid;
		mPswd = pswd;
	}

	mFuture.SetInfo(txt, vers_prefs);

	return result;
}

#pragma mark ____________________________CAuthenticatorOAuth2

const char* CAuthenticatorOAuth2::cAutomatic = "automatic";

cdstring CAuthenticatorOAuth2::GetInfo(void) const
{
	// Never the client secret (rule of section 3): it is in the keyring
	cdstring info;

	cdstring temp = GetUID();
	temp.quote();
	info += temp;
	info += cSpace;

	temp = mProvider;
	temp.quote();
	info += temp;
	info += cSpace;

	temp = mClientID;
	temp.quote();
	info += temp;
	info += cSpace;

	temp = mTenant;
	temp.quote();
	info += temp;

	info += mFuture.GetInfo();

	return info;
}

void CAuthenticatorOAuth2::SetUID(const cdstring& uid)
{
	CAuthenticatorUserPswd::SetUID(textinput::SingleLine(uid.c_str()).c_str());
}

bool CAuthenticatorOAuth2::SetInfo(char_stream& txt, NumVersion vers_prefs)
{
	cdstring uid;
	txt.get(uid);
	SetUID(uid);

	cdstring provider;
	txt.get(provider);
	SetProvider(provider);

	txt.get(mClientID);
	txt.get(mTenant);

	mFuture.SetInfo(txt, vers_prefs);

	return true;
}

#pragma mark ____________________________CAuthenticatorKerberos

CAuthenticatorKerberos::CAuthenticatorKerberos(const CAuthenticatorKerberos& copy)
	: CAuthenticator(copy), mFuture(copy.mFuture)
{
	mDefaultPrincipal = copy.mDefaultPrincipal;
	mServerPrincipal = copy.mServerPrincipal;
	mDefaultUID = copy.mDefaultUID;
	// The user recovered by a logon is not copied (as before)
	mUID = copy.GetUID();
}

cdstring CAuthenticatorKerberos::GetUID(void) const
{
	std::shared_lock<std::shared_mutex> lock(mCredentialsLock);
	return mUID;
}

void CAuthenticatorKerberos::SetUID(const cdstring& uid)
{
	std::unique_lock<std::shared_mutex> lock(mCredentialsLock);
	mUID = uid;
}

cdstring CAuthenticatorKerberos::GetRecoveredUID() const
{
	std::shared_lock<std::shared_mutex> lock(mCredentialsLock);
	return mRecoveredUID;
}

void CAuthenticatorKerberos::SetRecoveredUID(const cdstring& uid)
{
	std::unique_lock<std::shared_mutex> lock(mCredentialsLock);
	mRecoveredUID = uid;
}

cdstring CAuthenticatorKerberos::GetInfo(void) const
{
	// Create string list of items
	cdstring info;

	info += (mDefaultPrincipal ? cValueBoolTrue : cValueBoolFalse);
	info += cSpace;

	cdstring temp = mServerPrincipal;
	temp.quote();
	info += temp;
	info += cSpace;

	info += (mDefaultUID ? cValueBoolTrue : cValueBoolFalse);
	info += cSpace;

	temp = GetUID();
	temp.quote();
	info += temp;

	info += mFuture.GetInfo();

	return info;
}

bool CAuthenticatorKerberos::SetInfo(char_stream& txt, NumVersion vers_prefs)
{
	bool result = true;

	txt.get(mDefaultPrincipal);
	txt.get(mServerPrincipal);
	txt.get(mDefaultUID);
	cdstring uid;
	txt.get(uid);
	SetUID(uid);

	mFuture.SetInfo(txt, vers_prefs);

	return result;
}
