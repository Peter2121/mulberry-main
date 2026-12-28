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

/* 
	CCalDAVCalendarClient.cpp

	Author:			
	Description:	<describe the CCalDAVCalendarClient class here>
*/

#include "CCalDAVCalendarClient.h"

#include "CLogonRetry.h"

#include "CCalendarAccount.h"
#include "CCalendarProtocol.h"
#include "CCalendarStoreNode.h"
//#include "CDisplayItem.h"
#include "CGeneralException.h"
#include "CStatusWindow.h"
#include "CStreamFilter.h"
#include "CStreamUtils.h"
#include "CURL.h"

#include "CHTTPAuthorizationBasic.h"
#include "CHTTPAuthorizationDigest.h"
#include "CHTTPDataString.h"
#include "CHTTPDefinitions.h"
#include "CHTTPRequestResponse.h"
#include "CWebDAVDefinitions.h"
#include "CWebDAVDelete.h"
#include "CWebDAVErrorResponseParser.h"
#include "CWebDAVGet.h"
#include "CWebDAVMakeCollection.h"
#include "CWebDAVPropFind.h"
#include "CWebDAVPut.h"
#include "CWebDAVSyncReport.h"
#include "CWebDAVSyncReportParser.h"
#include "CCalDAVMakeCalendar.h"
#include "CCalDAVMultigetReport.h"
#include "CCalDAVReportParser.h"
#include "CCalDAVSchedule.h"
#include "CCalDAVScheduleParser.h"

#include "CICalendar.h"
#include "CICalendarSync.h"

#include "ctrbuf.h"

#if __dest_os == __win32_os || __dest_os == __linux_os
#include "StValueChanger.h"
#endif

#include <memory>
#include <strstream>

using namespace calstore; 

// sub-collections
//#define ORACLE_FIX_2	1

// no locking
#define ORACLE_FIX_3	1

// no multiget report
#define NO_MULTIGET_REPORT	1

#define OLD_STYLE_CALENDAR_DATA	1

#define NO_PRINCIPAL_REPORT	1

CCalDAVCalendarClient::CCalDAVCalendarClient(CCalendarProtocol* owner) :
	CWebDAVCalendarClient(owner)
{
	// Init instance variables
	InitCalDAVClient();
}

CCalDAVCalendarClient::CCalDAVCalendarClient(const CCalDAVCalendarClient& copy, CCalendarProtocol* owner) :
	CWebDAVCalendarClient(copy, owner)
{
	// Stream will be copied by parent constructor

	// Init instance variables
	InitCalDAVClient();
}

CCalDAVCalendarClient::~CCalDAVCalendarClient()
{
}

void CCalDAVCalendarClient::InitCalDAVClient()
{
	mCachedInboxOutbox = false;
}

// Create duplicate, empty connection
CINETClient* CCalDAVCalendarClient::CloneConnection()
{
	// Copy construct this
	return new CCalDAVCalendarClient(*this, GetCalendarProtocol());

}

#pragma mark ____________________________Protocol

// For CalDAV we need to do this twice - once on the base URI passed in, and then
// a second time on the principal resource, which we know must indicate caldav
// capability levels. The principal is found with DAV:current-user-principal
// (RFC 5397), which does not need access control support: servers that do not
// advertise "access-control" (e.g. Radicale) must work too. If no principal can
// be found that way, the configured address may be the principal itself: it
// then has a calendar-home-set (Google: /caldav/v2/<address>/user answers no
// current-user-principal, but its calendar home /caldav/v2/<address>/,
// OAUTH2-PLAN.md task 5.2). Otherwise the base URI configured in the account
// is used as it is. When the configured address is the principal, its
// calendar home is listed instead (a principal holds no calendars).
bool CCalDAVCalendarClient::Initialise(const cdstring& host, const cdstring& base_uri)
{
	cdstring actual_base_uri = base_uri;
	if (actual_base_uri.length() == 0)
		actual_base_uri = "/";

	if (!CWebDAVCalendarClient::Initialise(host, actual_base_uri))
		return false;

	// A web server answers any address, e.g. with an HTML page. Without a DAV
	// header this is not a CalDAV location (typically a wrong path): say so
	// instead of carrying on with an empty list.
	if (!HasDAV())
	{
		mLastResponse.code = cTagNO;
		mLastResponse.tag_msg = "The server does not answer as a CalDAV server at \"";
		mLastResponse.tag_msg += actual_base_uri;
		mLastResponse.tag_msg += "\" (no DAV header). Check the server and path of the account.";
		CINETException fake_ex(CINETException::err_NoResponse);
		INETDisplayError(fake_ex, "Error::Calendar::OSErrListCalendars", "Error::Calendar::NoBadListCalendars");
		return false;
	}

	bool no_preport = false;
#ifdef NO_PRINCIPAL_REPORT
	no_preport = (GetCalendarProtocol()->GetAccount()->GetName().find("nopreport") != cdstring::npos);
#endif
	if (no_preport)
		return true;

	if (GetSelfPrincipalResource(actual_base_uri, mPrincipalURI))
	{
		bool result = CWebDAVCalendarClient::Initialise(host, mPrincipalURI);
		if (result)
		{
			// Get details from principal resource
			_GetPrincipalDetails(mPrincipalURI, true, SamePath(mPrincipalURI, actual_base_uri));
		}
		return result;
	}

	// No principal found: the configured address may be the principal
	if (_GetPrincipalDetails(actual_base_uri, true, true))
	{
		mPrincipalURI = actual_base_uri;
		return true;
	}

	// No principal: use the configured base URI
	mPrincipalURI = cdstring::null_str;
	return true;
}

// Two paths are the same address: compared decoded, without a trailing slash
bool CCalDAVCalendarClient::SamePath(const cdstring& path1, const cdstring& path2)
{
	cdstring p1(path1);
	cdstring p2(path2);
	p1.DecodeURL();
	p2.DecodeURL();
	if (p1.compare_end("/"))
		p1.erase(p1.length() - 1);
	if (p2.compare_end("/"))
		p2.erase(p2.length() - 1);
	return p1 == p2;
}

bool CCalDAVCalendarClient::_GetPrincipalDetails(const cdstring& puri, bool reset_home, bool configured_is_principal)
{
	bool has_home = false;
	cdstrmap result;
	xmllib::XMLNameList props;
	props.push_back(http::caldav::cProperty_calendar_home_set);
	// Only if scheduling supported
	if (HasDAVVersion(eCALDAVsched))
	{
		props.push_back(http::caldav::cProperty_scheduleinboxURL);
		props.push_back(http::caldav::cProperty_scheduleoutboxURL);
	}
	if (GetProperties(puri, props, result))
	{
		cdstrmap::const_iterator found = result.find(http::caldav::cProperty_calendar_home_set.FullName());
		has_home = (found != result.end());
		if (has_home && reset_home)
		{
			// May need to reset calendar-home path: no path configured, or
			// the path configured is the principal (which holds no calendars)
			if (GetCalendarProtocol()->GetCalendarAccount()->GetBaseRURL().empty() || configured_is_principal)
			{
				// Decoded: _Reset() encodes it (Google's href has "%40")
                CURL url((*found).second, true);
				_Reset(url.Path());

				cdstring entry = "CalDAV: the calendars are listed at the calendar home ";
				entry += url.Path();
				mLog.LogEntry(entry);
			}
		}
		if (HasDAVVersion(eCALDAVsched))
		{
			found = result.find(http::caldav::cProperty_scheduleinboxURL.FullName());
			if (found != result.end())
            {
                CURL url((*found).second);
				mCachedInbox = url.Path();
            }
			found = result.find(http::caldav::cProperty_scheduleoutboxURL.FullName());
			if (found != result.end())
            {
                CURL url((*found).second);
				mCachedOutbox = url.Path();
            }
			mCachedInboxOutbox = true;
		}
	}
	return has_home;
}

