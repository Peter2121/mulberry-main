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

// The calendars' server syncs in the background (ASYNC-HARMONIZATION-PLAN.md
// 9.8, step 2).  No GUI; main thread.
//
// - An open calendar's sync (when it is opened: shown from its cache, or
//   empty without one; at each periodic check): a snapshot taken on the main
//   thread (CCalendarProtocol::SyncData), its requests sent ahead on a
//   connection of its account's own (a clone, kept while the account is
//   logged on), on a thread, their answers kept (CCalendarClient::
//   PrepareSync); then the unchanged check on the main thread when it is
//   free, its client answering from them (CCalendarProtocol::ApplyPrepared:
//   synchronised with its cache, or read whole when its ctag changed).  An
//   account's calendars one after the other (CBackgroundQueue).
// - Not applied when the calendar changed meanwhile (an edit here: its edit
//   count; unsubscribed; another calendar object): synchronised again in the
//   background.  A calendar with edits recorded offline: synchronised here,
//   as before (its uploads need it).  No network: nothing applied (the next
//   check tries again).
// - Its account logging off, removed, going offline or online: its syncs
//   stopped and waited for, its connection deleted (StopAccount).  The
//   preferences replaced: suspended (StSuspend).

#ifndef __CCALENDARSYNCER__MULBERRY__
#define __CCALENDARSYNCER__MULBERRY__

#include <memory>

namespace calstore {

class CCalendarProtocol;
class CCalendarStoreNode;

class CCalendarSyncer
{
public:
	// An open calendar synchronised (main thread); asked again while it runs:
	// again after; its changes announced (CMailControl::CalendarsChanged: the
	// calendar views redrawn).  check: from the periodic check; otherwise at
	// its opening (its timezones checked after it: CCalendarStoreManager::
	// CheckEDST)
	static void Sync(const CCalendarStoreNode& node, bool check);

	// Its account's syncs stopped and waited for, its connection deleted
	// (main thread)
	static void StopAccount(CCalendarProtocol* proto);
	static void StopAll();

	// While it exists, no sync's preparation runs (main thread)
	class StSuspend
	{
	public:
		StSuspend();
		~StSuspend();
		StSuspend(const StSuspend&) = delete;
		StSuspend& operator=(const StSuspend&) = delete;
	private:
		struct SImpl;
		std::unique_ptr<SImpl>	mImpl;
	};
};

}	// namespace calstore

#endif
