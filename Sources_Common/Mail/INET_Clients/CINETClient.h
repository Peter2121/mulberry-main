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


// Header for INET client class

// This is an abstract base class that can be used with IMAP, IMSP & ACAP protocols

#ifndef __CINETCLIENT__MULBERRY__
#define __CINETCLIENT__MULBERRY__

#include <chrono>
#include "CLog.h"
#include "CNetworkException.h"
#include "CTCPStream.h"
#include "CStreamTypeFwd.h"

#include "cdstring.h"

#include <time.h>

#include <deque>
#include <exception>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

class CStoredAnswer;

extern const char* cSpace;

// Others

#define TAG_TEST(x)		(((x)==cTagOK) || \
						 ((x)==cTagNO) || \
						 ((x)==cTagBAD))
#define STAR_TEST(x)	(((x)==cStarBYE) || \
						 ((x)==cStarOK) || \
						 ((x)==cStarNO) || \
						 ((x)==cStarBAD))	
#define PLUS_TEST(x)	((x)==cPlusLabel)

// Classes
class CINETProtocol;
class CTCPException;

class CINETClient
{
public:
	// Capture and replay (ASYNC-HARMONIZATION-PLAN.md 10.9, task C3).  A
	// capture runs an existing client method whose answer is stored instead
	// of parsed (the method must do nothing after INETFinishSend): the end of
	// an IDLE first if one was active, then the command's answer, or the error
	// that stopped its sending.  The answers are queued, then replayed on the
	// main thread through the unchanged parser, in order; every command sent
	// on the main thread replays the queue first (the server's order).
	struct SCapturedAnswer
	{
		std::shared_ptr<CStoredAnswer>	mAnswer;		// null when the sending failed
		bool							mIdleEnd = false;
		std::exception_ptr				mSendError;		// the sending failed (nothing stored)
		const char*						mErrorID = NULL;	// the command's, for the alert
		const char*						mNoBadID = NULL;
		cdstring						mErrContext;
	};
	typedef std::vector<SCapturedAnswer> CCapturedAnswers;

	// Prepared answers (ASYNC-HARMONIZATION-PLAN.md 10.13, task C8): commands
	// sent ahead, off the main thread, before the main thread needs them (a
	// mailbox's opening: SELECT, its SEARCHes, MYRIGHTS), their answers
	// stored unread.  On the main thread, a command whose text (its tag
	// aside) equals the next prepared one takes that answer instead of the
	// network ("answered from storage"): nothing sent, the stored answer
	// processed as if read from the socket, so that everything the command's
	// code does after it runs unchanged.  Any other command sent first drops
	// them all (it goes to the network, as usual).
	struct SPreparedAnswer
	{
		std::string		mCommand;			// its text, without tag and CRLF
		SCapturedAnswer	mCaptured;			// its answer, ended by an OK
	};
	enum EPrepared
	{
		ePreparedAll,						// every command answered OK, stored
		ePreparedRefused,					// one answered NO or BAD: those before it stored, none after sent
		ePreparedFailed,					// an error (the connection out of step): those before it stored
		ePreparedLost						// the connection lost on a network failure (CLogonRetry::IsNetworkError):
											// those before it stored, its alert shown (or held: INETHoldAlerts)
	};

	enum EINETResponseCode
	{
		cTagOK,
		cTagNO,
		cTagBAD,
		cStarOK,
		cStarNO,
		cStarBAD,
		cStarPREAUTH,
		cStarBYE,
		cStarCAPABILITY,
		cPlusLabel,
		cNoResponse,
		cResponseError,
		cINETResponseCode_Last
	};

protected:
	class CINETClientResponse
	{
	public:
		int			code;								// Code
		cdstring	tag_msg;							// Tagged message (stripped of tag and code)
		cdstrvect	untag_msgs;							// Untagged message list (stripped of * only)

		CINETClientResponse();
		CINETClientResponse(const CINETClientResponse& copy);				// Copy constructor

		CINETClientResponse& operator=(const CINETClientResponse& copy);	// Assignment with same type
		~CINETClientResponse() {};

		bool	FindTagged(const char* tagged) const;			// Find some text in a tagged response
		const cdstring& GetTagged() const						// Get tagged response
			{ return tag_msg; }
		