// Check version of server
void CCalDAVCalendarClient::_ProcessCapability()
{
	// Look for other capabilities
	CWebDAVCalendarClient::_ProcessCapability();
	if (!mSyncConnection)
		GetCalendarProtocol()->SetHasScheduling(HasDAVVersion(eCALDAVsched));

}

void CCalDAVCalendarClient::_CreateCalendar(const CCalendarStoreNode& node)
{
	// Start UI action
	StINETClientAction _action(this, "Status::Calendar::Creating", "Error::Calendar::OSErrCreateCalendar", "Error::Calendar::NoBadCreateCalendar", node.GetName());

	// Determine URL
	cdstring rurl = node.GetName();
	rurl.EncodeURL('/');

	// Use MKCOL for directories
	if (node.IsDirectory())
	{
		// Create WebDAV MKCOL (overwrite not allowed)
		std::unique_ptr<http::webdav::CWebDAVMakeCollection> request(new http::webdav::CWebDAVMakeCollection(this, rurl));

		// Process it
		RunSession(request.get());
	
		// Check response status
		switch(request->GetStatusCode())
		{
		case http::eStatus_OK:
		case http::eStatus_Created:
			break;
		default:
			HandleHTTPError(request.get());
			return;
		}
	}
	else
	{
		// Create CalDAV MKCALENDAR (overwrite not allowed)
		std::unique_ptr<http::caldav::CCalDAVMakeCalendar> request(new http::caldav::CCalDAVMakeCalendar(this, rurl));

		// Process it
		RunSession(request.get());
	
		// Check response status
		switch(request->GetStatusCode())
		{
		case http::eStatus_OK:
		case http::eStatus_Created:
			break;
		default:
			HandleHTTPError(request.get());
			return;
		}
	}
}

bool CCalDAVCalendarClient::_CalendarChanged(const CCalendarStoreNode& node, iCal::CICalendar& cal)
{
	// The ctag read in the background (async plan 9.8, step 2)
	CCalendarPrepared* prepared = Prepared(node);
	if ((prepared != NULL) && prepared->mHasCTag)
	{
		prepared->mUsed++;
		return prepared->mCTag.empty() || (prepared->mCTag != cal.GetETag());
	}
	if (prepared != NULL)
		prepared->mLive++;

	// Start UI action
	StINETClientAction _action(this, "Status::Calendar::Checking", "Error::Calendar::OSErrCheckCalendar", "Error::Calendar::NoBadCheckCalendar", node.GetName());

	// Determine URL and lock
	cdstring rurl = node.GetName();
	rurl.EncodeURL('/');
	cdstring lock_token = GetLockToken(rurl);

	// Get current CTag
	cdstring ctag = GetProperty(rurl, lock_token, http::calendarserver::cProperty_getctag);
	
	// Changed if ctags are different
	return ctag.empty() || (ctag != cal.GetETag());
}

void CCalDAVCalendarClient::_UpdateSyncToken(const CCalendarStoreNode& node, iCal::CICalendar& cal)
{
	// The ctag read in the background (async plan 9.8, step 2)
	CCalendarPrepared* prepared = Prepared(node);
	if ((prepared != NULL) && prepared->mHasCTag)
	{
		prepared->mUsed++;
		cal.SetETag(prepared->mCTag);
		return;
	}
	if (prepared != NULL)
		prepared->mLive++;

	// Start UI action
	StINETClientAction _action(this, "Status::Calendar::Checking", "Error::Calendar::OSErrCheckCalendar", "Error::Calendar::NoBadCheckCalendar", node.GetName());

	// Determine URL and lock
	cdstring rurl = node.GetName();
	rurl.EncodeURL('/');
	cdstring lock_token = GetLockToken(rurl);

	// Get current CTag
	cdstring ctag = GetProperty(rurl, lock_token, http::calendarserver::cProperty_getctag);
	
	cal.SetETag(ctag);
}

void CCalDAVCalendarClient::ListCalendars(CCalendarStoreNode* root, const http::webdav::CWebDAVPropFindParser& parser)
{
	cdstring nodeURL = root->GetName();
	nodeURL.EncodeURL('/');
	if (root->IsProtocol())
		nodeURL = mBaseRURL;
	cdstring nodeURLNoSlash = nodeURL;
	if (nodeURLNoSlash.compare_end("/"))
		nodeURLNoSlash.erase(nodeURLNoSlash.length() - 1);
	else
	{
		nodeURLNoSlash = nodeURL;
		nodeURL += "/";
	}

	
	cdstring relBase = nodeURL;
	cdstring relBaseNoSlash = nodeURLNoSlash;

	// Compare decoded paths: the server may encode its hrefs differently from
	// the request URL (e.g. SOGo returns "@" where we send "%40")
	relBase.DecodeURL();
	relBaseNoSlash.DecodeURL();
	
	// Look at each propfind result and determine type of calendar
	for(http::webdav::CWebDAVPropFindParser::CPropFindResults::const_iterator iter = parser.Results().begin(); iter != parser.Results().end(); iter++)
	{
		// Get child element name (decode URL)
		cdstring rpath((*iter)->GetResource());
		
		// Strip of path prefix
		if (rpath.compare_start(mHostURL))
			rpath.erase(0, mHostURL.length());
		
		// Ignore root (the collection being listed)
		rpath.DecodeURL();
		if ((rpath == relBase) || (rpath == relBaseNoSlash))
			continue;
		
		// Determine type of element
		bool is_dir = false;
		bool is_cal = false;
		bool is_inbox = false;
		bool is_outbox = false;
		bool is_principal = false;
		if ((*iter)->GetNodeProperties().count(http::webdav::cProperty_resourcetype.FullName()) != 0)
		{
			bool is_col = false;
			bool is_calendar_type = false;

			// Get the XML node for resourcetype
			const xmllib::XMLNode* node = (*(*iter)->GetNodeProperties().find(http::webdav::cProperty_resourcetype.FullName())).second;
			
			// Look at each child element
			for(xmllib::XMLNodeList::const_iterator iter2 = node->Children().begin(); iter2 != node->Children().end(); iter2++)
			{
				// Look for collection
				if ((*iter2)->CompareFullName(http::webdav::cProperty_collection))
					is_col = true;
				
				// Look for calendar
				if ((*iter2)->CompareFullName(http::caldav::cProperty_caldavcalendar))
				{
					is_cal = true;
					is_calendar_type = true;
				}
				else if ((*iter2)->CompareFullName(http::caldav::cProperty_scheduleinbox))
				{
					is_cal = true;
					is_inbox = true;
				}
				if ((*iter2)->CompareFullName(http::caldav::cProperty_scheduleoutbox))
				{
					is_cal = true;
					is_outbox = true;
				}

				// A principal (DAV:principal, the same name as in an ACL)
				if ((*iter2)->CompareFullName(http::webdav::cProperty_principal))
					is_principal = true;
				
			}
			
			// Only allow calendar if also a collection
			is_cal = is_cal && is_col;

			// Some servers (e.g. SOGo) also use a regular calendar as the scheduling
			// outbox: show it as a normal calendar instead of hiding it as an outbox.
			// (The outbox used for scheduling comes from the principal's
			// schedule-outbox-URL, not from this listing.)
			if (is_outbox && is_calendar_type)
				is_outbox = false;
			
			// Directory if a collection and not a calendar
			is_dir = is_col && !is_cal;
		}

		// Only add a node that is a normal collection or a calendar - ignore everything else
		// Also ignore the outbox - it clutters the display - and a principal,
		// which holds no calendars (Google lists the user's principal in the
		// calendar home, OAUTH2-PLAN.md task 5.2)
		if ((is_dir || is_cal) && !is_outbox && !is_principal)
		{
			// Create the new node and add to parent
			CCalendarStoreNode* node = new CCalendarStoreNode(GetCalendarProtocol(), root, is_dir, is_inbox, is_outbox, rpath);
			root->AddChild(node);
			
			// Cannot determine the size of the calendar collection without another PROPFIND, so ignore for now
			
			if ((*iter)->GetTextProperties().count(http::webdav::cProperty_displayname.FullName()) != 0)
			{
				cdstring result = (*(*iter)->GetTextProperties().find(http::webdav::cProperty_displayname.FullName())).second;
				// Temporary FIX for getting GUIDs back from the server
				if (result.length() == 36 && result.c_str()[8] == '-')
					result = cdstring::null_str;
				node->SetDisplayName(result);
			}
		}
	}
}

