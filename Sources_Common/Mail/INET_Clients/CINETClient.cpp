/*
    Copyright (c) 2007-2009 Cyrus Daboo. All rights reserved.
    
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


// Header for INET client class

// This is an abstract base class that can be used with IMAP, IMSP & ACAP protocols

#include "CINETClient.h"

#include "CTimingLog.h"
#include "CINETCommon.h"
#include "CLogonRetry.h"
#include "CINETProtocol.h"

#include "CAdbkProtocol.h"
#include "CAppIdentity.h"
#include "CAddress.h"
#include "CAuthPlugin.h"
#include "CCalendarProtocol.h"
#include "CCertificateManager.h"
#include "CCharSpecials.h"
#include "CFilterProtocol.h"
#include "CIdentity.h"
#include "CMailControl.h"
#include "CMboxProtocol.h"
#include "CMulberryApp.h"
#include "CMulberryCommon.h"
#include "COAuth2Tokens.h"
#include "COptionsProtocol.h"
#include "CPluginManager.h"
#include "CPreferences.h"
#include "CSecretStore.h"
#include "CSecurityPlugin.h"
#include "CStatusWindow.h"
#include "CStreamFilter.h"
#include "CStreamType.h"
#include "CStringUtils.h"
#include "CTaskClasses.h"
#include "CTCPException.h"
#include "CXStringResources.h"

#include "CStoredAnswer.h"
#include "MainThread.h"
#include "ThreadStop.h"

#include "CPRECIS.h"
#include "base64.h"

#include "oauth2/Encoding.h"
#include "oauth2/Sasl.h"

#if __dest_os == __mac_os || __dest_os == __mac_os_x

#include <LThread.h>

#elif __dest_os == __win32_os

#include <WIN_LStream.h>
#include "StValueChanger.h"

#elif __dest_os == __linux_os
#include "CWaitCursor.h"
#include "UNX_LStream.h"
#include "StValueChanger.h"
#endif

#include <stdio.h>
#include <stdlib.h>

#include <ios>
#include <strstream>
#include <sodium.h>

#include <atomic>
#include <cctype>
#include <cerrno>
#include <chrono>
#include <cstring>
#include <thread>
#include <typeinfo>
#include <vector>

extern const char* cSpace;

#define FORCE_LOGIN 1

namespace
{

// A failed command's outcome in the timing log (task C0): the failure's kind
// from the exception's class and code, never its text (a server's answer can
// name the user)
std::string TimingFailure(std::exception& ex)
{
	std::string kind;
	if (dynamic_cast<CTCPTimeoutException*>(&ex) != NULL)
		kind = "timeout";
	else if (CTCPException* tcp = dynamic_cast<CTCPException*>(&ex))
	{
		switch (tcp->error())
		{
		case CTCPException::err_TCPAbort:
			kind = "aborted";
			break;
		case CTCPException::err_TCPFailed:
			kind = "connection failed";
			break;
		case ENETRESET:
			// Also the connection check's abort (CTCPSocket::SetNetworkAbort)
			kind = "network reset";
			break;
		case CTCPException::err_TCPNoSSLPlugin:
		case CTCPException::err_TCPSSLError:
		case CTCPException::err_TCPSSLCertError:
		case CTCPException::err_TCPSSLCertNoAccept:
		case CTCPException::err_TCPSSLClientCertLoad:
			kind = "TLS error";
			break;
		default:
			// The socket's errno
			kind = "socket error " + std::to_string(tcp->error());
			break;
		}
	}
	else if (CINETClient::CINETException* inet = dynamic_cast<CINETClient::CINETException*>(&ex))
	{
		switch (inet->error())
		{
		case CINETClient::CINETException::err_NoResponse:
			kind = "NO answer";
			break;
		case CINETClient::CINETException::err_BadResponse:
			kind = "BAD answer";
			break;
		case CINETClient::CINETException::err_BadParse:
			kind = "answer not understood";
			break;
		case CINETClient::CINETException::err_NoSTARTTLS:
			kind = "no STARTTLS";
			break;
		case CINETClient::CINETException::err_TryCreateRetry:
			kind = "TRYCREATE answer";
			break;
		default:
			kind = "protocol error";
			break;
		}
	}
	else if (CNetworkException* net = dynamic_cast<CNetworkException*>(&ex))
		kind = "network error " + std::to_string(net->error());
	else
		kind = "exception";
	return "(failed: " + kind + ")";
}

} // namespace

#pragma mark ____________________________CINETClientResponse

CINETClient::CINETClientResponse::CINETClientResponse()
{
	code = cNoResponse;
}

// Copy constructor
CINETClient::CINETClientResponse::CINETClientResponse(const CINETClientResponse& copy)
	: code(copy.code),
	  tag_msg(copy.tag_msg),
	  untag_msgs(copy.untag_msgs)
{
}

// Assignment with same type
CINETClient::CINETClientResponse& CINETClient::CINETClientResponse::operator=(const CINETClientResponse& copy)
{
	code = copy.code;
	tag_msg = copy.tag_msg;
	untag_msgs = copy.untag_msgs;

	return *this;
}

// Find some text in a tagged response
bool CINETClient::CINETClientResponse::FindTagged(const char* tagged) const
{
	 return (::strstrnocase(tag_msg, tagged) != NULL);
}

// Added untagged response to list
void CINETClient::CINETClientResponse::AddUntagged(const char* untagged)
{
	untag_msgs.push_back(untagged);
}

// Find some text in an untagged response
bool CINETClient::CINETClientResponse::CheckUntagged(const char* key, bool token) const
{
	char* strtok_save = NULL;	// for strtok_r: strtok's position is shared by all threads
	for(cdstrvect::const_iterator iter = untag_msgs.begin(); iter != untag_msgs.end(); iter++)
	{
		cdstring temp = *iter;
		::strupper(temp);
		if (token)
		{
			const char* tok = ::strtok_r(temp, " ", &strtok_save);
			while(tok)
			{
				if (!::strcmp(tok, key))
					return true;
				
				tok = ::strtok_r(NULL, " ", &strtok_save);
			}
		}
		else if (::strstr(temp.c_str(), key) != NULL)
			return true;
	}

	return false;
}

// Get untagged response matching key
const cdstring& CINETClient::CINETClientResponse::GetUntagged(const char* key) const
{
	for(cdstrvect::const_iterator iter = untag_msgs.begin(); iter != untag_msgs.end(); iter++)
	{
		if (::strstrnocase(*iter, key) != NULL)
			return *iter;
	}

	return cdstring::null_str;
}

// Get untagged response matching key and remove from list
cdstring CINETClient::CINETClientResponse::PopUntagged(const char* key)
{
	for(cdstrvect::iterator iter = untag_msgs.begin(); iter != untag_msgs.end(); iter++)
	{
		if (::strstrnocase(*iter, key) != NULL)
		{
			cdstring temp(*iter);
			untag_msgs.erase(iter);
			return temp;
		}
	}

	return cdstring::null_str;
}

// Get last untagged response
cdstring CINETClient::CINETClientResponse::PopUntagged()
{
	cdstring result;

	if (untag_msgs.size())
	{
		result = untag_msgs.back();
		untag_msgs.pop_back();
	}
	
	return result;
}

// Clear messages
void CINETClient::CINETClientResponse::Clear()
{
	code = cResponseError;
	tag_msg = cdstring::null_str;
	untag_msgs.clear();
}

#pragma mark ____________________________CINETClient

// C O N S T R U C T I O N / D E S T R U C T I O N  M E T H O D S

// Default constructor

CINETClient::CINETClient()
{
	mOwner = NULL;
	mPrivateAccount = NULL;
	mStream = NULL;

	// Init instance variables
	InitINETClient();

}

CINETClient::CINETClient(CINETProtocol* owner)
{
	mOwner = owner;
	mPrivateAccount = NULL;
	mStream = NULL;

	// Init instance variables
	InitINETClient();
}

// Copy constructor
CINETClient::CINETClient(const CINETClient& copy, CINETProtocol* owner)
{
	mOwner = owner;
	mPrivateAccount = NULL;
	mStream = copy.mStream ? new CTCPStream(*copy.mStream) : NULL;

	// Init instance variables
	InitINETClient();

	// Clone server details
	mServerAddr = copy.mServerAddr;
}

CINETClient::~CINETClient()
{
	// Always delete buffers just in case
	delete[] mLineData;
	mLineData = NULL;
	delete[] mLongLine;
	mLongLine = NULL;

	mOwner = NULL;
	delete mPrivateAccount;
	mPrivateAccount = NULL;
	delete mStream;
	mStream = NULL;
}

// Create duplicate, empty connection
CINETClient* CINETClient::CloneConnection()
{
	// Copy construct this
	return NULL;

}

void CINETClient::InitINETClient()
{
	// Init instance variables
	mServerAddr = cdstring::null_str;
	mServerID = cdstring::null_str;

	mLineData = NULL;
	mLongLine = NULL;
	mTag[0] = 0;
	mTagCount = 0;
	mUseTag = true;
	mDoesTaggedResponses = false;
	mAuthenticated = false;

	mRcvStream = NULL;
	mRcvOStream = NULL;

	mAsyncLiteral = false;
	mAsyncLiteralLimit = 0;
	mLoginAllowed = true;
	mAuthLoginAllowed = false;
	mAuthPlainAllowed = false;
	mAuthAnonAllowed = false;
	mAuthXOAuth2Allowed = false;
	mAuthOAuthBearerAllowed = false;
	mOAuth2Attempt = 0;
	mOAuth2Outcome = eOAuth2None;
	mOAuth2RefusalFinal = true;
	mOAuth2LastTry = true;
	mAuthInitialClientData = false;
	mAuthBase64 = true;
	mSTARTTLSAllowed = false;

	mSilentCommand = false;
	mSilentError = false;
	mAllowLog = true;
	mLogType = CLog::eLogNone;

	mItemCtr = 0;
	mItemTotal = 0;
	mStatusUpdateTime = 0;

	mStatusQueue = 0;
	mBusyCursorStarts = 0;
	mStatusID = NULL;
	mErrorID = NULL;
	mNoBadID = NULL;

}

void CINETClient::SetPrivateAccount(CINETAccount* acct)
{
	delete mPrivateAccount;
	mPrivateAccount = acct;
}

CINETAccount* CINETClient::GetAccount() const
{
	return (mPrivateAccount != NULL) ? mPrivateAccount : mOwner->GetAccount();
}

const cdstring& CINETClient::GetCertText() const
{
	if (mStream != NULL)
	{
		return mStream->GetCertText();
	}
	else
		return cdstring::null_str;
}

// Add string for output processing
void CINETClient::SendString(const char* str, int flags)
{
	// Only if we have a stream
	if (!mStream)
		return;

	// Indicates literal sending required
	size_t literal_size = 0;

	const char* s = str;
	cdstring temp;

	// Look at flags
	if (flags & (eQueueProcess | eQueueLiteral | eQueueManualLiteral | eQueueBuffer))
	{
		// Check forced literal
		if (flags & eQueueManualLiteral)
			literal_size = GetManualLiteralLength();
		else if (flags & eQueueLiteral)
			literal_size = ::strlen(s);
		else if (flags & eQueueBuffer)
			literal_size = *reinterpret_cast<const uint32_t*>(s);
		else
		{
			temp = s;
			literal_size = ProcessString(temp);
			if (!literal_size)
				s = temp.c_str();
		}
	}

	// If literal_size => do literal
	if (literal_size)
	{
		// A literal needs the server (a synchronising one waits for its
		// continuation): not a prepared command (task C8), sent from here; a
		// text collected only (INETCollectText): not preparable
		if (mCollectText)
		{
			mCollectLiteral = true;
			return;
		}
		if (mCheckPrepared)
			INETSendCollected("a literal in the command");

		bool use_async = mAsyncLiteral &&
			(mAsyncLiteralLimit == 0 || literal_size <= mAsyncLiteralLimit);
		char size[32];
		::snprintf(size, 32, use_async ? "{%zu+}" : "{%zu}", literal_size);
		mStream->write(size, ::strlen(size));
		mStream->write(cCRLF, 2);
		if (mAllowLog)
			mLog.LogPartialEntry(size);

		// Synchronising literal
		if (!use_async)
		{
			// Flush out to server
			*mStream << std::flush;

			// Now process responses waiting for continuation
			INETProcess();

			// Only valid state is to have a continuation so fall through and send the literal
		}

		// Non-synchronising literal
		if (flags & eQueueManualLiteral)
			// Send manual literal
			SendManualLiteral();
		else if (flags & eQueueBuffer)
		{
			mStream->write(s + sizeof(uint32_t), literal_size);
			if (mAllowLog)
			{
				cdstring temp2(s + sizeof(uint32_t), literal_size);
				temp2.FilterInEscapeChars(cCEscapeChar);
				mLog.LogPartialEntry(temp2);
			}
		}
		else
		{
			mStream->write(s, ::strlen(s));
			if (mAllowLog)
				mLog.LogPartialEntry(s);
		}
	}
	else if (s && *s)
	{
		WriteCommandText(s, ::strlen(s));
		if (mAllowLog)
			mLog.LogPartialEntry(s);
	}
	else
	{
		WriteCommandText("\"\"", 2);
		if (mAllowLog)
			mLog.LogPartialEntry("\"\"");
	}
}

// A command's text: to the stream, or collected while it may be a prepared
// one (task C8: nothing sent until its end decides)
void CINETClient::WriteCommandText(const char* data, std::size_t length)
{
	if (mCheckPrepared || mCollectText)
		mCheckText.append(data, length);
	else
		mStream->write(data, length);
}

// Process for output (maybe quote specials or literalise), always quote
int CINETClient::ProcessString(cdstring& str)
{
	bool quote = false;
	bool literal = false;

	// Look for special cases
	const char* p = str.c_str();
	while(*p && !literal)
	{
		switch(cINETChar[(unsigned char) *p++])
		{
		case 0: // Atom
			break;
		case 1: // Quote
		case 2: // Escaped	 - quoting will force escaping
			quote = true;
			break;
		case 3: // Literal
			literal = true;
			break;
		}
	}

	// Process literal above all else
	if (literal)

		// Just return literal size - will be sent as is
		return str.length();

	// Quote forcibiliy  (use INET style escape chars)
	if (quote || str.empty())
		str.quote(true, true);

	return 0;
}

// Get length of manually processed literal
int CINETClient::GetManualLiteralLength()
{
	return 0;	// Default action
}

// Send manual literal
void CINETClient::SendManualLiteral()
{
	// Do nothing
}

// Initialise item counter
void CINETClient::InitItemCtr(unsigned long total)
{
	// Reset item counter for feedback
	mItemTotal = total;
	mItemCtr = 0;
	mStatusUpdateTime = ::time(NULL);
}

// Bump the item counter
void CINETClient::BumpItemCtr(const char* rsrcid)
{
	mItemCtr++;
	time_t now = ::time(NULL);

	if (::difftime(now, mStatusUpdateTime) > 0)
	{
		mStatusUpdateTime = now;
		DisplayItemCtr(rsrcid);
	}
}

// Check and update time since last status
void CINETClient::DisplayItemCtr(const char* rsrcid) const
{
	if (mItemTotal)
		CStatusWindow::SetIMAPStatus2(rsrcid, mItemCtr, mItemTotal);
	else
		CStatusWindow::SetIMAPStatus1(rsrcid, mItemCtr);
}

#pragma mark ____________________________Start/Stop

// Start TCP
void CINETClient::Open()
{
	// Stored answers belong to the session they came from (tasks C3, C8)
	INETDropPendingAnswers();
	INETDropPreparedAnswers();

	// Only if we have a stream
	if (!mStream)
		return;

	try
	{
		// Start action
		StINETClientAction status(this, "Status::INET::Connecting", "Error::INET::OSErrOpen", "Error::INET::NoBadOpen");

		// Init TCP
		mStream->TCPOpen();

		// Set server TCP info if not already
		{
			timinglog::Scope timing("net", "DNS lookup");
			if (timinglog::Enabled() && (GetAccount() != NULL))
				timing.SetDetails(std::string("account \"") + GetAccount()->GetName().c_str() + "\"");
			LookupServer();
		}

		// Create buffers
		mLineData = new char[cINETBufferLen];

		// Create log entry
		mLog.StartLog(mLogType, mServerAddr);
	}
	catch (std::exception& ex)
	{
		CLOG_LOGCATCH(std::exception&);

		mStream->TCPClose();

		Close();
		mServerAddr = cdstring::null_str;

		// Handle error
		INETDisplayError(ex, "Error::INET::OSErrOpen", "Error::INET::NoBadOpen");

		// Set status
		CStatusWindow::SetIMAPStatus("Status::INET::NotConnected");

		CLOG_LOGRETHROW;
		throw;
	}
	catch (...)
	{
		CLOG_LOGCATCH(...);

		mStream->TCPClose();

		Close();
		mServerAddr = cdstring::null_str;

		// Handle error
		INETDisplayError(CINETException::err_INETUnknown, "Error::INET::OSErrOpen", "Error::INET::NoBadOpen");

		// Set status
		CStatusWindow::SetIMAPStatus("Status::INET::NotConnected");

		CLOG_LOGRETHROW;
		throw;
	}

}

// Reset acount info
void CINETClient::Reset()
{
	// Does nothing
}

// Release TCP
void CINETClient::Close()
{
	// Stored answers belong to the session they came from, and their replay
	// needs the line buffer (tasks C3, C8)
	INETDropPendingAnswers();
	INETDropPreparedAnswers();

	// A command still timed (a captured one whose answer was just dropped)
	// is written now: at quit no next command would write it (task C0)
	TimingStop("(ended with the connection)");

	// Delete buffers
	delete[] mLineData;
	mLineData = NULL;

	// Set status
	CStatusWindow::SetIMAPStatus("Status::INET::NotConnected");

	// Last log entry
	mLog.StopLog();

	// Stop busy cursor
#if __dest_os == __mac_os || __dest_os == __mac_os_x
	//::StopSpinning();
#elif __dest_os == __win32_os
	CMulberryApp::sApp->EndWaitCursor();
#elif __dest_os == __linux_os
	//Busy cursor will turn itself off
#else
#error __dest_os
#endif

}

// Program initiated abort
void CINETClient::Abort()
{
	// Just set flag in stream-socket and allow it to abort itself
	if (mStream)
		mStream->SetAbort();
}

// Forced close
void CINETClient::Forceoff()
{
}

// Server and port to connect to
void CINETClient::GetServerAddress(cdstring& name, tcp_port& port)
{
	name = mOwner ? GetAccount()->GetServerIP() : mServerAddr;
	port = GetDefaultPort();
}

// Lookup IMAP server
void CINETClient::LookupServer()
{
	// Only if we have a stream
	if (!mStream)
		return;

	// reset server address if owner exists (it may not e.g. in password plugins)
	cdstring desc;
	if (mOwner)
	{
		mServerAddr = GetAccount()->GetServerIP();

		// Socket descriptor is server address, authenticator descriptor and TLS type
		desc = mServerAddr;
		desc += GetAccount()->GetAuthenticator().GetDescriptor();
		desc += cdstring((long) GetAccount()->GetTLSType());
	}
	else
		// If no owner just use existing server address - it must have already been set
		desc = mServerAddr;

	// Set server TCP info if not already
	if (mStream->GetDescriptor() != desc)
	{
		mStream->SetDescriptor(desc);

		// Find out whether reverse lookup is required
		bool need_cname = false;
		if (mOwner)
		{
			switch(GetAccount()->GetAuthenticatorType())
			{
			case CAuthenticator::eNone:			// Actually ANONYMOUS!
			case CAuthenticator::ePlainText:
			case CAuthenticator::eSSL:			// Actually EXTERNAL
			case CAuthenticator::eOAuth2:
			default:;
				break;

			// These ones do AUTHENTICATE processing via plugin
			case CAuthenticator::ePlugin:
				{
					// See if plugin wants cname
					CAuthPlugin* plugin	= GetAccount()->GetAuthenticator().GetPlugin();
					need_cname = plugin ? plugin->NeedCNAME() : false;
				}
				break;
			}
		}

		try
		{
			// Specify remote ip addr (will do reverse lookup if required by auth plugin)
			mStream->TCPSpecifyRemoteName(mServerAddr, GetDefaultPort(), need_cname);
		}
		catch (...)
		{
			CLOG_LOGCATCH(...);

			// Force invalid descriptor to make sure its looked up again
			mStream->SetDescriptor(cdstring::null_str);

			CLOG_LOGRETHROW;
			throw;
		}
	}

}

#pragma mark ____________________________Login & Logout

namespace
{

// Microsoft's "User is authenticated but not connected." (task 4.1b): 10
// connections at most, 2 seconds apart, with 30 seconds after the fifth
const unsigned long cNotConnectedTries = 10;
const unsigned long cNotConnectedPause = 2;
const unsigned long cNotConnectedLongPause = 30;

} // namespace

// Logon to the server.  With OAuth2 (OAUTH2-PLAN.md, tasks 4.1 and 4.1b) the
// access token is obtained before the connection is opened (a sign-in in the
// browser may take minutes, which an open connection would not survive), and
// a logon that fails is made again on a new connection:
// - the token refused: with a refreshed token, then with one from a new
//   sign-in (Microsoft does not attach the mailbox after a second
//   AUTHENTICATE on the same connection);
// - Microsoft's "User is authenticated but not connected.": with another
//   address of the server and a new token (refreshed), up to 10
//   connections.  The failure stays with the group of machines behind one
//   address for a while, whatever the token (seen 2026-12-04: 10 fresh
//   tokens failed on one address, a restart on another address worked).
//   After the 10th, a new sign-in is offered (Sign In, Cancel), then one
//   more connection: the refreshed tokens continue one sign-in, which may
//   be what fails (seen 2026-12-14: 10 refreshed tokens failed on 9
//   addresses, a new sign-in worked at once).  Cancelled: nothing more shown.
// Only the last failure is shown.
void CINETClient::Logon()
{
	mLogonCancelled = false;
	mLogonNoNetwork = false;
	const bool oauth2 = OAuth2Supported() && (GetAccount()->GetAuthenticatorType() == CAuthenticator::eOAuth2);
	COAuth2Manager::Request request;
	if (oauth2)
	{
		std::string error;
		if (!COAuth2Tokens::MakeRequest(GetAccount(), request, error))
			OAuth2LogonFailure(error.c_str(), false);
		mOAuth2Provider = request.provider.id;
		mOAuth2User = request.user;
		mOAuth2Sasl = request.provider.sasl;
	}

	unsigned long attempt = 0;			// 0: the token in memory or refreshed, 1: refreshed, 2: signed in
	unsigned long not_connected = 0;	// connections answered "not connected"
	bool not_connected_sign_in = false;	// the try after every "not connected": with a new sign-in
	while (true)
	{
		// The token, before connecting
		if (oauth2 && mOAuth2Token.empty())
		{
			timinglog::Scope token_timing("oauth2", "token");
			const COAuth2Manager::Result token = COAuth2Tokens::TokenForLogon(request, attempt == 2,
				[this](bool pause) { INETPauseAction(pause); });
			if (timinglog::Enabled())
				token_timing.SetDetails(std::string("account \"") + GetAccount()->GetName().c_str() + "\" " +
					((token.status != COAuth2Manager::eOK) ? "(failed)" :
					 (token.source == COAuth2Manager::eRefreshed) ? "(refreshed)" :
					 (token.source == COAuth2Manager::eSignedIn) ? "(new sign-in)" : "(from memory)"));
			if (token.status != COAuth2Manager::eOK)
			{
				// Cancelled by the user: not tried again (C1); without network
				// at an account's start: tried again later, not shown
				const bool cancelled = (token.status == COAuth2Manager::eCancelled);
				if (cancelled)
					mLogonCancelled = true;
				const bool network = (token.error.kind == oauth2::TokenError::Kind::Network) ||
										(token.error.kind == oauth2::TokenError::Kind::Timeout);
				if (network)
					mLogonNoNetwork = true;
				OAuth2LogonFailure(token.message.c_str(), cancelled || (network && CLogonRetry::QuietNetworkFailure()));
			}
			mOAuth2Token = token.access_token;

			// For the log: where the token came from, and a fingerprint (not
			// the token) showing whether it changed
			unsigned char hash[crypto_hash_sha256_BYTES];
			crypto_hash_sha256(hash, reinterpret_cast<const unsigned char*>(mOAuth2Token.data()), mOAuth2Token.size());
			char fingerprint[9];
			::snprintf(fingerprint, sizeof(fingerprint), "%02x%02x%02x%02x", hash[0], hash[1], hash[2], hash[3]);
			cdstring entry = "OAuth2: token ";
			entry += fingerprint;
			entry += (token.source == COAuth2Manager::eRefreshed) ? " (refreshed)" :
						(token.source == COAuth2Manager::eSignedIn) ? " (new sign-in)" : " (from memory)";
			mLog.LogEntry(entry);
		}

		mOAuth2Attempt = attempt;
		mOAuth2Outcome = eOAuth2None;
		mOAuth2RefusalFinal = true;
		mOAuth2LastTry = not_connected_sign_in;
		try
		{
			LogonOnce();
			ForgetOAuth2Token();
			mOAuth2LastTry = true;
			return;
		}
		catch (...)
		{
			CLOG_LOGCATCH(...);

			const EOAuth2Outcome outcome = mOAuth2Outcome;
			const bool again = (outcome == eOAuth2NotConnected && !mOAuth2LastTry) ||
								(outcome == eOAuth2Refused && !mOAuth2RefusalFinal);
			mOAuth2LastTry = true;
			if (!again)
			{
				ForgetOAuth2Token();
				CLOG_LOGRETHROW;
				throw;
			}
		}

		// Refused: a new token (refreshed, then from a sign-in), a new
		// connection at once
		if (mOAuth2Outcome == eOAuth2Refused)
		{
			ForgetOAuth2Token();
			++attempt;
			mLog.LogEntry("OAuth2: the token was refused; new connection with a new token");
			continue;
		}

		// Not connected: another address of the server (its addresses lead to
		// different groups of Microsoft's machines, and the failure stays
		// with the group: seen 2026-12-04), a new token, a new connection
		// after a pause
		const cdstring address = mStream->TCPRemoteAddressText();
		mStream->TCPAvoidRemoteAddress();
		mStream->SetDescriptor(cdstring::null_str);		// Looked up again
		ForgetOAuth2Token();
		++not_connected;
		if (not_connected >= cNotConnectedTries)
		{
			// Every try "not connected": a new sign-in, asked first (its
			// reason is the question), one more connection
			attempt = 2;
			not_connected_sign_in = true;
			std::string question = "The server accepted the sign-in but could not open the mailbox, ";
			question += std::to_string(cNotConnectedTries);
			question += " times (\"";
			question += mOAuth2NotConnectedText.c_str();
			question += "\").\n\nSign in again in the browser now?";
			request.sign_in_reason = question;
			cdstring entry = "OAuth2: the server at ";
			entry += address;
			entry += " accepted the sign-in but could not open the mailbox; a new sign-in offered (try ";
			entry += cdstring(not_connected + 1);
			entry += ")";
			mLog.LogEntry(entry);
			continue;
		}
		const unsigned long seconds = (not_connected == 5) ? cNotConnectedLongPause : cNotConnectedPause;
		cdstring entry = "OAuth2: the server at ";
		entry += address;
		entry += " accepted the sign-in but could not open the mailbox; another address, a new token and "
			"connection in ";
		entry += cdstring(seconds);
		entry += " s (try ";
		entry += cdstring(not_connected + 1);
		entry += " of ";
		entry += cdstring(cNotConnectedTries);
		entry += ")";
		mLog.LogEntry(entry);
		if (!PauseBeforeReconnect(seconds))
		{
			// Cancelled by the user: nothing more to show
			ForgetOAuth2Token();
			CINETException ex(CINETException::err_BadResponse);
			ex.sethandled();
			CLOG_LOGTHROW(CINETException, CINETException::err_BadResponse);
			throw ex;
		}
	}
}

void CINETClient::ForgetOAuth2Token()
{
	CSecretStore::Wipe(mOAuth2Token);
	mOAuth2Token.clear();
}

// The OAuth2 logon ends before any connection: the message shown as an
// authentication failure is (not when silent: a sign-in the user cancelled)
void CINETClient::OAuth2LogonFailure(const cdstring& message, bool silent)
{
	ForgetOAuth2Token();
	mLastResponse.code = cTagNO;
	mLastResponse.tag_msg = message;
	CINETException ex(CINETException::err_NoResponse);
	if (!silent)
		INETDisplayError(ex, "Error::INET::OSErrLogon", "Error::INET::NoBadLogon");
	ex.sethandled();
	CLOG_LOGTHROW(CINETException, CINETException::err_NoResponse);
	throw ex;
}

// Waits before a new connection, the user interface alive on the main
// thread (the busy dialog after a few seconds, with its Cancel); a
// background logon stopped meanwhile ends it at once (async plan 9.7, step
// 3, B1.7), as a Cancel
bool CINETClient::PauseBeforeReconnect(unsigned long seconds)
{
	CBusyContext busy;
	cdstring desc = "Waiting to connect again to ";
	desc += GetAccount()->GetServerIP();
	StMailBusy busy_lock(&busy, &desc);

	const std::stop_token stop = mulberry::async::ThreadStop();
	const std::chrono::steady_clock::time_point end =
		std::chrono::steady_clock::now() + std::chrono::seconds(seconds);
	while (std::chrono::steady_clock::now() < end)
	{
		if (CMailControl::ProcessBusy(&busy) || stop.stop_requested())
			return false;
		std::this_thread::sleep_for(std::chrono::milliseconds(50));
	}
	return true;
}

// One connection and logon
void CINETClient::LogonOnce()
{
	// Only if we have a stream
	if (!mStream)
		return;

	//OSErr err = noErr;
	bool connection_up = false;
	bool pre_auth = false;
	bool auth_done = false;
	bool redo_dns = true;

	try
	{
		// Start action
		StINETClientAction status(this, "Status::INET::LoggingOn", "Error::INET::OSErrLogon", "Error::INET::NoBadLogon");

		// Force tag to zero
		mTagCount = 0;

		// New session is not authenticated
		mAuthenticated = false;

		// Init TCP
		mStream->TCPOpen();

		// Set server TCP info if not already
		{
			timinglog::Scope timing("net", "DNS lookup");
			if (timinglog::Enabled())
				timing.SetDetails(std::string("account \"") + GetAccount()->GetName().c_str() + "\"");
			LookupServer();
		}

		// Look for SSL and turn on here
		if (mOwner && ((GetAccount()->GetTLSType() == CINETAccount::eSSL) ||
					   (GetAccount()->GetTLSType() == CINETAccount::eSSLv3)))
		{
			mStream->TLSSetTLSOn(true, GetAccount()->GetTLSType());
			
			// Check for client cert
			if (GetAccount()->GetUseTLSClientCert())
			{
				// Try to load client certificate
				if (!DoTLSClientCertificate())
				{
					CLOG_LOGTHROW(unsigned long, 1UL);
					throw 1UL;
				}
			}
		}
		else
			mStream->TLSSetTLSOn(false);

		// Make connection with server
		{
			timinglog::Scope timing("net", "connect (TCP, and TLS from the start)");
			if (timinglog::Enabled())
				timing.SetDetails(std::string("account \"") + GetAccount()->GetName().c_str() + "\"");
			mStream->TCPStartConnection();
		}

		// Flag connection
		connection_up = true;

		bool greeted = false;
		{
			timinglog::Scope timing("net", "greeting");
			if (timinglog::Enabled())
				timing.SetDetails(std::string("account \"") + GetAccount()->GetName().c_str() + "\"");
			greeted = _ProcessGreeting();
		}
		if (!greeted)
		{
			CLOG_LOGTHROW(CINETException, CINETException::err_BadResponse);
			throw CINETException(CINETException::err_BadResponse);
		}
		redo_dns = false;

		pre_auth = INETCompareResponse(cStarPREAUTH);

		// RFC 9051 §7.1.4: PREAUTH prevents STARTTLS, so reject on cleartext ports
		if (pre_auth && mOwner &&
			((GetAccount()->GetTLSType() == CINETAccount::eTLS) ||
			 (GetAccount()->GetTLSType() == CINETAccount::eTLSBroken)))
		{
			CLOG_LOGTHROW(CINETException, CINETException::err_NoSTARTTLS);
			throw CINETException(CINETException::err_NoSTARTTLS);
		}

		// Parse capability from greeting response code if available (RFC 9051 §7.1),
		// otherwise send explicit CAPABILITY command
		if (!_TryParseResponseCapability(mGreeting))
			_Capability();

		// Look for TLS and do STARTTLS
		if (mOwner &&
			((GetAccount()->GetTLSType() == CINETAccount::eTLS) ||
			 (GetAccount()->GetTLSType() == CINETAccount::eTLSBroken)))
		{
			// Server must advertise STARTTLS (RFC 8314 Section 3)
			if (!mSTARTTLSAllowed)
			{
				CLOG_LOGTHROW(CINETException, CINETException::err_NoSTARTTLS);
				throw CINETException(CINETException::err_NoSTARTTLS);
			}

			// Check for client cert
			if (GetAccount()->GetUseTLSClientCert())
			{
				// Try to load client certificate
				if (!DoTLSClientCertificate())
				{
					CLOG_LOGTHROW(unsigned long, 1UL);
					throw 1UL;
				}
			}

			DoStartTLS();
		}

		// Only logon if not aleady
		if (!pre_auth)
			auth_done = DoAuthentication();
		else
			auth_done = true;
		mAuthenticated = auth_done;

		// Refresh capabilities after authentication (RFC 9051 §6.2.2/§6.2.3).
		// Post-login capabilities differ from pre-login and may include
		// extensions like SORT, COMPRESS, MOVE, etc.
		// Use [CAPABILITY ...] from auth OK if available (saves one round-trip).
		if (auth_done && !pre_auth)
		{
			if (!_TryParseResponseCapability(mLastResponse.tag_msg))
				_Capability();
		}

		// Set up session extensions
		if (auth_done)
			_PostAuthenticate();
	}
	catch(unsigned long /*num*/)
	{
		CLOG_LOGCATCH(unsigned long num);

		// Fall through and treat like a failed auth
	}
	catch (std::exception& ex)
	{
		CLOG_LOGCATCH(std::exception&);

		// Restore logging
		mAllowLog = true;

		// Handle error
		INETDisplayError(ex, "Error::INET::OSErrLogon", "Error::INET::NoBadLogon");

		// Disconnect if connected
		if (connection_up)
			mStream->TCPCloseConnection();

		// For connection failure lets always force the client to re-do its DNS lookup
		if (redo_dns)
			mStream->SetDescriptor(cdstring::null_str);

		CLOG_LOGRETHROW;
		throw;
	}
	catch (...)
	{
		CLOG_LOGCATCH(...);

		// Restore logging
		mAllowLog = true;

		// Handle error
		INETDisplayError(CINETException::err_INETUnknown, "Error::INET::OSErrLogon", "Error::INET::NoBadLogon");

		// Disconnect if connected
		if (connection_up)
			mStream->TCPCloseConnection();

		// For connection failure lets always force the client to re-do its DNS lookup
		if (redo_dns)
			mStream->SetDescriptor(cdstring::null_str);

		CLOG_LOGRETHROW;
		throw;
	}

	// Check for cancel of authentication and throw out
	if (!auth_done)
	{
		// Disconnect if connected
		if (connection_up)
			mStream->TCPCloseConnection();

		CLOG_LOGTHROW(CINETException, CINETException::err_BadResponse);
		throw CINETException(CINETException::err_BadResponse);
	}

	// Logged on: the network answers; starts waiting for it tried at once
	CLogonRetry::NetworkBack();
}

