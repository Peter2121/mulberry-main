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


// Header for IMAP client class

#ifndef __CIMAPCLIENT__MULBERRY__
#define __CIMAPCLIENT__MULBERRY__

#include "CMboxClient.h"
#include "CIMAPCommon.h"
#include "CIMAPUrl.h"

class CSequence;

// consts
// Others
enum EIMAPVersion
{
	eIMAP2bis = 1,
	eIMAP4,
	eIMAP4rev1,
	eIMAP4rev2
};

const char cType_IMAP2bis[] = "IMAP2bis";
const char cType_IMAP4[] = "IMAP4";
const char cType_IMAP4rev1[] = "IMAP4rev1";
const char cType_IMAP4rev2[] = "IMAP4rev2";

enum
{
	err_FetchNoMemory = '*FET'
};

class CMbox;
class CMboxList;
class CMessage;
class CAttachment;
class CEnvelope;
class CAddress;
class CAddressList;

class LStream;

class CIMAPClient: public CMboxClient
{

	// I N S T A N C E  V A R I A B L E S

private:
	EIMAPVersion	mVersion;						// Version of server
	bool			mFindingHier;					// Finding hierarchy delimiter
	bool			mFindingSubs;					// Finding subscribed mailboxes
	CMboxList*		mCurrentWD;						// Current WD for LIST/LSUB
	unsigned long	mMboxNew;						// Counter to indicate new messages in mbox
	bool			mInPostProcess;					// Flag to indicate post-processing already happening
	bool			mMboxUpdate;					// Flag to indicate update of mbox
	bool			mMboxReset;						// Flag to indicate reset of mbox messages
	bool			mMboxReload;					// Flag to indicate mbox needs to be reread
	bool			mDummyFiles;					// Indicates that file attachments will not be processed
	CMessage*		mProcessMessage;				// Message being appended
	bool			mHasNamespace;					// Supports NAMESPACE extension
	bool			mHasUIDPlus;					// Supports UIDPLUS/LITERAL+ extension
	bool			mHasUnselect;					// Supports UNSELECT
	bool			mHasIdle;						// Supports IDLE (RFC 2177)
	bool			mHasBinary;						// Supports BINARY (RFC 3516)
	bool			mHasSort;						// Supports SORT
	bool			mHasSortDisplay;				// Supports SORT=DISPLAY (RFC 5957)
	bool			mHasESort;						// Supports ESORT (RFC 5267)
	bool			mHasContextSearch;				// Supports CONTEXT=SEARCH (RFC 5267)
	bool			mHasContextSort;				// Supports CONTEXT=SORT (RFC 5267) — detected, not used
	bool			mHasWithin;						// Supports WITHIN (RFC 5032)
	bool			mHasThreadSubject;				// Supports THREAD=ORDEREDSUBJECT
	bool			mHasThreadReferences;			// Supports THREAD=REFERENCES
	bool			mHasID;							// Supports ID extension (RFC 2971)
	bool			mHasMove;						// Supports MOVE extension (RFC 6851)
	bool			mHasESearch;					// Supports ESEARCH extension (RFC 4731)
	bool			mHasFuzzySearch;				// Supports SEARCH=FUZZY (RFC 6203)
	bool			mHasListExtended;				// Supports LIST-EXTENDED (RFC 5258)
	bool			mHasListStatus;					// Supports LIST-STATUS (RFC 5819)
	bool			mHasStatusSize;					// Supports STATUS=SIZE (RFC 8438)
	bool			mHasSaveDate;					// Supports SAVEDATE (RFC 8514)
	bool			mHasSearchRes;					// Supports SEARCHRES (RFC 5182)
	bool			mHasMultiAppend;				// Supports MULTIAPPEND (RFC 3502)
	bool			mHasSpecialUse;					// Supports SPECIAL-USE (RFC 6154)
	bool			mHasReplace;					// Supports REPLACE (RFC 8508)
	bool			mHasCompress;					// Supports COMPRESS=DEFLATE (RFC 4978)
	bool			mHasEnable;						// Supports ENABLE (RFC 5161)
	bool			mHasCondstore;					// Supports CONDSTORE (RFC 7162)
	bool			mHasQResync;					// Supports QRESYNC (RFC 7162)
	bool			mHasIMAP4rev2;					// Server advertises IMAP4REV2
	bool			mHasAppendLimit;				// Supports APPENDLIMIT (RFC 7889)
	bool			mAppendLimitPerMailbox;			// Bare APPENDLIMIT: limits asked with STATUS
	bool			mHasLanguage;					// Supports LANGUAGE (RFC 5255)
	bool			mHasI18NLevel1;					// Supports I18NLEVEL=1 (RFC 5255)
	bool			mHasI18NLevel2;					// Supports I18NLEVEL=2 (RFC 5255)
	bool			mHasUTF8Accept;					// Supports UTF8=ACCEPT (RFC 9755)
	bool			mHasUTF8Only;					// Supports UTF8=ONLY (RFC 9755)
	bool			mUTF8Accepted;					// UTF8=ACCEPT successfully ENABLED this session
	bool			mHasObjectId;					// Supports OBJECTID (RFC 8474)
	bool			mHasNotify;						// Supports NOTIFY (RFC 5465)
	bool			mNotifyActive;					// NOTIFY SET successfully sent this session
	bool			mHasUrlAuth;					// Supports URLAUTH (RFC 4467)
	bool			mHasUrlAuthBinary;				// Supports URLAUTH=BINARY (RFC 5524)
	bool			mHasUrlPartial;					// Supports URL-PARTIAL (RFC 5550)
	bool			mHasCatenate;					// Supports CATENATE (RFC 4469)
	cdstring		mActiveLanguage;				// Active language tag
	cdstring		mActiveComparator;				// Active comparator
	bool			mSearchSaved;					// SEARCH RETURN (SAVE) issued this session
	bool			mSortDollarBroken;				// $ in SORT search-key returned empty (server doesn't support it)
	ulvector		mSavedSearchResults;			// UIDs from last SAVE search
	unsigned long	mSearchCount;					// ESEARCH COUNT result
	unsigned long	mSearchMin;						// ESEARCH MIN result
	unsigned long	mSearchMax;						// ESEARCH MAX result
	bool			mListStatusDone;				// LIST-STATUS data obtained this cycle

