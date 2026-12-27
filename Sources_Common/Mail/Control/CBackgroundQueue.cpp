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

#include "CBackgroundQueue.h"

#include "AppScope.h"
#include "Blocking.h"
#include "IoContext.h"
#include "MainLoop.h"
#include "MainThread.h"
#include "MxExecution.h"
#include "ThreadStop.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <exception>
#include <list>
#include <thread>
#include <vector>

namespace async = mulberry::async;

namespace
{

CBackgroundQueue::WaitFunction	sWait;

// One work running: its thread, its stop, and whether it is over
struct SRun
{
	std::stop_source					mStop;
	std::shared_ptr<async::IoContext>	mIo;
	std::shared_ptr<std::atomic<bool>>	mFinished = std::make_shared<std::atomic<bool>>(false);
};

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

} // namespace

// One job asked.  Main thread only, but for what its thread reads (its work,
// its abort, its run's stop and flag)
struct SEntry
{
	enum EState
	{
		eWaiting,						// for its owner's turn, or a place
		eRunning,						// its work runs (mRun)
		eApplying						// its work over, its apply to come
	};

	const void*					mOwner = nullptr;
	CBackgroundQueue::SJob		mJob;
	EState						mState = eWaiting;
	std::shared_ptr<SRun>		mRun;
	bool						mAgain = false;	// asked again while it ran: again after
};

struct CBackgroundQueue::SState : std::enable_shared_from_this<CBackgroundQueue::SState>
{
	std::list<std::shared_ptr<SEntry>>	mEntries;		// waiting, running or applying, in order
	unsigned int						mSuspended = 0;

	// Asked: one job waiting, or again after the one running or applying
	void Add(const void* owner, const CBackgroundQueue::SJob& job)
	{
		for (const std::shared_ptr<SEntry>& entry : mEntries)
		{
			if ((entry->mOwner != owner) || (entry->mJob.mKey != job.mKey))
				continue;
			if (entry->mState != SEntry::eWaiting)
				entry->mAgain = true;
			return;
		}

		std::shared_ptr<SEntry> entry = std::make_shared<SEntry>();
		entry->mOwner = owner;
		entry->mJob = job;
		mEntries.push_back(entry);
		StartNext();
	}

	bool Listed(const std::shared_ptr<SEntry>& entry) const
	{
		return std::find(mEntries.begin(), mEntries.end(), entry) != mEntries.end();
	}

	bool OwnerRunning(const void* owner) const
	{
		for (const std::shared_ptr<SEntry>& entry : mEntries)
		{
			if ((entry->mOwner == owner) && (entry->mState == SEntry::eRunning))
				return true;
		}
		return false;
	}

	unsigned int Running() const
	{
		unsigned int count = 0;
		for (const std::shared_ptr<SEntry>& entry : mEntries)
		{
			if (entry->mState == SEntry::eRunning)
				count++;
		}
		return count;
	}

	// Its work over (done, or stopped and waited for): its thread joined later
	// (not from its own completion)
	static void Ended(const std::shared_ptr<SEntry>& entry)
	{
		std::shared_ptr<SRun> run;
		run.swap(entry->mRun);
		if (!run)
			return;
		std::shared_ptr<async::IoContext> io;
		io.swap(run->mIo);
		if (io)
			async::PostToMain([io]() {});
	}

	// Its works waited for until over (not after quit: work never started then
	// never sets its flag)
	static void WaitFinished(const std::vector<std::shared_ptr<SRun>>& runs)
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

	void StartNext()
	{
		if (mSuspended > 0)
			return;
		for (const std::shared_ptr<SEntry>& entry : std::list<std::shared_ptr<SEntry>>(mEntries))
		{
			if (Running() >= CBackgroundQueue::cMaxRunning)
				break;
			if (!Listed(entry) || (entry->mState != SEntry::eWaiting) || OwnerRunning(entry->mOwner))
				continue;
			Begin(entry);
		}
	}

	// Its part before, then its work on a thread of its own
	void Begin(const std::shared_ptr<SEntry>& entry)
	{
		bool go = false;
		try
		{
			go = !entry->mJob.mBefore || entry->mJob.mBefore();
		}
		catch (...)
		{
			async::ReportException(std::current_exception());
		}
		if (!go)
		{
			mEntries.remove(entry);
			Run(entry->mJob.mDropped);
			return;
		}

		std::shared_ptr<SRun> run = std::make_shared<SRun>();
		run->mIo = std::make_shared<async::IoContext>("background work");
		entry->mRun = run;
		entry->mState = SEntry::eRunning;

		const std::function<void(std::stop_token)> work = entry->mJob.mWork;
		const std::function<void()> abort = entry->mJob.mAbort;
		const std::stop_token stop = run->mStop.get_token();
		const std::shared_ptr<std::atomic<bool>> finished = run->mFinished;
		const std::weak_ptr<SState> weak = shared_from_this();
		auto chain = mx::starts_on(run->mIo->GetScheduler(), async::Blocking(
			[work, abort, stop, finished](std::stop_token scope_stop)
			{
				// Set last, after the stop callbacks are gone (WaitFinished)
				struct SetFinished
				{
					std::atomic<bool>& mFlag;
					~SetFinished() { mFlag = true; }
				} set_finished{*finished};

				// Stopped (its owner stopped, a suspension, quitting): aborted,
				// and what waits deep in it ends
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
					if (work && !either.stop_requested())
						work(either.get_token());
				}
				catch (...)
				{
					async::ReportException(std::current_exception());
				}
			}))
			| mx::upon_error([](std::exception_ptr) noexcept {})
			| mx::continues_on(async::Main().GetScheduler())
			| mx::then([weak, entry, run]() noexcept
			{
				try
				{
					const std::shared_ptr<SState> state = weak.lock();
					if (state)
						state->Finished(entry, run);
				}
				catch (...)
				{
					async::ReportException(std::current_exception());
				}
			});
		mx::spawn(std::move(chain), async::AppScope().get_token());
	}

	// Its work over: at once on the main thread, its owner's next job begun;
	// its apply when the main thread is free, unless stopped or suspended
	// meanwhile
	void Finished(const std::shared_ptr<SEntry>& entry, const std::shared_ptr<SRun>& run)
	{
		if (!Listed(entry) || (entry->mRun != run))
			return;
		Ended(entry);
		entry->mState = SEntry::eApplying;
		StartNext();

		const std::weak_ptr<SState> weak = shared_from_this();
		async::PostWhenFree([weak, entry]()
		{
			const std::shared_ptr<SState> state = weak.lock();
			if (!state || !state->Listed(entry) || (entry->mState != SEntry::eApplying))
				return;
			state->mEntries.remove(entry);
			Run(entry->mJob.mApply);

			// Asked again while it ran: again now (once, if its apply asked too)
			if (entry->mAgain)
				state->Add(entry->mOwner, entry->mJob);
		});
	}
};