bool CCalDAVCalendarClient::_ReadFullCalendar(const CCalendarStoreNode& node, iCal::CICalendar& cal, bool if_changed)
{
	// Listed and read in the background (async plan 9.8, step 2): its events
	// parsed (named as the server named them, as a multiget's are), those
	// not kept read now
	CCalendarPrepared* prepared = Prepared(node);
	if ((prepared != NULL) && prepared->mHasEvents)
	{
		cdstrvect names;
		for(cdstrmap::const_iterator iter = prepared->mEvents.begin(); iter != prepared->mEvents.end(); iter++)
			names.push_back((*iter).first);
		prepared->mHasEvents = false;
		prepared->mUsed++;
		_ReadComponents(node, cal, names);
		return true;
	}
	if (prepared != NULL)
		prepared->mLive++;

	// Start UI action
	StINETClientAction _action(this, "Status::Calendar::Reading", "Error::Calendar::OSErrReadCalendar", "Error::Calendar::NoBadReadCalendar", node.GetName());

	// Policy:
	//
	// Do PROPFIND Depth 1 to get all enclosed items
	// Extract HREFs for each item
	// Get each item found and parse into calendar one at a time whilst caching HREF
	
	// Create WebDAV propfind
	cdstring rurl = node.GetName();
	rurl.EncodeURL('/');
	xmllib::XMLNameList props;
	props.push_back(http::webdav::cProperty_getcontentlength);
	props.push_back(http::webdav::cProperty_getcontenttype);
	props.push_back(http::webdav::cProperty_resourcetype);
	props.push_back(http::webdav::cProperty_getetag);
	std::unique_ptr<http::webdav::CWebDAVPropFind> request(new http::webdav::CWebDAVPropFind(this, rurl, http::webdav::eDepth1, props));
	http::CHTTPOutputDataString dout;
	request->SetOutput(&dout);

	// Process it
	RunSession(request.get());

	// If its a 207 we want to parse the XML
	if (request->GetStatusCode() == http::webdav::eStatus_MultiStatus)
	{
		http::webdav::CWebDAVPropFindParser parser;
		parser.ParseData(dout.GetData());
		ReadCalendarComponents(node, parser, cal);
        return true;
	}
	else
	{
		HandleHTTPError(request.get());
		return false;
	}
}

void CCalDAVCalendarClient::ReadCalendarComponents(const CCalendarStoreNode& node, const http::webdav::CWebDAVPropFindParser& parser, iCal::CICalendar& cal)
{
	// Get all the component urls
	cdstrmap comps;
	GetCalendarComponents(node.GetName(), parser, comps, false);

	// Get list of hrefs
	cdstrvect hrefs;
	for(cdstrmap::const_iterator iter = comps.begin(); iter != comps.end(); iter++)
	{
		hrefs.push_back((*iter).first);
	}

	// Run the calendar-multiget report in batches
    while(hrefs.size() != 0)
    {
        // Limit to at most 50 resources
        cdstrvect hrefs_batched;
        while(hrefs.size() != 0 && hrefs_batched.size() < 50)
        {
            hrefs_batched.push_back(hrefs.back());
            hrefs.pop_back();
        }
        
        ReadCalendarComponents(node, hrefs_batched, cal);
    }

}

void CCalDAVCalendarClient::ReadCalendarComponents(const CCalendarStoreNode& node, const cdstrvect& hrefs, iCal::CICalendar& cal)
{
	bool no_report = false;
#ifdef NO_MULTIGET_REPORT
	no_report = (GetCalendarProtocol()->GetAccount()->GetName().find("noreport") != cdstring::npos);
#endif
	if (no_report)
	{
		for(cdstrvect::const_iterator iter = hrefs.begin(); iter != hrefs.end(); iter++)
		{
			// Read in the component
			ReadCalendarComponent(*iter, cal);
		}
	}
	else
	{
		// Don't bother with this if empty (actually spec requires at least one href)
		if (hrefs.empty())
			return;

		// Run the calendar-multiget report
		cdstring rurl = node.GetName();
		rurl.EncodeURL('/');
		http::caldav::CCalDAVReportParser parser(cal);
		Multiget(rurl, hrefs, parser, true);
	}
}

// The calendar-multiget report, its answer parsed (into a calendar, or kept
// raw: the parser's)
bool CCalDAVCalendarClient::Multiget(const cdstring& rurl, const cdstrvect& hrefs, http::caldav::CCalDAVReportParser& parser, bool handle_errors)
{
	// Create WebDAV REPORT
	bool old_style = false;
#ifdef OLD_STYLE_CALENDAR_DATA
	old_style = (GetCalendarProtocol()->GetAccount()->GetName().find("oldstyle") != cdstring::npos);
#endif
	std::unique_ptr<http::caldav::CCalDAVMultigetReport> request(new http::caldav::CCalDAVMultigetReport(this, rurl, hrefs, old_style));
	http::CHTTPOutputDataString dout;
	request->SetOutput(&dout);

	// Process it
	RunSession(request.get());

	// Check response status
	switch(request->GetStatusCode())
	{
	case http::webdav::eStatus_MultiStatus:
		// Do default action
		break;
	default:
		// Handle error and exit here
		if (handle_errors)
			HandleHTTPError(request.get());
		return false;
	}

	parser.ParseData(dout.GetData());
	return true;
}

