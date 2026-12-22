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

// CMboxEnvelopeLoader: see the header

#include "CMboxEnvelopeLoader.h"

#include "AppScope.h"
#include "Blocking.h"
#include "IoContext.h"
#include "MainLoop.h"
#include "MainThread.h"
#include "MxExecution.h"

#include <algorithm>
#include <map>
#include <stdexcept>
#include <thread>

namespace async = mulberry::async;

std::chrono::milliseconds CMboxEnvelopeLoader::sAbortAfter(10000);

namespace
{

// Every loader (main thread).  Never destroyed: loaders may go at exit
std::vector<CMboxEnvelopeLoader*>& Loaders()
{
	static std::vector<CMboxEnvelopeLoader*>* sLoaders = new std::vector<CMboxEnvelopeLoader*>;
	return *sLoaders;
}

// One I/O context per account, shared by its loaders: the last loader going
// joins its thread (on the main thread).  Never destroyed (exit)
std::map<const void*, std::weak_ptr<async::IoContext> >& AccountContexts()
{
	static std::map<const void*, std::weak_ptr<async::IoContext> >* sContexts = new std::map<const void*, std::weak_ptr<async::IoContext> >;
	return *sContexts;
}

// The trace (never destroyed; set once before any loader)
CMboxEnvelopeLoader::TraceFunction*& TraceSlot()
{
	static CMboxEnvelopeLoader::TraceFunction* sTrace = NULL;
	return sTrace;
}

void Trace(const std::string& what, std::chrono::steady_clock::duration took, const std::string& details)
{
	CMboxEnvelopeLoader::TraceFunction* trace = TraceSlot();
	if ((trace != NULL) && *trace)
		(*trace)(what, took, details);
}

// A background load's steps, for the timing log
std::string StepName(CMboxEnvelopeLoader::EKind kind)
{
	return (kind == CMboxEnvelopeLoader::eReferences) ? "References" : "envelopes";
}

std::string StepsName(const std::vector<CMboxEnvelopeLoader::EKind>& steps)
{
	std::string names;
	for (CMboxEnvelopeLoader::EKind kind : steps)
		names += (names.empty() ? "" : ", ") + StepName(kind);
	return names;
}

std::string ResultName(CMboxEnvelopeLoader::EResult result)
{
	switch (result)
	{
	case CMboxEnvelopeLoader::eDone:		return "done";
	case CMboxEnvelopeLoader::eFailed:		return "failed";
	case CMboxEnvelopeLoader::eNotSent:		return "not sent";
	case CMboxEnvelopeLoader::eStopped:		return "stopped";
	default:								return "not here";
	}
}

std::shared_ptr<async::IoContext> AccountContext(const void* account, const std::string& name)
{
	std::weak_ptr<async::IoContext>& slot = AccountContexts()[account];
	std::shared_ptr<async::IoContext> io = slot.lock();
	if (!io)
	{
		io = std::make_shared<async::IoContext>("envelopes " + name);
		slot = io;
	}
	return io;
}

} // namespace

CMboxEnvelopeLoader::CMboxEnvelopeLoader(IBackend* backend, const void* account, const std::string& account_name, WaitFunction wait)
	: mBackend(backend), mAccount(account), mWait(std::move(wait))
{
	mIo = AccountContext(account, account_name);
	Register();
}

CMboxEnvelopeLoader::~CMboxEnvelopeLoader()
{
	Unregister();

	// Stop() comes first (CMbox::Close); otherwise (a mailbox deleted while
	// open) the I/O work is stopped and waited for here, without running the
	// task queue (a destructor), bounded: its capture never waits for the main
	// thread but for the connection's lock (given up when stopped)
	if (mBatch && !mBatch->mFinished.load())
	{
		mBatch->mStop.request_stop();
		const std::chrono::steady_clock::time_point limit = std::chrono::steady_clock::now() + std::chrono::seconds(35);
		while (!mBatch->mFinished.load() && !async::Main().IsFinished() && (std::chrono::steady_clock::now() < limit))
			std::this_thread::sleep_for(std::chrono::milliseconds(10));
	}

	// The account's I/O thread joined here when this was its last loader
	mIo.reset();
}

