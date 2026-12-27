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
	CCalDAVReportParser.h

	Author:			
	Description:	<describe the CCalDAVReportParser class here>
*/

#ifndef CCalDAVReportParser_H
#define CCalDAVReportParser_H

#include "CWebDAVMultiResponseParser.h"

#include "cdstring.h"

using namespace http; 
using namespace webdav; 

namespace iCal
{
	class CICalendar;
	class CICalendarComponent;
}

namespace calstore
{
	class CCalendarPrepared;
}


namespace http {

namespace caldav {

class CCalDAVReportParser: public CWebDAVMultiResponseParser
{
public:
	CCalDAVReportParser(iCal::CICalendar& cal);

	// The events kept raw instead (async plan 9.8, step 2: on a thread, no
	// iCalendar object built)
	explicit CCalDAVReportParser(calstore::CCalendarPrepared& prepared);
	virtual ~CCalDAVReportParser();

	// One event's calendar data parsed into a calendar, named by the last
	// path of its href (main thread): a report's, or one kept raw
	static iCal::CICalendarComponent* ParseCalendarData(iCal::CICalendar& cal, const cdstring& href, const cdstring& data, const cdstring& etag);

protected:
	iCal::CICalendar*				mCalendar;
	calstore::CCalendarPrepared*	mPrepared;

	// Parse the response element down to the properties

	virtual void ParseResponse(const xmllib::XMLNode* response);
	virtual void ParsePropStat(const xmllib::XMLNode* response, const cdstring& href, cdstring& etag);
	virtual void ParseProp(const xmllib::XMLNode* response, const cdstring& href, cdstring& etag);
	
	// Parsing of property elements
	virtual void ParsePropElement(const xmllib::XMLNode* response, const cdstring& href, cdstring& etag);
	
	// Calendar data
	virtual void ParseCalendarData(const xmllib::XMLNode* response, const cdstring& href, const cdstring& etag);

};

}	// namespace caldav

}	// namespace http

#endif	// CCalDAVReportParser_H