void CCalDAVCalendarClient::GetCalendarComponents(const cdstring& calendar_name, const http::webdav::CWebDAVPropFindParser& parser, cdstrmap& compinfo, bool last_path)
{
	CURL base(mHostURL + calendar_name, true);
	
	// Look at each propfind result and determine type of calendar
	for(http::webdav::CWebDAVPropFindParser::CPropFindResults::const_iterator iter = parser.Results().begin(); iter != parser.Results().end(); iter++)
	{
		// Get child element name (decode URL)
		CURL name((*iter)->GetResource(), true);
	
		// Ignore if base
		if (base.Equal(name) || base.EqualRelative(name))
			continue;
		
		// Verify that its a text/calendar type
		if ((*iter)->GetTextProperties().count(http::webdav::cProperty_getcontenttype.FullName()) != 0)
		{
			// Get content-type
			cdstring result = (*(*iter)->GetTextProperties().find(http::webdav::cProperty_getcontenttype.FullName())).second;
			
			// Strip down to actual value
			result.erase(result.find(';'));
			result.trimspace();
			
			// Now look for text/calendar
			if (result.compare("text/calendar") != 0)
				continue;
		}
		
		// Get ETag for item
		cdstring etag;
		if ((*iter)->GetTextProperties().count(http::webdav::cProperty_getetag.FullName()) != 0)
		{
			etag = (*(*iter)->GetTextProperties().find(http::webdav::cProperty_getetag.FullName())).second;
			
			// Handle server bug: ETag value MUST be quoted per HTTP/1.1 3.11
			if (!etag.isquoted())
				etag.quote(true);
		}

		// Store the component
		compinfo.insert(cdstrmap::value_type(name.ToString(last_path ? CURL::eLastPath : CURL::eRelative), etag));
	}
}

iCal::CICalendarComponent* CCalDAVCalendarClient::ReadCalendarComponent(const cdstring& rurl, iCal::CICalendar& cal)
{
	// Create WebDAV GET
	std::unique_ptr<http::webdav::CWebDAVGet> request(new http::webdav::CWebDAVGet(this, rurl));
	http::CHTTPOutputDataString dout;
	request->SetData(&dout);

	// Process it
	RunSession(request.get());

	// Check response status
	switch(request->GetStatusCode())
	{
	case http::eStatus_OK:
		// Do default action
		break;
	default:
		// Handle error and exit here
		HandleHTTPError(request.get());
		return NULL;
	}

	// Get last segment of RURL path
	cdstring last_path(rurl);
	if (rurl.find('/') != cdstring::npos)
		last_path.assign(rurl, rurl.rfind('/') + 1, cdstring::npos);
	
	// Update ETag
	cdstring etag;
	if (request->GetNewETag() != NULL)
	{
		etag = *request->GetNewETag();

		// Handle server bug: ETag value MUST be quoted per HTTP/1.1 3.11
		if (!etag.isquoted())
			etag.quote(true);
	}
	else
		etag = cdstring::null_str;

	// Read calendar component(s) from file
	cdstring data = dout.GetData();
	std::istrstream is(data.c_str());
	return cal.ParseComponent(is, last_path, etag);
}

void CCalDAVCalendarClient::_WriteFullCalendar(const CCalendarStoreNode& node, iCal::CICalendar& cal)
{
	// Start UI action
	StINETClientAction _action(this, "Status::Calendar::Writing", "Error::Calendar::OSErrWriteCalendar", "Error::Calendar::NoBadWriteCalendar", node.GetName());

	// Policy:
	//
	// Write each component group to server if it has changed or is new
	// We do not attempt to delete components on the server if they are not present locally

	// No longer write timezones as those are included with each respective event/to-do etc as needed	
	//WriteCalendarComponents(node, cal, cal.GetVTimezone());

	WriteCalendarComponents(node, cal, cal.GetVEvents());
	WriteCalendarComponents(node, cal, cal.GetVToDos());
	WriteCalendarComponents(node, cal, cal.GetVJournals());
	WriteCalendarComponents(node, cal, cal.GetVFreeBusy());
}

void CCalDAVCalendarClient::WriteCalendarComponents(const CCalendarStoreNode& node, iCal::CICalendar& cal, const iCal::CICalendarComponentDB& components)
{
	for(iCal::CICalendarComponentDB::const_iterator iter = components.begin(); iter != components.end(); iter++)
		WriteCalendarComponent(node, cal, *(*iter).second);
}

void CCalDAVCalendarClient::WriteCalendarComponent(const CCalendarStoreNode& node, iCal::CICalendar& cal, const iCal::CICalendarComponent& component)
{
	// We do not write recurrence instances, only non-recurring or master instance components.
	// Writing the master will result in the instances being added automatically.
	if (!component.CanGenerateInstance())
		return;

	// Check whether it is new or existing
	if (component.GetRURL().empty())
		AddComponent(node, cal, component);
	else
		ChangeComponent(node, cal, component);
}

bool CCalDAVCalendarClient::_CanUseComponents() const
{
	// Can handle components separately
	return true;
}

bool SyncCollectionReportTest(const xmllib::XMLNode& node, void* data);
bool SyncCollectionReportTest(const xmllib::XMLNode& node, void* data)
{
	for(xmllib::XMLNodeList::const_iterator iter = node.Children().begin(); iter != node.Children().end(); iter++)
	{
		if ((*iter)->CompareFullName(http::webdav::cElement_supported_report))
		{
			const xmllib::XMLNode* child = (*iter)->GetChild(http::webdav::cElement_report);
			if (child != NULL)
			{
				if (child->GetChild(http::webdav::cElement_sync_collection))
				{
					*(bool*)data = true;
					break;
				}
			}
		}
	}
	
	return false;
}

void CCalDAVCalendarClient::_TestFastSync(const CCalendarStoreNode& node)
{
	// Tested in the background (async plan 9.8, step 2)
	CCalendarPrepared* prepared = Prepared(node);
	if ((prepared != NULL) && prepared->mSyncTested)
	{
		prepared->mUsed++;
		node.GetProtocol()->SetHasSync(prepared->mHasSync);
		return;
	}
	if (prepared != NULL)
		prepared->mLive++;

	// Start UI action
	StINETClientAction _action(this, "Status::Calendar::Reading", "Error::Calendar::OSErrReadCalendar", "Error::Calendar::NoBadReadCalendar", node.GetName());

	// Determine URL
	cdstring rurl = node.GetName();
	rurl.EncodeURL('/');

	// Set state
	node.GetProtocol()->SetHasSync(TestSyncCollection(rurl));
}