void CMboxEnvelopeLoader::Request(unsigned long msg_num, unsigned long count)
{
	if (mStopped || !async::InMainThread())
		return;

	// The same request queued: moved to the front (the newest matters most)
	for (std::deque<SRequest>::iterator iter = mQueue.begin(); iter != mQueue.end(); iter++)
	{
		if (((*iter).mMsgNum == msg_num) && ((*iter).mCount == count) && !(*iter).mWaited)
		{
			SRequest request = *iter;
			mQueue.erase(iter);
			mQueue.push_front(request);
			StartNext();
			return;
		}
	}

	mQueue.push_front(SRequest{msg_num, count, ++mNextId, false});
	StartNext();
}

// ____________________________ Drawing requests (task C6)

std::chrono::milliseconds CMboxEnvelopeLoader::sDrawDelay(200);

void CMboxEnvelopeLoader::RequestDraw(const void* requester, unsigned long msg_num, unsigned long count)
{
	if (mStopped || !async::InMainThread() || (requester == nullptr))
		return;
	const std::chrono::steady_clock::time_point now = std::chrono::steady_clock::now();

	// Calm: none from this table in the last sDrawDelay
	bool calm = true;
	std::vector<std::pair<const void*, std::chrono::steady_clock::time_point> >::iterator last =
		std::find_if(mLastDraw.begin(), mLastDraw.end(),
			[requester](const std::pair<const void*, std::chrono::steady_clock::time_point>& entry) { return entry.first == requester; });
	if (last != mLastDraw.end())
	{
		calm = (now - last->second >= sDrawDelay);
		last->second = now;
	}
	else
		mLastDraw.emplace_back(requester, now);

	// Its request still waiting replaced, held or queued
	mHeld.erase(std::remove_if(mHeld.begin(), mHeld.end(),
		[requester](const SHeld& held) { return held.mRequester == requester; }), mHeld.end());
	DropQueued(requester);

	if (calm)
	{
		Trace("draw request", std::chrono::steady_clock::duration::zero(),
			"row " + std::to_string(msg_num) + " count " + std::to_string(count) + ": at once");
		SRequest request{msg_num, count, ++mNextId, false};
		request.mRequester = requester;
		mQueue.push_front(request);
		StartNext();
	}
	else
		mHeld.push_back(SHeld{requester, msg_num, count, now + sDrawDelay});
}

void CMboxEnvelopeLoader::ForgetRequester(const void* requester)
{
	if (!async::InMainThread())
		return;
	mHeld.erase(std::remove_if(mHeld.begin(), mHeld.end(),
		[requester](const SHeld& held) { return held.mRequester == requester; }), mHeld.end());
	DropQueued(requester);
	mLastDraw.erase(std::remove_if(mLastDraw.begin(), mLastDraw.end(),
		[requester](const std::pair<const void*, std::chrono::steady_clock::time_point>& entry) { return entry.first == requester; }),
		mLastDraw.end());
}

void CMboxEnvelopeLoader::SetFetchedNotify(FetchedNotify notify)
{
	mFetchedNotify = std::move(notify);
}

// A requester's queued request, not started yet, dropped (replaced)
void CMboxEnvelopeLoader::DropQueued(const void* requester)
{
	mQueue.erase(std::remove_if(mQueue.begin(), mQueue.end(),
		[requester](const SRequest& request) { return !request.mWaited && (request.mRequester == requester); }), mQueue.end());
}

// The held drawing requests due: queued, newest first
void CMboxEnvelopeLoader::Tick(std::chrono::steady_clock::time_point now)
{
	if (mStopped || mHeld.empty())
		return;
	bool queued = false;
	for (std::vector<SHeld>::iterator iter = mHeld.begin(); iter != mHeld.end(); )
	{
		if (now < iter->mDue)
		{
			++iter;
			continue;
		}
		Trace("draw request", std::chrono::steady_clock::duration::zero(),
			"row " + std::to_string(iter->mMsgNum) + " count " + std::to_string(iter->mCount) + ": after the view was calm");
		SRequest request{iter->mMsgNum, iter->mCount, ++mNextId, false};
		request.mRequester = iter->mRequester;
		mQueue.push_front(request);
		iter = mHeld.erase(iter);
		queued = true;
	}
	if (queued)
		StartNext();
}