	// MULTIAPPEND state (RFC 3502)
	bool			mMultiAppending;				// Currently in MULTIAPPEND command
	unsigned long	mMultiAppendCount;				// Messages sent in current MULTIAPPEND
	ulvector		mMultiAppendUIDs;				// UIDs from APPENDUID response
	CMbox*			mMultiAppendMbox;				// Target mailbox for MULTIAPPEND

	// IDLE state (RFC 2177)
	enum EIdleState {
		eIdleOff,
		eIdleRequested,
		eIdleActive,
		eIdleEnding
	};
	EIdleState		mIdleState;
	time_t			mIdleStartTime;
	char			mIdleTag[16];

	// CONTEXT=SEARCH state (RFC 5267) — one context per connection;
	// previous is cancelled before creating new (matches one-view-at-a-time UI)
	cdstring		mContextTag;					// Tag of active UPDATE context (empty = none)

	threadvector*	mThreadResults;					// Place to store thread results

	// URLAUTH state (RFC 4467, RFC 5524)
	cdstrvect		mUrlMechanisms;					// Available URLAUTH mechanisms from URLMECH response
	cdstrvect*		mGenUrlAuthResults;				// Place to store GENURLAUTH response URLs
	SUrlFetchResults*	mUrlFetchResults;			// Place to store URLFETCH response data

	// C O N S T R U C T I O N / D E S T R U C T I O N  M E T H O D S

public:
			CIMAPClient(CMboxProtocol* owner);
			CIMAPClient(const CIMAPClient& copy, CMboxProtocol* owner);
	virtual	~CIMAPClient();

private:
			void	InitIMAPClient();

public:
	virtual CINETClient*	CloneConnection();		// Create duplicate, empty connection
			bool	GetUTF8Accepted() const { return mUTF8Accepted; }

protected:
	virtual tcp_port GetDefaultPort();						// Get default port;
	virtual bool	OAuth2Supported() const					// SASL XOAUTH2 (OAUTH2-PLAN.md, task 4.1)
		{ return true; }