// PROPFIND supported-report-set and check for DAV:sync-collection
bool CCalDAVCalendarClient::TestSyncCollection(const cdstring& rurl)
{
	bool found_report = false;
	TestProperty(rurl, GetLockToken(rurl), http::webdav::cProperty_supported_report_set, SyncCollectionReportTest, &found_report);
	return found_report;
}

CCalendarClient::EPrepareSync CCalDAVCalendarClient::PrepareSync(const SCalendarSyncData& data, CCalendarPrepared& prepared)
{
	if ((data.mKind != SCalendarSyncData::eComponents) && (data.mKind != SCalendarSyncData::eRead))
		return CWebDAVCalendarClient::PrepareSync(data, prepared);
	prepared.mName = data.mName;
	try
	{
		cdstring rurl = data.mName;
		rurl.EncodeURL('/');

		// The events the sync will read, then read
		cdstrvect to_read;
		const bool listed = (data.mKind == SCalendarSyncData::eRead) ? PrepareRead(rurl, data, prepared, to_read) :
																		PrepareChanges(rurl, data, prepared, to_read);
		if (listed)
			PrepareEvents(rurl, to_read, prepared);
		return ePrepared;
	}
	catch (const std::exception& ex)
	{
		CLOG_LOGCATCH(std::exception&);

		// No network: nothing to apply (the next check tries again)
		return CLogonRetry::IsNetworkError(ex) ? eLost : ePrepared;
	}
	catch (...)
	{
		CLOG_LOGCATCH(...);
		return ePrepared;
	}
}

// With its cache (SyncFromServer): the events new, or whose ETag differs from
// the calendar's (all of them after a refused token: its events are cleared
// then)
bool CCalDAVCalendarClient::PrepareChanges(const cdstring& rurl, const SCalendarSyncData& data, CCalendarPrepared& prepared, cdstrvect& to_read)
{
	// Its sync-collection support (tested once per account)
	bool has_sync = data.mHasSync;
	if (!data.mSyncTested)
	{
		has_sync = TestSyncCollection(rurl);
		prepared.mSyncTested = true;
		prepared.mHasSync = has_sync;
	}

	if (has_sync)
	{
		// The report for the calendar's token (SyncComponentsFromServerFast)
		CCalendarPrepared::SFastSync first;
		first.mSyncToken = data.mSyncToken;
		const ESyncReport reported = SyncReport(rurl, first.mChanged, first.mRemoved, first.mSyncToken, false);
		if (reported == eSyncReportFailed)
			return false;
		prepared.mFastSyncs[data.mSyncToken] = first;
		CCalendarPrepared::SFastSync last = first;
		bool cleared = false;

		// The token refused: the full report then
		if (first.mSyncToken.empty() && !data.mSyncToken.empty())
		{
			CCalendarPrepared::SFastSync full;
			if (SyncReport(rurl, full.mChanged, full.mRemoved, full.mSyncToken, false) == eSyncReportFailed)
				return false;
			prepared.mFastSyncs[cdstring::null_str] = full;
			last = full;
			cleared = true;
		}
		if (last.mSyncToken.empty())
			return false;

		for(cdstrmap::const_iterator iter = last.mChanged.begin(); iter != last.mChanged.end(); iter++)
		{
			cdstrmap::const_iterator known = data.mEvents.find((*iter).first);
			if (cleared || (known == data.mEvents.end()) || ((*known).second != (*iter).second))
				to_read.push_back((*iter).first);
		}

		// The new ctag, when the token changed (its _UpdateSyncToken)
		if (last.mSyncToken != data.mSyncToken)
		{
			prepared.mCTag = GetProperty(rurl, GetLockToken(rurl), http::calendarserver::cProperty_getctag);
			prepared.mHasCTag = true;
		}
		return true;
	}

	// The ctag (SyncComponentsFromServerSlow: changed, and its
	// _UpdateSyncToken), then the events' ETags when it changed
	prepared.mCTag = GetProperty(rurl, GetLockToken(rurl), http::calendarserver::cProperty_getctag);
	prepared.mHasCTag = true;
	if (!prepared.mCTag.empty() && (prepared.mCTag == data.mETag))
		return false;
	if (!ComponentInfo(data.mName, prepared.mEvents, false))
		return false;
	prepared.mHasEvents = true;
	for(cdstrmap::const_iterator iter = prepared.mEvents.begin(); iter != prepared.mEvents.end(); iter++)
	{
		cdstrmap::const_iterator known = data.mEvents.find((*iter).first);
		if ((known == data.mEvents.end()) || ((*known).second != (*iter).second))
			to_read.push_back((*iter).first);
	}
	return true;
}

// Without a cache (its opening, or CheckCalendar): its ctag
// (_CalendarChanged, and _UpdateSyncToken after the read), then, when it
// changed or at its opening, its listing (_ReadFullCalendar's, or
// RefreshComponents' _GetComponentInfo) and the events the opening or the
// check will read: all of them at its opening, the new ones and those whose
// ETag changed at a check (by canonical name, as RefreshComponents compares
// them).  The ctag first: a change on the server during the read is seen at
// the next check
bool CCalDAVCalendarClient::PrepareRead(const cdstring& rurl, const SCalendarSyncData& data, CCalendarPrepared& prepared, cdstrvect& to_read)
{
	prepared.mCTag = GetProperty(rurl, GetLockToken(rurl), http::calendarserver::cProperty_getctag);
	prepared.mHasCTag = true;
	if (!data.mOpening && !prepared.mCTag.empty() && (prepared.mCTag == data.mETag))
		return false;
	if (!ComponentInfo(data.mName, prepared.mEvents, false))
		return false;
	prepared.mHasEvents = true;
	for(cdstrmap::const_iterator iter = prepared.mEvents.begin(); iter != prepared.mEvents.end(); iter++)
	{
		if (!data.mOpening)
		{
			cdstrmap::const_iterator known = data.mEvents.find((*iter).first);
			if ((known != data.mEvents.end()) && ((*known).second == (*iter).second))
				continue;
		}
		to_read.push_back((*iter).first);
	}
	return true;
}

// The events read raw, in batches of 50 (as the sync does); a failed batch
// ends it (those not kept are read by the sync)
void CCalDAVCalendarClient::PrepareEvents(const cdstring& rurl, cdstrvect& to_read, CCalendarPrepared& prepared)
{
	http::caldav::CCalDAVReportParser parser(prepared);
	while (!to_read.empty())
	{
		cdstrvect hrefs;
		while (!to_read.empty() && (hrefs.size() < 50))
		{
			cdstring href = rurl;
			href += to_read.back();
			hrefs.push_back(href);
			to_read.pop_back();
		}
		if (!Multiget(rurl, hrefs, parser, false))
			return;
	}
}

