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
	CWebDAVSession.cpp

	Author:			
	Description:	<describe the CWebDAVSession class here>
*/

#include "CWebDAVSession.h"
#include "CStringUtils.h"		// strtok_r

#include "CHTTPAuthorization.h"
#include "CHTTPAuthorizationBearer.h"
#include "CHTTPDataString.h"
#include "CHTTPRequestResponse.h"
#include "CURL.h"
#include "CWebDAVDefinitions.h"
#include "CWebDAVPropFind.h"

#include <memory>

using namespace webdav; 

CWebDAVSession::CWebDAVSession()
{
	mInitialised = false;
	mVersion = eDAVUnknown;
	mInitialiseStatus = 0;
}

CWebDAVSession::CWebDAVSession(const cdstring& host) :
	CHTTPSession(host)
{
	mInitialised = false;
	mVersion = eDAVUnknown;
	mInitialiseStatus = 0;
}

CWebDAVSession::~CWebDAVSession()
{
}

// Initialise the session by contacting the server and making sure that the base_uri supports DAV
// Also check whether authorization is required.
// OPTIONS first, then (some servers refuse OPTIONS: Google answers 400)
// PROPFIND Depth 0 for the resource type: a 207 Multi-Status shows WebDAV
// even without a DAV header.  A redirect to the same server is followed
// (RFC 6764: /.well-known/carddav leads to the user's principal); the
// address reached is GetInitialisedURI().  quiet: a probe the caller may
// replace by another address: no error shown when the server has nothing
// there (InitialiseFoundNoAddress()), but other failures are (Google's 403
// "API not enabled" must not be hidden behind the 404 of the next address).
bool CWebDAVSession::Initialise(const cdstring& host, const cdstring& base_uri)
{
	return DoInitialise(host, base_uri, false);
}