// Get default port
tcp_port CINETClient::GetDefaultPort()
{
	// TCP/IP-based sub-classes must deal with this
	return 0;
}

// Get name of command for SASL
const char* CINETClient::GetAuthCommand() const
{
	return cAUTHENTICATE;
}

// Get name of command for TLS
const char* CINETClient::GetStartTLSCommand() const
{
	// Most protocols use STARTTLS, but POP3 doesn't
	return cSTARTTLS;
}

// Setup TLS certificate
bool CINETClient::DoTLSClientCertificate()
{
	bool result = false;

	// Only if we have a stream and account
	if (!mStream || !mOwner)
		return false;

	// Get client certificate name from account
	cdstring certfingerprint = GetAccount()->GetTLSClientCert();
	
	// Get the subject of the cert with this fingerprint
	cdstring certname;
	if (!CCertificateManager::sCertificateManager->GetSubject(certfingerprint, certname, CCertificateManager::eByFingerprint))
		return false;
	
	// Pause busy cursor before we do the prompt
	bool paused = INETPauseAction(true);
	
	// Get a passphrase for this certificate
	cdstrvect users;
	users.push_back(certname);
	const char** user_list = cdstring::ToArray(users);

	cdstring passphrase;
	passphrase.reserve(512);
	unsigned long chosen;
	while(true)
	{
		if (CSecurityPlugin::GetPassphrase(user_list, passphrase.c_str_mod(), chosen))
		{
			// Try to load private key (this will verify that the password etc is valid)
			if (mStream->TLSSetClientCert(certfingerprint, passphrase))
			{
				result = true;
				break;
			}

			// Display cert error alert
			CTCPException ex(CTCPException::err_TCPSSLClientCertLoad);
			INETDisplayError(ex, "Error::INET::OSErrTLSClientCert", "Error::INET::NoBadTLSClientCert");
			
			// Clear password cache
			CSecurityPlugin::ClearLastPassphrase();
		}
		else
			break;
	}

	// Clean-up	
	cdstring::FreeArray(user_list);

	// Restart busy cursor when dialog completes
	if (paused)
		paused = INETPauseAction(false);

	return result;
}