void CMboxEnvelopeLoader::TickAll()
{
	if (!async::InMainThread())
		return;
	const std::chrono::steady_clock::time_point now = std::chrono::steady_clock::now();

	// A copy: a loader may go during another's tick (its mailbox closed by
	// what a batch's start runs); each one still registered, kept alive
	const std::vector<CMboxEnvelopeLoader*> loaders = Loaders();
	for (CMboxEnvelopeLoader* loader : loaders)
	{
		if (std::find(Loaders().begin(), Loaders().end(), loader) == Loaders().end())
			continue;
		std::shared_ptr<CMboxEnvelopeLoader> self = loader->weak_from_this().lock();
		if (self)
			self->Tick(now);
	}
}

// After a batch of Request or RequestDraw fetched: posted (never inside the
// loader's own calls), while the loader exists
void CMboxEnvelopeLoader::PostFetched()
{
	if (!mFetchedNotify)
		return;
	FetchedNotify notify = mFetchedNotify;
	std::weak_ptr<CMboxEnvelopeLoader> weak = weak_from_this();
	async::PostToMain([weak, notify]()
	{
		std::shared_ptr<CMboxEnvelopeLoader> self = weak.lock();
		if (!self)
			return;
		try
		{
			notify();
		}
		catch (...)
		{
			async::ReportException(std::current_exception());
		}
	});
}

CMboxEnvelopeLoader::EResult CMboxEnvelopeLoader::RequestAndWait(unsigned long msg_num, unsigned long count, std::exception_ptr& failure)
{
	failure = nullptr;
	if (!async::InMainThread() || mStopped || mInPhase3)
		return eNotHere;

	// A task run during the wait may drop the last owner (the mailbox closed)
	std::shared_ptr<CMboxEnvelopeLoader> self = shared_from_this();

	const std::chrono::steady_clock::time_point start = std::chrono::steady_clock::now();
	const std::uint64_t id = ++mNextId;
	mQueue.push_front(SRequest{msg_num, count, id, true});
	StartNext();

	mWait([this, id]()
	{
		return mStopped || (std::find_if(mDone.begin(), mDone.end(),
			[id](const SDone& done) { return done.mId == id; }) != mDone.end());
	});

	std::vector<SDone>::iterator found = std::find_if(mDone.begin(), mDone.end(),
		[id](const SDone& done) { return done.mId == id; });
	if (found == mDone.end())
	{
		Trace("request and wait", std::chrono::steady_clock::now() - start,
			"row " + std::to_string(msg_num) + " count " + std::to_string(count) + ": stopped");
		return eStopped;
	}
	const EResult result = (*found).mResult;
	Trace("request and wait", std::chrono::steady_clock::now() - start,
		"row " + std::to_string(msg_num) + " count " + std::to_string(count) + ": " + ResultName(result));
	failure = (*found).mFailure;
	mDone.erase(found);
	return result;
}