CBackgroundQueue::CBackgroundQueue()
	: mState(std::make_shared<SState>())
{
}

CBackgroundQueue::~CBackgroundQueue()
{
	// Nothing may leave a destructor
	try
	{
		StopAll();
	}
	catch (...)
	{
		async::ReportException(std::current_exception());
	}
}

void CBackgroundQueue::Add(const void* owner, SJob job)
{
	if (async::InMainThread())
		mState->Add(owner, job);
}

bool CBackgroundQueue::IsBusy(const void* owner, const std::string& key) const
{
	for (const std::shared_ptr<SEntry>& entry : mState->mEntries)
	{
		if ((entry->mOwner == owner) && (entry->mJob.mKey == key))
			return true;
	}
	return false;
}

void CBackgroundQueue::StopOwner(const void* owner)
{
	if (!async::InMainThread())
		return;

	// Out of the list first: nothing else finds them while they are waited for
	std::vector<std::shared_ptr<SEntry>> entries;
	for (const std::shared_ptr<SEntry>& entry : std::list<std::shared_ptr<SEntry>>(mState->mEntries))
	{
		if (entry->mOwner != owner)
			continue;
		mState->mEntries.remove(entry);
		entries.push_back(entry);
	}

	// The running one aborted (its stop callback) and waited for
	std::vector<std::shared_ptr<SRun>> runs;
	for (const std::shared_ptr<SEntry>& entry : entries)
	{
		if ((entry->mState == SEntry::eRunning) && entry->mRun)
		{
			entry->mRun->mStop.request_stop();
			runs.push_back(entry->mRun);
		}
	}
	if (!runs.empty())
		SState::WaitFinished(runs);
	for (const std::shared_ptr<SEntry>& entry : entries)
	{
		SState::Ended(entry);
		Run(entry->mJob.mDropped);
	}
	mState->StartNext();
}

void CBackgroundQueue::StopAll()
{
	if (!async::InMainThread())
		return;
	std::vector<const void*> owners;
	for (const std::shared_ptr<SEntry>& entry : mState->mEntries)
	{
		if (std::find(owners.begin(), owners.end(), entry->mOwner) == owners.end())
			owners.push_back(entry->mOwner);
	}

	// None begun while they are stopped
	mState->mSuspended++;
	for (const void* owner : owners)
		StopOwner(owner);
	mState->mSuspended--;
}

void CBackgroundQueue::SetWait(WaitFunction wait)
{
	sWait = std::move(wait);
}

CBackgroundQueue::StSuspend::StSuspend(CBackgroundQueue& queue)
	: mQueue(queue)
{
	if (!async::InMainThread())
		return;
	SState& state = *mQueue.mState;
	state.mSuspended++;

	// Each work running: aborted, waited for, its job waiting again
	std::vector<std::shared_ptr<SEntry>> running;
	std::vector<std::shared_ptr<SRun>> runs;
	for (const std::shared_ptr<SEntry>& entry : state.mEntries)
	{
		if ((entry->mState != SEntry::eRunning) || !entry->mRun)
			continue;
		entry->mRun->mStop.request_stop();
		running.push_back(entry);
		runs.push_back(entry->mRun);
	}
	if (running.empty())
		return;
	SState::WaitFinished(runs);
	for (size_t i = 0; i < running.size(); i++)
	{
		const std::shared_ptr<SEntry>& entry = running[i];
		if (!state.Listed(entry) || (entry->mRun != runs[i]))
			continue;
		SState::Ended(entry);
		entry->mState = SEntry::eWaiting;
	}
}

CBackgroundQueue::StSuspend::~StSuspend()
{
	if (!async::InMainThread())
		return;
	SState& state = *mQueue.mState;
	if ((state.mSuspended == 0) || (--state.mSuspended > 0))
		return;

	// Nothing may leave a destructor (a work creates a thread)
	try
	{
		state.StartNext();
	}
	catch (...)
	{
		async::ReportException(std::current_exception());
	}
}