// Start TLS
void CINETClient::DoStartTLS()
{
	// Only if we have a stream
	if (!mStream)
		return;

	// Issue STARTTLS command
	INETStartSend("Status::INET::StartTLS", "Error::INET::OSErrStartTLS", "Error::INET::NoBadStartTLS");
	INETSendString(GetStartTLSCommand());
	INETFinishSend();

	// Now force TLS negotiation
	mStream->TLSSetTLSOn(true, GetAccount()->GetTLSType());
	mStream->TLSStartConnection();

	// Must redo capability after STARTTLS
	_Capability(true);

}

// Do authentication to server
bool CINETClient::DoAuthentication()
{
	bool first = true;
	bool done = false;

	// Loop while trying to authentciate
	CAuthenticator* acct_auth = GetAccount()->GetAuthenticator().GetAuthenticator();

	// Determine type of display
	bool rmail = (typeid(*mOwner) == typeid(CMboxProtocol));
	bool rsmtp = false;
	bool rprefs = (typeid(*mOwner) == typeid(COptionsProtocol));
	bool radbk = (typeid(*mOwner) == typeid(CAdbkProtocol));
	bool rfilter = (typeid(*mOwner) == typeid(CFilterProtocol));
	bool rhttp = (typeid(*mOwner) == typeid(calstore::CCalendarProtocol));

	// Pause busy cursor before we do the prompt
	bool paused = INETPauseAction(true);
	
	// Loop while waiting for successful login with optional user prompt
	while(CMailControl::PromptUser(acct_auth, GetAccount(), GetAccount()->IsSecure(),
									rmail, rsmtp, rprefs, radbk, rfilter, rhttp, first))
	{
		// Restart busy cursor while login proceeds
		if (paused)
			paused = INETPauseAction(false);

		first = false;

		// Do authentication, but trap protocol failures
		try
		{
			switch(GetAccount()->GetAuthenticatorType())
			{
			case CAuthenticator::eNone:			// Actually ANONYMOUS!
				DoAnonymousAuthentication();
				break;

			case CAuthenticator::ePlainText:
				DoPlainAuthentication();
				break;

			case CAuthenticator::eSSL:
				DoExternalAuthentication();
				break;

			// These ones do AUTHENTICATE processing via plugin
			case CAuthenticator::ePlugin:
				DoPluginAuthentication();
				break;

			case CAuthenticator::eOAuth2:
				DoOAuth2Authentication();
				break;
			}
			done = true;
		}
		catch(CINETException& ex)
		{
			CLOG_LOGCATCH(CINETException&);

			// If SASL-IR was active, retry without it (RFC 4959)
			if (mAuthInitialClientData)
			{
				mAuthInitialClientData = false;
				continue;
			}

			// Display error to user: shown also when alerts are held (a logon
			// in the background, async plan 9.7 step 3), as the user is asked
			// again at once and must see why
			if (!ex.handled())
			{
				struct StShown
				{
					bool&	mHold;
					bool	mWas;
					explicit StShown(bool& hold) : mHold(hold), mWas(hold) { mHold = false; }
					~StShown() { mHold = mWas; }
				} shown(mHoldAlerts);
				INETDisplayError(ex, "Error::INET::OSErrLogon", "Error::INET::NoBadLogon");
			}

			// Force it to recycle
			done = false;
		}

		// Auth done - exit the loop
		if (done)
			break;

		// Pause busy cursor again before we do the prompt
		paused = INETPauseAction(true);
	}

	// Restart busy cursor when login completes
	if (paused)
		paused = INETPauseAction(false);

	// The prompt cancelled
	if (!done)
		mLogonCancelled = true;
	
	return done;
}

// Do authentication to server directly
void CINETClient::DoAnonymousAuthentication()
{
	// Do not allow logging password
	StValueChanger<bool> value(mAllowLog, CLog::AllowAuthenticationLog());

	// Prevent changing status which is already set
	StINETClientSilent silent(this);

	// Start command
	INETStartSend(NULL, NULL, NULL, cdstring::null_str, false);

	// Send password next
	if (mAuthAnonAllowed)
		INETSendString(GetAuthCommand(), eQueueNoFlags, false);
	else
		INETSendString(cLOGIN, eQueueNoFlags, false);
	INETSendString(cSpace, eQueueNoFlags, false);

	// AUTHENTICATE/LOGIN ANONYMOUS token
	INETSendString(cANONYMOUS, eQueueProcess, false);	// Process since ACAP requires quoted strings always
	
	// Some SASL profiles allow extra data with AUTHENTICATE others do not
	if (mAuthInitialClientData)
		INETSendString(cSpace, eQueueNoFlags, false);
	else
	{
		INETSendString(cCRLF, eQueueNoFlags, false);
		
		// Wait for continuation or failure (which throws)
		INETSendString(NULL, eQueueNoFlags, false);
	}

	// Form buffer of plain text SASL response
	// anonymous token - don't send user info for privacy reasons
	cdstring token = "anonymous@anonymous";

	// Some SASL profiles allow 'raw' data, others require base64
	if (!mAuthBase64)
	{
		// Add as string
		INETSendString(token, eQueueProcess, false);
	}
	else
	{
		cdstring b64;
		b64.steal(::base64_encode(reinterpret_cast<const unsigned char*>(token.c_str()), token.length()));
		INETSendString(b64, eQueueProcess, false);
	}

	// Issue first call
	INETFinishSend(false);
}

// Do authentication to server directly
void CINETClient::DoPlainAuthentication()
{
	// The exchange logged with Show Authentication Details only; the
	// password never (INETSendSecret)
	StValueChanger<bool> value(mAllowLog, CLog::AllowAuthenticationLog());

	// Prevent changing status which is already set
	StINETClientSilent silent(this);

	// Start command
	INETStartSend(NULL, NULL, NULL, cdstring::null_str, false);

	bool force_login = false;
#ifdef FORCE_LOGIN
	force_login = (GetAccount()->GetName().find("-login") != cdstring::npos);
#endif

	CAuthenticatorUserPswd* auth = GetAccount()->GetAuthenticatorUserPswd();

	// RFC 8265 PRECIS enforcement — normalize credentials before wire use
	cdstring precis_uid;
	cdstring precis_pwd;
	try
	{
		precis_uid = precis::CPRECIS::EnforceUsernameCasePreserved(auth->GetUID());
		precis_pwd = precis::CPRECIS::EnforceOpaqueString(auth->GetPswd());
	}
	catch (std::invalid_argument&)
	{
		INETShowAlert([]() { (new CStopAlertRsrcTxtTask("Error::INET::PRECISError"))->Go(); });
		throw;
	}

	// RFC 9755 §5: UTF-8 credentials require AUTHENTICATE, not LOGIN
	bool has_utf8_creds = false;
	for (const char* p = precis_uid.c_str(); *p; p++)
		if ((unsigned char)*p >= 128) { has_utf8_creds = true; break; }
	if (!has_utf8_creds)
		for (const char* p = precis_pwd.c_str(); *p; p++)
			if ((unsigned char)*p >= 128) { has_utf8_creds = true; break; }

	bool use_login = !has_utf8_creds &&
		(force_login || (mLoginAllowed && !mAuthLoginAllowed && !mAuthPlainAllowed));

	// Send command
	if (use_login)
		INETSendString(cLOGIN, eQueueNoFlags, false);
	else
		INETSendString(GetAuthCommand(), eQueueNoFlags, false);
	INETSendString(cSpace, eQueueNoFlags, false);

	if (use_login)
	{
		// LOGIN uid pswd
		INETSendString(precis_uid, eQueueProcess, false);
		INETSendString(cSpace, eQueueNoFlags, false);
		INETSendSecret(precis_pwd, eQueueProcess, false);
	}

	// Use AUTH=PLAIN ahead of AUTH=LOGIN
	else if (mAuthPlainAllowed)
	{
		// AUTHENTICATE PLAIN {..+}\0uid\0pswd
		INETSendString(cPLAIN, eQueueProcess, false);	// Process since ACAP requires quoted strings always

		// Some SASL profiles allow extra data wiyth AUTHENTICATE others do not
		if (mAuthInitialClientData)
			INETSendString(cSpace, eQueueNoFlags, false);
		else
		{
			INETSendString(cCRLF, eQueueNoFlags, false);

			// Wait for continuation of failure (which throws)
			INETSendString(NULL, eQueueNoFlags, false);
		}

		// Form buffer of plain text SASL response
		// \0userid\0pswd
		std::ostrstream buffer;
		uint32_t buflen = 0;
		buffer.write(reinterpret_cast<const char*>(&buflen), sizeof(uint32_t));
		buffer.put('\0');
		buffer << precis_uid;
		buffer.put('\0');
		buffer << precis_pwd;
		buflen = buffer.pcount() - sizeof(uint32_t);

		// Some SASL profiles allow 'raw' data, others require base64
		if (!mAuthBase64)
		{
			cdstring temp;
			temp.steal(buffer.str());
			*reinterpret_cast<uint32_t*>(temp.c_str_mod()) = buflen;

			// Add as buffer
			INETSendSecret(temp, eQueueBuffer, false);
		}
		else
		{
			cdstring temp;
			temp.steal(buffer.str());
			cdstring b64;
			b64.steal(::base64_encode(reinterpret_cast<const unsigned char*>(temp.c_str() + sizeof(uint32_t)), buflen));
			INETSendSecret(b64, eQueueProcess, false);
		}
	}
	
	// AUTH=LOGIN
	else if (mAuthLoginAllowed)
	{
		// AUTHENTICATE LOGIN
		INETSendString(cLOGIN, eQueueProcess, false);	// Process since ACAP requires quoted strings always
		INETSendString(cCRLF, eQueueNoFlags, false);
		
		// Wait for continuation of failure (which throws)
		INETSendString(NULL, eQueueNoFlags, false);
		
		// Send base64 encoded user id
		cdstring buffer = precis_uid;
		cdstring b64;
		b64.steal(::base64_encode(reinterpret_cast<const unsigned char*>(buffer.c_str()), buffer.length()));
		INETSendString(b64, eQueueProcess, false);
		INETSendString(cCRLF, eQueueNoFlags, false);

		// Wait for continuation of failure (which throws)
		INETSendString(NULL, eQueueNoFlags, false);

		// Send base64 encoded password
		buffer = precis_pwd;
		b64.steal(::base64_encode(reinterpret_cast<const unsigned char*>(buffer.c_str()), buffer.length()));
		INETSendSecret(b64, eQueueProcess, false);
		
		// Fall through to finish processing in normal fashion
	}

	// Issue first call
	INETFinishSend(false);
}