		void	AddUntagged(const char* untagged);				// Added untagged response to list
		bool	CheckUntagged(const char* untagged,				// Check for some text in an untagged response
								bool token = false) const;
		

		const cdstring& GetUntagged(const char* key) const;		// Get untagged response matching key
		cdstring PopUntagged(const char* key);					// Get untagged response matching key and remove from list
		cdstring PopUntagged();									// get last untagged response added

		void	Clear();										// Clear messages
	};

public:
	class CINETException : public CNetworkException
	{
	public:
		enum { class_ID = 'inet' };

		enum EINETException
		{
			err_NoResponse = '*NO ',
			err_BadResponse = '*BAD',
			err_BadParse = '*PAR',
			err_NoSTARTTLS = '*TLS',
			err_INETUnknown = '*UKN',
			err_TryCreateRetry = '*TRY'
		};

		// Only allow construction from the error codes we know about
		CINETException(EINETException err_code) : CNetworkException(err_code)
			{ _class = class_ID; }
	};

	// The status shown for the commands sent meanwhile, in place of each
	// command's own ("Fetching..."): a sort's background load (task C5,
	// ASYNC-HARMONIZATION-PLAN.md 10.11).  Unlike StINETClientSilent, errors
	// keep their texts.  Set by the thread holding the connection's lock
	class StINETStatusText
	{
	public:
		StINETStatusText(CINETClient* client, const cdstring& text)
			: mClient(client), mWas(client->mStatusText)
			{ mClient->mStatusText = text; }
		~StINETStatusText()
			{ mClient->mStatusText = mWas; }
	private:
		CINETClient* mClient;
		cdstring mWas;
	};

protected:
	class StINETClientAction
	{
	public:
		StINETClientAction(CINETClient* client, const char* status_id, const char* err_id, const char* nobad_id, const cdstring& err_context = cdstring::null_str)
			{ mClient = client; client->INETStartAction(status_id, err_id, nobad_id, err_context); }
		~StINETClientAction()
			{ mClient->INETStopAction(); }
	private:
		CINETClient* mClient;
	};

	class StINETClientPause
	{
	public:
		StINETClientPause(CINETClient* client)
			{ mClient = client; mWasBusy = client->INETPauseAction(true); }
		~StINETClientPause()
			{ if (mWasBusy) mClient->INETPauseAction(false); }
	private:
		CINETClient* mClient;
		bool mWasBusy;
	};

	class StINETClientSilent
	{
	public:
		StINETClientSilent(CINETClient* client)
			{ mClient = client; mWasSilent = mClient->mSilentCommand; mClient->mSilentCommand = true; }
		~StINETClientSilent()
			{ mClient->mSilentCommand = mWasSilent; }
	private:
		CINETClient* mClient;
		bool mWasSilent;
	};

	friend class StINETClientAction;
	friend class StINETClientPause;
	friend class StINETClientSilent;

	// I N S T A N C E  V A R I A B L E S
	