void CMboxEnvelopeLoader::Stop(bool closing)
{
	if (!async::InMainThread())
		return;

	// A task run during the wait may drop the last owner (the mailbox closed)
	std::shared_ptr<CMboxEnvelopeLoader> self = shared_from_this();
	const std::chrono::steady_clock::time_point start = std::chrono::steady_clock::now();
	const bool had_batch = static_cast<bool>(mBatch);

	mStopped = true;
	if (closing)
		mClosed = true;

	// The background load: ended, notified even when closing (a mailbox
	// kept open after its connection's logoff must learn it; the notify
	// guards its target); its running batch handled below as any other
	if (mLoad)
		EndLoad(eLoadStopped);

	for (const SRequest& request : mQueue)
	{
		if (request.mWaited)
			mDone.push_back(SDone{request.mId, eStopped, nullptr});
	}
	mQueue.clear();
	mHeld.clear();

	std::shared_ptr<SBatch> batch = mBatch;
	if (batch && (mState == eCapturing))
	{
		// Left to finish (the connection stays in step), aborted after
		// sAbortAfter; the wait shows what the I/O thread may wait for, and
		// the busy dialog whose Cancel stops it
		const std::chrono::steady_clock::time_point deadline = std::chrono::steady_clock::now() + sAbortAfter;
		mWait([batch, deadline]()
		{
			if (!batch->mFinished.load() && !batch->mAborted && (std::chrono::steady_clock::now() >= deadline))
			{
				batch->mAborted = true;
				batch->mStop.request_stop();
			}
			return batch->mFinished.load() || async::Main().IsFinished();
		});
	}

	// Still this loader's (a Stop nested in the wait may have ended it)
	if (batch && (batch == mBatch))
	{
		const bool broken = batch->mAborted || (batch->mCapture == IBackend::eBroken);
		try
		{
			if (batch->mCapture != IBackend::eNotSent)
			{
				if (closing || broken)
					mBackend->Drop(broken);
				else
				{
					// The mailbox stays open: its answer applied (EXPUNGEs)
					mInPhase3 = true;
					std::exception_ptr failure;
					mBackend->Replay(true, failure);
					mBackend->Finish(batch->mPlan, failure != nullptr);
					mInPhase3 = false;
				}
			}
		}
		catch (...)
		{
			mInPhase3 = false;
		}

		for (std::uint64_t id : batch->mRequests)
			mDone.push_back(SDone{id, eStopped, nullptr});
		mBatch.reset();
		mState = eIdle;
		mBusy = false;
	}

	if (had_batch)
		Trace("stop", std::chrono::steady_clock::now() - start, std::string(closing ? "closing" : "staying open") +
			((batch && batch->mAborted) ? ", aborted" : ""));
}

void CMboxEnvelopeLoader::Resume()
{
	// Stopped for closing: its mailbox (the backend) may be gone already
	if (!async::InMainThread() || mClosed)
		return;
	mStopped = false;
	StartNext();
}

void CMboxEnvelopeLoader::StartNext()
{
	if (mStopped || (mState != eIdle) || mInPhase3)
		return;

	while (!mQueue.empty())
	{
		const SRequest request = mQueue.front();
		mQueue.pop_front();

		// Phase 1: what to fetch (nothing: done at once)
		std::shared_ptr<SBatch> batch = std::make_shared<SBatch>();
		batch->mId = ++mNextId;
		batch->mPlan.mBackground = !request.mWaited;
		bool fetch = false;
		try
		{
			fetch = mBackend->Prepare(request.mMsgNum, request.mCount, batch->mPlan);
		}
		catch (...)
		{
			fetch = false;
		}
		if (!fetch)
		{
			if (request.mWaited)
				mDone.push_back(SDone{request.mId, eDone, nullptr});
			continue;
		}
		if (request.mWaited)
			batch->mRequests.push_back(request.mId);

		mBatch = batch;
		mState = eCapturing;
		mBusy = true;
		RunBatch(batch);
		return;
	}

	// Nothing asked: the background load's next batch (task C5)
	if (mLoad)
		StartLoadBatch();
}