// Do authentication to server directly
void CINETClient::DoExternalAuthentication()
{
	// Do not allow logging password
	StValueChanger<bool> value(mAllowLog, CLog::AllowAuthenticationLog());

	// Prevent changing status which is already set
	StINETClientSilent silent(this);

	// Start command
	INETStartSend(NULL, NULL, NULL, cdstring::null_str, false);

	// Send password next
	INETSendString(GetAuthCommand(), eQueueNoFlags, false);
	INETSendString(cSpace, eQueueNoFlags, false);

	// AUTHENTICATE EXTERNAL token
	INETSendString(cEXTERNAL, eQueueProcess, false);	// Process since ACAP requires quoted strings always
	
	// Some SASL profiles allow extra data with AUTHENTICATE others do not
	if (mAuthInitialClientData)
		INETSendString(cSpace, eQueueNoFlags, false);
	else
	{
		INETSendString(cCRLF, eQueueNoFlags, false);
		
		// Wait for continuation or failure (which throws)
		INETSendString(NULL, eQueueNoFlags, false);
	}

	// Zero-length EXTERNAL response: "=" per RFC 4959 Section 4
	if (mAuthInitialClientData)
		INETSendString("=", eQueueNoFlags, false);
	else
		INETSendString(cdstring::null_str, eQueueProcess, false);

	// Issue first call
	INETFinishSend(false);
}

// Do authentication to server via plugin
void CINETClient::DoPluginAuthentication()
{
	// Only if we have a stream
	if (!mStream)
		return;

	// Find plugin
	cdstring plugin_name;
	CAuthPlugin* plugin	= GetAccount()->GetAuthenticator().GetPlugin();

	if (plugin)
	{
		// Check if server advertises -PLUS variant of the mechanism
		cdstring plusMech = plugin->GetAuthTypeID() + "-PLUS";
		bool serverSupportsPlus = (mCapability.find(plusMech) != cdstring::npos);

		cdstring capability;
		if (!plugin->DoAuthentication(&GetAccount()->GetAuthenticator(),
									GetAccount()->GetServerType(),
									GetAccount()->GetServerTypeString(),
									*mStream, mLog, mLineData, cINETBufferLen,
									capability, serverSupportsPlus,
									mAuthInitialClientData))
		{
			const char* p = mLineData;

			// Bump past tag & space "a " if there
			if (::strncmp(p, "a ", 2) == 0)
				p += 2;

			// Fake response
			mLastResponse.code = cTagNO;
			mLastResponse.tag_msg = p;
			CLOG_LOGTHROW(CINETException, CINETException::err_NoResponse);
			throw CINETException(CINETException::err_NoResponse);
		}
		
		// Handle capability
		if (!capability.empty())
		{
			// Store capability string
			_InitCapability();
			capability.erase(0, 13);
			mCapability = capability;
			
			mLastResponse.code = cStarCAPABILITY;
			mLastResponse.AddUntagged(capability);
			
			_ProcessCapability();
		}
	}
	else
	{
		// Fake bad response
		mLastResponse.code = cTagBAD;
		mLastResponse.tag_msg = "Authentication plugin \"";
		mLastResponse.tag_msg += GetAccount()->GetAuthenticator().GetDescriptor();
		mLastResponse.tag_msg += "\" not found";
		CLOG_LOGTHROW(CINETException, CINETException::err_BadResponse);
		throw CINETException(CINETException::err_BadResponse);
	}
}

namespace
{

// Microsoft's front ends: the token accepted, but the mailbox not attached
// ("User is authenticated but not connected.", seen in task 1.8): not a
// token problem
bool NotConnected(const cdstring& text)
{
	return ::strstrnocase(text.c_str(), "authenticated but not connected") != NULL;
}

} // namespace

// OAuth2 (OAUTH2-PLAN.md, task 4.1): one SASL XOAUTH2 exchange with the token
// Logon() obtained before connecting.  Its outcome is left for Logon(): a
// refused token is forgotten and Logon() connects again with a refreshed one
// (then with one from a new sign-in); Microsoft's "not connected" makes it
// connect again with the same token.  Only the last failure is shown.  The
// protocols without OAuth2 yet fail cleanly, once, without sending anything,
// never falling back to a password (rule "Unfinished paths fail cleanly").
void CINETClient::DoOAuth2Authentication()
{
	if (!OAuth2Supported())
	{
		// No second try without SASL-IR: nothing was sent
		mAuthInitialClientData = false;

		// Fake bad response, shown by DoAuthentication
		mLastResponse.code = cTagBAD;
		mLastResponse.tag_msg = CAuthenticator::OAuth2NotSupported(GetAccount());
		CLOG_LOGTHROW(CINETException, CINETException::err_BadResponse);
		throw CINETException(CINETException::err_BadResponse);
	}

	if (mOAuth2Token.empty())
		OAuth2Failure("Internal error: no OAuth2 access token for this connection.");

	// A token is a credential: never over a connection without TLS, but to
	// this machine (a local test server: the connection's address is
	// 127.x.x.x); SMTP refuses it too (task 4.4)
	if (!mStream->TLSIsTLSOn())
	{
		const cdstring address = mStream->TCPRemoteAddressText();
		if (::strncmp(address.c_str(), "127.", 4) != 0)
			OAuth2Failure("The OAuth2 sign-in is never sent over a connection without encryption: choose SSL or "
				"TLS for this account (only a server on this machine, 127.0.0.1, is exempt).");
	}

	// The mechanism (task 4.2): the first of the provider's list ("sasl" in
	// the provider files, OAUTHBEARER before XOAUTH2 for Google) that the
	// server advertises
	std::string mechanism_error;
	const std::string chosen = COAuth2Tokens::ChooseMechanism(mOAuth2Sasl, [this](const std::string& name)
	{
		return (name == oauth2::cSaslOAuthBearer) ? mAuthOAuthBearerAllowed : mAuthXOAuth2Allowed;
	}, mechanism_error);
	if (chosen.empty())
		OAuth2Failure(mechanism_error.c_str());
	const char* mechanism = (chosen == oauth2::cSaslOAuthBearer) ? oauth2::cSaslOAuthBearer : oauth2::cSaslXOAuth2;

	std::string access_token = mOAuth2Token;
	if (COAuth2Tokens::SpoilThisToken())
	{
		access_token += "-spoiled";
		mLog.LogEntry("OAuth2: debug: this token is spoiled on purpose (OAUTH2_BREAK_TOKEN in the environment)");
	}
	// OAUTHBEARER without host and port (optional with bearer tokens, RFC 7628)
	std::string response = (mechanism == oauth2::cSaslOAuthBearer) ?
		oauth2::OAuthBearerResponse(mOAuth2User, std::string(), 0, access_token) :
		oauth2::XOAuth2Response(mOAuth2User, access_token);
	CSecretStore::Wipe(access_token);
	std::string payload = oauth2::Base64Encode(response);
	CSecretStore::Wipe(response);
	if (payload.empty())
		OAuth2Failure("The user name cannot be sent with OAuth2 (a control character).");

	cdstring refusal;
	bool token_refused = true;
	const bool accepted = SendOAuth2(mechanism, payload, refusal, token_refused);
	CSecretStore::Wipe(payload);
	if (accepted)
		return;

	// Microsoft could not attach the mailbox with this token: forgotten,
	// Logon() connects again with a refreshed one
	if (NotConnected(refusal))
	{
		if (COAuth2Tokens::Manager() != NULL)
			COAuth2Tokens::Manager()->InvalidateAccessToken(mOAuth2Provider, mOAuth2User, mOAuth2Token);
		mOAuth2Outcome = eOAuth2NotConnected;
		mOAuth2NotConnectedText = refusal;
		cdstring message = "The server accepted the sign-in but could not open the mailbox, ";
		if (mOAuth2Attempt == 2)
			message += "also after a new sign-in";
		else
		{
			message += cdstring(cNotConnectedTries);
			message += " times";
		}
		message += " (\"";
		message += refusal;
		message += "\"). Try again later.";
		OAuth2Failure(message, !mOAuth2LastTry);
	}

	// The token refused: forgotten.  Logon() connects again with a refreshed
	// one, then, when the server blames the token, with one from a new
	// sign-in; after that the refusal is shown.
	if (COAuth2Tokens::Manager() != NULL)
		COAuth2Tokens::Manager()->InvalidateAccessToken(mOAuth2Provider, mOAuth2User, mOAuth2Token);
	mOAuth2Outcome = eOAuth2Refused;
	mOAuth2RefusalFinal = (mOAuth2Attempt >= 2) || (mOAuth2Attempt == 1 && !token_refused);
	OAuth2Failure(refusal, !mOAuth2RefusalFinal);
}

// One SASL exchange; false with the server's answer when it refuses.
// token_refused: the server's error challenge blames the token (status 401
// or invalid_token), or it gave none.  The server's lines are logged as for
// the other mechanisms (with "Show Authentication Details"); the token
// never is.
bool CINETClient::SendOAuth2(const char* mechanism, const std::string& payload, cdstring& refusal,
	bool& token_refused)
{
	StValueChanger<bool> value(mAllowLog, CLog::AllowAuthenticationLog());
	StINETClientSilent silent(this);

	std::string challenge_text;
	token_refused = true;
	try
	{
		INETStartSend(NULL, NULL, NULL, cdstring::null_str, false);
		INETSendString(GetAuthCommand(), eQueueNoFlags, false);
		INETSendString(cSpace, eQueueNoFlags, false);
		INETSendString(mechanism, eQueueProcess, false);

		// The initial response with the command (SASL-IR), or after the
		// server's empty continuation
		if (mAuthInitialClientData)
			INETSendString(cSpace, eQueueNoFlags, false);
		else
		{
			INETSendString(cCRLF, eQueueNoFlags, false);
			INETSendString(NULL, eQueueNoFlags, false);
		}
		SendSecret(payload);
		INETFinishSend(false);

		// A continuation after the token is the server's error challenge:
		// answered (XOAUTH2: an empty line; OAUTHBEARER: ^A, RFC 7628), the
		// server then says NO
		if (INETCheckLastResponse(cPlusLabel))
		{
			oauth2::SaslError challenge;
			std::string message;
			if (oauth2::ParseSaslErrorChallenge(mLastResponse.tag_msg.c_str(), challenge, message))
			{
				challenge_text = challenge.Describe();
				token_refused = challenge.status == "401" || challenge.status == "invalid_token";
			}
			else
				token_refused = false;

			// A SASL response line: no tag
			// (ManageSieve: as a string, "" or "AQ==")
			const std::string reply = oauth2::SaslErrorReply(mechanism);
			mLog.StartPartialEntry();
			if (SaslDataAsStrings())
				INETSendString(reply.empty() ? "" : oauth2::Base64Encode(reply).c_str(), eQueueProcess, false);
			else if (!reply.empty())
				INETSendString(oauth2::Base64Encode(reply).c_str(), eQueueNoFlags, false);
			mLog.StopPartialEntry();
			INETSendString(cCRLF, eQueueNoFlags, false);
			INETSendString(NULL, eQueueNoFlags, false);
		}
		return true;
	}
	catch (CINETException&)
	{
		CLOG_LOGCATCH(CINETException&);

		refusal = mLastResponse.tag_msg;
		if (refusal.empty())
			refusal = "the server refused the OAuth2 sign-in";
		if (!challenge_text.empty())
			refusal += (" (" + challenge_text + ")").c_str();
		return false;
	}
}

// A secret on the wire: the log gets its length only, whatever the
// authentication log setting
void CINETClient::SendSecret(const std::string& secret)
{
	// As a string (ManageSieve): a non-synchronizing literal, whatever its
	// length (a token is longer than the protocol's quoted strings)
	if (SaslDataAsStrings())
	{
		const cdstring size = ("{" + std::to_string(secret.size()) + "+}").c_str();
		INETSendString(size, eQueueNoFlags, false);
		INETSendString(cCRLF, eQueueNoFlags, false);
	}
	{
		StValueChanger<bool> quiet(mAllowLog, false);
		INETSendString(secret.c_str(), eQueueNoFlags, false);
	}
	if (mAllowLog)
		mLog.LogPartialEntry(("<redacted " + std::to_string(secret.size()) + " bytes>").c_str());
}

// A password, or data made from it, on the wire: the log gets its length
// only, whatever the authentication log setting
void CINETClient::INETSendSecret(const char* secret, int flags, bool handle_throw)
{
	const bool log = mAllowLog;
	{
		StValueChanger<bool> quiet(mAllowLog, false);
		INETSendString(secret, flags, handle_throw);
	}
	if (log && (secret != NULL))
	{
		// A buffer: its length first (eQueueBuffer)
		const size_t length = (flags & eQueueBuffer) ? *reinterpret_cast<const uint32_t*>(secret) : ::strlen(secret);
		mLog.LogPartialEntry(("<redacted " + std::to_string(length) + " bytes>").c_str());
	}
}

// Ends the OAuth2 logon: the message shown by DoAuthentication (not when
// silent: a sign-in the user cancelled)
void CINETClient::OAuth2Failure(const cdstring& message, bool silent)
{
	// No second try without SASL-IR: the retries were made here
	mAuthInitialClientData = false;

	mLastResponse.code = cTagNO;
	mLastResponse.tag_msg = message;
	CINETException ex(CINETException::err_NoResponse);
	if (silent)
		ex.sethandled();
	CLOG_LOGTHROW(CINETException, CINETException::err_NoResponse);
	throw ex;
}

// Logoff from IMAP server
void CINETClient::Logoff()
{
	// Only if we have a stream
	if (!mStream)
		return;

	try
	{
		// Issue logout call
		INETStartSend("Status::INET::LoggingOut", "Error::INET::OSErrLogout", "Error::INET::NoBadLogout");
		INETSendString(cLOGOUT);
		INETFinishSend();

		// Break connection with server
		mStream->TCPCloseConnection();

	}
	catch (...)
	{
		CLOG_LOGCATCH(...);

		// Set status
		CStatusWindow::SetIMAPStatus("Status::INET::NotConnected");
		CLOG_LOGRETHROW;
		throw;
	}

	// Set status
	CStatusWindow::SetIMAPStatus("Status::INET::NotConnected");

}

#pragma mark ____________________________Protocol