	CINETProtocol*		mOwner;							// Protocol that owns this
	CINETAccount*		mPrivateAccount;				// Private account
	CTCPStream*			mStream;						// Comms stream
	cdstring			mServerAddr;					// Text of server address
	cdstring			mGreeting;						// Greeting string
	cdstring			mCapability;					// Capability string
	cdstring			mServerID;						// RFC 2971 server identification
	bool				mAsyncLiteral;					// Non-synchronising literals supported
	unsigned long		mAsyncLiteralLimit;				// 0 = unlimited (LITERAL+), 4096 = LITERAL-
	bool				mLoginAllowed;					// Has 'LOGIN' command
	bool				mAuthLoginAllowed;				// Has 'AUTH=LOGIN' command
	bool				mAuthPlainAllowed;				// Has 'AUTH=PLAIN' command
	bool				mAuthAnonAllowed;				// Has 'AUTH=ANONYMOUS' command
	bool				mAuthXOAuth2Allowed;			// Has 'AUTH=XOAUTH2' (OAuth2, task 4.1)
	bool				mAuthOAuthBearerAllowed;		// Has 'AUTH=OAUTHBEARER' (OAuth2, task 4.2)
	// OAuth2 logon (tasks 4.1, 4.1b): the token obtained before connecting,
	// what the last exchange gave
	enum EOAuth2Outcome
	{
		eOAuth2None,
		eOAuth2Refused,					// the token refused (forgotten)
		eOAuth2NotConnected				// Microsoft's "authenticated but not connected"
	};
	std::string			mOAuth2Token;
	std::string			mOAuth2Provider;
	std::string			mOAuth2User;
	std::vector<std::string>	mOAuth2Sasl;			// The provider's mechanisms, in order of preference
	unsigned long		mOAuth2Attempt;					// 0: in memory or refreshed, 1: refreshed, 2: signed in
	EOAuth2Outcome		mOAuth2Outcome;
	bool				mOAuth2RefusalFinal;			// A refusal ends the logon: it is shown
	bool				mOAuth2LastTry;					// A "not connected" ends the logon: it is shown
	cdstring			mOAuth2NotConnectedText;		// The server's words for "not connected"
	bool				mAuthInitialClientData;			// Allows initial client data with AUTH
	bool				mLogonCancelled = false;		// The last logon ended by the user
	bool				mLogonNoNetwork = false;		// The last logon ended by an OAuth2 token request without network
	bool				mHoldAlerts = false;			// Alerts held, not shown (INETHoldAlerts)
	std::function<void()>	mHeldAlert;					// The last alert held
	bool				mAuthBase64;					// Do Base64 encoding of AUTH data
	bool				mSTARTTLSAllowed;				// Has STARTTLS capability
	char*				mLineData;						// Receive line buffer
	char*				mLongLine;						// Receive long line buffer
	char				mTag[16];						// Tag
	unsigned long		mTagCount;						// Tag counter
	bool				mUseTag;						// Use tags
	bool				mDoesTaggedResponses;			// Protocol does tagged responses
	CINETClientResponse	mLastResponse;					// Last response code received
	LStream*			mRcvStream;						// Stream to receive data
	costream*			mRcvOStream;					// Stream to copy data
	bool				mSilentCommand;					// Do not display status
	cdstring			mStatusText;					// Shown in place of the commands' status (StINETStatusText)
	// The command being timed (task C0 of ASYNC-HARMONIZATION-PLAN.md,
	// MULBERRY_TIMING_LOG): its status label, never its arguments
	std::string			mTimingWhat;					// empty: none timed
	bool				mTimingWantVerb = false;		// no status label: the command's first word (never more)
	std::chrono::steady_clock::time_point	mTimingStart;
	void				TimingStart(const char* status_id);
	void				TimingStop(const char* outcome);
	bool				mSilentError;					// Do not explicitly handle error
	bool				mAuthenticated;					// Session has been authenticated
	bool				mAllowLog;						// Allow logging
	CLog				mLog;							// Logging control
	CLog::ELogType		mLogType;						// Type of log
	unsigned long		mItemCtr;						// Count different types of items being read in
	unsigned long		mItemTotal;						// Total number of items to be read in
	time_t				mStatusUpdateTime;				// Time since last status update
	unsigned long		mStatusQueue;					// Pending status items
	unsigned long		mBusyCursorStarts;				// Busy cursor starts (main thread only) awaiting their stop
	const char*			mStatusID;						// Status string
	const char*			mErrorID;						// Error string for general errors
	const char*			mNoBadID;						// Error string for NO's and BAD's
	cdstring			mErrContext;					// Object specific error context

	// Capture and replay (task C3): the capture's target (capture mode), the
	// answer being replayed (replays nest), the queue (I/O thread adds, main
	// thread takes)
	CCapturedAnswers*	mCaptureTarget = NULL;
	CStoredAnswer*		mReplay = NULL;
	// A copy of the client (the implicit copy of the CloneConnection
	// functions) starts with its own empty queue and lock, never shared
	struct SPendingAnswers
	{
		mutable std::mutex			mLock;
		std::deque<SCapturedAnswer>	mQueue;

		SPendingAnswers() {}
		SPendingAnswers(const SPendingAnswers&) {}
		SPendingAnswers& operator=(const SPendingAnswers&) { return *this; }
	};
	SPendingAnswers		mPending;
	void				INETCaptureAnswer(const char* tag, bool idle_end);	// stores the answer arriving
	std::exception_ptr	INETReplayAnswer(SCapturedAnswer& answer);

