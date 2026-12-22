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

// CMboxEnvelopeLoader: a mailbox's envelopes fetched on its account's I/O
// thread (ASYNC-HARMONIZATION-PLAN.md, section 10.10, task C4).
//
// One per open mailbox, owned by its open state (a shared pointer: posted
// completions hold weak ones).  A batch runs in three phases:
// 1. main thread: what to fetch (the backend's Prepare: CMbox::PrepareFetch);
// 2. the account's I/O thread: the fetch captured (C3: the answer stored, not
//    parsed), under the connection's lock;
// 3. main thread: the answer replayed through the parser, then the backend's
//    Finish (CMbox::FinishFetch); then the next batch.
// At most one batch at a time; requests are queued newest first.
//
// Drawing requests (section 10.12, task C6): a table asks for the rows it
// shows without their envelope, without waiting.  One request per table (the
// requester) waits at a time, replaced by its latest; it is sent at once when
// the table is calm (none from it in the last sDrawDelay), else held and sent
// once the table has been calm for sDrawDelay (TickAll), so that a fast
// scroll fetches only the screen it stops on.  After every background
// request batch fetched, a notification is posted (the rows redrawn).
//
// A background load (section 10.11, task C5): every message's envelopes,
// then optionally their References, fetched in batches by the same three
// phases, the connection's lock free between them; requests go before its
// next batch.  Its batches follow the sequence numbers (the sorted list moves
// as they arrive), their size adapts to the server (a batch lasting about a
// second), messages missed (an expunge shifting the numbers) are taken by a
// further pass.  Its progress and end are posted to the main thread.
//
// Stopping (closing the mailbox, logging off, quitting, the preferences
// replaced): no new batch; a batch fetching is left to finish so that the
// connection stays in step with the server (its LOGOUT is then clean), the
// wait running the task queue; after sAbortAfter (or the busy dialog's
// Cancel) it is aborted.  A captured answer is dropped when the mailbox
// closes, replayed when it stays open (its EXPUNGEs must not be lost).
//
// No GUI: the mailbox and its connection are reached through IBackend, and
// the wait is given (CMailControl::WaitRunningTasks in Mulberry).  Main thread
// only, but for IsBusy() and what the I/O thread touches (the batch's flags).

#ifndef __CMBOXENVELOPELOADER__MULBERRY__
#define __CMBOXENVELOPELOADER__MULBERRY__

#include <atomic>
#include <chrono>
#include <cstdint>
#include <deque>
#include <exception>
#include <functional>
#include <memory>
#include <stop_token>
#include <string>
#include <vector>

namespace mulberry::async
{
class IoContext;
}

class CMboxEnvelopeLoader : public std::enable_shared_from_this<CMboxEnvelopeLoader>
{
public:
	// What a batch fetches
	enum EKind
	{
		eEnvelopes,			// the summary (CMbox::PrepareFetch)
		eReferences			// the References header (local threading)
	};

	// What a batch fetches (CMbox::SFetchPlan's content)
	struct SPlan
	{
		EKind						mKind = eEnvelopes;
		std::vector<unsigned long>	mNums;		// sequence numbers
		std::vector<std::uintptr_t>	mMsgs;		// the messages by address (never followed)
		std::string					mStatus;	// the status shown for its commands (empty: theirs)
		bool						mBackground = false;	// a request nobody waits for (Request, RequestDraw):
														// its re-sort left to the owner (CMbox: the views)
	};

	// A background load's state, given with its notifications
	enum ELoadEvent
	{
		eLoadBatch,			// a batch done (its answer applied)
		eLoadDone,			// every step done
		eLoadStopped,		// stopped (StopLoad, the loader stopped with its mailbox open)
		eLoadFailed			// a batch failed (already reported), or never sent
	};
	struct SLoadProgress
	{
		std::uint64_t	mJob = 0;			// StartLoad's job: a replaced job's events can be told apart
		EKind			mKind = eEnvelopes;	// the step running (the last one at the end)
		std::size_t		mStep = 0;			// its index, of mSteps
		std::size_t		mSteps = 0;
		unsigned long	mDone = 0;			// messages fetched by this step
		unsigned long	mTotal = 0;			// missing when the step started, plus what came since
	};
	typedef std::function<void(ELoadEvent event, const SLoadProgress& progress)> LoadNotify;