// Tickle to keep connection alive
void CINETClient::_Tickle(bool force_tickle)
{
	// Only if we have a stream
	if (!mStream)
		return;

	// Tickle timeout too large check
	if (_TickleExpired())
	{
		// Write to log file
		mLog.LogEntry("Tickle Abort due to excess idle time");

		// Force abort and reconnect
		_TickleAbort();
	}

	// Intervals
	unsigned long tickleInterval = CPreferences::sPrefs ? CPreferences::sPrefs->mTickleInterval.GetValue() : 25 * 60;

	// Current time plus timeout
	time_t curr_time = ::time(NULL);
	double timeout = ::difftime(curr_time, mStream->GetTimer());

	// Timeout check
	if (force_tickle || (timeout > tickleInterval))
	{
		// Write to log file
		mLog.LogEntry("Tickle CHECK next:");

		// Prevent changing status which is already set
		StINETClientSilent silent(this);

		// Just do NOOP
		INETStartSend(NULL, NULL, NULL);
		INETSendString(cNOOP);
		INETFinishSend();
	}

}

// Connection idle for longer than any tickle allows (e.g. after sleep)
bool CINETClient::_TickleExpired() const
{
	// Intervals
	unsigned long tickleInterval = CPreferences::sPrefs ? CPreferences::sPrefs->mTickleInterval.GetValue() : 25 * 60;
	unsigned long tickleIntervalExpireTimeout = CPreferences::sPrefs ? CPreferences::sPrefs->mTickleIntervalExpireTimeout.GetValue() : 5 * 60;

	// Current time plus timeout
	double timeout = ::difftime(::time(NULL), mStream->GetTimer());

	return timeout > tickleInterval + tickleIntervalExpireTimeout;
}

// Force abort and recovery of a connection that is no longer usable
void CINETClient::_TickleAbort()
{
	// Owner may wait to reconnect in the background rather than reconnect here
	if (INETRecoverWait())
	{
		// Kill the connection if one present
		if (mStream && (mStream->TCPGetState() >= CTCPSocket::TCPConnected))
			mStream->TCPAbort();
		return;
	}

	// Force abort and reconnect
	Abort();

	// Prevent changing status which is already set
	StINETClientSilent silent(this);

	// Just do NOOP to trigger abort and recovery
	INETStartSend(NULL, NULL, NULL);
	INETSendString(cNOOP);
	INETFinishSend();
}

// Process greeting response
bool CINETClient::_ProcessGreeting()
{
	// Receive first info from server
	mStream->qgetline(mLineData, cINETBufferLen);

	// Store in greeting
	mGreeting = mLineData;

	// Write to log file
	mLog.LogEntry(mLineData);

	bool ok = INETCompareResponse(cStarOK) || INETCompareResponse(cTagOK) || INETCompareResponse(cStarPREAUTH);

	return ok;
}

// Check version of server
void CINETClient::_Capability(bool after_tls)
{
	// Try capability command - do not allow failure
	try
	{
		// Prevent changing status which is already set
		StINETClientSilent silent(this);

		// Clear out existng capabilities before issuing command again
		_InitCapability();

		// Issue first call
		INETStartSend(NULL, NULL, NULL, cdstring::null_str, false);
		INETSendString(cCAPABILITY, eQueueNoFlags, false);
		INETFinishSend(false);

		_ProcessCapability();
	}

	// Trap NO or BAD response
	catch (CINETException& ex)
	{
		CLOG_LOGCATCH(CINETException&);

		if ((ex.error() == CINETException::err_NoResponse) ||
			(ex.error() == CINETException::err_BadResponse))
		{
			_NoCapability();
		}
		else
		{
			// Throw up
			CLOG_LOGRETHROW;
			throw;
		}
	}

}

bool CINETClient::_TryParseResponseCapability(const cdstring& text)
{
	const char* p = ::strstr(text.c_str(), "[CAPABILITY ");
	if (!p)
		return false;
	p += 12;

	const char* end = ::strchr(p, ']');
	if (!end)
		return false;

	cdstring caps(p, end - p);

	_InitCapability();
	mCapability = caps;
	mLastResponse.Clear();
	mLastResponse.AddUntagged(caps);
	_ProcessCapability();
	return true;
}

// Authenticate user
void CINETClient::_Authenticate()
{
	// Does nothing for now

	// Eventually this will use a plug-in authentication mechanism

}

#pragma mark ____________________________Status

// Starting an INET call
void CINETClient::INETStartAction(const char* status_id, const char* err_id, const char* nobad_id, const cdstring& err_context)
{
	// Only if not silent and status done
	if (!mSilentCommand && (status_id != NULL))
	{
		// Cache the error context for later use
		mErrContext  = err_context;

		// Set status: a text given for the commands of a moment in its place
		// (a sort's background load, task C5)
		if (!mStatusText.empty())
			CStatusWindow::SetIMAPStatusText(mStatusText);
		else
			CStatusWindow::SetIMAPStatus(status_id);

		// Start busy cursor
#if __dest_os == __mac_os || __dest_os == __mac_os_x
		// Only do this in the main thread
		//if (LThread::InMainThread())
		//	::BeginResSpinning(crsr_StdSpin);
#elif __dest_os == __win32_os
		// Only do in main thread, counted for its stop (mBusyCursorStarts)
		if (CTaskQueue::sTaskQueue.InMainThread())
		{
			CMulberryApp::sApp->BeginWaitCursor();
			mBusyCursorStarts++;
		}
#elif __dest_os == __linux_os
		// Only do in main thread, counted for its stop (mBusyCursorStarts)
		if (CTaskQueue::sTaskQueue.InMainThread())
		{
			CWaitCursor::StartBusyCursor();
			mBusyCursorStarts++;
		}
#else
#error __dest_os
#endif

		mStatusQueue++;
		mStatusID = status_id;
		mErrorID = err_id;
		mNoBadID = nobad_id;
	}

	// Set busy status info
	{
		// Status string
		cdstring status;
		if (status_id != NULL)
			status = rsrc::GetString(status_id);
	
		// Append Error context
		INETGetErrorContext(status);
		
		// Set this as the busy indicator
		if (mStream)
			mStream->SetBusyDescriptor(status);
	}
}

// Pause UI busy
bool CINETClient::INETPauseAction(bool pause)
{
	if (pause && mStatusQueue)
	{
		// Turn off busy cursor
#if __dest_os == __mac_os || __dest_os == __mac_os_x
		// Only do this in the main thread
		//if (LThread::InMainThread())
		//	::StopSpinning();
#elif __dest_os == __win32_os
		// Only do in main thread, for a busy cursor this client started
		if (CTaskQueue::sTaskQueue.InMainThread() && (mBusyCursorStarts > 0))
			CMulberryApp::sApp->EndWaitCursor();
#elif __dest_os == __linux_os
		// Only do in main thread, for a busy cursor this client started
		if (CTaskQueue::sTaskQueue.InMainThread() && (mBusyCursorStarts > 0))
			CWaitCursor::StopBusyCursor();
#else
#error __dest_os
#endif
		return true;
	}
	else if (!pause && mStatusQueue)
	{
		// Turn on busy cursor
#if __dest_os == __mac_os || __dest_os == __mac_os_x
		// Only do this in the main thread
		//if (LThread::InMainThread())
		//	::BeginResSpinning(crsr_StdSpin);
#elif __dest_os == __win32_os
		// Only do in main thread, for a busy cursor this client started
		if (CTaskQueue::sTaskQueue.InMainThread() && (mBusyCursorStarts > 0))
			CMulberryApp::sApp->BeginWaitCursor();
#elif __dest_os == __linux_os
		// Only do in main thread, for a busy cursor this client started
		if (CTaskQueue::sTaskQueue.InMainThread() && (mBusyCursorStarts > 0))
			CWaitCursor::StartBusyCursor();
#else
#error __dest_os
#endif
		return false;
	}
	else
		return false;
}

// Stopping an IMAP call
void CINETClient::INETStopAction()
{
	// Only if not silent and status done previously
	if (!mSilentCommand && (mStatusID != NULL))
	{
		// Set status
		CMailControl::ShowIdleStatus();

		// Stop busy cursor
#if __dest_os == __mac_os || __dest_os == __mac_os_x
		// Only do this in the main thread
		//if (LThread::InMainThread())
		//	::StopSpinning();
#elif __dest_os == __win32_os
		// Only do in main thread, for a busy cursor this client started: a
		// captured command started on its I/O thread, without one, and stops
		// at its replay on main (tasks C3-C5)
		if (CTaskQueue::sTaskQueue.InMainThread() && (mBusyCursorStarts > 0))
		{
			CMulberryApp::sApp->EndWaitCursor();
			mBusyCursorStarts--;
		}
#elif __dest_os == __linux_os
		// Only do in main thread, for a busy cursor this client started: a
		// captured command started on its I/O thread, without one, and stops
		// at its replay on main (tasks C3-C5)
		if (CTaskQueue::sTaskQueue.InMainThread() && (mBusyCursorStarts > 0))
		{
			CWaitCursor::StopBusyCursor();
			mBusyCursorStarts--;
		}
#else
#error __dest_os
#endif

		// Only zero these when queue is empty
		if (!--mStatusQueue)
		{
			mStatusID = NULL;
			mErrorID = NULL;
			mNoBadID = NULL;
		}
	}

}

#pragma mark ____________________________Receive Data

// Get a line of data - possibly long
char* CINETClient::INETGetLine()
{
	// Replaying a stored answer (task C3): its next line, as the socket gave it
	if (mReplay)
	{
		delete[] mLongLine;
		mLongLine = NULL;

		// The connection closed meanwhile (its buffer gone): nothing to give
		if (mLineData == NULL)
		{
			CLOG_LOGTHROW(CINETException, CINETException::err_BadParse);
			throw CINETException(CINETException::err_BadParse);
		}

		const std::string* line = NULL;
		if (mReplay->NextLine(line))
		{
			if (line->size() < cINETBufferLen)
			{
				::memcpy(mLineData, line->c_str(), line->size() + 1);
				return mLineData;
			}
			mLongLine = new char[line->size() + 1];
			::memcpy(mLongLine, line->c_str(), line->size() + 1);
			return mLongLine;
		}

		// Nothing more stored: the error that ended the storing, or what a
		// closed connection gives (an empty line, which the parser rejects)
		if (mReplay->AtEnd() && mReplay->HasError())
			mReplay->RethrowError();
		*mLineData = 0;
		return mLineData;
	}

	// Only if we have a stream
	if (!mStream)
		return mLineData;

	// Delete any existing long line buffer
	if (mLongLine)
	{
		delete[] mLongLine;
		mLongLine = NULL;
	}

	// Now get a line of text
	mStream->qgetline(mLineData, cINETBufferLen);

	// Check for overrun
	if (mStream->fail())
	{
		char* so_far = mLineData;
		char* next = NULL;
		unsigned long len = cINETBufferLen;
		do
		{
			// Current length
			unsigned long current_len;
			current_len = len;

			// Increment buffer size
			len += cINETBufferLen;

			// Create new buffer
			next = new char[len];

			// Copy old to new
			::memcpy(next, so_far, current_len);

			// Try to get some more (after clearing existing error)
			// NB Remember that previous line was terminated with '\0' which we dont now need
			mStream->clear();
			mStream->qgetline(next + current_len - 1, cINETBufferLen + 1);

			if (so_far != mLineData)
				delete[] so_far;
			so_far = next;

		} while (mStream->fail());

		mLongLine = so_far;
		return mLongLine;
	}
	else
		return mLineData;
}

// Process IMAP request
void CINETClient::INETProcess()
{
	// Clear any previous response
	mLastResponse.Clear();

	// Do pre-processing actions
	_PreProcess();

	// Wait for tag to arrive
	try
	{
		do
		{
			// Now get a line of text
			char* txt = INETGetLine();

			// Write to log file
			if (mAllowLog)
				mLog.AddEntry(txt);

			// Parse received string and act on it
			INETParseResponse(&txt, &mLastResponse);

			// Clean up any long lines
			if (mLongLine)
			{
				delete[] mLongLine;
				mLongLine = NULL;
			}

		// Tag or continuation must end loop
		} while (!TAG_TEST(mLastResponse.code) && !PLUS_TEST(mLastResponse.code));
	}
	catch (...)
	{
		CLOG_LOGCATCH(...);

		// Response only partly read so connection is out of step with the server - force it closed
		if (mStream && (mStream->TCPGetState() >= CTCPSocket::TCPConnected))
			mStream->TCPAbort();

		CLOG_LOGRETHROW;
		throw;
	}

	// A replayed answer is consumed by the line loop (task C3): what follows
	// (_PostProcess) may send commands, whose answers come from the socket
	mReplay = NULL;

	// Look for special unsolicited responses
	// RFC 9051 §11.3: ignore ALERT before TLS or authentication
	bool confidential = (mStream && mStream->TLSIsTLSOn()) || mAuthenticated;
	while(mLastResponse.CheckUntagged(cALERT))
	{
		const cdstring alert = mLastResponse.PopUntagged(cALERT);
		if (!confidential)
			continue;
		char* alrt_msg = ::strstrnocase(alert, cALERT);
		if (alrt_msg)
		{
			alrt_msg += ::strlen(cALERT);
			if (*alrt_msg)
				alrt_msg++;		// the space after [ALERT], when there is text
			cdstring txt(alrt_msg, ::strlen(alrt_msg));
			CMailControl::PushAlert(txt);
		}
	}

	// Do post processing actions
	// Should do this BEFORE processing NO and BAD since mailbox updates etc must be processed
	_PostProcess();

	// Reset bulk fetch counter so IDLE flag changes trigger per-message UI updates
	mItemTotal = 0;

	// Make sure the result was OK
	if (!INETCheckLastResponse(cTagOK) && !INETCheckLastResponse(cPlusLabel))
	{
		if (INETCheckLastResponse(cTagNO))
		{
			CLOG_LOGTHROW(CINETException, CINETException::err_NoResponse);
			throw CINETException(CINETException::err_NoResponse);
		}
		else
		{
			CLOG_LOGTHROW(CINETException, CINETException::err_BadResponse);
			throw CINETException(CINETException::err_BadResponse);
		}
	}

}

#pragma mark ____________________________Capture and replay

// Task C3 (ASYNC-HARMONIZATION-PLAN.md 10.9)

void CINETClient::INETCapture(CCapturedAnswers& answers, const std::function<void()>& command)
{
	CCapturedAnswers* previous = mCaptureTarget;
	mCaptureTarget = &answers;
	try
	{
		command();
	}
	catch (...)
	{
		CLOG_LOGCATCH(...);

		// A failure not stored by INETSendString (before any sending):
		// stored here, so that its replay reports it
		if (answers.empty() || !answers.back().mSendError)
		{
			SCapturedAnswer failed;
			failed.mSendError = std::current_exception();
			failed.mErrorID = mErrorID;
			failed.mNoBadID = mNoBadID;
			failed.mErrContext = mErrContext;
			answers.push_back(failed);
		}
	}
	mCaptureTarget = previous;
}

void CINETClient::INETQueueAnswers(CCapturedAnswers& answers)
{
	std::lock_guard<std::mutex> lock(mPending.mLock);
	for (CCapturedAnswers::iterator iter = answers.begin(); iter != answers.end(); iter++)
		mPending.mQueue.push_back(std::move(*iter));
	answers.clear();
}

void CINETClient::INETDropPendingAnswers()
{
	std::size_t dropped = 0;
	{
		std::lock_guard<std::mutex> lock(mPending.mLock);
		dropped = mPending.mQueue.size();
		mPending.mQueue.clear();
	}
	if (dropped)
		CLOG_LOGERROR("CINETClient: stored answers dropped with their session");
}

bool CINETClient::INETHasPendingAnswers() const
{
	std::lock_guard<std::mutex> lock(mPending.mLock);
	return !mPending.mQueue.empty();
}

