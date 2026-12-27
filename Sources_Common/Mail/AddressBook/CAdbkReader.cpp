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

#include "CAdbkReader.h"

#include "CAdbkClient.h"
#include "CAdbkPrepared.h"
#include "CAdbkProtocol.h"
#include "CAddressBook.h"
#include "CAddressBookManager.h"
#include "CBackgroundQueue.h"
#include "CLog.h"
#include "CLogonRetry.h"
#include "CTimingLog.h"
#include "MainThread.h"

#include <atomic>
#include <chrono>
#include <cstdint>
#include <map>
#include <string>

namespace async = mulberry::async;

namespace
{

// An account's connection for the reads (a clone of its client), opened and
// logged on on its thread at its first use; replaced by a new one after it
// was aborted (a stop, a suspension) or lost (no network)
struct SConnection
{
	std::unique_ptr<CAdbkClient>	mClient;
	bool							mOpened = false;	// its thread only
	std::atomic<bool>				mBroken{false};
};

// One read: written on the main thread before its work, by its thread during
// it, read on the main thread after
struct SRead
{
	std::shared_ptr<SConnection>	mConnection;
	std::shared_ptr<CAdbkPrepared>	mPrepared;
	cdstring						mName;				// the address book's name (its path)
	uint32_t						mEdits = 0;			// its edit count then
	bool							mLost = false;		// no network
	bool							mDelivered = false;	// its requester answered (main thread)
};

// A requester's pending read: its ticket (a newer read replaces it), what
// opens the address book
struct SRequest
{
	uint64_t								mTicket = 0;
	std::function<void(CAddressBook*)>		mOpen;
};

CBackgroundQueue& Queue()
{
	static CBackgroundQueue sQueue;
	return sQueue;
}

std::map<const CAdbkProtocol*, std::shared_ptr<SConnection>>& Connections()
{
	static std::map<const CAdbkProtocol*, std::shared_ptr<SConnection>> sConnections;
	return sConnections;
}

std::map<const void*, SRequest>& Requests()
{
	static std::map<const void*, SRequest> sRequests;
	return sRequests;
}

uint64_t sNextTicket = 0;

std::shared_ptr<SConnection> Connection(const CAdbkProtocol* proto)
{
	std::shared_ptr<SConnection>& connection = Connections()[proto];
	if (!connection || connection->mBroken)
	{
		connection = std::make_shared<SConnection>();
		connection->mClient.reset(proto->NewReadConnection());
	}
	return connection;
}

std::string TimingAdbk(const cdstring& name)
{
	return timinglog::Enabled() ? std::string("address book \"") + name.c_str() + "\"" : std::string();
}

// The address book of this account name, if it is still there (main thread)
CAddressBook* FindAdbk(const cdstring& account_name)
{
	return (CAddressBookManager::sAddressBookManager != NULL) ?
			const_cast<CAddressBook*>(CAddressBookManager::sAddressBookManager->GetNode(account_name)) : NULL;
}

// A requester answered, once, if it still wants this read (main thread, when
// it is free).  stopped: its read stopped (nothing to open); read: what was
// read (NULL: opened as before)
void Deliver(const void* requester, uint64_t ticket, const cdstring& account_name, const std::shared_ptr<SRead>& read, bool stopped)
{
	std::map<const void*, SRequest>::iterator found = Requests().find(requester);
	if ((found == Requests().end()) || (found->second.mTicket != ticket))
		return;
	const std::function<void(CAddressBook*)> open = std::move(found->second.mOpen);
	Requests().erase(found);

	// Quitting: nothing to open
	if (CAddressBookManager::sAddressBookManager == NULL)
		return;
	CAddressBook* adbk = stopped ? NULL : FindAdbk(account_name);
	try
	{
		// What was read used only for the same address book, closed and
		// unchanged since, its account still logged on; otherwise opened as
		// before (read there)
		CAdbkProtocol* proto = (adbk != NULL) ? adbk->GetProtocol() : NULL;
		if ((adbk == NULL) || !read || read->mLost || !read->mPrepared || adbk->IsOpen() ||
			(adbk->GetEdits() != read->mEdits) || (proto == NULL) || !proto->IsLoggedOn())
		{
			if ((adbk != NULL) && read && timinglog::Enabled())
				timinglog::Write("net", "address book read not used", std::chrono::steady_clock::duration::zero(),
					TimingAdbk(read->mName) + (read->mLost ? ": no network, read here" : ": changed or opened meanwhile, read here"));
			open(adbk);
			return;
		}

		timinglog::Scope timing("net", "address book read applied");
		struct StPrepared
		{
			CAdbkProtocol*	mProto;
			~StPrepared() { mProto->SetPrepared(std::shared_ptr<CAdbkPrepared>()); }
		} prepared_now{proto};
		proto->SetPrepared(read->mPrepared);
		open(adbk);
		if (timinglog::Enabled())
			timing.SetDetails(TimingAdbk(read->mName) + ": " + std::to_string(read->mPrepared->mUsed) + " answers used, " +
				std::to_string(read->mPrepared->mLive) + " requests sent");
	}
	catch (...)
	{
		CLOG_LOGCATCH(...);
	}
}

} // namespace