	// Prepared answers (task C8): the queue (another thread fills it before
	// the connection is handed to the main thread, which takes them), and a
	// main-thread command being collected, not sent yet, until its end shows
	// whether it is the next prepared one (its text so far, tag included)
	struct SPreparedAnswers
	{
		mutable std::mutex			mLock;
		std::deque<SPreparedAnswer>	mQueue;

		SPreparedAnswers() {}
		SPreparedAnswers(const SPreparedAnswers&) {}
		SPreparedAnswers& operator=(const SPreparedAnswers&) { return *this; }
	};
	SPreparedAnswers	mPrepared;
	bool				mCheckPrepared = false;
	std::string			mCheckText;
	bool				mCollectText = false;			// INETCollectText: pieces collected only
	bool				mCollectLiteral = false;		// one of them needed a literal
	void				WriteCommandText(const char* data, std::size_t length);	// to the stream, or collected
	void				INETSendCollected(const char* why);	// the text collected sent, the prepared answers dropped
	void				TimingPreparedDropped(const char* why) const;	// the drop's timing line
	bool				INETAnswerPrepared();			// true: answered from storage; false: the text sent

	enum
	{
		eQueueNoFlags = 0,
		eQueueProcess = 1 << 0,
		eQueueLiteral = 1 << 1,
		eQueueManualLiteral = 1 << 2,
		eQueueBuffer = 1 << 3
	};
		
	// C O N S T R U C T I O N / D E S T R U C T I O N  M E T H O D S

public:
			CINETClient();
			CINETClient(CINETProtocol* owner);
			CINETClient(const CINETClient& copy, CINETProtocol* owner);
	virtual	~CINETClient();

	virtual CINETClient*	CloneConnection();				// Create duplicate, empty connection

	CINETAccount*	GetPrivateAccount() const
	{
		return mPrivateAccount;
	}
	void SetPrivateAccount(CINETAccount* acct);
	CINETAccount*	GetAccount() const;

	const cdstring& GetCertText() const;

	// Capture and replay (task C3, see SCapturedAnswer above).  The caller
	// holds the protocol's lock; never throws (errors are stored)
	void			INETCapture(CCapturedAnswers& answers, const std::function<void()>& command);
	bool			INETIsCapturing() const
		{ return mCaptureTarget != NULL; }
	void			INETQueueAnswers(CCapturedAnswers& answers);
	bool			INETHasPendingAnswers() const;
	void			INETDropPendingAnswers();			// the session ends (closed, reconnected), or the answers are unwanted
	// Main thread: the queued answers replayed in order; the first failure
	// returned (already handled as a command's failure is: alert, recovery)
	std::exception_ptr	INETReplayPending();

	// Prepared answers (task C8, see SPreparedAnswer above).  Off the main
	// thread, the caller holding the protocol's lock: each command sent, its
	// answer stored if it ended OK; stops at the first that did not (stored:
	// how many are); never throws.  A network failure: its alert (err_id,
	// nobad_id: the command's, as when sent on the main thread) shown, or
	// held.  Then any thread
	EPrepared		INETPrepareCommands(const std::vector<std::string>& commands, const char* status_id,
										const char* err_id, const char* nobad_id, std::size_t& stored);
	bool			INETHasPreparedAnswers() const;
	void			INETDropPreparedAnswers();		// the session ends, or the connection goes to another use

	// Off the main thread, for a command to prepare: the text a command's
	// code sends between its start and its end (pieces), collected, nothing
	// sent nor logged (the same code builds it as when the command is sent,
	// so both texts match); false: it needs a literal (not preparable), or
	// failed
	bool			INETCollectText(const std::function<void()>& pieces, std::string& text);

	// The first prepared answer (a SELECT's): its message count (* n EXISTS)
	// and whether its tagged line says READ-ONLY; false: none prepared
	bool			INETPreparedSelectInfo(unsigned long& exists, bool& read_only) const;

	// The next prepared command's text (its tag aside); empty: none waiting
	std::string		INETNextPreparedCommand() const;

private:
			void	InitINETClient();