std::exception_ptr CINETClient::INETReplayPending()
{
	std::exception_ptr first;
	if (!mulberry::async::InMainThread())
	{
		CLOG_LOGERROR("CINETClient::INETReplayPending: not on the main thread");
		return first;
	}

	for (;;)
	{
		SCapturedAnswer answer;
		{
			std::lock_guard<std::mutex> lock(mPending.mLock);
			if (mPending.mQueue.empty())
				break;
			answer = std::move(mPending.mQueue.front());
			mPending.mQueue.pop_front();
		}
		std::exception_ptr failed = INETReplayAnswer(answer);
		if (failed && !first)
			first = failed;
	}
	return first;
}

// The answer arriving now stored, read with the framing only (no parsing, no
// change to anything but the stored answer and the line buffers)
// ____________________________ Prepared answers (task C8)

CINETClient::EPrepared CINETClient::INETPrepareCommands(const std::vector<std::string>& commands, const char* status_id,
														 const char* err_id, const char* nobad_id, std::size_t& stored)
{
	stored = 0;
	for (const std::string& command : commands)
	{
		// Sent, its answer stored unread (C3's capture: nothing parsed here)
		CCapturedAnswers captured;
		INETCapture(captured, [this, &command, status_id, err_id, nobad_id]()
		{
			INETStartSend(status_id, err_id, nobad_id);
			INETSendString(command.c_str());
			INETFinishSend();
		});

		// Its time and status ended here (the main thread's command is timed
		// on its own when it takes the answer)
		TimingStop("(prepared)");
		INETStopAction();

		// Kept only if it ended OK; a refusal (NO, BAD) or an error stops here
		// (no IDLE on such a connection: an IDLE's end stored is an error too)
		const bool one = (captured.size() == 1) && !captured.front().mIdleEnd;
		if (one && captured.front().mAnswer && !captured.front().mSendError && captured.front().mAnswer->IsTaggedOK())
		{
			std::lock_guard<std::mutex> lock(mPrepared.mLock);
			mPrepared.mQueue.push_back(SPreparedAnswer{command, std::move(captured.front())});
			stored++;
			continue;
		}
		const bool refused = one && captured.front().mAnswer && !captured.front().mSendError &&
								(captured.front().mAnswer->GetEnd() == CStoredAnswer::eTagged);
		if (refused)
			return ePreparedRefused;

		// A network failure: the connection lost, its alert as the command's
		// on the main thread (without the recovery: nothing waits for it)
		if (!captured.empty() && captured.back().mSendError)
		{
			try
			{
				std::rethrow_exception(captured.back().mSendError);
			}
			catch (std::exception& ex)
			{
				if (CLogonRetry::IsNetworkError(ex))
				{
					try
					{
						INETDisplayError(ex, err_id, nobad_id);
					}
					catch (...)
					{
						CLOG_LOGCATCH(...);
					}
					return ePreparedLost;
				}
			}
			catch (...)
			{
			}
		}
		return ePreparedFailed;
	}
	return ePreparedAll;
}

bool CINETClient::INETHasPreparedAnswers() const
{
	std::lock_guard<std::mutex> lock(mPrepared.mLock);
	return !mPrepared.mQueue.empty();
}

void CINETClient::INETDropPreparedAnswers()
{
	std::lock_guard<std::mutex> lock(mPrepared.mLock);
	mPrepared.mQueue.clear();
}

bool CINETClient::INETCollectText(const std::function<void()>& pieces, std::string& text)
{
	text.clear();
	if (!mStream)
		return false;

	// Not logged: the command is logged when it is sent
	const bool allow_log = mAllowLog;
	mAllowLog = false;
	mCollectText = true;
	mCollectLiteral = false;
	mCheckText.clear();
	bool ok = true;
	try
	{
		pieces();
	}
	catch (...)
	{
		CLOG_LOGCATCH(...);
		ok = false;
	}
	mCollectText = false;
	mAllowLog = allow_log;
	text.swap(mCheckText);
	mCheckText.clear();
	return ok && !mCollectLiteral && !text.empty();
}

std::string CINETClient::INETNextPreparedCommand() const
{
	std::lock_guard<std::mutex> lock(mPrepared.mLock);
	return mPrepared.mQueue.empty() ? std::string() : mPrepared.mQueue.front().mCommand;
}

bool CINETClient::INETPreparedSelectInfo(unsigned long& exists, bool& read_only) const
{
	exists = 0;
	read_only = false;
	std::lock_guard<std::mutex> lock(mPrepared.mLock);
	if (mPrepared.mQueue.empty() || !mPrepared.mQueue.front().mCaptured.mAnswer)
		return false;

	// "* n EXISTS" (the last one counts), and the tagged line (the last line)
	std::string tagged;
	mPrepared.mQueue.front().mCaptured.mAnswer->ForEachLine([&exists, &tagged](const std::string& line)
	{
		tagged = line;
		if ((line.size() < 3) || (line[0] != '*') || (line[1] != ' '))
			return;
		char* end = NULL;
		const unsigned long n = ::strtoul(line.c_str() + 2, &end, 10);
		if ((end != line.c_str() + 2) && (::strcmpnocase(end, " EXISTS") == 0))
			exists = n;
	});
	read_only = (::strstrnocase(tagged.c_str(), "[READ-ONLY]") != NULL);
	return true;
}

// The command collected sent as it is (from its tag); the prepared answers
// dropped: what follows is no longer the prepared order
void CINETClient::INETSendCollected(const char* why)
{
	TimingPreparedDropped(why);
	mCheckPrepared = false;
	mStream->write(mCheckText.data(), mCheckText.size());
	mCheckText.clear();
	INETDropPreparedAnswers();
}

namespace
{

// "SELECT": a command's first word
std::string CommandVerb(const std::string& command)
{
	return command.substr(0, command.find(' '));
}

// At most 200 characters, marked when cut
std::string TimingCut(const std::string& text)
{
	return (text.size() > 200) ? text.substr(0, 200) + "..." : text;
}

} // namespace

// Why prepared answers were not taken (task C8), when timing: the command
// sent in their place and the one expected.  The command sent is shown in
// full only when its first word is one a prepared command starts with (they
// are built by PrepareOpening: mailbox names and search keys, never a
// password); else its first word only
void CINETClient::TimingPreparedDropped(const char* why) const
{
	if (!timinglog::Enabled())
		return;
	std::vector<std::string> prepared;
	{
		std::lock_guard<std::mutex> lock(mPrepared.mLock);
		for (const SPreparedAnswer& answer : mPrepared.mQueue)
			prepared.push_back(answer.mCommand);
	}
	if (prepared.empty())
		return;

	// The text collected, without its tag nor its line end
	std::string sent = mCheckText;
	const std::string::size_type tag_end = sent.find(' ');
	sent.erase(0, (tag_end == std::string::npos) ? sent.size() : tag_end + 1);
	while (!sent.empty() && ((sent.back() == '\r') || (sent.back() == '\n')))
		sent.pop_back();
	const std::string verb = CommandVerb(sent);
	bool shown = false;
	for (const std::string& command : prepared)
	{
		if (::strcmpnocase(CommandVerb(command).c_str(), verb.c_str()) == 0)
			shown = true;
	}
	if (!shown)
		sent = verb + " ...";

	std::string details = std::string("account \"") + ((GetAccount() != NULL) ? GetAccount()->GetName().c_str() : "") +
		"\": " + why + ": sent \"" + TimingCut(sent) + "\", expected \"" + TimingCut(prepared.front()) + "\", " +
		std::to_string(prepared.size()) + ((prepared.size() == 1) ? " answer" : " answers") + " dropped";
	timinglog::Write("net", "prepared answers dropped", std::chrono::steady_clock::duration::zero(), details);
}

// At the end of a command collected: the next prepared one (the same text,
// the tag aside) answered from storage; another one sent
bool CINETClient::INETAnswerPrepared()
{
	SPreparedAnswer prepared;
	bool match = false;
	{
		std::lock_guard<std::mutex> lock(mPrepared.mLock);
		if (!mPrepared.mQueue.empty())
		{
			const std::string expected = std::string(mTag) + cSpace + mPrepared.mQueue.front().mCommand + cCRLF;
			if (mCheckText == expected)
			{
				prepared = std::move(mPrepared.mQueue.front());
				mPrepared.mQueue.pop_front();
				match = true;
			}
		}
	}
	if (!match)
	{
		INETSendCollected("another command");
		return false;
	}
	mCheckPrepared = false;
	mCheckText.clear();

	// Processed as if read from the socket, under the tag it was stored with
	// (the parser looks for it); a failure goes out as the command's own
	if (mAllowLog && mLog.DoLog())
		mLog.AddEntry("(answered from storage)");
	TimingStop("(answered from storage)");
	CStoredAnswer* answer = prepared.mCaptured.mAnswer.get();
	char saved_tag[sizeof(mTag)];
	::memcpy(saved_tag, mTag, sizeof(mTag));
	CStoredAnswer* previous = mReplay;
	::strncpy(mTag, answer->GetTag().c_str(), sizeof(mTag) - 1);
	mTag[sizeof(mTag) - 1] = 0;
	answer->Rewind();
	mReplay = answer;
	try
	{
		INETProcess();
	}
	catch (...)
	{
		mReplay = previous;
		::memcpy(mTag, saved_tag, sizeof(mTag));
		throw;
	}
	mReplay = previous;
	::memcpy(mTag, saved_tag, sizeof(mTag));
	return true;
}

void CINETClient::INETCaptureAnswer(const char* tag, bool idle_end)
{
	SCapturedAnswer captured;
	captured.mAnswer = std::make_shared<CStoredAnswer>(tag ? tag : "");
	captured.mIdleEnd = idle_end;
	captured.mErrorID = mErrorID;
	captured.mNoBadID = mNoBadID;
	captured.mErrContext = mErrContext;

	captured.mAnswer->Frame(
		[this]()
		{
			const char* line = INETGetLine();
			return std::string(line ? line : "");
		},
		[this](std::size_t length)
		{
			std::string bytes(length, '\0');
			if (length)
			{
				mStream->read(&bytes[0], length);
				if (static_cast<std::size_t>(mStream->gcount()) != length)
				{
					CLOG_LOGTHROW(CINETException, CINETException::err_INETUnknown);
					throw CINETException(CINETException::err_INETUnknown);
				}
			}
			return bytes;
		});

	// The line buffers as INETProcess leaves them
	delete[] mLongLine;
	mLongLine = NULL;

	// The lines themselves are logged at the replay (in the server's order)
	if (mAllowLog && mLog.DoLog())
	{
		cdstring note("(answer stored for later parsing: ");
		note += cdstring(static_cast<unsigned long>(captured.mAnswer->GetBytes()));
		note += " bytes)";
		mLog.AddEntry(note);
	}

	mCaptureTarget->push_back(std::move(captured));
}

// What the command's INETFinishSend, and INETSendString's catch on a
// failure, would have done, with the stored answer in place of the socket
std::exception_ptr CINETClient::INETReplayAnswer(SCapturedAnswer& answer)
{
	// The command's error strings, for the alert
	mErrorID = answer.mErrorID;
	mNoBadID = answer.mNoBadID;
	mErrContext = answer.mErrContext;
	const char* err_id = mErrorID;
	const char* nobad_id = mNoBadID;

	char saved_tag[sizeof(mTag)];
	::memcpy(saved_tag, mTag, sizeof(mTag));
	CStoredAnswer* previous = mReplay;
	std::exception_ptr failure;

	try
	{
		if (answer.mSendError)
			std::rethrow_exception(answer.mSendError);

		// The answer's tag is the one the tagged line carries
		::strncpy(mTag, answer.mAnswer->GetTag().c_str(), sizeof(mTag) - 1);
		mTag[sizeof(mTag) - 1] = 0;
		answer.mAnswer->Rewind();
		mReplay = answer.mAnswer.get();

		INETProcess();

		mReplay = previous;
		::memcpy(mTag, saved_tag, sizeof(mTag));

		// An IDLE's end has no timing or status of its own (_EndIdle)
		if (!answer.mIdleEnd)
		{
			TimingStop(NULL);
			INETStopAction();
		}
	}
	catch (std::exception& ex)
	{
		CLOG_LOGCATCH(std::exception&);

		// The real socket again for the recovery
		mReplay = previous;
		::memcpy(mTag, saved_tag, sizeof(mTag));
		failure = std::current_exception();

		// An IDLE's end failing is ignored, as _EndIdle does
		if (!answer.mIdleEnd)
		{
			try
			{
				TimingStop(TimingFailure(ex).c_str());
				INETStopAction();
				INETHandleError(ex, err_id, nobad_id);
			}
			catch (...)
			{
				CLOG_LOGCATCH(...);
			}
		}
	}
	catch (...)
	{
		CLOG_LOGCATCH(...);

		mReplay = previous;
		::memcpy(mTag, saved_tag, sizeof(mTag));
		failure = std::current_exception();

		if (!answer.mIdleEnd)
		{
			try
			{
				TimingStop("(failed: unknown exception)");
				INETStopAction();
				CINETException iex(CINETException::err_INETUnknown);
				INETHandleError(iex, err_id, nobad_id);
			}
			catch (...)
			{
				CLOG_LOGCATCH(...);
			}
		}
	}

	return failure;
}

#pragma mark ____________________________Send Data

// Update tag
void CINETClient::INETNextTag()
{
	// Increment tag counter
	mTagCount++;

	// Create tag string
	::snprintf(mTag, 16, "%c%05ld", cTAG_CHAR, mTagCount);

}

// Start sending a new command
void CINETClient::INETStartSend(const char* status_id, const char* err_id, const char* nobad_id, const cdstring& err_context, bool handle_throw)
{
	// Answers stored by a capture and not parsed yet go first, the server's
	// order (task C3); only the main thread replays (a capture's thread never
	// has answers waiting: one capture at a time, the next after the replay)
	if (!mCaptureTarget && INETHasPendingAnswers())
	{
		if (mulberry::async::InMainThread())
			INETReplayPending();
		else
			CLOG_LOGERROR("CINETClient::INETStartSend: a command sent off the main thread while stored answers wait");
	}

	// Exit IDLE before sending any command (RFC 2177)
	ExitIdleIfActive();

	// Prepared answers waiting (task C8): this command's text collected, not
	// sent, until its end shows whether it is the next prepared one
	mCheckPrepared = false;
	mCheckText.clear();
	if (!mCaptureTarget && mulberry::async::InMainThread() && INETHasPreparedAnswers())
		mCheckPrepared = true;

	// Timed until its answer is processed (task C0)
	TimingStart(status_id);

	// Does action status
	INETStartAction(status_id, err_id, nobad_id, err_context);

	// Only if processing tags
	if (mUseTag)
	{
		// Get next tag
		INETNextTag();

		// Push onto front of queue
		mLog.StartPartialEntry();
		INETSendString(mTag, eQueueNoFlags, handle_throw);
		INETSendString(cSpace, eQueueNoFlags, handle_throw);
	}

	// A command without status label: named by its first word (task C0)
	mTimingWantVerb = !mTimingWhat.empty() && (status_id == NULL);
}