	// P R O T O C O L
	virtual void	_InitCapability();					// Initialise capability flags to empty set
	virtual void	_ProcessCapability();				// Handle capability response
	virtual void	_PostAuthenticate();				// Set up session extensions after authentication
	virtual void	_NoCapability();					// Handle failed capability response
			void	SetRev2FoldedInCapabilities();		// Set folded-in capability flags for rev2

	virtual void	_PreProcess();						// About to start processing input
	virtual void	_PostProcess();						// Finished processing input

	virtual void	_ParseResponse(char** txt,
							CINETClientResponse* response);		// Parse text sent by server

	// M B O X
	virtual void	_CreateMbox(CMbox* mbox);			// Do create
	virtual void	_TouchMbox(CMbox* mbox)	{}			// Do touch - not done by IMAP
	virtual bool	_TestMbox(CMbox* mbox);				// Do test of mailbox existence
	virtual void	_RebuildMbox(CMbox* mbox);			// Rebuild cache
	virtual void	_OpenMbox(CMbox* mbox);				// Do open mailbox
	virtual void	_CloseMbox(CMbox* mbox);			// Do close mailbox

	virtual void	_SelectMbox(CMbox* mbox,
								bool examine = false);	// Do Selection
	virtual EPrepared	PrepareOpening(const CMboxProtocol::SOpeningData& data);	// task C8
	virtual EPrepared	PrepareList(const CMboxProtocol::SListPlan& plan, std::size_t& stored);	// async plan 9.7, step 5
	virtual void	_Deselect(CMbox* mbox);				// Unselect

	virtual void	_CheckMbox(CMbox* mbox,				// Do check
								bool fast = false);
	virtual void	_BatchStatusCheck();				// Batch STATUS via LIST-STATUS (RFC 5819)
			cdstring	BuildStatusAttributes() const;	// Build STATUS attribute list for STATUS/LIST-STATUS

	// IDLE (RFC 2177)
	virtual void	_Tickle(bool force_tickle);			// Override: IDLE-aware tickle
			void	_StartIdle();
			void	_EndIdle();
			void	_CheckIdleResponses();
			bool	IsIdleActive() const { return mIdleState == eIdleActive; }
			bool	ShouldStartIdle();
			bool	ShouldReIdle() const;
	virtual void	ExitIdleIfActive();
	virtual void	_MailboxSize(CMbox* mbox) {}		// Get mailbox size;
	virtual bool	_DoesMailboxSize() const			// Does server handle mailbox size?
		{ return mHasStatusSize; }
	virtual bool	_ExpungeMbox(bool closing);			// Do expunge mailbox
	virtual void	_DeleteMbox(CMbox* mbox);			// Do delete mailbox
	virtual void	_RenameMbox(CMbox* mbox_old,
									const char* mbox_new);	// Do rename mbox

	virtual void	_SubscribeMbox(CMbox* mbox);		// Do subscribe mbox
	virtual void	_UnsubscribeMbox(CMbox* mbox);		// Do unsubscribe mbox
	virtual void	_Namespace(CMboxProtocol::SNamespace* names);	// Get namespace
			void	_SendID();					// Send RFC 2971 ID command
			void	_Enable();					// Send RFC 5161 ENABLE command
			void	_Compress();				// Send RFC 4978 COMPRESS command
			void	_Language();				// Send RFC 5255 LANGUAGE command
			void	_Comparator();				// Send RFC 5255 COMPARATOR command
			void	_Notify();					// Send RFC 5465 NOTIFY command
			void	EncodeMailboxName(cdstring& name);
	virtual int		ProcessString(cdstring& str);
	virtual void	_FindAllSubsMbox(CMboxList* mboxes);		// Do find subscribed mboxes
	virtual void	_FindAllMbox(CMboxList* mboxes);			// Do find all mboxes
			void	_FindSpecialUseMbox(CMboxList* mboxes);	// Find special-use mailboxes only (RFC 6154)
	virtual void	_StartAppend(CMbox* mbox);			// Starting multiple append
	virtual void	_StopAppend(CMbox* mbox);			// Stopping multiple append
	virtual bool	_IsAppending() const { return mMultiAppending; }
	virtual void	_AppendMbox(CMbox* mbox,
									CMessage* theMsg,
									unsigned long& new_uid,
									bool dummy_files = false);	// Do append message to mbox
			void	BuildAppendFlags(CMessage* theMsg, cdstring& flags);
			void	BuildAppendDate(CMessage* theMsg, cdstring& internaldate);
			void	CheckAppendLimit(CMbox* mbox);
			void	SendAppendMessage(CMessage* theMsg, const cdstring& flags, const cdstring& internaldate);

