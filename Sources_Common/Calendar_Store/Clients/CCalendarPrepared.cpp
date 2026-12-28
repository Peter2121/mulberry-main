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

#include "CCalendarPrepared.h"

#include "CURL.h"

using namespace calstore;

cdstring calstore::CanonicalEventName(const cdstring& name)
{
	cdstring result(name);
	result.DecodeURL();
	result.EncodeURL('/');
	return result;
}

void CCalendarPrepared::AddEvent(const cdstring& href, const cdstring& etag, const cdstring& data)
{
	std::shared_ptr<SEvent> event = std::make_shared<SEvent>();
	event->mHref = href;
	event->mETag = etag;
	event->mData = data;

	// Its raw last path (as CCalDAVReportParser names the component)
	cdstring raw(href);
	if (href.find('/') != cdstring::npos)
		raw.assign(href, href.rfind('/') + 1, cdstring::npos);

	// Its decoded last path (as the sync report names it)
	const cdstring decoded = CURL(href, true).ToString(CURL::eLastPath);

	mEventsByName[raw] = event;
	mEventsByName[decoded] = event;
	mEventsLeft++;
}

std::shared_ptr<CCalendarPrepared::SEvent> CCalendarPrepared::TakeEvent(const cdstring& name)
{
	std::map<cdstring, std::shared_ptr<SEvent>>::iterator found = mEventsByName.find(name);
	if (found == mEventsByName.end())
		return std::shared_ptr<SEvent>();

	// Taken once: under both its names
	std::shared_ptr<SEvent> event = found->second;
	for (std::map<cdstring, std::shared_ptr<SEvent>>::iterator it = mEventsByName.begin(); it != mEventsByName.end(); )
	{
		if (it->second == event)
			it = mEventsByName.erase(it);
		else
			++it;
	}
	mEventsLeft--;
	mUsed++;
	return event;
}
