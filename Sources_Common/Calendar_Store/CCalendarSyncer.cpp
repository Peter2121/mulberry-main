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

#include "CCalendarSyncer.h"

#include "CBackgroundQueue.h"
#include "CCalendarClient.h"
#include "CCalendarPrepared.h"
#include "CCalendarProtocol.h"
#include "CCalendarStoreManager.h"
#include "CCalendarStoreNode.h"
#include "CLog.h"
#include "CLogonRetry.h"
#include "CMailControl.h"
#include "CTimingLog.h"
#include "MainThread.h"

#include "CICalendar.h"

#include <atomic>
#include <chrono>
#include <map>
#include <string>

using namespace calstore;
namespace async = mulberry::async;

namespace
{

// An account's connection for the preparations (a clone of its client),
// opened and logged on on its thread at its first use; replaced by a new one
// after it was aborted (a stop, a suspension) or lost (no network)
struct SConnection
{
	std::unique_ptr<CCalendarClient>	mClient;
	bool								mOpened = false;	// its thread only
	std::atomic<bool>					mBroken{false};
};

// One sync: written on the main thread before its work, by its thread
// during it, read on the main thread after
struct SSync
{
	std::shared_ptr<SConnection>		mConnection;
	SCalendarSyncData					mData;
	std::shared_ptr<CCalendarPrepared>	mPrepared;
	iCal::CICalendarRef					mCalendar = 0;		// the calendar object it was taken from
	uint32_t							mEdits = 0;			// its edit count then
	bool								mLost = false;		// no network
};

CBackgroundQueue& Queue()
{
	static CBackgroundQueue sQueue;
	return sQueue;
}

std::map<const CCalendarProtocol*, std::shared_ptr<SConnection>>& Connections()
{
	static std::map<const CCalendarProtocol*, std::shared_ptr<SConnection>> sConnections;
	return sConnections;
}

std::shared_ptr<SConnection> Connection(const CCalendarProtocol* proto)
{
	std::shared_ptr<SConnection>& connection = Connections()[proto];
	if (!connection || connection->mBroken)
	{
		connection = std::make_shared<SConnection>();
		connection->mClient.reset(proto->NewSyncConnection());
	}
	return connection;
}

std::string TimingCalendar(const cdstring& name)
{
	return timinglog::Enabled() ? std::string("calendar \"") + name.c_str() + "\"" : std::string();
}

// The calendar of this node, subscribed and active (main thread)
iCal::CICalendar* ActiveCalendar(CCalendarStoreNode* node)
{
	return ((node != NULL) && node->IsActive()) ? node->GetCalendar() : NULL;
}

// An opening's sync over (applied, or not possible): its timezones checked,
// as at an opening read here (CCalendarStoreManager::ActivateNode).  Last: it
// may show an alert
void Opened(CCalendarStoreNode* node, bool check)
{
	if (!check && (node != NULL) && (CCalendarStoreManager::sCalendarStoreManager != NULL))
		CCalendarStoreManager::sCalendarStoreManager->CheckEDST(node);
}

} // namespace