// Phase 2 on the account's I/O thread, then phase 3 posted back
void CMboxEnvelopeLoader::RunBatch(const std::shared_ptr<SBatch>& batch)
{
	IBackend* backend = mBackend;
	std::weak_ptr<CMboxEnvelopeLoader> weak = weak_from_this();
	const std::uint64_t id = batch->mId;
	const std::chrono::milliseconds pause = sLoadRetryPause;
	auto work = mx::starts_on(mIo->GetScheduler(), async::Blocking(
		[backend, batch, pause](std::stop_token scope_stop)
		{
			// Set last (Stop waits for it)
			struct SFinished
			{
				std::atomic<bool>& mFlag;
				~SFinished() { mFlag = true; }
			} finished{batch->mFinished};

			// Quitting or this batch stopped: the capture's token
			std::stop_source stop;
			std::stop_callback quitting(scope_stop, [&stop]() { stop.request_stop(); });
			std::stop_callback stopping(batch->mStop.get_token(), [&stop]() { stop.request_stop(); });

			// A background load's batch not sent before: a pause first, which a
			// stop ends
			if (batch->mDelay)
			{
				const std::chrono::steady_clock::time_point until = std::chrono::steady_clock::now() + pause;
				while (!stop.stop_requested() && (std::chrono::steady_clock::now() < until))
					std::this_thread::sleep_for(std::chrono::milliseconds(5));
			}

			const std::chrono::steady_clock::time_point start = std::chrono::steady_clock::now();
			IBackend::ECapture capture = IBackend::eNotSent;
			try
			{
				if (!stop.stop_requested())
					capture = backend->Capture(batch->mPlan, stop.get_token());
			}
			catch (...)
			{
				capture = IBackend::eNotSent;
			}
			batch->mCapture = capture;
			batch->mCaptured = std::chrono::steady_clock::now();
			batch->mCaptureTook = batch->mCaptured - start;
			Trace("capture", batch->mCaptureTook, std::to_string(batch->mPlan.mNums.size()) +
				((batch->mPlan.mKind == eReferences) ? " References: " : " messages: ") +
				((capture == IBackend::eComplete) ? "whole" : ((capture == IBackend::eBroken) ? "broken" : "not sent")) +
				(batch->mForLoad ? " (background load)" : ""));
			return true;
		}))
		| mx::upon_error([](std::exception_ptr) noexcept { return false; })
		| mx::continues_on(async::Main().GetScheduler())
		| mx::then([weak, id](bool) noexcept
		{
			try
			{
				std::shared_ptr<CMboxEnvelopeLoader> self = weak.lock();
				if (self)
					self->Completed(id);
			}
			catch (...)
			{
				async::ReportException(std::current_exception());
			}
		});
	mx::spawn(std::move(work), async::AppScope().get_token());
}

void CMboxEnvelopeLoader::Completed(std::uint64_t batch)
{
	// Stopped meanwhile: Stop() has handled it
	if (!mBatch || (mBatch->mId != batch) || mStopped)
		return;
	Trace("completion delay", std::chrono::steady_clock::now() - mBatch->mCaptured, std::string());
	mState = eReplayPending;
	TryReplay();
}

void CMboxEnvelopeLoader::TryReplay()
{
	if (!mBatch || (mState != eReplayPending) || mStopped)
		return;

	// Nothing sent (not logged on, another mailbox selected, the lock not
	// obtained): the caller fetches synchronously, or asks again
	if (mBatch->mCapture == IBackend::eNotSent)
	{
		EndBatch(eNotSent, nullptr);
		return;
	}

	// Phase 3: the replay, only if the connection's lock is free; a command
	// holding it replays the answer itself (INETStartSend), and this tries
	// again at idle time for Finish
	std::exception_ptr failure;
	mInPhase3 = true;
	EReplay replay = eReplayed;
	const std::chrono::steady_clock::time_point start = std::chrono::steady_clock::now();
	try
	{
		replay = mBackend->Replay(false, failure);
	}
	catch (...)
	{
		failure = std::current_exception();
		replay = eReplayed;
	}
	mInPhase3 = false;
	Trace("replay", std::chrono::steady_clock::now() - start, (replay == eBusy) ? "lock busy" : (failure ? "failed" : "done"));

	if (replay == eBusy)
	{
		std::weak_ptr<CMboxEnvelopeLoader> weak = weak_from_this();
		async::PostToMain([weak]()
		{
			std::shared_ptr<CMboxEnvelopeLoader> self = weak.lock();
			if (self)
				self->TryReplay();
		});
		return;
	}

	EndBatch(failure ? eFailed : eDone, failure);
}