	virtual void	_ReplaceMessage(unsigned long old_uid,
									CMbox* mbox,
									CMessage* theMsg,
									unsigned long& new_uid,
									bool dummy_files = false);	// Atomic message replacement (RFC 8508)

	virtual void	_SearchMbox(const CSearchItem* spec,	// Search messages on the server
								ulvector* results,
								bool uids,
								bool save = false);
	virtual void	_SearchMboxContext(const CSearchItem* spec,	// Search with CONTEXT=SEARCH (RFC 5267)
								ulvector* results,
								bool uids,
								bool save,
								bool context_update);
	virtual void	_CancelUpdate(const cdstring& tag);			// Cancel UPDATE context (RFC 5267)
	virtual bool	_HasContextUpdate() const					// Has active UPDATE context? (RFC 5267)
		{ return !mContextTag.empty(); }
	virtual void	_ClearContextTag()							// Clear context state without sending command
		{ mContextTag.clear(); }
			void	_CancelAllUpdates();						// Cancel all active UPDATE contexts

			unsigned long GetSearchCount() const { return mSearchCount; }
			unsigned long GetSearchMin() const { return mSearchMin; }
			unsigned long GetSearchMax() const { return mSearchMax; }

			void	AddSearchItem(const CSearchItem* spec,	// Add search item to command line
									bool force_charset = false);
			void	AddSearchAddress(const CSearchItem* spec,
										const char* spec_type);	// Add search item referring to an address

	virtual void	_SetUIDValidity(unsigned long uidv) {}	// Set the UIDValidity - not done in IMAP
	virtual void	_SetUIDNext(unsigned long uidn) {}		// Set the UIDNext - not done in IMAP
	virtual void	_SetLastSync(time_t sync) {}				// Set the time of the last sync operation - not done in IMAP

	// M E S S A G E S
	virtual unsigned long _GetMessageLocalUID(unsigned long uid)
		{ return 0; }

	virtual void	_FetchItems(const ulvector& nums,					// Do fetch envelopes
										bool uids,
										CMboxProtocol::EFetchItems items,
										bool use_saved = false);
	virtual void	_ReadHeaders(const ulvector& nums,				// Get header list from messages
									bool uids,
									const cdstring& hdrs);
	virtual void	_ReadHeader(CMessage* msg);					// Get message header
	virtual void	_ReadAttachment(unsigned long msg_num,
									CAttachment* attach,
									LStream* aStream,
									bool peek = false,
									unsigned long count = 0,
									unsigned long start = 1);	// Get attachment data into stream
	virtual void	_ReadAttachment(unsigned long msg_num,
									const char* attach_spec,
									LStream* aStream,
									bool peek = false,
									unsigned long count = 0,
									unsigned long start = 1);	// Get attachment data into stream
	virtual void	_CopyAttachment(unsigned long msg_num,
									CAttachment* attach,
									costream* aStream,
									bool peek = false,
									unsigned long count = 0,
									unsigned long start = 1);	// Copy raw attachment data into stream

	virtual void	_RemapUID(unsigned long local_uid,
							unsigned long new_uid) {}			// Set the UID
	virtual void	_MapLocalUIDs(const ulvector& uids,			// Map local to remote UIDs
								ulvector* missing,
								ulmap* local_map) {}

