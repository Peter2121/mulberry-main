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


// CAuthenticator.h

// Class that holds authentication mechanism

#ifndef __CAUTHENTICATOR__MULBERRY__
#define __CAUTHENTICATOR__MULBERRY__

#include "CSecretForms.h"
#include "CFutureItems.h"
#include "cdstring.h"

#include <shared_mutex>

class CAuthPlugin;
class CINETAccount;

// The descriptor of eOAuth2, "OAuth2": also the Method popup's item
extern const char* cOAuth2Descriptor;

class CAuthenticator
{
public:
	enum EAuthenticators
	{
		eNone = 0,
		ePlainText,
		eSSL,
		ePlugin,
		eOAuth2				// OAUTH2-PLAN.md, task 3.1: descriptor "OAuth2"
	};

			CAuthenticator(bool letter = false);
			CAuthenticator(const CAuthenticator& copy);
	virtual	~CAuthenticator();

			CAuthenticator& operator=(const CAuthenticator& copy);				// Assignment with same type

	int operator==(const CAuthenticator& comp) const;							// Compare with same type

	virtual EAuthenticators GetAuthenticatorType(void) const
		{ return mType; }
	virtual void SetAuthenticatorType(EAuthenticators type);
	virtual void ResetAuthenticatorType(EAuthenticators type);

	virtual cdstring GetSASLID() const;
	virtual const cdstring& GetDescriptor() const
		{ return mDescriptor; }
	virtual void SetDescriptor(const cdstring& desc);

	virtual CAuthenticator* GetAuthenticator(void) const
		{ return mAuthenticator; }
	virtual CAuthPlugin* GetPlugin() const;

	virtual bool RequiresUserPswd(void) const
		{ return mAuthenticator->RequiresUserPswd(); }
	virtual bool RequiresKerberos(void) const
		{ return mAuthenticator->RequiresKerberos(); }

	virtual cdstring GetUniqueness(void) const									// Get string that defines 'uniqueness' of authenticator
		{ return mAuthenticator->GetUniqueness(); }

	// A copy (the user may change meanwhile, on another thread)
	virtual cdstring GetActualUID() const
		{ return cdstring::null_str; }

	virtual cdstring GetInfo(void) const;
	virtual bool SetInfo(char_stream& info, NumVersion vers_prefs);

	// The message of a protocol that cannot use OAuth2 yet (OAUTH2-PLAN.md,
	// rule "Unfinished paths fail cleanly"): "OAuth2 is not supported for
	// <the account's protocol> yet..."
	static cdstring OAuth2NotSupported(const CINETAccount* acct);

private:
	EAuthenticators	mType;
	cdstring		mDescriptor;
	CAuthenticator* mAuthenticator;
};

class CAuthenticatorNone : public CAuthenticator
{
public:
			CAuthenticatorNone()
				: CAuthenticator(true) {}
			CAuthenticatorNone(const CAuthenticatorNone& copy)
				: CAuthenticator(copy), mFuture(copy.mFuture) { }
	virtual	~CAuthenticatorNone() {}

	int operator==(const CAuthenticatorNone& comp) const				// Compare with same type
		{ return true; }

	virtual bool RequiresUserPswd(void) const
		{ return false; }
	virtual bool RequiresKerberos(void) const
		{ return false; }

	virtual cdstring GetUniqueness(void) const									// Get string that defines 'uniqueness' of authenticator
		{ return cdstring::null_str; }

	virtual cdstring GetInfo(void) const;
	virtual bool SetInfo(char_stream& info, NumVersion vers_prefs);

private:
	CFutureItems	mFuture;
};

// The user and the password are read and written by logons on any thread
// (the main thread, background mailbox logons, the mail check's
// reconnects; several accounts at once, async plan 9.7) while other
// threads read them: both under mCredentialsLock, shared to read, exclusive
// to write, and read as copies (a reference would be read after the lock
// is released).  The lock is held only to copy, never across a network
// call or a dialog.
class CAuthenticatorUserPswd : public CAuthenticator
{
public:
			CAuthenticatorUserPswd()
				: CAuthenticator(true)
				{ mSaveUID = false; mSavePswd = false; }
			CAuthenticatorUserPswd(const CAuthenticatorUserPswd& copy);
	virtual	~CAuthenticatorUserPswd() {}

