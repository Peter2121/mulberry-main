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

/* 
	CCalDAVCalendarClient.h

	Author:			
	Description:	<describe the CCalDAVCalendarClient class here>
*/

#ifndef CCalDAVCalendarClient_H
#define CCalDAVCalendarClient_H

#include "CWebDAVCalendarClient.h"

namespace iCal
{
	class CICalendarComponent;
	class CICalendarComponentDB;
}

namespace http
{
namespace caldav
{
	class CCalDAVReportParser;
}
}

namespace calstore {

class CCalDAVCalendarClient : public CWebDAVCalendarClient
{
public:
	CCalDAVCalendarClient(CCalendarProtocol* owner);
	CCalDAVCalendarClient(const CCalDAVCalendarClient& copy, CCalendarProtocol* owner);
	virtual ~CCalDAVCalendarClient();

private:
			void	InitCalDAVClient();

public:
	virtual CINETClient*	CloneConnection();			// Create duplicate, empty connection

	virtual bool Initialise(const cdstring& host, const cdstring& base_uri);

	// A calendar's sync prepared on this connection, off the main thread
	// (async plan 9.8, step 2): its sync-collection support (once), the
	// sync report (fast) or the ctag and the events' ETags (slow), then the
	// events the sync will read (new, or their ETag changed), kept raw
	virtual EPrepareSync	PrepareSync(const SCalendarSyncData& data, CCalendarPrepared& prepared);

protected:
	cdstring mCachedInbox;
	cdstring mCachedOutbox;
	bool mCachedInboxOutbox;

	// P R O T O C O L
	virtual void	_ProcessCapability();				// Handle capability response

	// C A L E N D A R

	// The principal's calendar home and scheduling inbox/outbox; true when
	// it has a calendar home (only a principal has).  reset_home: the home
	// replaces the account's address when the account has no path, or when
	// its path is this principal (configured_is_principal)
	virtual bool _GetPrincipalDetails(const cdstring& puri, bool reset_home=false, bool configured_is_principal=false);
	static bool SamePath(const cdstring& path1, const cdstring& path2);

	virtual void _CreateCalendar(const CCalendarStoreNode& node);
	virtual bool _CalendarChanged(const CCalendarStoreNode& node, iCal::CICalendar& cal);
	virtual void _UpdateSyncToken(const CCalendarStoreNode& node, iCal::CICalendar& cal);

	virtual bool _ReadFullCalendar(const CCalendarStoreNode& node, iCal::CICalendar& cal, bool if_changed=false);
	virtual void _WriteFullCalendar(const CCalendarStoreNode& node, iCal::CICalendar& cal);

	virtual bool _CanUseComponents() const;
	virtual void _TestFastSync(const CCalendarStoreNode& node);
	virtual void _FastSync(const CCalendarStoreNode& node, iCal::CICalendar& cal, cdstrmap& changed, cdstrset& removed, cdstring& synctoken);
	virtual void _GetComponentInfo(const CCalendarStoreNode& node, iCal::CICalendar& cal, cdstrmap& comps);
	virtual void _AddComponent(const CCalendarStoreNode& node, iCal::CICalendar& cal, const iCal::CICalendarComponent& component);
	virtual void _ChangeComponent(const CCalendarStoreNode& node, iCal::CICalendar& cal, const iCal::CICalendarComponent& component);
	virtual void _RemoveComponent(const CCalendarStoreNode& node, iCal::CICalendar& cal, const iCal::CICalendarComponent& component);
	virtual void _RemoveComponent(const CCalendarStoreNode& node, iCal::CICalendar& cal, const cdstring& rurl, const cdstring& etag = cdstring::null_str);
	virtual void _ReadComponents(const CCalendarStoreNode& node, iCal::CICalendar& cal, const cdstrvect& rurls);
	virtual iCal::CICalendarComponent* _ReadComponent(const CCalendarStoreNode& node, iCal::CICalendar& cal, const cdstring& rurl);