	// O T H E R  M E T H O D S
protected:
	virtual void	SendString(const char* str, int flags);					// Add string for output processing
	virtual int		ProcessString(cdstring& str);				// Process for output (maybe quote or literalise)
	virtual int		GetManualLiteralLength();				// Get length of manually processed literal
	virtual void	SendManualLiteral();					// Send manual literal

	virtual void	InitItemCtr(unsigned long total = 0);		// Initialise item counter
	virtual void	BumpItemCtr(const char* rsrcid);			// Bump the item counter
	virtual void	DisplayItemCtr(const char* rsrcid) const;	// Display the item counter

public:
	// S T A R T  &  S T O P
	virtual void	Open();									// Start TCP (specify server)
	virtual void	Reset();								// Reset acount info
	virtual void	Close();								// Release TCP
	virtual void	Abort();								// Program initiated abort
			bool	LogonWasCancelled() const				// The last logon ended by the user (a dialog cancelled)
				{ return mLogonCancelled; }
			bool	LogonFailedWithoutNetwork() const		// The last logon ended by an OAuth2 token request
				{ return mLogonNoNetwork; }					// without network (its exception does not say it)

	// Alerts held (a connection logged on off the main thread, tasks C1, C8):
	// an error alert is not shown, the last one is kept instead, to be shown
	// later on the main thread (INETTakeHeldAlert) or dropped.  The
	// connection idle (not used by two threads)
			void	INETHoldAlerts(bool hold);
			std::function<void()>	INETTakeHeldAlert();	// Empty: none held
	virtual void	Forceoff();								// Forced close
			void	GetServerAddress(cdstring& name, tcp_port& port);	// Server and port to connect to

protected:
	virtual void	LookupServer();							// Lookup server on net

public:
	// L O G I N  &  L O G O U T
	virtual void	Logon();								// Logon to server

protected:
			void	LogonOnce();							// One connection and logon
			bool	PauseBeforeReconnect(unsigned long seconds);	// False: cancelled
			void	ForgetOAuth2Token();
			void	OAuth2LogonFailure(const cdstring& message, bool silent);

protected:
	virtual tcp_port GetDefaultPort();							// Get default port;
	virtual const char*	GetAuthCommand() const;					// Get name of command for SASL
	virtual const char*	GetStartTLSCommand() const;				// Get name of command for TLS
	virtual bool	DoTLSClientCertificate();					// Setup TLS certificate
	virtual void	DoStartTLS();								// Start TLS
	virtual bool	DoAuthentication();							// Do authentication
	virtual void	DoAnonymousAuthentication();				// Do authentication
	virtual void	DoPlainAuthentication();					// Do authentication
	virtual void	DoExternalAuthentication();					// Do authentication
	virtual void	DoPluginAuthentication();					// Do authentication
			void	DoOAuth2Authentication();					// OAuth2 (OAUTH2-PLAN.md, stage 4)

	// OAuth2: the protocols that send it say so (task 4.1: IMAP); the others
	// fail cleanly until their task
	virtual bool	OAuth2Supported() const
		{ return false; }
	// SASL data sent as protocol strings (ManageSieve, RFC 5804) rather than
	// bare base64 lines (IMAP, POP3)
	virtual bool	SaslDataAsStrings() const
		{ return false; }
			bool	SendOAuth2(const char* mechanism, const std::string& payload, cdstring& refusal,
							bool& token_refused);
			void	SendSecret(const std::string& secret);
			void	OAuth2Failure(const cdstring& message, bool silent = false);

	// A password, or data made from it, sent as INETSendString() does: the
	// log gets its length only, whatever the authentication log setting
			void	INETSendSecret(const char* secret, int flags = eQueueNoFlags, bool handle_throw = true);

public:
	virtual void	Logoff();									// Logoff from server

	virtual const cdstring& GetGreeting()
		{ return mGreeting; }

	virtual const cdstring& GetCapability()
		{ return mCapability; }

	virtual const cdstring& GetServerID()
		{ return mServerID; }