// Send a string
void CINETClient::INETSendString(const char* str, int flags, bool handle_throw)
{
	// Only if we have a stream
	if (!mStream)
		return;

	// The first word of a command without status label (task C0): letters
	// only, never what follows (a password, a token)
	if (mTimingWantVerb && (str != NULL) && *str)
	{
		mTimingWantVerb = false;
		std::string verb;
		for (const char* p = str; *p && (verb.size() < 20) && (((*p >= 'A') && (*p <= 'Z')) || ((*p >= 'a') && (*p <= 'z'))); p++)
			verb += *p;
		if (!verb.empty())
			mTimingWhat = verb;
	}

	try
	{
		// NULL input that's not a manual literal => flush and process server response
		if (str || (flags & eQueueManualLiteral))
			SendString(str, flags);

		// A collected command answered from storage (task C8), else sent
		else if (!mCheckPrepared || !INETAnswerPrepared())
		{
			*mStream << std::flush;

			// Process response, or store it (a capture, task C3)
			if (mCaptureTarget)
				INETCaptureAnswer(mUseTag ? mTag : "", false);
			else
				INETProcess();
		}
	}
	catch (std::exception& ex)
	{
		CLOG_LOGCATCH(std::exception&);

		// Text collected only (INETCollectText): its caller handles it
		if (mCollectText)
		{
			CLOG_LOGRETHROW;
			throw;
		}

		// A command collected (task C8) failed before its end: nothing sent;
		// the prepared answers dropped (their order is lost)
		if (mCheckPrepared)
		{
			mCheckPrepared = false;
			mCheckText.clear();
			INETDropPreparedAnswers();
		}

		// A capture stores the failure for its replay, which reports it
		if (mCaptureTarget)
		{
			SCapturedAnswer failed;
			failed.mSendError = std::current_exception();
			failed.mErrorID = mErrorID;
			failed.mNoBadID = mNoBadID;
			failed.mErrContext = mErrContext;
			mCaptureTarget->push_back(failed);
			CLOG_LOGRETHROW;
			throw;
		}

		const char* err_id = mErrorID;
		const char* nobad_id = mNoBadID;

		// Stop timing and UI action on failure
		TimingStop(TimingFailure(ex).c_str());
		INETStopAction();

		// Handle error
		if (handle_throw)
			INETHandleError(ex, err_id, nobad_id);

		CLOG_LOGRETHROW;
		throw;
	}
	catch (...)
	{
		CLOG_LOGCATCH(...);

		// Text collected only (INETCollectText): its caller handles it
		if (mCollectText)
		{
			CLOG_LOGRETHROW;
			throw;
		}

		// A command collected (task C8) failed before its end (see above)
		if (mCheckPrepared)
		{
			mCheckPrepared = false;
			mCheckText.clear();
			INETDropPreparedAnswers();
		}

		// A capture stores the failure for its replay, which reports it
		if (mCaptureTarget)
		{
			SCapturedAnswer failed;
			failed.mSendError = std::current_exception();
			failed.mErrorID = mErrorID;
			failed.mNoBadID = mNoBadID;
			failed.mErrContext = mErrContext;
			mCaptureTarget->push_back(failed);
			CLOG_LOGRETHROW;
			throw;
		}

		const char* err_id = mErrorID;
		const char* nobad_id = mNoBadID;

		// Stop timing and UI action on failure
		TimingStop("(failed: unknown exception)");
		INETStopAction();

		// Handle error
		if (handle_throw)
		{
			CINETException iex(CINETException::err_INETUnknown);
			INETHandleError(iex, err_id, nobad_id);
		}

		CLOG_LOGRETHROW;
		throw;
	}
}

// Finish sending string
void CINETClient::INETFinishSend(bool handle_throw)
{
	// Send CRLF and flush, then process response
	mLog.StopPartialEntry();
	INETSendString(cCRLF, eQueueNoFlags, handle_throw);
	INETSendString(NULL, eQueueNoFlags, handle_throw);

	// A capture leaves the timing and the status to the replay (task C3)
	if (mCaptureTarget)
		return;

	TimingStop(NULL);

	// Stop UI action on success
	INETStopAction();
}

// Task C0 (MULBERRY_TIMING_LOG): a command's time from its sending to its
// answer processed.  A failure writes it at once (INETSendString's catch, or
// the replay's); one still timed when the next starts, or when the connection
// is released, ended without either
void CINETClient::TimingStart(const char* status_id)
{
	if (!timinglog::Enabled())
		return;
	if (!mTimingWhat.empty())
		TimingStop("(ended by an error)");
	mTimingWhat = (status_id != NULL) ? status_id : "command";
	mTimingWantVerb = false;
	mTimingStart = std::chrono::steady_clock::now();
}

void CINETClient::TimingStop(const char* outcome)
{
	if (mTimingWhat.empty())
		return;
	std::string what = mTimingWhat;
	if (what.compare(0, 8, "Status::") == 0)
		what.erase(0, 8);
	std::string details;
	if (GetAccount() != NULL)
		details = std::string("account \"") + GetAccount()->GetName().c_str() + "\"";
	if (outcome != NULL)
		details += std::string(" ") + outcome;
	timinglog::Write("net", what, std::chrono::steady_clock::now() - mTimingStart, details);
	mTimingWhat.clear();
	mTimingWantVerb = false;
}

#pragma mark ____________________________Handle Response

// Look for a specific response
bool CINETClient::INETCompareResponse(EINETResponseCode compare)
{
	char* p = mLineData;

	// Clear any previous response
	mLastResponse.Clear();

	// Parse received string to determine nature of response
	INETParseResponse(&p, &mLastResponse);

	return (mLastResponse.code == compare);

}

// Check last response
bool CINETClient::INETCheckLastResponse(EINETResponseCode compare)
{
	return (mLastResponse.code==compare);

}

// Parse text sent by server (advance pointer to next bit to be parsed)
void CINETClient::INETParseResponse(char** txt, CINETClientResponse* response)
{
	// Clear response message first
	response->tag_msg = cdstring::null_str;

	// Look for tags first
	if (!mUseTag || (::stradvtokcmp(txt, mTag) == 0))
		INETParseTagged(txt, response);

	// Look for star responses next
	else if (::stradvtokcmp(txt,cSTAR) == 0)
	{

		// Look for specific star responses
		if (::stradvtokcmp(txt,cOK) == 0)
		{
			response->code = cStarOK;
			response->AddUntagged(*txt);

			// RFC 9585 INPROGRESS: update status bar with progress
			const char* ip = ::strstrnocase(*txt, "[INPROGRESS");
			if (ip)
			{
				ip += 11; // skip "[INPROGRESS"
				while (*ip == ' ') ip++;
				if (*ip == '(')
				{
					ip++;
					// Skip tag (quoted string or NIL)
					if (*ip == '"')
					{
						ip++;
						while (*ip && *ip != '"') ip++;
						if (*ip == '"') ip++;
					}
					else if (::strncmpnocase(ip, "NIL", 3) == 0)
						ip += 3;
					while (*ip == ' ') ip++;

					// Parse progress and goal
					unsigned long progress = 0;
					unsigned long goal = 0;
					bool has_progress = false;
					bool has_goal = false;

					if (::strncmpnocase(ip, "NIL", 3) != 0)
					{
						progress = ::strtoul(ip, const_cast<char**>(&ip), 10);
						has_progress = true;
					}
					else
						ip += 3;
					while (*ip == ' ') ip++;
					if (::strncmpnocase(ip, "NIL", 3) != 0)
					{
						goal = ::strtoul(ip, const_cast<char**>(&ip), 10);
						has_goal = true;
					}

					if (has_progress && has_goal && goal > 0)
						CStatusWindow::SetIMAPStatus2("Status::IMAP::Progress", progress, goal);
					else if (has_progress)
						CStatusWindow::SetIMAPStatus1("Status::IMAP::ProgressCount", progress);
				}
			}
		}
		else if (::stradvtokcmp(txt,cNO) == 0)
		{
			response->code = cStarNO;
			response->AddUntagged(*txt);
		}
		else if (::stradvtokcmp(txt,cBAD) == 0)
		{
			response->code = cStarBAD;
			response->AddUntagged(*txt);
		}

		else if (::stradvtokcmp(txt,cPREAUTH) == 0)
		{
			response->code = cStarPREAUTH;
			response->AddUntagged(*txt);
		}

		else if (::stradvtokcmp(txt,cCAPABILITY)==0)
		{
			response->code = cStarCAPABILITY;
			response->AddUntagged(*txt);

			// Store capability string
			mCapability = *txt;
		}

		else if (::stradvtokcmp(txt,cBYE)==0)
		{
			response->code = cStarBYE;
			response->tag_msg = *txt;
			response->AddUntagged(*txt);
		}

		// Do protocols processing
		else
			_ParseResponse(txt, response);
	}

	// Look for continuation response; its text kept (an OAuth2 error
	// challenge, task 4.1)
	else if (::stradvtokcmp(txt,cPLUS)==0)
	{
		response->code = cPlusLabel;
		response->tag_msg = *txt;
	}

	// Anything else is an error
	else
	{
		CLOG_LOGTHROW(CINETException, CINETException::err_BadParse);
		throw CINETException(CINETException::err_BadParse);
	}
}

// Parse tagged response
void CINETClient::INETParseTagged(char** txt, CINETClientResponse* response)
{
	// Look for specific tag responses
	if (::stradvtokcmp(txt,cOK) == 0)
		response->code = cTagOK;
	else if (::stradvtokcmp(txt,cNO) == 0)
		response->code = cTagNO;
	else if (::stradvtokcmp(txt,cBAD) == 0)
		response->code = cTagBAD;
	// Do protocols processing
	else if (mDoesTaggedResponses)
		_ParseResponse(txt, response);
	else
		response->code = cResponseError;

	// Copy remaining tag message
	if (response->code != cResponseError)
		// Copy the error message text
		response->tag_msg = *txt;
}

#pragma mark ____________________________Handle Errors

// Handle an error condition
void CINETClient::INETHandleError(std::exception& ex, const char* err_id, const char* nobad_id)
{
	// Always make sure outstanding alerts are processed before attempting any reconnects etc
	// RFC 9051 §11.3: ignore ALERT before TLS or authentication
	{
		bool confidential = (mStream && mStream->TLSIsTLSOn()) || mAuthenticated;
		while(mLastResponse.CheckUntagged(cALERT))
		{
			const cdstring alert = mLastResponse.PopUntagged(cALERT);
			if (!confidential)
				continue;
			char* alrt_msg = ::strstrnocase(alert, cALERT);
			if (alrt_msg)
			{
				alrt_msg += ::strlen(cALERT);
				if (*alrt_msg)
					alrt_msg++;		// the space after [ALERT], when there is text
				cdstring txt(alrt_msg, ::strlen(alrt_msg));
				CMailControl::PushAlert(txt);
			}
		}
	}

	bool recovered = false;
	bool failed_recovery = false;
	bool connection_lost = false;

	// Check for network or general exception
	CNetworkException* nex = dynamic_cast<CNetworkException*>(&ex);
	//CGeneralException* gex = dynamic_cast<CGeneralException*>(&ex);

	// iostream failure from dead socket is effectively a network error
	CTCPException synth_ex(CTCPException::err_TCPAbort);
	if (!nex && dynamic_cast<std::ios_base::failure*>(&ex))
		nex = &synth_ex;

	// Handle network exception
	if (nex)
	{
		try
		{
			// See if recovery is possible before presenting an alert to the user
			INETTryRecoverError(*nex, err_id, nobad_id);
			
			recovered = true;
		}
		catch(CINETException&)
		{
			CLOG_LOGCATCH(CINETException&);

			// Server refused the recovery (e.g. logon rejected)

			// use this to force the recover disconnect
			failed_recovery = true;
		}
		catch(...)
		{
			CLOG_LOGCATCH(...);

			// Catch any recovery error
			
			// use this to force the recover disconnect
			failed_recovery = true;

			// Connection could not be re-established yet
			connection_lost = INETIsConnectionLost(*nex);
		}
	}

	// A logon running off the main thread (an account's start or a mailbox's
	// logon in the background: async plan 9.7 step 3, task C1): its owner is
	// not logged on, so there is nothing to recover; the logon fails, and its
	// starter deals with it on the main thread.  Neither the owner's wait to
	// reconnect nor the windows' clean-up after a disconnection (main thread
	// only) is done from here
	const bool background_logon = (mOwner != NULL) && !mOwner->IsLoggedOn() && !mulberry::async::InMainThread();

	// Connection lost to the network - owner may wait to reconnect rather than disconnect
	if (connection_lost && !background_logon && INETRecoverWait())
	{
		// Kill the connection if one present
		if (mStream && (mStream->TCPGetState() >= CTCPSocket::TCPConnected))
			mStream->TCPAbort();

		// Flag exception as disconnected
		nex->setdisconnect();
	}

	// Handle general/unknown exception or failed recovery
	else if (!recovered)
	{
		// Recovery is not possible, so...

		// Display alert to user
		INETDisplayError(ex, err_id, nobad_id);
		
		// Error has been reported once so don't let it happen
		// again during the current recovery process
		StValueChanger<bool> value(mSilentError, true);

		// At the moment force the server closed by killing the connection if one present
		if (mStream && (mStream->TCPGetState() >= CTCPSocket::TCPConnected))
			mStream->TCPAbort();

		// Force servers to closed state
		if (failed_recovery || !mOwner || mOwner->IsOpen() || mOwner->IsLoggedOn())
		{
			// Force disconnect cleanup
			if (mOwner)
				mOwner->SetState(CINETProtocol::eINETNotOpen);
			if (!background_logon)
				INETRecoverDisconnect();

			// Flag exception as diconnected
			if (nex)
				nex->setdisconnect();
		}
	}
	
	// Mark as handled
	if (nex)
		nex->sethandled();
}

// RFC 5530 response codes: map the bracketed protocol token (kept in code as the
// lookup key) to a resource ID; the user-visible explanation lives in ProtocolErrors.xml
static cdstring GetResponseCodeExplanation(const cdstring& tag_msg)
{
	struct SResponseCode
	{
		const char* code;
		const char* rsrc_id;
	};

	static const SResponseCode cResponseCodes[] =
	{
		{ "[UNAVAILABLE]",          "Error::INET::ResponseCode::UNAVAILABLE" },
		{ "[AUTHENTICATIONFAILED]", "Error::INET::ResponseCode::AUTHENTICATIONFAILED" },
		{ "[AUTHORIZATIONFAILED]",  "Error::INET::ResponseCode::AUTHORIZATIONFAILED" },
		{ "[EXPIRED]",              "Error::INET::ResponseCode::EXPIRED" },
		{ "[PRIVACYREQUIRED]",      "Error::INET::ResponseCode::PRIVACYREQUIRED" },
		{ "[CONTACTADMIN]",         "Error::INET::ResponseCode::CONTACTADMIN" },
		{ "[NOPERM]",               "Error::INET::ResponseCode::NOPERM" },
		{ "[INUSE]",                "Error::INET::ResponseCode::INUSE" },
		{ "[EXPUNGEISSUED]",        "Error::INET::ResponseCode::EXPUNGEISSUED" },
		{ "[CORRUPTION]",           "Error::INET::ResponseCode::CORRUPTION" },
		{ "[SERVERBUG]",            "Error::INET::ResponseCode::SERVERBUG" },
		{ "[CLIENTBUG]",            "Error::INET::ResponseCode::CLIENTBUG" },
		{ "[CANNOT]",               "Error::INET::ResponseCode::CANNOT" },
		{ "[LIMIT]",                "Error::INET::ResponseCode::LIMIT" },
		{ "[OVERQUOTA]",            "Error::INET::ResponseCode::OVERQUOTA" },
		{ "[ALREADYEXISTS]",        "Error::INET::ResponseCode::ALREADYEXISTS" },
		{ "[NONEXISTENT]",          "Error::INET::ResponseCode::NONEXISTENT" },
		{ "[TOOBIG]",               "Error::INET::ResponseCode::TOOBIG" },
		{ "[UNKNOWN-CTE]",          "Error::INET::ResponseCode::UNKNOWN-CTE" },
		{ "[BADCHARSET]",           "Error::INET::ResponseCode::BADCHARSET" },
		{ "[UIDNOTSTICKY]",         "Error::INET::ResponseCode::UIDNOTSTICKY" },
		{ "[NOTSAVED]",             "Error::INET::ResponseCode::NOTSAVED" },
		{ "[HASCHILDREN]",          "Error::INET::ResponseCode::HASCHILDREN" },
		{ "[BADCOMPARATOR]",        "Error::INET::ResponseCode::BADCOMPARATOR" },
		{ "[AUTH]",                 "Error::INET::ResponseCode::AUTH" },
		{ "[SYS/PERM]",             "Error::INET::ResponseCode::SYS_PERM" },
		{ "[SYS/TEMP]",             "Error::INET::ResponseCode::SYS_TEMP" },
		{ NULL, NULL }
	};

	for (const SResponseCode* rc = cResponseCodes; rc->code; rc++)
	{
		if (::strstrnocase(tag_msg, rc->code) != NULL)
			return rsrc::GetString(rc->rsrc_id);
	}

	return cdstring::null_str;
}

