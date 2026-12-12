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


// CINETAccount.cpp

// Header file for class/structs that define mail accounts

#include "CINETAccount.h"
#include <cctype>
#include <cstdio>
#include "CSecretScan.h"
#include "CAdminLock.h"
#include "CPasswordManager.h"

#include "CTextInput.h"

#include "CPreferenceVersions.h"

#include "char_stream.h"
#include "CStringUtils.h"
#include "CUtils.h"

extern const char* cSpace;
extern const char* cValueBoolTrue;
extern const char* cValueBoolFalse;

// Classes

#pragma mark ____________________________CINETAccount

const char* cINETDescriptors[] =
	{"Unknown",
	 "IMAP",
	 "POP3",
	 "Local",
	 "SMTP",
	 "NNTP",
	 "WebDAV Prefs",
	 "IMSP",
	 "ACAP",
	 "LDAP",
	 "Whois++",
	 "Finger",
	 "Local Adbk",
	 "Manage SIEVE",
	 "OS Adbk",
	 "Local Calendar",
	 "HTTP Calendar",
	 "WebDAV Calendar",
	 "CalDAV Calendar",
	 "CardDAV Calendar",
	 NULL};

const char* cTLSDescriptors[] =
	{"NoTLS",
	 "SSLv3",
	 "SSLv3Real",
	 "TLSv1",
	 "TLSv1SSLHello"};

CINETAccount::CINETAccount()
{
	mServerType = eUnknown;
	mTLSType = eNoTLS;
	mUseTLSClientCert = false;
	mLogonAtStart = false;
	mProtocol = NULL;
}

void CINETAccount::_copy(const CINETAccount& copy)
{
	mName = copy.mName;
	mServerType = copy.mServerType;
	mServerIP = copy.mServerIP;
	mTLSType = copy.mTLSType;
	mUseTLSClientCert = copy.mUseTLSClientCert;
	mTLSClientCert = copy.mTLSClientCert;
	mAuthenticator = copy.mAuthenticator;
	mLogonAtStart = copy.mLogonAtStart;
	mCWD = copy.mCWD;
	mFuture = copy.mFuture;
	mProtocol = copy.mProtocol;
}

// Compare with same type (do not compare protocols - only compare contents)
int CINETAccount::operator==(const CINETAccount& comp) const
{
	return (mName == comp.mName) &&
			(mServerType == comp.mServerType) &&
			(mServerIP == comp.mServerIP) &&
			(mTLSType == comp.mTLSType) &&
			(mUseTLSClientCert == comp.mUseTLSClientCert) &&
			(mTLSClientCert == comp.mTLSClientCert) &&
			(mAuthenticator == comp.mAuthenticator) &&
			(mLogonAtStart == comp.mLogonAtStart) &&
			(mCWD == comp.mCWD);
}

// New account being created
void CINETAccount::NewAccount()
{
	// Default to Implicit TLS (RFC 8314)
	switch (mServerType)
	{
	case eSMTP:
	case eCalDAVCalendar:
	case eCardDAVAdbk:
	case eWebDAVPrefs:
		mTLSType = eSSL;
		break;
	default:
		break;
	}
}

const char* CINETAccount::GetServerTypeString() const
{
	return cINETDescriptors[mServerType];
}

void CINETAccount::SetServerType(EINETServerType type)
{
	mServerType = type;
}

bool CINETAccount::SupportsTLSType(ETLSType type) const
{
	switch (mServerType)
	{
	case eIMAP:
	case ePOP3:
	case eSMTP:
	case eIMSP:
	case eACAP:
	case eLDAP:
		return true;
	case eLocal:
	case eNNTP:
	case eWHOISPP:
	case eFinger:
	case eLocalAdbk:
	case eOSAdbk:
	case eLocalCalendar:
	default:
		return false;
		
	// ManageSIEVE only does STARTTLS - no high port SSL
	case eManageSIEVE:
		return ((type != eSSL) && (type != eSSLv3));
		
	// HTTP only does SSL - no STARTTLS
	case eWebDAVPrefs:
	case eHTTPCalendar:
	case eWebDAVCalendar:
	case eCalDAVCalendar:
	case eCardDAVAdbk:
		return (type == eNoTLS) || (type == eSSL) || (type == eSSLv3);
	}
}