	// P R O T O C O L
	virtual void	_Tickle(bool force_tickle);				// Do tickle
protected:
			bool	_TickleExpired() const;					// Idle for longer than any tickle allows
			void	_TickleAbort();							// Force abort and recovery of connection
	virtual bool	_ProcessGreeting();						// Process greeting response
	virtual void	_Capability(bool after_tls = false);	// Determine version
	virtual void	_InitCapability() {}					// Initialise capability flags to empty set
	virtual void	_ProcessCapability() {}					// Handle capability response
	virtual void	_NoCapability() {}						// Handle failed capability response
			bool	_TryParseResponseCapability(const cdstring& text);	// Parse [CAPABILITY ...] from response code
	virtual void	_Authenticate();						// Authenticate with server
	virtual void	_PostAuthenticate() {}					// Set up session after authentication

	virtual void	_PreProcess() {}						// About to start processing input
	virtual void	_PostProcess() {}						// Finished processing input

	virtual void	_ParseResponse(char** txt,
							CINETClientResponse* response) {}	// Parse text sent by server

	// S T A T U S
	virtual void	INETStartAction(const char* status_id,			// Starting an INET call
									const char* err_id,
									const char* nobad_id,
									const cdstring& err_context);
	virtual bool	INETPauseAction(bool pause);					// Pause UI busy
	virtual void	INETStopAction();								// Stopping an INET call

	// S E N D  D A T A
	virtual void	ExitIdleIfActive() {}							// Exit IDLE if active (override in CIMAPClient)
	virtual void	INETNextTag();									// Update tag
	virtual void	INETStartSend(const char* status_id, const char* err_id, const char* nobad_id,
									const cdstring& err_context = cdstring::null_str, bool handle_throw = true);
	virtual void	INETSendString(const char* str, int flags = eQueueNoFlags, bool handle_throw = true);
	virtual void	INETFinishSend(bool handle_throw = true);

	// R E C E I V E  D A T A
	virtual char*	INETGetLine();									// Get a line of data - possibly long
	virtual void	INETProcess();									// Process IMAP request

	// H A N D L E  R E S P O N S E
	virtual bool	INETCompareResponse(EINETResponseCode compare);		// Compare responses
	virtual bool	INETCheckLastResponse(EINETResponseCode compare);	// Check last response

	virtual void 	INETParseResponse(char** txt,
							CINETClientResponse* response);		// Parse text sent by server
	virtual void	INETParseTagged(char** txt,
							CINETClientResponse* response);		// Parse tagged response

	// H A N D L E  E R R O R S
	virtual void	INETHandleError(std::exception& ex,
							const char* err_id,
							const char* nobad_id);					// Handle an error condition

	virtual void	INETDisplayError(std::exception& ex,
							const char* err_id,
							const char* nobad_id);					// Handle an error condition
	virtual void	INETDisplayError(CINETException& ex,
							const char* err_id,
							const char* nobad_id);					// Handle an error condition
	virtual void	INETDisplayError(CTCPException& ex,
							const char* err_id,
							const char* nobad_id);					// Handle an error condition
	virtual void	INETDisplayError(ExceptionCode err,
							const char* err_id,
							const char* nobad_id);					// Handle an error condition
			void	INETShowAlert(std::function<void()> alert);	// Shown now, or held (INETHoldAlerts)

	virtual void	INETTryRecoverError(CNetworkException& ex,	// Try to recover from the error
							const char* err_id,
							const char* nobad_id);
	virtual void	INETRecoverReconnect();						// Force reconnect
	virtual void	INETRecoverDisconnect();					// Force disconnect
	virtual bool	INETRecoverWait();							// Wait to reconnect
			bool	INETIsConnectionLost(CNetworkException& ex) const;	// Error that recovery reconnects from
	virtual void	INETGetErrorContext(cdstring& error) const;		// Get error context string
	virtual const char*	INETGetErrorDescriptor() const;				// Descriptor for object error context

	// P A R S I N G  S T R I N G S
	virtual void	INETParseMultiString(char** txt,					// Parse INET multi-valued string reply
											cdstrvect& strs,
											bool nullify = false);
	virtual char*	INETParseString(char** txt, bool nullify = false);	// Parse INET string reply
	virtual void	INETParseStringStream(char** txt);					// Parse INET string reply to a stream

	virtual const char* INETGetAtomSpecials() const;					// Get ATOM special characters for parsing
};

#endif