bool CAdbkReader::CanRead(const CAddressBook* adbk)
{
	return async::InMainThread() && (adbk != NULL) && (adbk->GetProtocol() != NULL) &&
			adbk->GetProtocol()->CanReadInBackground(adbk);
}

void CAdbkReader::Read(CAddressBook* adbk, const void* requester, std::function<void(CAddressBook*)> open)
{
	if (!CanRead(adbk))
		return;
	CAdbkProtocol* proto = adbk->GetProtocol();
	const cdstring account_name = adbk->GetAccountName();
	const uint64_t ticket = ++sNextTicket;

	// A newer read of this requester replaces its older one (never answered)
	SRequest& request = Requests()[requester];
	request.mTicket = ticket;
	request.mOpen = std::move(open);

	const std::shared_ptr<SRead> read = std::make_shared<SRead>();
	read->mName = adbk->GetName();

	CBackgroundQueue::SJob job;
	job.mKey = std::string(account_name.c_str()) + " " + std::to_string(ticket);

	// Main thread, when it begins: still wanted, the address book found
	// again, closed, readable in the background; otherwise opened as before
	// (or not: gone), when the main thread is free
	job.mBefore = [proto, account_name, requester, ticket, read]()
	{
		std::map<const void*, SRequest>::const_iterator found = Requests().find(requester);
		if ((found == Requests().end()) || (found->second.mTicket != ticket))
			return false;
		CAddressBook* again = FindAdbk(account_name);
		const bool possible = (again != NULL) && !again->IsOpen() && proto->CanReadInBackground(again);
		if (possible)
			read->mConnection = Connection(proto);
		if (!possible || !read->mConnection->mClient)
		{
			if (possible)
				Connections().erase(proto);
			read->mDelivered = true;
			async::PostWhenFree([requester, ticket, account_name]()
			{
				Deliver(requester, ticket, account_name, std::shared_ptr<SRead>(), false);
			});
			return false;
		}
		read->mPrepared = std::make_shared<CAdbkPrepared>();
		read->mEdits = again->GetEdits();
		return true;
	};

	// Its thread: its connection opened and logged on (once), the opening's
	// requests sent ahead, their answers kept
	job.mWork = [read](std::stop_token stop)
	{
		timinglog::Scope timing("net", "address book read (background)");
		CAdbkClient* client = read->mConnection->mClient.get();
		try
		{
			if (!read->mConnection->mOpened)
			{
				client->Open();
				client->Logon();
				read->mConnection->mOpened = true;
			}
			if (!stop.stop_requested())
				read->mLost = (client->PrepareRead(read->mName, *read->mPrepared) == CAdbkClient::eLost);
		}
		catch (const std::exception& ex)
		{
			CLOG_LOGCATCH(std::exception&);

			// No network: read at its opening (its error shown there); another
			// failure: the same
			read->mLost = CLogonRetry::IsNetworkError(ex);
		}
		catch (...)
		{
			CLOG_LOGCATCH(...);
		}

		// Its connection lost: a new one for the next read
		if (read->mLost)
			read->mConnection->mBroken = true;
		if (timinglog::Enabled())
			timing.SetDetails(TimingAdbk(read->mName) + (read->mLost ? ": no network" :
				": " + std::to_string((read->mPrepared->mHasList ? 1 : 0) + (read->mPrepared->mHasReport ? 1 : 0)) + " answers kept"));
	};

	// Any thread, at a stop while it works: its connection aborted (a new one
	// for the next read)
	job.mAbort = [read]()
	{
		if (read->mConnection && read->mConnection->mClient)
		{
			read->mConnection->mBroken = true;
			read->mConnection->mClient->Abort();
		}
	};

	// Main thread, when it is free: the requester's opening, answered from
	// what was kept
	job.mApply = [requester, ticket, account_name, read]()
	{
		read->mDelivered = true;
		Deliver(requester, ticket, account_name, read, false);
	};

	// Main thread: stopped (its account logged off, removed, offline...):
	// nothing to open, the requester told when the main thread is free
	job.mDropped = [requester, ticket, account_name, read]()
	{
		if (read->mDelivered)
			return;
		read->mDelivered = true;
		async::PostWhenFree([requester, ticket, account_name]()
		{
			Deliver(requester, ticket, account_name, std::shared_ptr<SRead>(), true);
		});
	};

	Queue().Add(proto, std::move(job));
}

void CAdbkReader::Cancel(const void* requester)
{
	if (!async::InMainThread())
		return;
	Requests().erase(requester);
}

void CAdbkReader::StopAccount(CAdbkProtocol* proto)
{
	if (!async::InMainThread())
		return;
	Queue().StopOwner(proto);
	Connections().erase(proto);
}

void CAdbkReader::StopAll()
{
	if (!async::InMainThread())
		return;
	Queue().StopAll();
	Connections().clear();
}

struct CAdbkReader::StSuspend::SImpl
{
	CBackgroundQueue::StSuspend	mSuspend{Queue()};
};

CAdbkReader::StSuspend::StSuspend()
	: mImpl(std::make_unique<SImpl>())
{
}

CAdbkReader::StSuspend::~StSuspend()
{
}