	virtual void	_SetFlag(const ulvector& nums,
									bool uids,
									NMessage::EFlags flags,
									bool set,
									bool use_saved = false);	// Change flag

	virtual void	_CopyMessage(const ulvector& nums,
									bool uids,
									CMbox* mbox_to,
									ulmap& copy_uids,
									bool use_saved = false);	// Do copy sequence to mailbox
	virtual void	_CopyMessage(unsigned long msg_num,
									bool uids,
									costream* aStream,
									unsigned long count = 0,
									unsigned long start = 1);	// Do copy message to stream
	virtual void	_MoveMessage(const ulvector& nums,
									bool uids,
									CMbox* mbox_to,
									bool use_saved = false);	// Do move sequence to mailbox
	bool			HandleTryCreate(CMbox* mbox_to);				// Handle [TRYCREATE] response
	bool			HandleSelectCreate(CMbox* mbox);				// Offer to create on SELECT NO
	virtual void	INETHandleError(std::exception& ex,
									const char* err_id,
									const char* nobad_id);		// Skip error display for TRYCREATE

	virtual bool	_DoesCopy() const							// Does server handle copy?
		{ return true; }
	bool			_HasMove() const							// Does server support MOVE?
		{ return mHasMove; }
	virtual bool	_HasBinary() const							// Does server support BINARY?
		{ return mHasBinary; }
	virtual bool	_HasReplace() const							// Does server support REPLACE?
		{ return mHasReplace; }
	virtual bool	_HasSaveDate() const						// Does server support SAVEDATE?
		{ return mHasSaveDate; }
	virtual bool	_HasObjectId() const						// Does server support OBJECTID?
		{ return mHasObjectId; }
	virtual bool	_HasCondstore() const						// Does server support CONDSTORE?
		{ return mHasCondstore; }
	virtual bool	_HasQResync() const							// Does server support QRESYNC?
		{ return mHasQResync; }
	virtual bool	_CanUseSavedSearch(const ulvector& expected) const
		{ return mSearchSaved && !mSortDollarBroken && MatchesSavedSearch(expected); }
	virtual void	_SetSortDollarBroken()
		{ mSortDollarBroken = true; }
	virtual void	_FetchChangedFlags(uint64_t modseq);		// Fetch flags changed since modseq
	virtual void	_ExpungeMessage(const ulvector& nums, bool uids,
									bool use_saved = false);	// Expunge uids
			bool	MatchesSavedSearch(const ulvector& nums) const;
	virtual bool	_DoesExpungeMessage() const					// Does server handle copy?
		{ return mHasUIDPlus; }

	// S O R T / T H R E A D
	virtual bool	_DoesSort(ESortMessageBy sortby) const;			// Does server-side sorting
	virtual void    _Sort(ESortMessageBy sortby,					// Do server-side sort
							EShowMessageBy show_by,
							const CSearchItem* search,
							ulvector* results,
							bool uids);
	
	virtual bool	_DoesThreading(EThreadMessageBy threadby) const;	// Does server-side threading
	virtual void    _Thread(EThreadMessageBy threadby,				// Do server-side thread
							const CSearchItem* search,
							threadvector* results,
							bool uids);

	// A C L S
	virtual void	_SetACL(CMbox* mbox, CACL* acl);			// Set acl on server
	virtual void	_DeleteACL(CMbox* mbox, CACL* acl);			// Delete acl on server
	virtual void	_GetACL(CMbox* mbox);						// Get all acls for mailbox from server
	virtual void	_ListRights(CMbox* mbox, CACL* acl);		// Get allowed rights for user
	virtual void	_MyRights(CMbox* mbox);						// Get current user's rights to mailbox

