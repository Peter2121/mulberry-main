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
	for (const SRequest& request : mQueue)
	{
		if (request.mWaited)
			mDone.push_back(SDone{request.mId, eStopped, nullptr});
	}
	mQueue.clear();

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

		// Phase 2 on the account's I/O thread, then phase 3 posted back
		IBackend* backend = mBackend;
		std::weak_ptr<CMboxEnvelopeLoader> weak = weak_from_this();
		const std::uint64_t id = batch->mId;
		auto work = mx::starts_on(mIo->GetScheduler(), async::Blocking(
			[backend, batch](std::stop_token scope_stop)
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
				Trace("capture", batch->mCaptured - start, std::to_string(batch->mPlan.mNums.size()) + " messages: " +
					((capture == IBackend::eComplete) ? "whole" : ((capture == IBackend::eBroken) ? "broken" : "not sent")));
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
		return;
	}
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

	StartNext();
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
