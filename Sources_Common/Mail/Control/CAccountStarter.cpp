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

#include "CAccountStarter.h"

#include "AppScope.h"
#include "Blocking.h"
#include "IoContext.h"
#include "MainLoop.h"
#include "MainThread.h"
#include "MxExecution.h"
#include "ThreadStop.h"

#include "CServerLogons.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <exception>
#include <list>
#include <memory>
#include <thread>
#include <vector>

namespace async = mulberry::async;

namespace
{

// One connect: its thread, its stop, and whether its work is over
struct SRun
{
	std::stop_source					mStop;
	std::shared_ptr<async::IoContext>	mIo;
	std::shared_ptr<std::atomic<bool>>	mFinished = std::make_shared<std::atomic<bool>>(false);
};

// One account's start.  Main thread only, but for what its thread reads
// (the parts it runs, its run's stop and flag)
struct SEntry
{
	enum EState
	{
		eQueued,						// waiting for a place
		eConnecting,					// its connect runs (mRun)
		eConnected						// its connect over, to be installed
	};

	const CINETProtocol*		mAccount = nullptr;
	CAccountStarter::SStart		mParts;
	EState						mState = eQueued;
	std::shared_ptr<SRun>		mRun;
};

std::list<std::shared_ptr<SEntry>>	sEntries;		// handed over, not installed nor stopped, in order
unsigned int						sSuspended = 0;
CAccountStarter::WaitFunction		sWait;

std::shared_ptr<SEntry> Find(const CINETProtocol* account)
{
	for (const std::shared_ptr<SEntry>& entry : sEntries)
	{
		if (entry->mAccount == account)
			return entry;
	}
	return std::shared_ptr<SEntry>();
}

bool Listed(const std::shared_ptr<SEntry>& entry)
{
	return std::find(sEntries.begin(), sEntries.end(), entry) != sEntries.end();
}

unsigned int Connecting()
{
	unsigned int count = 0;
	for (const std::shared_ptr<SEntry>& entry : sEntries)
	{
		if (entry->mState == SEntry::eConnecting)
			count++;
	}
	return count;
}

// A part run, its exception reported (logged), never further
void Run(const std::function<void()>& part)
{
	if (!part)
		return;
	try
	{
		part();
	}
	catch (...)
	{
		async::ReportException(std::current_exception());
	}
}

// The main thread waits until done()
void WaitUntil(const std::function<bool()>& done)
{
	if (done())
		return;
	if (sWait)
		sWait(done);
	else
	{
		while (!done())
			std::this_thread::sleep_for(std::chrono::milliseconds(20));
	}
}

// Its run's work over: waited for until its flag is set (not after quit:
// work never started then never sets it)
void WaitFinished(const std::vector<std::shared_ptr<SRun>>& runs)
{
	WaitUntil([&runs]()
	{
		if (async::Main().IsFinished())
			return true;
		for (const std::shared_ptr<SRun>& run : runs)
		{
			if (!run->mFinished->load())
				return false;
		}
		return true;
	});
}

void StartNext();
void Finished(const std::shared_ptr<SEntry>& entry, const std::shared_ptr<SRun>& run);

// A connect over (its work done, or stopped and waited for): its thread
// joined later (not from its own completion), its server's logon given back
void Ended(const std::shared_ptr<SEntry>& entry)
{
	std::shared_ptr<SRun> run;
	run.swap(entry->mRun);
	if (!run)
		return;
	std::shared_ptr<async::IoContext> io;
	io.swap(run->mIo);
	if (io)
		async::PostToMain([io]() {});
	CServerLogons::Give(entry->mParts.mServer);
	entry->mState = SEntry::eConnected;
}

// Its connect started on a thread of its own; anyway: beyond the limits (a
// start waited for).  False: its mBefore failed, the start stopped
bool Connect(const std::shared_ptr<SEntry>& entry, bool anyway)
{
	// Its part before (the server changed: the connection closed first)
	try
	{
		if (entry->mParts.mBefore)
			entry->mParts.mBefore();
	}
	catch (...)
	{
		async::ReportException(std::current_exception());
		sEntries.remove(entry);
		Run(entry->mParts.mStopped);
		return false;
	}

	CServerLogons::Take(entry->mParts.mServer, anyway);
	std::shared_ptr<SRun> run = std::make_shared<SRun>();
	run->mIo = std::make_shared<async::IoContext>("account start");
	entry->mRun = run;
	entry->mState = SEntry::eConnecting;

	const std::function<void(std::stop_token)> connect = entry->mParts.mConnect;
	const std::function<void()> abort = entry->mParts.mAbort;
	const std::stop_token stop = run->mStop.get_token();
	const std::shared_ptr<std::atomic<bool>> finished = run->mFinished;
	auto work = mx::starts_on(run->mIo->GetScheduler(), async::Blocking(
		[connect, abort, stop, finished](std::stop_token scope_stop)
		{
			// Set last, after the stop callbacks are gone (WaitFinished)
			struct SetFinished
			{
				std::atomic<bool>& mFlag;
				~SetFinished() { mFlag = true; }
			} set_finished{*finished};

			// Stopped (its account logging off, the preferences, quitting):
			// the connection aborted, and what waits deep in it ends
			std::stop_source either;
			auto stopping = [&either, &abort]()
			{
				either.request_stop();
				if (abort)
					abort();
			};
			std::stop_callback quitting(scope_stop, stopping);
			std::stop_callback stopped(stop, stopping);
			async::StThreadStop thread_stop(either.get_token());
			try
			{
				if (connect && !either.stop_requested())
					connect(either.get_token());
			}
			catch (...)
			{
				async::ReportException(std::current_exception());
			}
		}))
		| mx::upon_error([](std::exception_ptr) noexcept {})
		| mx::continues_on(async::Main().GetScheduler())
		| mx::then([entry, run]() noexcept
		{
			try
			{
				Finished(entry, run);
			}
			catch (...)
			{
				async::ReportException(std::current_exception());
			}
		});
	mx::spawn(std::move(work), async::AppScope().get_token());
	return true;
}

// Installed (once): out of the list, the next starts woken first, then its
// part
void Install(const std::shared_ptr<SEntry>& entry)
{
	sEntries.remove(entry);
	CServerLogons::Wake();
	Run(entry->mParts.mInstall);
}

// Its thread's work over (async plan 9.8, step 2a): at once on the main
// thread, its place given back and the next connects begun (light work: their
// part before), unless a Wait, a Stop or a suspension did it; then installed
// when the main thread is free, if still connected and listed (a suspension
// may have kept it connected, done its bookkeeping itself)
void Finished(const std::shared_ptr<SEntry>& entry, const std::shared_ptr<SRun>& run)
{
	if (Listed(entry) && (entry->mRun == run))
	{
		Ended(entry);
		CServerLogons::Wake();
	}
	async::PostWhenFree([entry]()
	{
		if (Listed(entry) && (entry->mState == SEntry::eConnected))
			Install(entry);
	});
}

void StartNext()
{
	if (sSuspended > 0)
		return;
	for (const std::shared_ptr<SEntry>& entry : std::list<std::shared_ptr<SEntry>>(sEntries))
	{
		if (Connecting() >= CAccountStarter::cMaxRunning)
			break;
		if (!Listed(entry) || (entry->mState != SEntry::eQueued))
			continue;
		if (CServerLogons::Running(entry->mParts.mServer) >= CServerLogons::cMaxPerServer)
			continue;
		Connect(entry, false);
	}
}

} // namespace