	enum EReplay
	{
		eReplayed,			// done (failure set if it failed: already reported)
		eBusy				// the connection's lock is held: try again later
	};

	enum EResult
	{
		eDone,				// fetched and replayed
		eFailed,			// the replay failed (already reported: alert, recovery)
		eNotSent,			// nothing sent (the caller may fetch synchronously)
		eStopped,			// the loader was stopped
		eNotHere			// RequestAndWait cannot run here (see there)
	};

	// The mailbox and its connection (CMbox in Mulberry; a fake in the test)
	class IBackend
	{
	public:
		virtual ~IBackend() {}

		// Main thread: what to fetch; false: nothing
		virtual bool		Prepare(unsigned long msg_num, unsigned long count, SPlan& plan) = 0;

		// Main thread, a background load: up to count messages missing
		// plan.mKind's data, from cursor on (0: a pass starts; the backend's
		// own order), cursor moved past them; false: none left in this pass
		virtual bool		PrepareLoad(unsigned long& cursor, unsigned long count, SPlan& plan) = 0;

		// Main thread: how many messages miss kind's data
		virtual unsigned long	CountMissing(EKind kind) = 0;

		// I/O thread: the fetch captured and queued on the connection, under
		// its lock (waited for while stop is not requested; once held, a stop
		// aborts the connection).  eNotSent: nothing sent (not logged on,
		// another mailbox selected, answers waiting, lock not obtained,
		// stopped); eBroken: the answer did not arrive whole (an error, an
		// abort: the connection is out of step)
		enum ECapture
		{
			eNotSent,
			eComplete,
			eBroken
		};
		virtual ECapture	Capture(const SPlan& plan, std::stop_token stop) = 0;

		// Main thread: the connection's queued answers replayed (only if its
		// lock is free, or if must is set: then taken)
		virtual EReplay		Replay(bool must, std::exception_ptr& failure) = 0;

		// Main thread: after the replay (failed: the caches validated)
		virtual void		Finish(const SPlan& plan, bool failed) = 0;

		// Main thread: the queued answers dropped (the mailbox closes);
		// aborted: the connection is out of step, to be closed, not reused
		virtual void		Drop(bool aborted) = 0;

	};

	// Waits until done() is true, the user interface kept alive (main thread)
	typedef std::function<void(const std::function<bool()>& done)> WaitFunction;

	// A batch fetching when stopped is aborted after this
	static std::chrono::milliseconds sAbortAfter;		// 10 s (tests shorten it)

	// account: the key of the account's I/O context (its protocol)
	CMboxEnvelopeLoader(IBackend* backend, const void* account, const std::string& account_name, WaitFunction wait);
	~CMboxEnvelopeLoader();

	// Main thread: a batch for the rows around msg_num (or count from it),
	// queued newest first
	void		Request(unsigned long msg_num, unsigned long count = 0);

	// Main thread: a drawing request (see the header's comment): count rows
	// from msg_num, for requester (a table: only its identity is used), its
	// request still waiting replaced
	void		RequestDraw(const void* requester, unsigned long msg_num, unsigned long count);

	// Main thread: a requester gone (a table destroyed, or showing another
	// mailbox): its held and queued requests dropped
	void		ForgetRequester(const void* requester);

	// Main thread: posted after each batch of Request or RequestDraw fetched
	// (not a waited one's, nor a background load's), load or not: the rows
	// it brought redrawn; the notify must check that its target still exists
	typedef std::function<void()> FetchedNotify;
	void		SetFetchedNotify(FetchedNotify notify);