void CMboxEnvelopeLoader::EndBatch(EResult result, std::exception_ptr failure)
{
	std::shared_ptr<SBatch> batch = mBatch;

	mInPhase3 = true;
	const std::chrono::steady_clock::time_point start = std::chrono::steady_clock::now();
	try
	{
		mBackend->Finish(batch->mPlan, result != eDone);
	}
	catch (...)
	{
	}
	mInPhase3 = false;
	Trace("finish", std::chrono::steady_clock::now() - start, ResultName(result));

	for (std::uint64_t id : batch->mRequests)
		mDone.push_back(SDone{id, result, failure});
	mBatch.reset();
	mState = eIdle;
	mBusy = false;

	// A background load's batch: its job's (the load may have been stopped,
	// another one started meanwhile)
	if (batch->mForLoad && mLoad && (batch->mLoadJob == mLoad->mProgress.mJob))
		EndLoadBatch(*batch, result);

	// A batch of Request or RequestDraw fetched (tasks C5, C6: its views
	// draw without waiting): the rows it brought redrawn, load or not;
	// counted in a load's trace.  Only when fetched: a batch not sent would
	// be asked again by the redraw, and fail again, without end
	else if (!batch->mForLoad && batch->mRequests.empty() && (result == eDone))
	{
		if (mLoad)
			mLoad->mRequests++;
		PostFetched();
	}

	StartNext();
}

// ____________________________ Background load (task C5)

unsigned long CMboxEnvelopeLoader::sLoadBatchFirst = 250;
unsigned long CMboxEnvelopeLoader::sLoadBatchMin = 100;
unsigned long CMboxEnvelopeLoader::sLoadBatchMax = 2000;
std::chrono::milliseconds CMboxEnvelopeLoader::sLoadGrowBelow(700);
std::chrono::milliseconds CMboxEnvelopeLoader::sLoadShrinkAbove(2000);
std::chrono::milliseconds CMboxEnvelopeLoader::sLoadRetryPause(500);
unsigned int CMboxEnvelopeLoader::sLoadMaxRetries = 3;
unsigned int CMboxEnvelopeLoader::sLoadMaxPasses = 3;

std::uint64_t CMboxEnvelopeLoader::StartLoad(const std::vector<EKind>& steps, LoadNotify notify)
{
	if (!async::InMainThread() || mStopped || steps.empty())
		return 0;

	// A load running: the new steps and notification, the same job
	if (mLoad)
	{
		const std::uint64_t job = mLoad->mProgress.mJob;
		const EKind current = mLoad->mSteps[mLoad->mProgress.mStep];
		mLoad->mSteps = steps;
		mLoad->mNotify = std::move(notify);
		mLoad->mProgress.mSteps = steps.size();
		std::vector<EKind>::const_iterator found = std::find(steps.begin(), steps.end(), current);
		Trace("load retarget", std::chrono::steady_clock::duration::zero(), "job " + std::to_string(job) + ": " +
			StepsName(steps) + ((found != steps.end()) ? "" : " (past them: done)"));
		if (found != steps.end())
		{
			mLoad->mProgress.mStep = static_cast<std::size_t>(found - steps.begin());
			return job;
		}

		// Past the new steps (done before the running one): done
		EndLoad(eLoadDone);
		return job;
	}

	mLoad = std::make_unique<SLoad>();
	mLoad->mSteps = steps;
	mLoad->mNotify = std::move(notify);
	mLoad->mProgress.mJob = ++mNextJob;
	mLoad->mProgress.mSteps = steps.size();
	mLoad->mBatchSize = std::min(std::max(sLoadBatchFirst, sLoadBatchMin), sLoadBatchMax);
	mLoad->mStart = std::chrono::steady_clock::now();
	const std::uint64_t job = mLoad->mProgress.mJob;
	Trace("load start", std::chrono::steady_clock::duration::zero(), "job " + std::to_string(job) + ": " + StepsName(steps));
	StartStep(0);

	// Nothing to fetch: done at once (posted)
	StartNext();
	return job;
}

void CMboxEnvelopeLoader::StopLoad()
{
	if (!async::InMainThread() || !mLoad)
		return;
	EndLoad(eLoadStopped);
}