bool CAccountStarter::Start(const CINETProtocol* account, SStart start)
{
	if (!async::InMainThread() || Find(account))
		return false;

	// Woken when a logon of their server is over (once)
	static const bool sWaiting = []()
	{
		CServerLogons::SetWaiting(CServerLogons::eAccountStarts, []() { StartNext(); });
		return true;
	}();
	(void) sWaiting;

	std::shared_ptr<SEntry> entry = std::make_shared<SEntry>();
	entry->mAccount = account;
	entry->mParts = std::move(start);
	sEntries.push_back(entry);
	StartNext();
	return true;
}

bool CAccountStarter::IsStarting(const CINETProtocol* account)
{
	return async::InMainThread() && Find(account);
}

bool CAccountStarter::Wait(const CINETProtocol* account)
{
	if (!async::InMainThread())
		return false;
	std::shared_ptr<SEntry> entry = Find(account);
	if (!entry)
		return false;

	// Waiting for a place: begun now (not while suspended: the accounts are
	// being replaced; it stays handed over, the caller sees it not ready)
	if (entry->mState == SEntry::eQueued)
	{
		if (sSuspended > 0)
			return true;
		if (!Connect(entry, true))
			return true;
	}

	// Its connect waited for: dialogs and tasks run meanwhile (it may be
	// stopped or installed by them)
	if (entry->mState == SEntry::eConnecting)
	{
		const std::shared_ptr<SRun> run = entry->mRun;
		WaitFinished({run});
		if (!Listed(entry))
			return true;
		if ((entry->mRun == run) && run->mFinished->load())
			Ended(entry);
	}

	// Installed here
	if (Listed(entry) && (entry->mState == SEntry::eConnected))
		Install(entry);
	return true;
}