void CCalendarSyncer::Sync(const CCalendarStoreNode& node, bool check)
{
	if (!async::InMainThread())
		return;
	CCalendarProtocol* proto = node.GetProtocol();
	const cdstring account_name = node.GetAccountName();
	const std::shared_ptr<SSync> sync = std::make_shared<SSync>();

	CBackgroundQueue::SJob job;
	job.mKey = account_name.c_str();

	// Main thread, when it begins: the calendar found again, its snapshot;
	// one that cannot be synchronised in the background any more (edits
	// recorded offline, local changes to write, meanwhile) synchronised here,
	// when the main thread is free, as before (SyncWithServer)
	job.mBefore = [proto, account_name, sync, check]()
	{
		CCalendarStoreNode* found = proto->GetNode(account_name);
		iCal::CICalendar* cal = ActiveCalendar(found);
		if (cal == NULL)
			return false;
		if (!proto->CanSyncInBackground(*found, *cal))
		{
			async::PostWhenFree([proto, account_name, check]()
			{
				// Its account may be gone meanwhile
				unsigned long pos = 0;
				if ((CCalendarStoreManager::sCalendarStoreManager == NULL) ||
					!CCalendarStoreManager::sCalendarStoreManager->FindProtocol(proto, pos))
					return;
				CCalendarStoreNode* again = proto->GetNode(account_name);
				iCal::CICalendar* again_cal = ActiveCalendar(again);
				if (again_cal == NULL)
					return;
				try
				{
					if (proto->IsLoggedOn() && proto->SyncWithServer(*again, *again_cal, !check))
						CMailControl::CalendarsChanged();
				}
				catch (...)
				{
					CLOG_LOGCATCH(...);
				}
				Opened(proto->GetNode(account_name), check);
			});
			return false;
		}
		sync->mConnection = Connection(proto);
		sync->mData = proto->SyncData(*found, *cal, !check);
		sync->mPrepared = std::make_shared<CCalendarPrepared>();
		sync->mCalendar = found->GetCalendarRef();
		sync->mEdits = found->GetEdits();
		return true;
	};

	// Its thread: its connection opened and logged on (once), the sync's
	// requests sent ahead, their answers kept
	job.mWork = [sync](std::stop_token stop)
	{
		timinglog::Scope timing("net", "calendar sync (background)");
		CCalendarClient* client = sync->mConnection->mClient.get();
		try
		{
			if (!sync->mConnection->mOpened)
			{
				client->Open();
				client->Logon();
				sync->mConnection->mOpened = true;
			}
			if (!stop.stop_requested())
				sync->mLost = (client->PrepareSync(sync->mData, *sync->mPrepared) == CCalendarClient::eLost);
		}
		catch (const std::exception& ex)
		{
			CLOG_LOGCATCH(std::exception&);

			// No network: nothing to apply; another failure: the sync on the
			// main thread sends its requests and shows the error, as before
			sync->mLost = CLogonRetry::IsNetworkError(ex);
		}
		catch (...)
		{
			CLOG_LOGCATCH(...);
		}

		// Its connection lost: a new one for the next sync
		if (sync->mLost)
			sync->mConnection->mBroken = true;
		if (timinglog::Enabled())
			timing.SetDetails(TimingCalendar(sync->mData.mName) + (sync->mLost ? ": no network" :
				": " + std::to_string(sync->mPrepared->mFastSyncs.size() + sync->mPrepared->EventsLeft() +
									  (sync->mPrepared->mHasCTag ? 1 : 0) + (sync->mPrepared->mHasEvents ? 1 : 0) +
									  (sync->mPrepared->mHasFull ? 1 : 0)) + " answers kept"));
	};

	// Any thread, at a stop while it works: its connection aborted (a new
	// one for the next sync)
	job.mAbort = [sync]()
	{
		if (sync->mConnection && sync->mConnection->mClient)
		{
			sync->mConnection->mBroken = true;
			sync->mConnection->mClient->Abort();
		}
	};

	// Main thread, when it is free: the unchanged check, answered from what
	// was kept; not over a calendar changed meanwhile (synchronised again)
	job.mApply = [proto, account_name, sync, check]()
	{
		CCalendarStoreNode* found = proto->GetNode(account_name);
		iCal::CICalendar* cal = ActiveCalendar(found);
		if (cal == NULL)
			return;
		if (sync->mLost || !proto->IsLoggedOn())
		{
			Opened(found, check);
			return;
		}
		if ((found->GetCalendarRef() != sync->mCalendar) || (found->GetEdits() != sync->mEdits))
		{
			if (timinglog::Enabled())
				timinglog::Write("net", "calendar sync not applied", std::chrono::steady_clock::duration::zero(),
					TimingCalendar(sync->mData.mName) + ": changed meanwhile, synchronised again");
			CCalendarSyncer::Sync(*found, check);
			return;
		}

		{
			timinglog::Scope timing("net", "calendar sync applied");
			bool changed = false;
			try
			{
				changed = proto->ApplyPrepared(*found, *cal, sync->mPrepared, !check);
			}
			catch (...)
			{
				CLOG_LOGCATCH(...);
			}
			if (timinglog::Enabled())
				timing.SetDetails(TimingCalendar(sync->mData.mName) + ": " + (changed ? "changed" : "unchanged") +
					", " + std::to_string(sync->mPrepared->mUsed) + " answers used, " +
					std::to_string(sync->mPrepared->mLive) + " requests sent, " +
					std::to_string(sync->mPrepared->EventsLeft()) + " events left");
			// The calendar views redrawn (they listen to no calendar: only
			// this resets them, as the check thread's changes did)
			if (changed)
				CMailControl::CalendarsChanged();
		}

		// (Found again: a request sent live runs the task queue)
		Opened(proto->GetNode(account_name), check);
	};

	Queue().Add(proto, std::move(job));
}

void CCalendarSyncer::StopAccount(CCalendarProtocol* proto)
{
	if (!async::InMainThread())
		return;
	Queue().StopOwner(proto);
	Connections().erase(proto);
}

void CCalendarSyncer::StopAll()
{
	if (!async::InMainThread())
		return;
	Queue().StopAll();
	Connections().clear();
}

struct CCalendarSyncer::StSuspend::SImpl
{
	CBackgroundQueue::StSuspend	mSuspend{Queue()};
};

CCalendarSyncer::StSuspend::StSuspend()
	: mImpl(std::make_unique<SImpl>())
{
}

CCalendarSyncer::StSuspend::~StSuspend()
{
}