void CMboxEnvelopeLoader::StartStep(std::size_t step)
{
	SLoad& load = *mLoad;
	load.mProgress.mStep = step;
	load.mProgress.mKind = load.mSteps[step];
	load.mProgress.mDone = 0;
	load.mCursor = 0;
	load.mPasses = 0;
	load.mPassFetched = false;
	try
	{
		load.mProgress.mTotal = mBackend->CountMissing(load.mProgress.mKind);
	}
	catch (...)
	{
		load.mProgress.mTotal = 0;
	}
	load.mStepStart = std::chrono::steady_clock::now();
	load.mStepMissing = load.mProgress.mTotal;
	load.mStepBatches = 0;
	Trace("load step", std::chrono::steady_clock::duration::zero(), "job " + std::to_string(load.mProgress.mJob) + ": " +
		StepName(load.mProgress.mKind) + ", " + std::to_string(load.mStepMissing) + " missing");
}

// The step running, ended (the next one starts, or the load ends)
void CMboxEnvelopeLoader::TraceStepEnd()
{
	const SLoad& load = *mLoad;
	Trace("load step end", std::chrono::steady_clock::now() - load.mStepStart, "job " +
		std::to_string(load.mProgress.mJob) + ": " + StepName(load.mProgress.mKind) + ", " +
		std::to_string(load.mProgress.mDone) + " of " + std::to_string(load.mStepMissing) + " fetched in " +
		std::to_string(load.mStepBatches) + " batches, " + std::to_string(load.mPasses + 1) +
		((load.mPasses == 0) ? " pass" : " passes"));
}

// Main thread, idle (no batch, nothing asked): the load's next batch, or its
// next pass or step, or its end.  True: a batch started
bool CMboxEnvelopeLoader::StartLoadBatch()
{
	while (mLoad)
	{
		SLoad& load = *mLoad;

		// Phase 1: the next messages missing the step's data
		std::shared_ptr<SBatch> batch = std::make_shared<SBatch>();
		batch->mPlan.mKind = load.mSteps[load.mProgress.mStep];
		batch->mForLoad = true;
		batch->mLoadJob = load.mProgress.mJob;
		batch->mCursorBefore = load.mCursor;
		bool fetch = false;
		try
		{
			fetch = mBackend->PrepareLoad(load.mCursor, load.mBatchSize, batch->mPlan);
		}
		catch (...)
		{
			EndLoad(eLoadFailed);
			return false;
		}
		if (fetch && !batch->mPlan.mNums.empty())
		{
			load.mPassFetched = true;
			batch->mId = ++mNextId;
			batch->mDelay = load.mDelayNext;
			load.mDelayNext = false;
			mBatch = batch;
			mState = eCapturing;
			mBusy = true;
			RunBatch(batch);
			return true;
		}

		// The pass is over: another one if it fetched something (messages
		// missed: an expunge shifted the numbers), within the limit
		if (load.mPassFetched && (load.mPasses + 1 < sLoadMaxPasses))
		{
			load.mPasses++;
			load.mCursor = 0;
			load.mPassFetched = false;
			Trace("load pass", std::chrono::steady_clock::duration::zero(), "job " + std::to_string(load.mProgress.mJob) +
				": " + StepName(load.mProgress.mKind) + ", pass " + std::to_string(load.mPasses + 1));
			continue;
		}

		// The step is over: the next one, or the end
		if (load.mProgress.mStep + 1 < load.mSteps.size())
		{
			TraceStepEnd();
			StartStep(load.mProgress.mStep + 1);
			continue;
		}
		EndLoad(eLoadDone);
	}
	return false;
}