bool CWebDAVSession::DoInitialise(const cdstring& host, const cdstring& base_uri, bool quiet)
{
	char* strtok_save = NULL;	// for strtok_r: strtok's position is shared by all threads
	// Set host change
	SetHost(host);
	mInitialisedURI = base_uri;
	mInitialiseStatus = 0;
	
	// Loop repeating until we can do it or get a fatal error
	bool first_time = true;
	unsigned long redirects = 0;
	http::CHTTPRequestResponse::ERequestMethod method = CHTTPRequestResponse::eRequest_OPTIONS;
	while(true)
	{
		// OPTIONS, or PROPFIND Depth 0 of the resource type, for the base_uri
		CHTTPOutputDataString sout;
		std::unique_ptr<CHTTPRequestResponse> request;
		if (method == CHTTPRequestResponse::eRequest_PROPFIND)
		{
			xmllib::XMLNameList props;
			props.push_back(cProperty_resourcetype);
			CWebDAVPropFind* propfind = new CWebDAVPropFind(this, mInitialisedURI, eDepth0, props);
			propfind->SetOutput(&sout);
			request.reset(propfind);
		}
		else
		{
			request.reset(new CHTTPRequestResponse(this, method, mInitialisedURI));
			request->SetData(NULL, &sout);
		}
		request->SetSession(this);

		// Add request and process it
		SendRequest(request.get());
		
		// Check response
		if (request->GetStatusCode() == eStatus_Unauthorized)
		{
			// If we had authorization before, then chances are auth details are wrong - so delete and try again with new auth
			if (HasAuthorization())
			{
				// A refused OAuth2 token is not shown: GetAuthorization() refreshes it,
				// and shows the failure when there is nothing more to try
				const bool bearer = dynamic_cast<CHTTPAuthorizationBearer*>(mAuthorization) != NULL;
				delete mAuthorization;
				mAuthorization = NULL;
				
				// Display error so user knows why the prompt occurs again
				if (!bearer && !quiet)
					DisplayHTTPError(request.get());
			}

			// Get authorization object (prompt the user) and redo the request
			cdstrvect hdrs;
			mAuthorization = GetAuthorization(first_time, request->GetResponseHeaders(cHeaderWWWAuthenticate, hdrs));
			
			// Check for auth cancellation
			if (mAuthorization == (CHTTPAuthorization*) -1)
			{
				mAuthorization = NULL;
				mInitialiseStatus = eStatus_Unauthorized;
				return false;
			}

			first_time = false;
			
			// Repeat the request loop with new authorization
			continue;
		}

		// A redirect to the same server: the same request at the new address
		if (request->IsRedirect() && (redirects < 5))
		{
			const cdstring path = SameServerRedirect(request->GetResponseHeader(cHeaderLocation));
			if (!path.empty())
			{
				++redirects;
				mInitialisedURI = path;
				continue;
			}
		}
		
		// Look for success and exit loop for further processing
		if ((request->GetStatusCode() == eStatus_OK) || (request->GetStatusCode() == eStatus_NoContent) || (request->GetStatusCode() == eStatus_MultiStatus))
		{
			// Grab the server string
			if (request->GetResponseHeaders().count(cHeaderServer) != 0)
			{
				SetServerDescriptor((*request->GetResponseHeaders().find(cHeaderServer)).second);
			}
			
			// Now check the response headers for a DAV version (may be more than one)
			mVersion = eDAVUnknown;
			for(cdstrmultimapcasei::const_iterator iter = request->GetResponseHeaders().lower_bound(cHeaderDAV); iter != request->GetResponseHeaders().upper_bound(cHeaderDAV); iter++)
			{
			
				// Get the dav version value
				cdstring dav_version = (*iter).second;

				// Tokenize on commas
				const char* p = ::strtok_r(dav_version.c_str_mod(), ",", &strtok_save);
				while(p != NULL)
				{
					cdstring temp(p);
					temp.trimspace();
					if (temp == cHeaderDAV1)
						mVersion |= eDAV1;
					else if (temp == cHeaderDAV2)
						mVersion |= eDAV2;
					else if (temp == cHeaderDAVbis)
						mVersion |= eDAV2bis;
					else if (temp == cHeaderDAVACL)
						mVersion |= eDAVACL;
					else if (temp == caldav::cHeaderCalendarAccess)
						mVersion |= eCALDAVaccess;
					else if ((temp == caldav::cHeaderCalendarSchedule) || (temp == caldav::cHeaderCalendarAutoSchedule))
						mVersion |= eCALDAVsched;
					else if (temp == carddav::cHeaderAddressBook)
						mVersion |= eCARDDAV;
					
					p = ::strtok_r(NULL, ",", &strtok_save);
				}
			}

			// A Multi-Status answer to PROPFIND is WebDAV, with or without a DAV
			// header (Google sends none)
			if ((mVersion == eDAVUnknown) && (request->GetStatusCode() == eStatus_MultiStatus))
				mVersion |= eDAV1;
			SetServerType(mVersion);

			// Put other strings into capability
			cdstring capa;
			for(cdstrmultimapcasei::const_iterator iter = request->GetResponseHeaders().begin(); iter != request->GetResponseHeaders().end(); iter++)
			{
				if (((*iter).first.compare(cHeaderServer, true) != 0) &&
					((*iter).first.compare(cHeaderDate, true) !=0) &&
					!(*iter).first.compare_start("Content-", true))
				{
					capa += (*iter).first;
					capa += ": ";
					capa += (*iter).second;
					capa += os_endl;
				}
			}
			SetServerCapability(capa);

			// Just assume any version is fine for now
			break;
		}
		else
		{
			if (method == CHTTPRequestResponse::eRequest_OPTIONS)
			{
				method = CHTTPRequestResponse::eRequest_PROPFIND;
				continue;
			}
		}

		
		// If we get here we had some kind of fatal error
		mInitialiseStatus = request->GetStatusCode();
		if (!quiet || !InitialiseFoundNoAddress())
			HandleHTTPError(request.get());
		return false;
	}
	
	mInitialised = true;

	return true;
}

bool CWebDAVSession::InitialiseFoundNoAddress() const
{
	switch (mInitialiseStatus)
	{
	case eStatus_NotFound:
	case eStatus_MethodNotAllowed:
	case eStatus_Gone:
	case eStatus_NotImplemented:
		return true;
	default:
		// A redirect not followed: to another server
		return (mInitialiseStatus >= 300) && (mInitialiseStatus < 400);
	}
}

// The path of a redirect's Location on the same server (an absolute path,
// or a URL whose host is this session's host); empty otherwise
cdstring CWebDAVSession::SameServerRedirect(const cdstring& location) const
{
	if (location.empty())
		return cdstring::null_str;
	if (location.c_str()[0] == '/')
		return location;

	CURL parsed(location);
	if (((parsed.SchemeType() == CURL::eHTTP) || (parsed.SchemeType() == CURL::eHTTPS)) &&
		!parsed.Path().empty() && (parsed.Server() == GetHost()))
		return parsed.Path();
	return cdstring::null_str;
}
