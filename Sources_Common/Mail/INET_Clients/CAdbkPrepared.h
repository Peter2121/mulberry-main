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

// An address book's read prepared in the background (ASYNC-HARMONIZATION-
// PLAN.md 9.8, step 4).  No GUI, no vCard object: built on a thread.
//
// The opening (CAddressBook::Open, CAdbkProtocol::OpenAdbk) runs unchanged on
// the main thread; its client answers its requests from what was prepared
// (CAdbkClient::SetPrepared): each answer once, a request not prepared sent to
// the server as before (a wrong guess costs time, never correctness).

#ifndef __CADBKPREPARED__MULBERRY__
#define __CADBKPREPARED__MULBERRY__

#include "cdstring.h"

#include <cstddef>

class CAdbkPrepared
{
public:
	// The address book they belong to (its name: its path under the account)
	cdstring	mName;

	// Its listing: the PROPFIND Depth 1 answer (207)
	bool		mHasList = false;
	cdstring	mList;

	// Its contacts: the multiget asked (its hrefs) and its answer (207)
	bool		mHasReport = false;
	cdstrvect	mReportHrefs;
	cdstring	mReport;

	// How many answers were taken, and requests sent to the server instead
	std::size_t	mUsed = 0;
	std::size_t	mLive = 0;
};

#endif