	// Main thread: the same, then waited for (the switch of 10.10).  eNotHere
	// when it cannot be done here: not the main thread, stopped, or called
	// from the loader's own phase 3 (a replay's _PostProcess fetching, a sort
	// after it): the caller then fetches synchronously, as for eNotSent.
	// failure: with eFailed (already reported)
	EResult		RequestAndWait(unsigned long msg_num, unsigned long count, std::exception_ptr& failure);

	// Main thread: see the header's comment; closing: the mailbox closes
	// (answers dropped) or stays open (answers replayed); waits
	void		Stop(bool closing);
	void		Resume();								// after Stop(false); never after Stop(true)
	bool		IsStopped() const
		{ return mStopped; }

	// Any thread: a batch fetching or waiting for its replay
	bool		IsBusy() const
		{ return mBusy.load(); }

	// Main thread: a background load of steps (in order; eEnvelopes first),
	// notify called (posted, on the main thread) after each of its batches
	// (eLoadBatch; a Request's: SetFetchedNotify) and at the end, also
	// after a stop for closing (eLoadStopped): notify must check that its
	// target still exists (CMbox: a weak pointer); returns its job.  A load
	// running takes the new steps and notify (the step running kept if it is
	// one of them, the job done if it is past them): the job is the same.
	// Not while stopped (0)
	std::uint64_t	StartLoad(const std::vector<EKind>& steps, LoadNotify notify);

	// Main thread: no new batch of the load (the running one ends normally),
	// eLoadStopped notified
	void		StopLoad();

	// Main thread: a background load running, and its job (0: none)
	bool		IsLoading() const
		{ return static_cast<bool>(mLoad); }
	std::uint64_t	GetLoadJob() const
		{ return mLoad ? mLoad->mProgress.mJob : 0; }

	// The background load's tuning (tests shorten the times)
	static unsigned long				sLoadBatchFirst;		// 250 messages
	static unsigned long				sLoadBatchMin;			// 100
	static unsigned long				sLoadBatchMax;			// 2000
	static std::chrono::milliseconds	sLoadGrowBelow;			// 700 ms: a faster batch doubles the size
	static std::chrono::milliseconds	sLoadShrinkAbove;		// 2 s: a slower one halves it
	static std::chrono::milliseconds	sLoadRetryPause;		// 500 ms before a batch not sent is tried again
	static unsigned int					sLoadMaxRetries;		// 3
	static unsigned int					sLoadMaxPasses;			// 3 passes fetching something, per step

	// Drawing requests: how long a table must be calm for its request to be
	// sent (tests shorten it)
	static std::chrono::milliseconds	sDrawDelay;				// 200 ms

	// Every loader, main thread
	static void	StopAll(bool closing);
	static void	TickAll();									// regularly: the held drawing requests due sent
	static void	StopAccount(const void* account, bool closing);
	static void	ResumeAll();

	// An optional trace of each phase's time (Mulberry: the timing log,
	// MULBERRY_TIMING_LOG); called from the main and the I/O threads; set
	// once, before any loader exists
	typedef std::function<void(const std::string& what, std::chrono::steady_clock::duration took,
								const std::string& details)> TraceFunction;
	static void	SetTrace(TraceFunction trace);

private:
	struct SRequest
	{
		unsigned long	mMsgNum;
		unsigned long	mCount;
		std::uint64_t	mId;
		bool			mWaited;					// RequestAndWait's: its result kept
		const void*		mRequester = nullptr;		// RequestDraw's table
	};

	// A drawing request held until its table is calm
	struct SHeld
	{
		const void*		mRequester;
		unsigned long	mMsgNum;
		unsigned long	mCount;
		std::chrono::steady_clock::time_point	mDue;
	};

	struct SDone
	{
		std::uint64_t		mId;
		EResult				mResult;
		std::exception_ptr	mFailure;
	};