	int operator==(const CAuthenticatorUserPswd& comp) const				// Compare with same type
		{ return (GetUID() == comp.GetUID()) &&
					(mSaveUID == comp.mSaveUID) && (mSavePswd == comp.mSavePswd); }

	virtual bool RequiresUserPswd(void) const
		{ return true; }
	virtual bool RequiresKerberos(void) const
		{ return false; }

	virtual cdstring GetUID(void) const;
	virtual void SetUID(const cdstring& uid);				// Reset password if UID changes

	virtual cdstring GetPswd(void) const;
	virtual void SetPswd(const cdstring& pswd);				// never written in the preferences (task 2.9a)
	
	virtual bool GetSaveUID(void) const
		{ return mSaveUID; }
	virtual void SetSaveUID(bool save_uid)
		{ mSaveUID = save_uid; }

	virtual bool GetSavePswd(void) const
		{ return mSavePswd; }
	virtual void SetSavePswd(bool save_pswd)
		{ mSavePswd = save_pswd; }

	virtual cdstring GetUniqueness(void) const									// Get string that defines 'uniqueness' of authenticator
		{ return GetUID(); }

	virtual cdstring GetActualUID() const
		{ return GetUID(); }

	virtual cdstring GetInfo(void) const;
	virtual bool SetInfo(char_stream& info, NumVersion vers_prefs);

	// Passwords decoded from a preferences file (OAUTH2-PLAN.md, task 2.7),
	// whatever the format: counted by every reader, reset by
	// CPreferencesFile before a read
	static void CountReadPassword(const cdstring& pswd)
		{ if (!pswd.empty()) ++sPasswordsRead; }
	static unsigned long GetPasswordsRead()
		{ return sPasswordsRead; }
	static void ResetPasswordsRead()
		{ sPasswordsRead = 0; }

private:
	static unsigned long	sPasswordsRead;
	mutable std::shared_mutex	mCredentialsLock;		// mUID, mPswd
	cdstring 		mUID;
	cdstring 		mPswd;
	bool 			mSaveUID;
	bool 			mSavePswd;
	CFutureItems	mFuture;			// Future preference items
};

// OAuth2 (OAUTH2-PLAN.md, task 3.1). Derived from CAuthenticatorUserPswd so
// that code reading the user of any account (GetAuthenticatorUserPswd()->
// GetUID(), a plain cast) stays safe; but RequiresUserPswd() is false: no
// password is asked for, kept or stored.
//
// Saved in the preferences: the user (e-mail), the provider ID ("automatic"
// or an ID of the provider files, section 7), the account's own client ID
// and tenant (empty: the provider file's), then future items. The client
// secret is never saved there: it lives in memory here, and the keyring
// (task 3.2) holds it. A Mulberry without OAuth2 reads "OAuth2" as a missing
// plugin (CAuthenticatorNone), keeps these fields as future items and writes
// them back unchanged.
class CAuthenticatorOAuth2 : public CAuthenticatorUserPswd
{
public:
	static const char* cAutomatic;		// The provider ID "automatic"

			CAuthenticatorOAuth2()
				: mProvider(cAutomatic) {}
			CAuthenticatorOAuth2(const CAuthenticatorOAuth2& copy)
				: CAuthenticatorUserPswd(copy), mProvider(copy.mProvider), mClientID(copy.mClientID),
					mClientSecret(copy.mClientSecret), mTenant(copy.mTenant), mFuture(copy.mFuture) {}
	virtual	~CAuthenticatorOAuth2() {}

	// The client secret is not compared, like a password: it is not a
	// preference
	int operator==(const CAuthenticatorOAuth2& comp) const						// Compare with same type
		{ return CAuthenticatorUserPswd::operator==(comp) && (mProvider == comp.mProvider) &&
					(mClientID == comp.mClientID) && (mTenant == comp.mTenant); }

	virtual bool RequiresUserPswd(void) const
		{ return false; }
	virtual bool RequiresKerberos(void) const
		{ return false; }