// After a background load's batch (the loader idle again)
void CMboxEnvelopeLoader::EndLoadBatch(const SBatch& batch, EResult result)
{
	SLoad& load = *mLoad;

	// Not sent (another mailbox selected, the lock not obtained): planned
	// again from the same place after a pause, a few times
	if (result == eNotSent)
	{
		if (++load.mRetries > sLoadMaxRetries)
		{
			EndLoad(eLoadFailed);
			return;
		}
		load.mCursor = batch.mCursorBefore;
		load.mDelayNext = true;
		return;
	}
	load.mRetries = 0;

	// Failed (reported by the replay): the load ends
	if (result != eDone)
	{
		EndLoad(eLoadFailed);
		return;
	}

	// Counted for the job, and for the step it belongs to (the steps may
	// have changed)
	load.mBatches++;
	load.mFetched += batch.mPlan.mNums.size();
	if (batch.mPlan.mKind == load.mProgress.mKind)
	{
		load.mStepBatches++;
		load.mProgress.mDone += batch.mPlan.mNums.size();
		if (load.mProgress.mDone > load.mProgress.mTotal)
			load.mProgress.mTotal = load.mProgress.mDone;
	}

	// The size adapted to the server: a batch lasting about a second
	if (batch.mCaptureTook < sLoadGrowBelow)
		load.mBatchSize = std::min(load.mBatchSize * 2, sLoadBatchMax);
	else if (batch.mCaptureTook > sLoadShrinkAbove)
		load.mBatchSize = std::max(load.mBatchSize / 2, sLoadBatchMin);

	PostLoadEvent(eLoadBatch);
}

void CMboxEnvelopeLoader::EndLoad(ELoadEvent event)
{
	if (!mLoad)
		return;
	TraceStepEnd();
	Trace("load end", std::chrono::steady_clock::now() - mLoad->mStart,
		std::string((event == eLoadDone) ? "done" : ((event == eLoadStopped) ? "stopped" : "failed")) + ", job " +
		std::to_string(mLoad->mProgress.mJob) + ": " + std::to_string(mLoad->mFetched) + " messages in " +
		std::to_string(mLoad->mBatches) + " batches, " + std::to_string(mLoad->mRequests) + " row requests");
	PostLoadEvent(event);
	mLoad.reset();
}

// The notification posted (never run inside the loader's own calls), while
// the loader exists (its owner's target checked by the notify itself)
void CMboxEnvelopeLoader::PostLoadEvent(ELoadEvent event)
{
	if (!mLoad || !mLoad->mNotify)
		return;
	LoadNotify notify = mLoad->mNotify;
	const SLoadProgress progress = mLoad->mProgress;
	std::weak_ptr<CMboxEnvelopeLoader> weak = weak_from_this();
	async::PostToMain([weak, notify, progress, event]()
	{
		std::shared_ptr<CMboxEnvelopeLoader> self = weak.lock();
		if (!self)
			return;
		try
		{
			notify(event, progress);
		}
		catch (...)
		{
			async::ReportException(std::current_exception());
		}
	});
}

void CMboxEnvelopeLoader::SetTrace(TraceFunction trace)
{
	TraceFunction*& slot = TraceSlot();
	if (slot == NULL)
		slot = new TraceFunction(std::move(trace));
	else
		*slot = std::move(trace);
}

void CMboxEnvelopeLoader::StopAll(bool closing)
{
	// Looked up again after each Stop: a wait may close mailboxes (loaders go)
	for (;;)
	{
		CMboxEnvelopeLoader* next = NULL;
		for (CMboxEnvelopeLoader* loader : Loaders())
		{
			if (!loader->mStopped)
			{
				next = loader;
				break;
			}
		}
		if (next == NULL)
			return;
		next->Stop(closing);
	}
}

void CMboxEnvelopeLoader::StopAccount(const void* account, bool closing)
{
	for (;;)
	{
		CMboxEnvelopeLoader* next = NULL;
		for (CMboxEnvelopeLoader* loader : Loaders())
		{
			if ((loader->mAccount == account) && !loader->mStopped)
			{
				next = loader;
				break;
			}
		}
		if (next == NULL)
			return;
		next->Stop(closing);
	}
}

void CMboxEnvelopeLoader::ResumeAll()
{
	// Resume() starts no wait: the list does not change meanwhile
	std::vector<CMboxEnvelopeLoader*> loaders = Loaders();
	for (CMboxEnvelopeLoader* loader : loaders)
		loader->Resume();
}

void CMboxEnvelopeLoader::Register()
{
	Loaders().push_back(this);
}

void CMboxEnvelopeLoader::Unregister()
{
	std::vector<CMboxEnvelopeLoader*>& loaders = Loaders();
	loaders.erase(std::remove(loaders.begin(), loaders.end(), this), loaders.end());
}