void CCalDAVCalendarClient::_FastSync(const CCalendarStoreNode& node, iCal::CICalendar& cal, cdstrmap& changed, cdstrset& removed, cdstring& synctoken)
{
	// Its report read in the background, for this token (async plan 9.8,
	// step 2)
	CCalendarPrepared* prepared = Prepared(node);
	if (prepared != NULL)
	{
		std::map<cdstring, CCalendarPrepared::SFastSync>::iterator found = prepared->mFastSyncs.find(synctoken);
		if (found != prepared->mFastSyncs.end())
		{
			changed = found->second.mChanged;
			removed = found->second.mRemoved;
			synctoken = found->second.mSyncToken;
			prepared->mFastSyncs.erase(found);
			prepared->mUsed++;
			return;
		}
		prepared->mLive++;
	}

	// Start UI action
	StINETClientAction _action(this, "Status::Calendar::Reading", "Error::Calendar::OSErrReadCalendar", "Error::Calendar::NoBadReadCalendar", node.GetName());
	
	// Policy:
	//
	// Do REPORT Depth 1 to get all changed items
	// Extract HREFs for each item
	// Get each item found and parse into calendar one at a time whilst caching HREF
	cdstring rurl = node.GetName();
	rurl.EncodeURL('/');
	SyncReport(rurl, changed, removed, synctoken, true);
}

// The sync-collection report for this token: the changes and the new token,
// or the token refused (emptied)
CCalDAVCalendarClient::ESyncReport CCalDAVCalendarClient::SyncReport(const cdstring& rurl, cdstrmap& changed, cdstrset& removed, cdstring& synctoken, bool handle_errors)
{
	// Create WebDAV report
	std::unique_ptr<http::webdav::CWebDAVSyncReport> request(new http::webdav::CWebDAVSyncReport(this, rurl, synctoken));
	http::CHTTPOutputDataString dout;
	request->SetOutput(&dout);
	
	// Process it
	RunSession(request.get());
	
	// If its a 207 we want to parse the XML
	if (request->GetStatusCode() == http::webdav::eStatus_MultiStatus)
	{
		http::webdav::CWebDAVSyncReportParser parser(changed, removed, synctoken);
		parser.ParseData(dout.GetData());
		return eSyncReportDone;
	}
	else if (request->GetStatusCode()/100 == 4)	// 4xx code
	{
		// Check for DAV:error/DAV:invalid-sync-token
		http::webdav::CWebDAVErrorResponseParser parser;
		parser.ParseData(dout.GetData());
		if (parser.HasElement(cElement_valid_sync_token))
		{
			synctoken.clear();
			return eSyncReportInvalidToken;
		}
	}

	if (handle_errors)
		HandleHTTPError(request.get());
	return eSyncReportFailed;
}

void CCalDAVCalendarClient::_GetComponentInfo(const CCalendarStoreNode& node, iCal::CICalendar& cal, cdstrmap& comps)
{
	// The events' ETags read in the background (async plan 9.8, step 2)
	CCalendarPrepared* prepared = Prepared(node);
	if ((prepared != NULL) && prepared->mHasEvents)
	{
		comps = prepared->mEvents;
		prepared->mHasEvents = false;
		prepared->mUsed++;
		return;
	}
	if (prepared != NULL)
		prepared->mLive++;

	// Start UI action
	StINETClientAction _action(this, "Status::Calendar::Reading", "Error::Calendar::OSErrReadCalendar", "Error::Calendar::NoBadReadCalendar", node.GetName());

	// Policy:
	//
	// Do PROPFIND Depth 1 to get all enclosed items
	// Extract HREFs for each item
	// Get each item found and parse into calendar one at a time whilst caching HREF
	ComponentInfo(node.GetName(), comps, true);
}

// PROPFIND Depth 1: each event's name and ETag
bool CCalDAVCalendarClient::ComponentInfo(const cdstring& name, cdstrmap& comps, bool handle_errors)
{
	// Create WebDAV propfind
	cdstring rurl = name;
	rurl.EncodeURL('/');
	xmllib::XMLNameList props;
	props.push_back(http::webdav::cProperty_getcontentlength);
	props.push_back(http::webdav::cProperty_getcontenttype);
	props.push_back(http::webdav::cProperty_resourcetype);
	props.push_back(http::webdav::cProperty_getetag);
	std::unique_ptr<http::webdav::CWebDAVPropFind> request(new http::webdav::CWebDAVPropFind(this, rurl, http::webdav::eDepth1, props));
	http::CHTTPOutputDataString dout;
	request->SetOutput(&dout);

	// Process it
	RunSession(request.get());

	// If its a 207 we want to parse the XML
	if (request->GetStatusCode() == http::webdav::eStatus_MultiStatus)
	{
		http::webdav::CWebDAVPropFindParser parser;
		parser.ParseData(dout.GetData());
		GetCalendarComponents(name, parser, comps, true);
		return true;
	}

	if (handle_errors)
		HandleHTTPError(request.get());
	return false;
}

void CCalDAVCalendarClient::_AddComponent(const CCalendarStoreNode& node, iCal::CICalendar& cal, const iCal::CICalendarComponent& component)
{
	// Start UI action
	StINETClientAction _action(this, "Status::Calendar::Adding", "Error::Calendar::OSErrAddingToCalendar", "Error::Calendar::NoBadAddingToCalendar", node.GetName());

	// Create new resource via lock NULL
	AddComponent(node, cal, component);
}

void CCalDAVCalendarClient::_ChangeComponent(const CCalendarStoreNode& node, iCal::CICalendar& cal, const iCal::CICalendarComponent& component)
{
	// Start UI action
	StINETClientAction _action(this, "Status::Calendar::Changing", "Error::Calendar::OSErrChangingCalendar", "Error::Calendar::NoBadChangingCalendar", node.GetName());

	// We will assume that we always overwrite the server even if the server copy has changed
	ChangeComponent(node, cal, component);
}

void CCalDAVCalendarClient::_RemoveComponent(const CCalendarStoreNode& node, iCal::CICalendar& cal, const iCal::CICalendarComponent& component)
{
	// Must have valid component URL
	if (component.GetRURL().empty())
		return;

	// Do removal with ETag for conflict detection
	_RemoveComponent(node, cal, component.GetRURL(), component.GetETag());
}

void CCalDAVCalendarClient::_RemoveComponent(const CCalendarStoreNode& node, iCal::CICalendar& cal, const cdstring& comp_rurl, const cdstring& etag)
{
	// Start UI action
	StINETClientAction _action(this, "Status::Calendar::Removing", "Error::Calendar::OSErrRemoveFromCalendar", "Error::Calendar::NoBadRemoveFromCalendar", node.GetName());

	// Must have valid component URL
	if (comp_rurl.empty())
		return;

	// Determine URL
	cdstring rurl = node.GetName();
	rurl.EncodeURL('/');
	rurl += comp_rurl;

	// Create WebDAV DELETE with If-Match for conflict detection
	std::unique_ptr<http::webdav::CWebDAVDelete> request(new http::webdav::CWebDAVDelete(this, rurl));
	request->SetData(etag);

	// Process it
	RunSession(request.get());
	
	// Check response status
	switch(request->GetStatusCode())
	{
	case http::eStatus_OK:
	case http::eStatus_Accepted:
	case http::eStatus_NoContent:
		break;
	case http::webdav::eStatus_MultiStatus:
		break;
	default:
		HandleHTTPError(request.get());
		return;
	}
}