	// Q U O T A S
	virtual void	_SetQuota(CQuotaRoot* root);				// Set quota root values on server
	virtual void	_GetQuota(CQuotaRoot* root);				// Get quota root values from server
	virtual void	_GetQuotaRoot(CMbox* mbox);					// Get quota roots for a mailbox

protected:
	// The text of the opening's commands, between their start and their end
	// (task C8): the same code sends them and builds them to prepare them
	void			SendSelectText(const cdstring& name, bool examine, unsigned long uidvalidity, uint64_t modseq,
									CSequence* known_uids, CSequence* seq_set, CSequence* uid_set);
	void			SendSearchText(const CSearchItem* spec, bool uids, bool save);
	void			SendMyRightsText(const cdstring& name);
	// The list commands' texts (their pieces, sent or collected): LIST of a
	// pattern (root: not encoded; discovery: the delimiter's, without RETURN
	// options), the subscribed list, NAMESPACE
	void			SendListText(const cdstring& root, bool discovery);
	void			SendSubsListText();
	void			SendNamespaceText();

	// The opening prepared on this connection (task C8): what its SELECT was
	// built from.  Written before the connection is handed to the main
	// thread, read there after
	CMboxProtocol::SOpeningData	mPreparedOpening;
	bool			UsePreparedOpening(const CMbox* mbox, bool examine) const;

	virtual int		GetManualLiteralLength();				// Get length of manually processed literal
	virtual void	SendManualLiteral();					// Send manual literal

	// H A N D L E  E R R O R
	virtual void	INETRecoverReconnect();						// Force reconnect
	virtual void	INETRecoverDisconnect();					// Force disconnect
	virtual bool	INETRecoverWait();							// Wait to reconnect
	using CINETClient::INETDisplayError;
	virtual void	INETDisplayError(std::exception& ex,
							const char* err_id,
							const char* nobad_id);					// Handle an error condition
	virtual const char*	INETGetErrorDescriptor() const;			// Descriptor for object error context

	// H A N D L E  R E S P O N S E
	void 	IMAPParseResponse(char** txt,
							CINETClientResponse* response);			// Parse text sent by server
	void 	IMAPParseMessageResponse(char** txt,
							CINETClientResponse* response);			// Parse <n> message text sent by server

	// P A R S I N G  I M A P  I N F O
	void	IMAPParseListLsub(char** txt, bool lsub);			// Parse IMAP LIST/LSUB reply
	void	IMAPParseMailbox(char** txt,
								char delim,
								NMbox::EFlags mbox_flags,
								unsigned char special_use = 0);		// Parse IMAP MAILBOX reply
	void	IMAPParseSearch(char** txt);						// Parse IMAP SEARCH reply
	void	IMAPParseESearch(char** txt);					// Parse IMAP ESEARCH reply (RFC 4731)
	void	IMAPParseStatus(char** txt);						// Parse IMAP STATUS reply
	void	IMAPParseVanished(char** txt);					// Parse IMAP VANISHED reply (RFC 7162)

	void	IMAPParseFetch(char** txt);							// Parse IMAP FETCH reply
	void	IMAPParseEnvelope(char** txt);						// Parse IMAP ENVELOPE reply
	void	IMAPParseFlags(char** txt);							// Parse IMAP FLAGS reply
	void	IMAPParseAddressList(char** txt,
									CAddressList* addr_list);	// Parse IMAP style address list
	void	IMAPParseAddress(char** txt,
								CAddress* addr);				// Parse IMAP style address
	void	IMAPParseBody(char** txt);							// Parse IMAP BODY/BODYSTRUCTURE reply
	CAttachment* IMAPParseBodyItem(char** txt,
										CAttachment* parent);	// Parse IMAP BODY/BODYSTRUCTURE item
	CAttachment* IMAPParseBodyContent(char** txt);				// Parse IMAP BODY/BODYSTRUCTURE content
	void	IMAPParseBodyParameter(char** txt,
										CMIMEContent& content,
										bool is_content,
										bool is_disposition);	// Parse IMAP body_fld_param
	void	IMAPParseBodyDisposition(char** txt,
										CMIMEContent& content);	// Parse IMAP body_fld_dsp
	void	IMAPParseBodyLanguage(char** txt,
										CMIMEContent& content);	// Parse IMAP body_fld_lang
	void	IMAPParseBodyExtension(char** txt,
										CMIMEContent& content);	// Parse IMAP body_fld_extension
	void	IMAPParseBodySection(char** txt);					// Parse IMAP BODY[#] reply
	void	IMAPParseBodySectionHeader(char** txt);				// Parse IMAP BODY[HEADER.XXX] reply
	void	IMAPParseBinarySize(char** txt);					// Parse IMAP BINARY.SIZE[#] reply
	void	IMAPParseInternalDate(char** txt);					// Parse IMAP INTERNALDATE reply
	void	IMAPParseSaveDate(char** txt);						// Parse IMAP SAVEDATE reply (RFC 8514)
	void	IMAPParseEmailId(char** txt);						// Parse IMAP EMAILID reply (RFC 8474)
	void	IMAPParseThreadId(char** txt);						// Parse IMAP THREADID reply (RFC 8474)
	void	IMAPParseUID(char** txt);							// Parse IMAP UID reply
	void	IMAPParseRFC822(char** txt);						// Parse IMAP RFC822 reply
	void	IMAPParseRFC822Header(char** txt);					// Parse IMAP RFC822.HEADER reply
	void	IMAPParseRFC822Size(char** txt);					// Parse IMAP RFC822.SIZE reply
	void	IMAPParseRFC822Text(char** txt);					// Parse IMAP RFC822.TEXT reply