	struct SBatch
	{
		SPlan				mPlan;
		std::uint64_t		mId = 0;
		std::vector<std::uint64_t>	mRequests;			// the waited requests it serves
		std::atomic<bool>	mFinished{false};			// its I/O work is over
		std::atomic<IBackend::ECapture>	mCapture{IBackend::eNotSent};	// set by the I/O work
		std::stop_source	mStop;						// stops the capture
		bool				mAborted = false;			// main thread
		std::chrono::steady_clock::time_point	mCaptured;	// when the I/O work ended (trace)
		std::chrono::steady_clock::duration		mCaptureTook{};	// set by the I/O work
		bool				mForLoad = false;			// a background load's batch
		bool				mDelay = false;				// the I/O work waits sLoadRetryPause first
		unsigned long		mCursorBefore = 0;			// the load's cursor before it (planned again)
		std::uint64_t		mLoadJob = 0;				// the load's job (a later job ignores it)
	};

	struct SLoad
	{
		std::vector<EKind>	mSteps;
		LoadNotify			mNotify;
		SLoadProgress		mProgress;
		unsigned long		mCursor = 0;
		unsigned int		mPasses = 0;				// passes of this step started after its first
		bool				mPassFetched = false;
		unsigned long		mBatchSize = 0;
		unsigned int		mRetries = 0;				// batches not sent in a row
		bool				mDelayNext = false;

		// For the timing log (the trace): the job's and the step's figures
		std::chrono::steady_clock::time_point	mStart;
		std::chrono::steady_clock::time_point	mStepStart;
		unsigned long		mStepMissing = 0;			// missing when the step started
		unsigned long		mStepBatches = 0;			// the step's batches fetched
		unsigned long		mBatches = 0;				// the job's batches fetched, every step
		unsigned long		mFetched = 0;				// their messages
		unsigned long		mRequests = 0;				// row requests' batches fetched meanwhile
	};

	enum EState
	{
		eIdle,
		eCapturing,			// phase 2
		eReplayPending		// phase 3 to do
	};

	IBackend*							mBackend;
	const void*							mAccount;
	std::shared_ptr<mulberry::async::IoContext>	mIo;
	WaitFunction						mWait;
	std::deque<SRequest>				mQueue;
	std::shared_ptr<SBatch>				mBatch;
	EState								mState = eIdle;
	bool								mStopped = false;
	bool								mClosed = false;	// stopped for closing: never resumed
	bool								mInPhase3 = false;	// replaying or finishing
	std::atomic<bool>					mBusy{false};
	std::uint64_t						mNextId = 0;
	std::vector<SDone>					mDone;			// waited requests done
	std::unique_ptr<SLoad>				mLoad;			// the background load
	std::uint64_t						mNextJob = 0;
	std::vector<SHeld>					mHeld;			// drawing requests held, one per requester
	std::vector<std::pair<const void*, std::chrono::steady_clock::time_point> >	mLastDraw;	// each requester's last drawing request
	FetchedNotify						mFetchedNotify;

	void		StartNext();
	void		Completed(std::uint64_t batch);
	void		TryReplay();
	void		EndBatch(EResult result, std::exception_ptr failure);
	bool		StartLoadBatch();
	void		EndLoadBatch(const SBatch& batch, EResult result);
	void		StartStep(std::size_t step);
	void		TraceStepEnd();
	void		EndLoad(ELoadEvent event);
	void		PostLoadEvent(ELoadEvent event);
	void		PostFetched();
	void		DropQueued(const void* requester);
	void		Tick(std::chrono::steady_clock::time_point now);
	void		RunBatch(const std::shared_ptr<SBatch>& batch);
	void		Register();
	void		Unregister();

	CMboxEnvelopeLoader(const CMboxEnvelopeLoader&) = delete;
	CMboxEnvelopeLoader& operator=(const CMboxEnvelopeLoader&) = delete;
};

#endif