// Read single component from server
void CCalDAVCalendarClient::_ReadComponents(const CCalendarStoreNode& node, iCal::CICalendar& cal, const cdstrvect& rurls)
{
	// Those read in the background parsed (named as the server named them,
	// as a multiget's are: async plan 9.8, step 2); the others read now
	cdstrvect to_read;
	CCalendarPrepared* prepared = Prepared(node);
	for(cdstrvect::const_iterator iter = rurls.begin(); iter != rurls.end(); iter++)
	{
		const std::shared_ptr<CCalendarPrepared::SEvent> event = (prepared != NULL) ? prepared->TakeEvent(*iter) : std::shared_ptr<CCalendarPrepared::SEvent>();
		if (event)
			http::caldav::CCalDAVReportParser::ParseCalendarData(cal, event->mHref, event->mData, event->mETag);
		else
			to_read.push_back(*iter);
	}
	if (to_read.empty())
		return;
	if (prepared != NULL)
		prepared->mLive++;

	// Start UI action
	StINETClientAction _action(this, "Status::Calendar::Reading", "Error::Calendar::OSErrReadCalendar", "Error::Calendar::NoBadReadCalendar", node.GetName());

	// Determine URLs
	cdstrvect hrefs;
	cdstring root_url = node.GetName();
	root_url.EncodeURL('/');
	for(cdstrvect::const_iterator iter = to_read.begin(); iter != to_read.end(); iter++)
	{
		cdstring rurl = root_url;
		rurl += *iter;
		hrefs.push_back(rurl);
	}

	// Read it all in	
	return ReadCalendarComponents(node, hrefs, cal);
}


// Read single component from server
iCal::CICalendarComponent* CCalDAVCalendarClient::_ReadComponent(const CCalendarStoreNode& node, iCal::CICalendar& cal, const cdstring& comp_rurl)
{
	// Read in the background: parsed, named as a GET of it names it (async
	// plan 9.8, step 2)
	CCalendarPrepared* prepared = Prepared(node);
	if (prepared != NULL)
	{
		const std::shared_ptr<CCalendarPrepared::SEvent> event = prepared->TakeEvent(comp_rurl);
		if (event)
			return http::caldav::CCalDAVReportParser::ParseCalendarData(cal, comp_rurl, event->mData, event->mETag);
		prepared->mLive++;
	}

	// Start UI action
	StINETClientAction _action(this, "Status::Calendar::Reading", "Error::Calendar::OSErrReadCalendar", "Error::Calendar::NoBadReadCalendar", node.GetName());

	// Determine URL
	cdstring rurl = node.GetName();
	rurl.EncodeURL('/');
	rurl += comp_rurl;

	// Read it in	
	return ReadCalendarComponent(rurl, cal);
}

#pragma mark ____________________________Schedule

// Get Scheduling Inbox/Outbox URIs
void CCalDAVCalendarClient::_GetScheduleInboxOutbox(const CCalendarStoreNode& node, cdstring& inboxURI, cdstring& outboxURI)
{
	// Policy:
	//
	// Assume we've authenticated at least once so our principal is known and auth sent to the server with the requests.
	//
	// Determine the principal collections set for a suitable URI (/).
	//
	// Run a principal-match report for self returning the inbox/outbox URIs.
	
	// Only if scheduling supported
	if (!HasDAVVersion(eCALDAVsched))
		return;
	
	// Use cached values
	if (mCachedInboxOutbox)
	{
		inboxURI = mCachedInbox;
		outboxURI = mCachedOutbox;
		return;
	}

	// Without a principal (see Initialise) there is no inbox/outbox to find
	if (mPrincipalURI.empty())
		return;

	// Get <DAV:principal-collection-set> property on root URI

	// Start UI action
	StINETClientAction _action(this, "Status::Calendar::Listing", "Error::Calendar::OSErrListCalendars", "Error::Calendar::NoBadListCalendars");

	// Get calendar-home-set from principal resource
	_GetPrincipalDetails(mPrincipalURI);
	inboxURI = mCachedInbox;
	outboxURI = mCachedOutbox;
}

// Run scheduling request
void CCalDAVCalendarClient::_Schedule(const cdstring& outboxURI,
									  const cdstring& originator,
									  const cdstrvect& recipients,
									  const iCal::CICalendar& cal,
									  iCal::CITIPScheduleResultsList& results)
{
	// Start UI action
	StINETClientAction _action(this, "Status::Calendar::Scheduling", "Error::Calendar::OSErrScheduling", "Error::Calendar::NoBadScheduling", outboxURI);

	// Now POST the resource

	// Write calendar file to stream
	std::ostrstream os;
	cal.Generate(os);
	os << std::ends;
	cdstring data;
	data.steal(os.str());

	// Create CalDAV POST (Schedule)
	std::unique_ptr<http::caldav::CCalDAVSchedule> request(new http::caldav::CCalDAVSchedule(this, outboxURI, originator, recipients));
	http::CHTTPInputDataString din(data, "text/calendar; charset=utf-8");
	http::CHTTPOutputDataString dout;
	request->SetData(&din, &dout);

	// Process it
	RunSession(request.get());	
	
	// Check response status
	switch(request->GetStatusCode())
	{
	case http::eStatus_OK:
	case http::eStatus_Created:
	case http::eStatus_NoContent:
		// Do default action
		break;
	default:
		// Handle error and exit here
		HandleHTTPError(request.get());
		return;
	}

	http::caldav::CCalDAVScheduleParser parser(results);
	parser.ParseData(dout.GetData());
}

void CCalDAVCalendarClient::_GetFreeBusyCalendars(cdstrvect& calendars)
{
	// Start UI action
	StINETClientAction _action(this, "Status::Calendar::Scheduling", "Error::Calendar::OSErrScheduling", "Error::Calendar::NoBadScheduling");
	
	// Determine URL
	cdstring rurl = mCachedInbox;
	
	calendars = GetHrefListProperty(rurl, http::caldav::cProperty_schedulefreebusyset);
}

void CCalDAVCalendarClient::_SetFreeBusyCalendars(const cdstrvect& calendars)
{
	
}

#pragma mark ____________________________Others

void CCalDAVCalendarClient::AddComponent(const CCalendarStoreNode& node, iCal::CICalendar& cal, const iCal::CICalendarComponent& component)
{
	// Create new resource via lock NULL
	
	// Policy:
	//
	// Generate new unique URL for component
	// Get LOCK NULL on that - if it exists, regenerate unique URL
	// Once we have the lock, PUT it to create it
	// Then unlock
	
	cdstring rurl;
	cdstring lock_token;
	while(true)
	{
		// Generate unqiue RURL
		const_cast<iCal::CICalendarComponent&>(component).GenerateRURL();

		// Determine URL
		rurl = node.GetName();
		rurl.EncodeURL('/');
		rurl += component.GetRURL();

#ifndef ORACLE_FIX_3
		// Do LOCK NULL request (5 minute timeout)
		lock_token = LockResource(rurl, 300, true);

		if (lock_token != "?")
#endif
			break;
	}
	
	// Make sure we got the lock
#ifndef ORACLE_FIX_3
	if (lock_token.empty())
		return;
	
	// Add lock token to list
	mLockTokens.insert(cdstrmap::value_type(rurl, lock_token));
#endif

	// Now PUT the resource
	WriteComponent(node, cal, component, true);

	// Now unlock
#ifndef ORACLE_FIX_3
	UnlockToken(rurl);
#endif
}