	// E X T E N S I O N S
	void	IMAPParseSort(char** txt);							// Parse IMAP SORT reply
	void	IMAPParseThread(char** txt);						// Parse IMAP THREAD reply
	void	IMAPParseThreadItem(char** txt,						// Parse IMAP THREAD reply
								unsigned long depth);

	void	IMAPParseACL(char** txt);							// Parse IMAP ACL reply
	void	IMAPParseListRights(char** txt);					// Parse IMAP LISTRIGHTS reply
	void	IMAPParseMyRights(char** txt);						// Parse IMAP MYRIGHTS reply

	void	IMAPParseQuota(char** txt);							// Parse IMAP QUOTA reply
	void	IMAPParseQuotaRoot(char** txt);						// Parse IMAP QUOTAROOT reply

	// URLAUTH (RFC 4467, RFC 5524, RFC 5593)
	void	_GenUrlAuth(const cdstrvect& rump_urls,
						const cdstring& mechanism,
						cdstrvect* results);
	void	_UrlFetch(const cdstrvect& urls,
					  SUrlFetchResults* results);
	void	_UrlFetchExtended(const cdstrvect& urls,
							  bool want_binary,
							  bool want_bodypartstructure,
							  SUrlFetchResults* results);
	void	_ResetKey(const cdstring& mailbox = cdstring::null_str,
					  const cdstrvect* mechanisms = NULL);
	bool	_HasUrlAuth() const { return mHasUrlAuth; }
	bool	_HasUrlAuthBinary() const { return mHasUrlAuthBinary; }
	bool	_HasUrlPartial() const { return mHasUrlPartial; }
	bool	_HasCatenate() const { return mHasCatenate; }

	// CATENATE (RFC 4469)
	void	_AppendCatenate(CMbox* mbox,
							const cdstring& flags,
							const cdstring& internaldate,
							const ::SCatenatePartList& parts,
							unsigned long& new_uid);
	const cdstrvect& _GetUrlMechanisms() const { return mUrlMechanisms; }

	void	IMAPParseUrlMech();							// Parse [URLMECH ...] from tagged OK

	void	IMAPParseGenUrlAuth(char** txt);					// Parse IMAP GENURLAUTH reply
	void	IMAPParseUrlFetch(char** txt);					// Parse IMAP URLFETCH reply

	void	IMAPParseNamespace(char** txt);						// Parse IMAP NAMESPACE reply
	void	IMAPParseNamespaceItem(cdstrpairvect* names,		// Parse IMAP NAMESPACE item
									char** txt);
	void	IMAPParseID(char** txt);							// Parse RFC 2971 ID reply
	void	IMAPParseLanguage(char** txt);						// Parse RFC 5255 LANGUAGE reply
	void	IMAPParseComparator(char** txt);						// Parse RFC 5255 COMPARATOR reply

};

#endif