// Handle an error condition
void CINETClient::INETDisplayError(std::exception& ex, const char* err_id, const char* nobad_id)
{
	// Only handle if not silent
	if (mSilentError) return;

	// Tell owner in error state
	if (mOwner)
		mOwner->SetErrorProcess(true);

	// See whether oner wants an alert
	if (mOwner && mOwner->GetNoErrorAlert())
		return;

	// Check for network or general exception
	CNetworkException* nex = dynamic_cast<CNetworkException*>(&ex);
	CTCPException* tex = dynamic_cast<CTCPException*>(&ex);
	CINETException* iex = dynamic_cast<CINETException*>(&ex);
	CGeneralException* gex = dynamic_cast<CGeneralException*>(&ex);

	// Route generic network exception to appropriate handler
	if (iex)
		INETDisplayError(*iex, err_id, nobad_id);
	else if (tex)
		INETDisplayError(*tex, err_id, nobad_id);
	else if (nex)
		INETDisplayError(nex->error(), err_id, nobad_id);
	else if (gex)
		INETDisplayError(gex->GetErrorCode(), err_id, nobad_id);

}

// Handle an error condition
void CINETClient::INETDisplayError(CINETException& ex, const char* err_id, const char* nobad_id)
{
	// Get Error context
	cdstring err_context;
	INETGetErrorContext(err_context);

	// Handle protocol errors
	switch(ex.error())
	{
	case CINETException::err_BadParse:
		{
			INETShowAlert([err_context]() { (new CStopAlertRsrcTxtTask("Error::INET::BadParse", err_context))->Go(); });
		}
		break;
	case CINETException::err_NoResponse:
	case CINETException::err_BadResponse:
	default:
		{
			cdstring err = mLastResponse.tag_msg;
			cdstring explanation = GetResponseCodeExplanation(err);
			if (!explanation.empty())
			{
				err += "\n(";
				err += explanation;
				err += ")";
			}
			err += err_context;
			INETShowAlert([nobad_id, err]() { (new CStopAlertRsrcTxtTask(nobad_id, err))->Go(); });
		}
		break;
	}
}

// Handle an error condition
void CINETClient::INETDisplayError(CTCPException& ex, const char* err_id, const char* nobad_id)
{
	// An account's start without network: tried again later, not shown
	// (CLogonRetry); which failure, for the timing log (its kind, no text)
	if (CLogonRetry::QuietNetworkError(ex))
	{
		if (timinglog::Enabled())
			timinglog::Write("net", "logon failed (network)", std::chrono::steady_clock::duration::zero(),
				std::string("account \"") + ((GetAccount() != NULL) ? GetAccount()->GetName().c_str() : "") + "\" " +
				TimingFailure(ex));
		return;
	}

	// Get Error context
	cdstring err_context;
	INETGetErrorContext(err_context);

	// Handle network errors
	const char* mapped_errid = err_id;
	switch(ex.error())
	{
	case CTCPException::err_TCPAbort:
	case CTCPException::err_TCPFailed:
	case ENETRESET:		// also the connection check's abort (the computer's addresses changed)
		mapped_errid = "Error::INET::ConnectionAborted";
		break;
	case CTCPException::err_TCPNoSSLPlugin:
		mapped_errid = "Error::INET::NoSSLPlugin";
		break;
	case CTCPException::err_TCPSSLError:
		mapped_errid = "Error::INET::NoSSLError";
		break;
	case CTCPException::err_TCPSSLCertError:
		mapped_errid = "Error::INET::NoSSLCertError";
		break;
	case CTCPException::err_TCPSSLCertNoAccept:
		mapped_errid = "Error::INET::NoSSLCertNoAccept";
		break;
	case CTCPException::err_TCPSSLClientCertLoad:
		mapped_errid = "Error::INET::OSErrTLSClientCert";
		break;
	default:
		{
			const int error = ex.error();
			INETShowAlert([err_id, error, err_context]() { (new COSErrAlertRsrcTxtTask(err_id, error, err_context))->Go(); });
		}
		return;
	}

	INETShowAlert([mapped_errid, err_context]() { (new CStopAlertRsrcTxtTask(mapped_errid, err_context))->Go(); });
}

// Handle an error condition
void CINETClient::INETDisplayError(ExceptionCode err, const char* err_id, const char* nobad_id)
{
	// Get Error context
	cdstring err_context;
	INETGetErrorContext(err_context);

	// Make NULL pointers look like memory full
#if __dest_os == __mac_os || __dest_os == __mac_os_x
	if (err == err_NilPointer)
		err = memFullErr;
#endif

	// Handle SysErr
	INETShowAlert([err_id, err, err_context]() { (new COSErrAlertRsrcTxtTask(err_id, err, err_context))->Go(); });
}

// An error alert, shown now (on the main thread, or queued for it), or held
// in its place: the last one kept (INETHoldAlerts)
void CINETClient::INETShowAlert(std::function<void()> alert)
{
	if (mHoldAlerts)
		mHeldAlert = std::move(alert);
	else
		alert();
}

void CINETClient::INETHoldAlerts(bool hold)
{
	mHoldAlerts = hold;
	if (!hold)
		mHeldAlert = nullptr;
}

std::function<void()> CINETClient::INETTakeHeldAlert()
{
	std::function<void()> alert;
	alert.swap(mHeldAlert);
	return alert;
}

// Recover from an error condition
void CINETClient::INETTryRecoverError(CNetworkException& ex, const char* err_id, const char* nobad_id)
{
	// Only recover if that's what the owner expects
	if (!mOwner || mOwner->GetNoRecovery())
	{
		CLOG_LOGTHROW(CGeneralException, -1L);
		throw CGeneralException(-1L);
	}

	switch(ex.error())
	{
	case CINETException::err_NoResponse:
	case CINETException::err_BadResponse:
		// No need to do anything as server state OK

		// Display alert to user
		INETDisplayError(ex, err_id, nobad_id);

		// Tell owner not in error state as recovery succeeded
		if (mOwner)
			mOwner->SetErrorProcess(false);
		return;

	case CINETException::err_BadParse:
		// Force connection closed
		if (mStream)
			mStream->TCPAbort();
		// Cannot recover from this
		break;

	case CINETException::err_INETUnknown:

		// Force connection closed
		if (mStream)
			mStream->TCPAbort();

		// Fall through to handle aborted state
	case CTCPException::err_TCPAbort:
	default:	// Catch all standard TCP/IP errors
		// Only try recovery if previously logged on
		if (mOwner && mOwner->IsLoggedOn() && mStream)
		{
			StValueChanger<bool> value(mSilentError, true);

			// Stored answers belong to the old session (tasks C3, C8)
			INETDropPendingAnswers();
			INETDropPreparedAnswers();

			// Init TCP
			mStream->TCPOpen();

			// Try to recover state
			INETRecoverReconnect();

			// Flag exception as diconnected
			ex.setreconnect();
		}

		// Tell owner not in error state as recovery succeeded
		if (mOwner)
			mOwner->SetErrorProcess(false);
		return;

	case CTCPException::err_TCPFailed:
		// Cannot recover from this
		break;
	}

	// If we get here we cannot recover
	CLOG_LOGTHROW(CGeneralException, -1L);
	throw CGeneralException(-1L);

}

// Force reconnect
void CINETClient::INETRecoverReconnect()
{
}

// Force disconnect
void CINETClient::INETRecoverDisconnect()
{
}

// Wait to reconnect - returns false if owner does not wait
bool CINETClient::INETRecoverWait()
{
	return false;
}

// Is this an error that recovery would try to reconnect from
bool CINETClient::INETIsConnectionLost(CNetworkException& ex) const
{
	switch(ex.error())
	{
	case CINETException::err_NoResponse:
	case CINETException::err_BadResponse:
	case CINETException::err_BadParse:
	case CTCPException::err_TCPFailed:
		return false;
	default:
		return true;
	}
}

// Get error context string
void CINETClient::INETGetErrorContext(cdstring& error) const
{
	// Add account descriptor
	error += os_endl;
	if (mOwner)
	{
		error += os_endl;
		error += "Account: ";
		error += mOwner->GetAccountName();
	}
	
	// Add object descriptor if present
	if (!mErrContext.empty())
	{
		error += os_endl;
		error += INETGetErrorDescriptor();
		error += mErrContext;
	}
}

// Descriptor for object error context
const char*	CINETClient::INETGetErrorDescriptor() const
{
	return cdstring::null_str;
}

#pragma mark ____________________________Parsing

// Parse INET multi-valued string reply
void CINETClient::INETParseMultiString(char** txt, cdstrvect& strs, bool nullify)
{
	char* p = *txt;

	// Remove leading white space
	while(*p == ' ') p++;

	// Look for '('
	if (*p == '(')
	{
		p++;

		// Parse list of strings
		while(*p && (*p != ')'))
		{
			strs.push_back(cdstring::null_str);
			strs.back().steal(INETParseString(&p, nullify));
			while(*p == ' ') p++;
		}
		if (*p) p++;
	}
	else
	{
		strs.push_back(cdstring::null_str);
		strs.back().steal(INETParseString(&p, nullify));
	}

	// Readjust pointer
	*txt = p;
}

// Parse IMAP string/NULL reply
char* CINETClient::INETParseString(char** txt, bool nullify)
{
	// Only if we have a stream
	if (!mStream)
		return NULL;

	char*	p = *txt;
	char*	msg_txt = NULL;

	// Remove leading white space
	while(*p == ' ') p++;

	// If its NIL return null pointer and update text ptr
	if ((*p == 'N') && (*(p+1) == 'I') && (*(p+2) == 'L') && (!*(p+3) || ::strchr(INETGetAtomSpecials(), *(p+3))))
	{
		*txt = p+3;
		return NULL;
	}

	// Is it a literal (ie {###} or ~{###} for literal8)
	*txt = p;
	if (*p == '~' && *(p+1) == '{')
	{
		p++;
		(*txt)++;
	}
	if (*p=='{')
	{
		try
		{
			// Match the bracket (fail if no match) update text ptr
			p = ::strmatchbra(txt);
			if (!p)
			{
				CLOG_LOGTHROW(CINETException, CINETException::err_BadParse);
				throw CINETException(CINETException::err_BadParse);
			}

			// Get length of text (RFC 9051 allows number64 in literals)
			unsigned long length = ::strtoull(p, NULL, 10);

			// Create new pointer for text (remember +1 for \0)
			msg_txt = new char[length+1];

			// Get data of specified size from TCP
			// NB Only read if length != 0 otherwise we get an exception
			if (mReplay)
			{
				// Replaying a stored answer (task C3): its next literal, of
				// the length the marker says
				const std::string* literal = NULL;
				if (!mReplay->NextLiteral(length, literal))
				{
					if (mReplay->AtEnd() && mReplay->HasError())
						mReplay->RethrowError();
					CLOG_LOGTHROW(CINETException, CINETException::err_BadParse);
					throw CINETException(CINETException::err_BadParse);
				}
				if (length)
					::memcpy(msg_txt, literal->data(), length);
			}
			else if (length)
				mStream->read(msg_txt, length);
			msg_txt[length] = 0;

			// Must replace NULLs if required
			if (nullify)
			{
				char* p2 = msg_txt;
				while(length--)
				{
					if (!*p2) *p2 = 1;
					p2++;
				}
			}

			// Write to log file
			if (mAllowLog)
				mLog.AddEntry(msg_txt);

			// Now get another line of text and carry on processing
			*txt = INETGetLine();

			// Write to log file
			if (mAllowLog)
				mLog.AddEntry(*txt);
		}
		catch (...)
		{
			CLOG_LOGCATCH(...);

			// Clean up and throw up
			delete[] msg_txt;
			CLOG_LOGRETHROW;
			throw;
		}
		return msg_txt;

	}
	else
	{
		// Duplicate atom/quoted string
		*txt = p;
		return ::strduptokenstr(txt, INETGetAtomSpecials());;
	}

}

// Parse IMAP string/NULL reply
void CINETClient::INETParseStringStream(char** txt)
{
	// Only if we have a stream
	if (!mStream)
		return;

	char* p= *txt;

	// Remove leading white space
	while(*p == ' ') p++;

	// If its NIL return null pointer and update text ptr
	if ((*p == 'N') && (*(p+1) == 'I') && (*(p+2) == 'L') && (!*(p+3) || ::strchr(INETGetAtomSpecials(), *(p+3))))
	{
		*txt = p+3;
		return;
	}

	// Is it a literal (ie {###} or ~{###} for literal8)
	*txt = p;
	if (*p == '~' && *(p+1) == '{')
	{
		p++;
		(*txt)++;
	}
	if (*p=='{')
	{
		// Match the bracket (fail if no match) update text ptr
		p = ::strmatchbra(txt);
		if (!p)
		{
			CLOG_LOGTHROW(CINETException, CINETException::err_BadParse);
			throw CINETException(CINETException::err_BadParse);
		}

		// Get length of text (RFC 9051 allows number64 in literals)
		unsigned long length = ::strtoull(p, NULL, 10);

		// Create network status item for % progress counter
		CNetworkAttachProgress progress;

		// Replaying a stored answer (task C3): its next literal, written where
		// the socket's data would go
		if (mReplay)
		{
			const std::string* literal = NULL;
			if (!mReplay->NextLiteral(length, literal))
			{
				if (mReplay->AtEnd() && mReplay->HasError())
					mReplay->RethrowError();
				CLOG_LOGTHROW(CINETException, CINETException::err_BadParse);
				throw CINETException(CINETException::err_BadParse);
			}
			if (mRcvStream)
				mRcvStream->WriteBlock(literal->data(), literal->size());
			else if (mRcvOStream)
			{
				if (mRcvOStream->IsNetworkType())
					mRcvOStream->Stream().write(literal->data(), literal->size());
				else
				{
					CStreamFilter filter(new crlf_filterbuf(mRcvOStream->GetEndlType()), mRcvOStream->GetStream());
					filter.write(literal->data(), literal->size());
				}
			}
		}

		// Get data of specified size from TCP
		// gettostream takes long* — narrow here (lossless on LP64)
		long stream_len = (long)length;
		if (mReplay)
			;
		else if (mRcvStream)
			mStream->gettostream(*mRcvStream, NULL, &stream_len, &progress);
		else if (mRcvOStream)
		{
			// May need to filter
			if (mRcvOStream->IsNetworkType())
				mStream->gettostream(mRcvOStream->Stream(), NULL, &stream_len, &progress);
			else
			{
				CStreamFilter filter(new crlf_filterbuf(mRcvOStream->GetEndlType()), mRcvOStream->GetStream());
				mStream->gettostream(filter, NULL, &stream_len, &progress);
			}
		}

		// Now get another line of text and carry on processing
		*txt = INETGetLine();

		// Write to log file
		if (mAllowLog)
			mLog.AddEntry(*txt);

	}
	else
	{
		// Get atom/quoted string
		p = ::strgettokenstr(txt, INETGetAtomSpecials());

		// Send data to stream
		if (p)
		{
			if (mRcvStream)
				mRcvStream->WriteBlock(p, ::strlen(p));
			else if (mRcvOStream)
				mRcvOStream->Stream().write(p, ::strlen(p));
		}
	}

}

// Get ATOM special characters for parsing
const char* CINETClient::INETGetAtomSpecials() const
{
	// This is the default from RFC3501 (IMAP)
	return "\t\n\r \"%()*\\{";
}