void CAccountStarter::Stop(const CINETProtocol* account)
{
	if (!async::InMainThread())
		return;
	std::shared_ptr<SEntry> entry = Find(account);
	if (!entry)
		return;

	// Out of the list first: nothing else finds it while it is waited for
	sEntries.remove(entry);
	switch (entry->mState)
	{
	case SEntry::eQueued:
		break;

	case SEntry::eConnecting:
		{
			// Aborted (its stop callback), its work waited for
			const std::shared_ptr<SRun> run = entry->mRun;
			run->mStop.request_stop();
			WaitFinished({run});
			Ended(entry);
			Run(entry->mParts.mClose);
		}
		break;

	case SEntry::eConnected:
		Run(entry->mParts.mClose);
		break;
	}
	Run(entry->mParts.mStopped);
	CServerLogons::Wake();
}

void CAccountStarter::Stop(const std::vector<const CINETProtocol*>& accounts)
{
	if (!async::InMainThread())
		return;

	// No start begun while they are stopped (each stop frees a place)
	sSuspended++;
	for (const CINETProtocol* account : accounts)
		Stop(account);
	sSuspended--;
	StartNext();
}

void CAccountStarter::StopAll()
{
	if (!async::InMainThread())
		return;
	std::vector<const CINETProtocol*> accounts;
	for (const std::shared_ptr<SEntry>& entry : sEntries)
		accounts.push_back(entry->mAccount);
	Stop(accounts);
}

void CAccountStarter::SetWait(WaitFunction wait)
{
	sWait = std::move(wait);
}

CAccountStarter::StSuspend::StSuspend()
{
	if (!async::InMainThread())
		return;
	sSuspended++;

	// Each connect over already (its completion to come): connected, kept;
	// each one running: aborted (its stop callback)
	std::vector<std::shared_ptr<SEntry>> connecting;
	std::vector<std::shared_ptr<SRun>> runs;
	for (const std::shared_ptr<SEntry>& entry : sEntries)
	{
		if (entry->mState != SEntry::eConnecting)
			continue;
		if (entry->mRun->mFinished->load())
		{
			Ended(entry);
			continue;
		}
		entry->mRun->mStop.request_stop();
		connecting.push_back(entry);
		runs.push_back(entry->mRun);
	}
	if (connecting.empty())
		return;

	// Their work waited for (dialogs and tasks run meanwhile: an account may
	// be stopped, or log off), their connections closed, and back to wait for
	// a place
	WaitFinished(runs);
	for (size_t i = 0; i < connecting.size(); i++)
	{
		const std::shared_ptr<SEntry>& entry = connecting[i];
		if (!Listed(entry) || (entry->mRun != runs[i]))
			continue;
		Ended(entry);
		Run(entry->mParts.mClose);
		entry->mState = SEntry::eQueued;
	}
}

CAccountStarter::StSuspend::~StSuspend()
{
	if (!async::InMainThread() || (sSuspended == 0))
		return;
	if (--sSuspended > 0)
		return;

	// Nothing may leave a destructor (a connect creates a thread)
	try
	{
		StartNext();
	}
	catch (...)
	{
		async::ReportException(std::current_exception());
	}
}