	// The user is an e-mail address: one line, blanks at the ends removed
	// (textinput::SingleLine), also when read from a file
	virtual void SetUID(const cdstring& uid);

	const cdstring& GetProvider() const
		{ return mProvider; }
	void SetProvider(const cdstring& provider)
		{ mProvider = provider.empty() ? cdstring(cAutomatic) : provider; }
	bool IsAutomatic() const
		{ return mProvider == cAutomatic; }

	const cdstring& GetClientID() const
		{ return mClientID; }
	void SetClientID(const cdstring& client_id)
		{ mClientID = client_id; }

	// In memory only (see above)
	const cdstring& GetClientSecret() const
		{ return mClientSecret; }
	void SetClientSecret(const cdstring& secret)
		{ mClientSecret = secret; secretforms::Remember(secret); }

	const cdstring& GetTenant() const
		{ return mTenant; }
	void SetTenant(const cdstring& tenant)
		{ mTenant = tenant; }

	virtual cdstring GetUniqueness(void) const									// Get string that defines 'uniqueness' of authenticator
		{ return mProvider + "\n" + mClientID + "\n" + mTenant + "\n" + GetUID(); }

	virtual cdstring GetInfo(void) const;
	virtual bool SetInfo(char_stream& info, NumVersion vers_prefs);

private:
	cdstring		mProvider;
	cdstring		mClientID;
	cdstring		mClientSecret;
	cdstring		mTenant;
	CFutureItems	mFuture;			// Future preference items
};

class CAuthenticatorKerberos : public CAuthenticator
{
public:
			CAuthenticatorKerberos()
				: CAuthenticator(true) { mDefaultPrincipal = true; mDefaultUID = true; }
			CAuthenticatorKerberos(const CAuthenticatorKerberos& copy);
	virtual	~CAuthenticatorKerberos() {}

	int operator==(const CAuthenticatorKerberos& comp) const						// Compare with same type
		{ return (mDefaultPrincipal == comp.mDefaultPrincipal) && (mServerPrincipal == comp.mServerPrincipal) &&
					(mDefaultUID == comp.mDefaultUID) && (GetUID() == comp.GetUID()); }

	virtual bool RequiresUserPswd(void) const
		{ return false; }
	virtual bool RequiresKerberos(void) const
		{ return true; }

	virtual bool GetDefaultPrincipal(void) const
		{ return mDefaultPrincipal; }
	virtual void SetUsePrincipal(bool use_default)
		{ mDefaultPrincipal = use_default; }

	virtual const cdstring& GetServerPrincipal(void) const
		{ return mServerPrincipal; }
	virtual void SetServerPrincipal(const cdstring& principal)
		{ mServerPrincipal = principal; }

	virtual bool GetDefaultUID(void) const
		{ return mDefaultUID; }
	virtual void SetUseUID(bool use_default)
		{ mDefaultUID = use_default; }

	// As CAuthenticatorUserPswd's: copies, under mCredentialsLock (the user
	// recovered is written by a logon, on any thread)
	virtual cdstring GetUID(void) const;
	virtual void SetUID(const cdstring& uid);

	virtual cdstring GetRecoveredUID() const;
	virtual void SetRecoveredUID(const cdstring& uid);

	virtual cdstring GetUniqueness(void) const									// Get string that defines 'uniqueness' of authenticator
		{ return mServerPrincipal + (mDefaultPrincipal ? "1" : "0") + GetUID() + (mDefaultUID ? "1" : "0"); }

	virtual cdstring GetActualUID() const
		{ return GetRecoveredUID(); }

	virtual cdstring GetInfo(void) const;
	virtual bool SetInfo(char_stream& info, NumVersion vers_prefs);

private:
	bool			mDefaultPrincipal;		// Use default principal?
	cdstring		mServerPrincipal;		// Kerberos Principal
	bool			mDefaultUID;			// Use default user id?
	mutable std::shared_mutex	mCredentialsLock;	// mUID, mRecoveredUID
	cdstring		mUID;					// Server user ID
	cdstring		mRecoveredUID;			// UID returned by plugin
	CFutureItems	mFuture;				// Future preference items
};

#endif