void CCalDAVCalendarClient::ChangeComponent(const CCalendarStoreNode& node, iCal::CICalendar& cal, const iCal::CICalendarComponent& component)
{
	// Determine URL
#ifndef ORACLE_FIX_3
	cdstring rurl = node.GetName();
	rurl.EncodeURL('/');
	rurl += component.GetRURL();

	// Lock it
	bool locked = LockToken(rurl, 300);
#endif

	// Now PUT the resource
	WriteComponent(node, cal, component, false);

	// Now unlock
#ifndef ORACLE_FIX_3
	if (locked)
		UnlockToken(rurl);
#endif
}

void CCalDAVCalendarClient::WriteComponent(const CCalendarStoreNode& node, iCal::CICalendar& cal, const iCal::CICalendarComponent& component, bool new_item)
{
	// Determine URL
	cdstring rurl = node.GetName();
	rurl.EncodeURL('/');
	rurl += component.GetRURL();
	cdstring lock_token = GetLockToken(rurl);

	// Now PUT the resource

	// Write calendar file to stream
	std::ostrstream os;
	cal.GenerateOne(os, component);
	os << std::ends;
	cdstring data;
	data.steal(os.str());

	// Create WebDAV PUT
	std::unique_ptr<http::webdav::CWebDAVPut> request(new http::webdav::CWebDAVPut(this, rurl, lock_token));
	http::CHTTPInputDataString din(data, "text/calendar; charset=utf-8");
	http::CHTTPOutputDataString dout;
	
	// Use lock if present, otherwise ETag
	request->SetData(&din, &dout, new_item);

	// Process it
	RunSession(request.get());	
	
	// Check response status
	switch(request->GetStatusCode())
	{
	case http::eStatus_OK:
	case http::eStatus_Created:
	case http::eStatus_NoContent:
		// Do default action
		break;
	default:
		// Handle error and exit here
		HandleHTTPError(request.get());
		return;
	}

	// Get new location
	cdstring location = request->GetResponseHeader(cHeaderLocation);
	if (!location.empty())
	{
		// Check for "redirect" on PUT
		
		// We will assume that we only get redirected to another resource in the same collection
		cdstrvect splits;
		location.split("/", splits);
		cdstring new_path = splits.back();
		if (new_path != component.GetRURL())
		{
			const_cast<iCal::CICalendarComponent&>(component).SetRURL(new_path);
			rurl = node.GetName();
			rurl.EncodeURL('/');
			rurl += component.GetRURL();
		}
	}

	// Update ETag
	if (request->GetNewETag() != NULL)
	{
		cdstring temp(*request->GetNewETag());

		// Handle server bug: ETag value MUST be quoted per HTTP/1.1 3.11
		if (!temp.isquoted())
			temp.quote(true);
		
		const_cast<iCal::CICalendarComponent&>(component).SetETag(temp);
	}
	else
		const_cast<iCal::CICalendarComponent&>(component).SetETag(GetETag(rurl));
	
	const_cast<iCal::CICalendarComponent&>(component).SetChanged(false);
}

void CCalDAVCalendarClient::SizeCalendar_DAV(CCalendarStoreNode& node)
{
	// Create WebDAV propfind
	cdstring rurl = node.GetName();
	rurl.EncodeURL('/');
	xmllib::XMLNameList props;
	props.push_back(http::webdav::cProperty_getcontentlength);
	std::unique_ptr<http::webdav::CWebDAVPropFind> request(new http::webdav::CWebDAVPropFind(this, rurl, http::webdav::eDepth0, props));
	http::CHTTPOutputDataString dout;
	request->SetOutput(&dout);

	// Process it
	RunSession(request.get());

	// If its a 207 we want to parse the XML
	if (request->GetStatusCode() == http::webdav::eStatus_MultiStatus)
	{
		http::webdav::CWebDAVPropFindParser parser;
		parser.ParseData(dout.GetData());

		// Look at each propfind result and determine size of calendar
		for(http::webdav::CWebDAVPropFindParser::CPropFindResults::const_iterator iter = parser.Results().begin(); iter != parser.Results().end(); iter++)
		{
			// Get child element name (decode URL)
			cdstring name((*iter)->GetResource());
			name.DecodeURL();
		
			// Must match rurl
			if (name.compare_end(rurl))
			{
				if ((*iter)->GetTextProperties().count(http::webdav::cProperty_getcontentlength.FullName()) != 0)
				{
					cdstring result = (*(*iter)->GetTextProperties().find(http::webdav::cProperty_getcontentlength.FullName())).second;
					long size = ::strtoul(result.c_str(), NULL, 10);
					node.SetSize(size);
					break;
				}
			}
		}
	}
	else
	{
		HandleHTTPError(request.get());
		return;
	}
}

void CCalDAVCalendarClient::SizeCalendar_HTTP(CCalendarStoreNode& node)
{
	// Create WebDAV HEAD
	cdstring rurl = node.GetName();
	rurl.EncodeURL('/');
	std::unique_ptr<http::webdav::CWebDAVGet> request(new http::webdav::CWebDAVGet(this, rurl, true));
	http::CHTTPOutputDataString dout;
	request->SetData(&dout);

	// Process it
	RunSession(request.get());
	
	// Check response status
	switch(request->GetStatusCode())
	{
	case http::eStatus_OK:
		// Do default action
		break;
	default:
		// Handle error and exit here
		HandleHTTPError(request.get());
		return;
	}

	// Grab size from response
	node.SetSize(request->GetContentLength());
}

// Return the encoded url for the node
cdstring CCalDAVCalendarClient::GetRURL(const CCalendarStoreNode* node, bool abs) const
{
	if (node->IsProtocol())
		return abs ? mBaseURL : mBaseRURL;
	else
		return GetRURL(node->GetName(), node->IsDirectory(), abs);
}

// Return the encoded url for the node
cdstring CCalDAVCalendarClient::GetRURL(const cdstring& name, bool directory, bool abs) const
{
	// Determine URL
	cdstring rurl = (abs ? mBaseURL : mBaseRURL);
	if (name.c_str()[0] == '/')
		rurl = "";
	cdstring temp(name);
	temp.EncodeURL('/');
	rurl += temp;

	// CalDAV calendars are collections with no special extensions and should be treated as directories
	if (rurl.empty() || rurl[(cdstring::size_type)(rurl.length() - 1)] != '/')
		rurl += "/";
	
#ifdef ORACLE_FIX_2
	// Oracle server currently uses separate collections with the calendar
	if (!directory && (mBaseURL.find("caldavlinux.oracle.com") != cdstring::npos))
		rurl += "events/";
#endif
	
	return rurl;
}