cdstring CINETAccount::GetInfo() const
{
	// Create string list of items
	cdstring info;
	cdstring temp = mName;
	temp.quote();
	temp.ConvertFromOS();
	info += temp;
	info += cSpace;

	temp = cINETDescriptors[mServerType];
	temp.quote();
	info += temp;
	info += cSpace;

	temp = mServerIP;
	temp.quote();
	info += temp;
	info += cSpace;

	info += (mLogonAtStart ? cValueBoolTrue : cValueBoolFalse);
	info += cSpace;

	info += "((";
	info += mAuthenticator.GetInfo();
	info += "))";
	info += cSpace;

	info += '(';
	info += GetCWD().GetInfo();
	info += ')';
	info += cSpace;

	// New for TLS support
	temp = cTLSDescriptors[mTLSType];
	temp.quote();
	info += temp;
	info += cSpace;
	
	// New for TLS client cert support
	info += (mUseTLSClientCert ? cValueBoolTrue : cValueBoolFalse);
	info += cSpace;

	// New for TLS client cert support
	temp = mTLSClientCert;
	temp.quote();
	temp.ConvertFromOS();
	info += temp;
	info += cSpace;

	// Future expansion
	info += mFuture.GetInfo();

	// Got it all
	return info;
}

void CINETAccount::SetServerIP(const cdstring& server_ip)
{
	mServerIP = textinput::SingleLine(server_ip.c_str()).c_str();
}

bool CINETAccount::SetInfo(char_stream& txt, NumVersion vers_prefs)
{
	bool result = true;

	// Determine account type first
	txt.get(mName, true);

	char* p = txt.get();
	mServerType = static_cast<EINETServerType>(::strindexfind(p, cINETDescriptors, eUnknown));

	// Cleaned as typed values are: a file written before carries the line
	// breaks of a pasted value
	cdstring server_ip;
	txt.get(server_ip);
	SetServerIP(server_ip);

	txt.get(mLogonAtStart);

	// Force reset of type to enforce typing rules
	// Must do this before authenticator is set
	SetServerType(mServerType);

	if (txt.start_sexpression())
	{
		if (txt.start_sexpression())
		{
			result = mAuthenticator.SetInfo(txt, vers_prefs);
			txt.end_sexpression();
		}
		txt.end_sexpression();
	}

	// >= v2.0a2
	if (VersionTest(vers_prefs, VERS_2_0_0_A_2) >= 0)
	{
		txt.start_sexpression();
			GetCWD().SetInfo(txt, vers_prefs);
		txt.end_sexpression();
	}

	// Expansion items:
	
	// TLS state
	p = txt.get();
	mTLSType = eNoTLS;
	if (p)
		for(int i = eNoTLS; i <= eTLSTypeMax; i++)
		{
			if (::strcmp(p, cTLSDescriptors[i]) == 0)
				mTLSType = (ETLSType) i;
		}

	// TLS client cert
	p = txt.get();
	if (p)
	{
		mUseTLSClientCert = (::strcmpnocase(p, cValueBoolTrue) == 0);
		
		txt.get(mTLSClientCert, true);
	}

	// Unknown expansion items
	mFuture.SetInfo(txt, vers_prefs);

	// A password in the server's address (task 2.9d): taken out of it
	const cdstring note = TakeURLCredentials(true);
	if (!note.empty())
		std::fprintf(stderr, "Preferences, account \"%s\": %s\n", mName.c_str(), note.c_str());

	return result;
}

cdstring CINETAccount::TakeURLCredentials(bool from_file)
{
	cdstring note;
	TakeURLCredentialsFrom(mServerIP, "server", from_file, note);
	if (mServerType != eLocal)
		ReduceServerField(note);
	cdstring* base = GetBaseRURLField();
	if (base != NULL)
		TakeURLCredentialsFrom(*base, "path", from_file, note);
	return note;
}

