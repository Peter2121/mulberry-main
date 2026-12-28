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

// A calendar's sync prepared in the background (ASYNC-HARMONIZATION-PLAN.md
// 9.8, step 2).  No GUI, no iCalendar object: built on a thread.
//
// The sync code (CCalendarProtocol::SyncFromServer, SubscribeFullCalendar)
// runs unchanged on the main thread; its client answers it from what was
// prepared (CCalendarClient::SetPrepared): each answer once, a request not
// prepared sent to the server as before (a wrong guess costs time, never
// correctness).

#ifndef __CCALENDARPREPARED__MULBERRY__
#define __CCALENDARPREPARED__MULBERRY__

#include "cdstring.h"

#include <cstddef>
#include <map>
#include <memory>

namespace calstore {

// An event's name (the last part of its URL) in one spelling: decoded, then
// encoded the standard way, as a listing names it (CURL::ToString); a
// calendar keeps the server's own spelling, which may differ ("@" or "%40")
cdstring CanonicalEventName(const cdstring& name);

// What a calendar's sync in the background needs, taken on the main thread
struct SCalendarSyncData
{
	enum EKind
	{
		eComponents,					// a CalDAV calendar with its cache, synchronised per event (fast or slow)
		eRead,							// a CalDAV calendar without a cache, read whole when its ctag changed
		eWhole,							// a WebDAV calendar (one file), read whole when its ETag changed
		eFull							// a whole calendar read (a web calendar subscription)
	};

	EKind		mKind = eComponents;
	bool		mOpening = false;		// at its opening: read whatever its tag (OpenCalendar reads it)
	cdstring	mName;					// the node's name (its path under the account)
	cdstring	mRemoteURL;				// a web calendar's address (eFull)
	bool		mSyncTested = false;	// the server's sync-collection support known
	bool		mHasSync = false;		// ... and found
	cdstring	mSyncToken;				// the calendar's sync token
	cdstring	mETag;					// its ctag (eComponents, eRead), its ETag (eWhole, eFull)
	cdstrmap	mEvents;				// each event's name -> its ETag (eComponents; eRead at a check, its canonical name)
};

// The answers a calendar's sync will ask for, kept
class CCalendarPrepared
{
public:
	// The node they belong to
	cdstring	mName;

	// _TestFastSync
	bool		mSyncTested = false;
	bool		mHasSync = false;

	// _FastSync, by the token asked: the changes, the new token (empty: the
	// token was not valid)
	struct SFastSync
	{
		cdstrmap	mChanged;
		cdstrset	mRemoved;
		cdstring	mSyncToken;
	};
	std::map<cdstring, SFastSync>	mFastSyncs;

	// _CalendarChanged and _UpdateSyncToken: the calendar's ctag (CalDAV), its
	// ETag (WebDAV)
	bool		mHasCTag = false;
	cdstring	mCTag;

	// _GetComponentInfo, and _ReadFullCalendar's listing: each event's name
	// -> its ETag
	bool		mHasEvents = false;
	cdstrmap	mEvents;

	// The events read (_ReadComponents, _ReadComponent), by name
	struct SEvent
	{
		cdstring	mHref;				// as the server named it
		cdstring	mETag;
		cdstring	mData;				// its iCalendar text
	};
	void AddEvent(const cdstring& href, const cdstring& etag, const cdstring& data);
	std::shared_ptr<SEvent> TakeEvent(const cdstring& name);

	// A whole calendar's GET and OPTIONS (_ReadFullCalendar: WebDAV, web)
	struct SFullRead
	{
		bool		mChanged = false;	// false: not modified (304)
		cdstring	mData;
		bool		mHasETag = false;
		cdstring	mETag;
		enum EReadOnly
		{
			eReadOnlyKept,				// not known (OPTIONS not answered): as it was
			eReadOnly,
			eReadWrite
		};
		EReadOnly	mReadOnly = eReadOnlyKept;
	};
	bool		mHasFull = false;
	SFullRead	mFull;

	// How many answers were taken, and requests sent to the server instead
	std::size_t	mUsed = 0;
	std::size_t	mLive = 0;

	// Events still kept (not taken)
	std::size_t	EventsLeft() const
		{ return mEventsLeft; }

private:
	// Each event under the names the sync code may ask it by: its raw last
	// path (CCalDAVReportParser) and its decoded one (the sync report's)
	std::map<cdstring, std::shared_ptr<SEvent>>	mEventsByName;
	std::size_t	mEventsLeft = 0;
};

}	// namespace calstore

#endif
