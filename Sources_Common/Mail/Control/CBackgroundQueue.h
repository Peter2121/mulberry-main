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

// Work done in the background per owner (an account), its result applied on
// the main thread (ASYNC-HARMONIZATION-PLAN.md 9.8, step 2: the calendars'
// syncs).  No GUI; main thread only, but for a job's work and abort.
//
// - An owner's jobs run one at a time, in the order asked, on a thread of the
//   owner's own; a few owners at once (cMaxRunning).
// - A job asked again while it waits: one job; while it runs: run again
//   once it is over (its key).
// - Each job: its part before (main thread, when it begins: its snapshot),
//   its work (its owner's thread), its apply (main thread, when it is free:
//   async::PostWhenFree; never inside a dialog or another command's wait).
//   The next job of its owner begins as soon as the work is over.
// - StopOwner: its jobs dropped, the running one aborted and waited for;
//   nothing of them applied afterwards.  StSuspend: the running works aborted
//   and waited for, their jobs waiting again, begun when it ends.

#ifndef __CBACKGROUNDQUEUE__MULBERRY__
#define __CBACKGROUNDQUEUE__MULBERRY__

#include <functional>
#include <memory>
#include <stop_token>
#include <string>

class CBackgroundQueue
{
public:
	// One job (its parts may be empty)
	struct SJob
	{
		// Asked again with the same key: one job (see above)
		std::string									mKey;

		// Main thread, when it begins: its snapshot.  False: nothing to do
		// (dropped)
		std::function<bool()>						mBefore;

		// Its owner's thread
		std::function<void(std::stop_token stop)>	mWork;

		// Any thread, at a stop while it works
		std::function<void()>						mAbort;

		// Main thread, when it is free, after its work (not after a stop)
		std::function<void()>						mApply;

		// Main thread: stopped or dropped, never applied
		std::function<void()>						mDropped;
	};

	CBackgroundQueue();
	~CBackgroundQueue();
	CBackgroundQueue(const CBackgroundQueue&) = delete;
	CBackgroundQueue& operator=(const CBackgroundQueue&) = delete;

	// Asked (main thread)
	void Add(const void* owner, SJob job);

	// Waiting or running (main thread)
	bool IsBusy(const void* owner, const std::string& key) const;

	// Its jobs stopped for good (main thread): the waiting ones dropped, the
	// running one aborted and waited for; none applied afterwards
	void StopOwner(const void* owner);
	void StopAll();

	// While it exists, no work runs (main thread)
	class StSuspend
	{
	public:
		explicit StSuspend(CBackgroundQueue& queue);
		~StSuspend();
		StSuspend(const StSuspend&) = delete;
		StSuspend& operator=(const StSuspend&) = delete;
	private:
		CBackgroundQueue&	mQueue;
	};

	// The main thread's wait until done() (the application's
	// CMailControl::WaitRunningTasks; tests: their own)
	typedef std::function<void(const std::function<bool()>& done)> WaitFunction;
	static void SetWait(WaitFunction wait);

	// Owners at work at once
	static const unsigned int cMaxRunning = 4;

private:
	struct SState;
	std::shared_ptr<SState>	mState;
};

#endif