void CINETAccount::ReduceServerField(cdstring& note)
{
	std::string server(mServerIP.c_str(), mServerIP.length());
	cdstring said;

	// The scheme
	const std::size_t mark = server.find("://");
	if (mark != std::string::npos)
	{
		std::string scheme = server.substr(0, mark);
		for (char& c : scheme)
			c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
		server.erase(0, mark + 3);
		said += "The scheme \"";
		said += scheme.c_str();
		said += "://\" was removed from the server address";
		const bool secure = scheme == "https" || scheme == "imaps" || scheme == "pop3s" || scheme == "smtps" ||
			scheme == "ldaps" || scheme == "webcals" || scheme == "davs";
		if (secure && mTLSType == eNoTLS && SupportsTLSType(eSSL))
		{
			mTLSType = eSSL;
			said += "; TLS from the start is now on, as the address asked for it";
		}
		else if (!secure && mTLSType != eNoTLS)
			said += "; the account's TLS setting is kept";
		said += ".";
	}

	// A path: to the account's own path when it has an empty one
	const std::size_t slash = server.find_first_of("/?#");
	if (slash != std::string::npos)
	{
		std::string path = server.substr(slash);
		server.erase(slash);
		if (path != "/")
		{
			if (path[0] != '/')
				path.insert(0, "/");
			cdstring* base = GetBaseRURLField();
			if (!said.empty())
				said += " ";
			if (base != NULL && base->empty())
			{
				if (path[path.size() - 1] != '/' && path.find_first_of("?#") == std::string::npos)
					path += '/';
				*base = path.c_str();
				said += "The path \"";
				said += path.c_str();
				said += "\" was moved to the account's path.";
			}
			else if (base != NULL && *base != cdstring(path.c_str()))
			{
				said += "The path in the server address was removed; the account's path \"";
				said += *base;
				said += "\" is kept.";
			}
			else if (base == NULL)
				said += "The path in the server address was removed: this account has no path.";
		}
	}

	if (server.c_str() != std::string(mServerIP.c_str()))
		mServerIP = server.c_str();
	if (!said.empty())
	{
		if (!note.empty())
			note += " ";
		note += said;
	}
}

void CINETAccount::TakeURLCredentialsFrom(cdstring& field, const char* what, bool from_file, cdstring& note)
{
	std::string url(field.c_str(), field.length());
	std::string user;
	std::string password;
	if (secretscan::SplitUserInfo(url, user, password))
	{
		field = cdstring(url.c_str(), url.length());

		// A password authenticator (plain text, the SASL plugins), not OAuth2
		CAuthenticatorUserPswd* auth = dynamic_cast<CAuthenticatorUserPswd*>(mAuthenticator.GetAuthenticator());
		if (dynamic_cast<CAuthenticatorOAuth2*>(mAuthenticator.GetAuthenticator()) != NULL)
			auth = NULL;
		if (!note.empty())
			note += " ";
		note += "The user name and password were taken out of the ";
		note += what;
		note += " address.";
		if (auth != NULL)
		{
			// Given in the address: meant to be kept, as the boxes "Save
			// User ID" and "Keep Password in Keyring" would do (live test of
			// 2.9d: left unticked, the password was lost at the next start)
			if (!user.empty() && auth->GetUID().empty())
			{
				auth->SetUID(cdstring(user.c_str()));
				auth->SetSaveUID(true);
				note += " The user is now the account's user (\"Save User ID\" ticked).";
			}
			else if (!user.empty() && auth->GetUID() != cdstring(user.c_str()))
				note += " The user in the address differs from the account's user, which is kept.";
			else if (!user.empty())
				auth->SetSaveUID(true);
			if (!password.empty())
			{
				auth->SetPswd(cdstring(password.c_str()));
				if (from_file)
					CAuthenticatorUserPswd::CountReadPassword(auth->GetPswd());
				// Only where the box could be ticked by hand
				if (CPasswordManager::KeyringInUse() && !CAdminLock::sAdminLock.mLockSavePswd)
				{
					auth->SetSavePswd(true);
					note += " The password is now the account's password, kept in the keyring after the next "
						"logon (\"Keep Password in Keyring\" ticked: untick it to keep it for this session only).";
				}
				else if (!CPasswordManager::KeyringInUse())
					note += " The password is now the account's password, for this session only: no keyring is in use.";
				else
					note += " The password is now the account's password, for this session only: the administrator "
						"does not allow keeping passwords.";
			}
		}
		else if (!password.empty())
			note += " The password was dropped: this account does not sign in with a password.";
		secretscan::Wipe(password);
	}

	const std::vector<std::string> names = secretscan::CredentialParameters(std::string(field.c_str()));
	if (!names.empty())
	{
		if (!note.empty())
			note += " ";
		note += "The ";
		note += what;
		note += " address has a credential in its parameters (";
		for (std::size_t i = 0; i < names.size(); ++i)
		{
			if (i)
				note += ", ";
			note += names[i].c_str();
		}
		note += "): it stays, as the server needs it, but the preferences ask about it when saved.";
	}
}