	// Schedule related
	virtual void	_GetScheduleInboxOutbox(const CCalendarStoreNode& node, cdstring& inboxURI, cdstring& outboxURI);
	virtual void	_Schedule(const cdstring& outboxURI,
							  const cdstring& originator,
							  const cdstrvect& recipients,
							  const iCal::CICalendar& cal,
							  iCal::CITIPScheduleResultsList& results);
	virtual void	_GetFreeBusyCalendars(cdstrvect& calendars);
	virtual void	_SetFreeBusyCalendars(const cdstrvect& calendars);

	// The requests of a calendar's sync, by its URL (rurl, encoded) or its
	// name: shared by the sync on the main thread and its preparation on a
	// thread (async plan 9.8, step 2).  handle_errors: an error's alert shown
	// (the sync); otherwise false returned (its preparation stops there)
			bool	TestSyncCollection(const cdstring& rurl);
	enum ESyncReport
	{
		eSyncReportDone,				// the changes and the new token
		eSyncReportInvalidToken,		// the token refused: emptied
		eSyncReportFailed
	};
			ESyncReport	SyncReport(const cdstring& rurl, cdstrmap& changed, cdstrset& removed, cdstring& synctoken, bool handle_errors);
			bool	ComponentInfo(const cdstring& name, cdstrmap& comps, bool handle_errors);
			bool	Multiget(const cdstring& rurl, const cdstrvect& hrefs, http::caldav::CCalDAVReportParser& parser, bool handle_errors);

	// PrepareSync's parts (its thread): the events the sync will read
	// listed (false: none), then read and kept raw
			bool	PrepareChanges(const cdstring& rurl, const SCalendarSyncData& data, CCalendarPrepared& prepared, cdstrvect& to_read);
			bool	PrepareRead(const cdstring& rurl, const SCalendarSyncData& data, CCalendarPrepared& prepared, cdstrvect& to_read);
			void	PrepareEvents(const cdstring& rurl, cdstrvect& to_read, CCalendarPrepared& prepared);

	virtual void ListCalendars(CCalendarStoreNode* root, const http::webdav::CWebDAVPropFindParser& parser);

	virtual void ReadCalendarComponents(const CCalendarStoreNode& node, const http::webdav::CWebDAVPropFindParser& parser, iCal::CICalendar& cal);
	virtual void ReadCalendarComponents(const CCalendarStoreNode& node, const cdstrvect& hrefs, iCal::CICalendar& cal);
	virtual void GetCalendarComponents(const cdstring& calendar_name, const http::webdav::CWebDAVPropFindParser& parser, cdstrmap& compinfo, bool last_path);
	virtual iCal::CICalendarComponent* ReadCalendarComponent(const cdstring& url, iCal::CICalendar& cal);
	
	virtual void WriteCalendarComponents(const CCalendarStoreNode& node, iCal::CICalendar& cal, const iCal::CICalendarComponentDB& components);
	virtual void WriteCalendarComponent(const CCalendarStoreNode& node, iCal::CICalendar& cal, const iCal::CICalendarComponent& component);

	virtual void AddComponent(const CCalendarStoreNode& node, iCal::CICalendar& cal, const iCal::CICalendarComponent& component);
	virtual void ChangeComponent(const CCalendarStoreNode& node, iCal::CICalendar& cal, const iCal::CICalendarComponent& component);
	virtual void WriteComponent(const CCalendarStoreNode& node, iCal::CICalendar& cal, const iCal::CICalendarComponent& component, bool new_item = false);

	virtual void SizeCalendar_DAV(CCalendarStoreNode& node);
	virtual void SizeCalendar_HTTP(CCalendarStoreNode& node);

	virtual cdstring GetRURL(const CCalendarStoreNode* node, bool abs = false) const;
	virtual cdstring GetRURL(const cdstring& name, bool directory, bool abs = false) const;

};

}	// namespace calstore

#endif	// CCalDAVCalendarClient_H
