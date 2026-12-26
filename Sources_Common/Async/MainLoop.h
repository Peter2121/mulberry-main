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

// The main thread as a C++26 scheduler (ASYNC-HARMONIZATION-PLAN.md, section
// 4.1, task H2), without GUI dependencies.
//
// C++26's run_loop runs until finish(); a GUI event loop needs instead to run
// what is queued and return.  MainLoop is written against the standard
// scheduler concept the way run_loop is: work scheduled on it is queued, and
// the GUI adapter (the only toolkit-specific part) calls Poll() from the
// toolkit's loop and may set a wake-up function to be called when work
// arrives.  With JX, CPeriodicCheck polls at idle time.
//
//   mx::schedule(async::Main().GetScheduler()) | mx::then(...)
//   ... | mx::continues_on(async::Main().GetScheduler())
//
// A scheduled operation completes with set_value on the main thread at the
// next Poll(), or with set_stopped when its receiver's stop token is set by
// then, or when the loop is finished (Finish(): at quit).

#ifndef __MAINLOOP__MULBERRY__
#define __MAINLOOP__MULBERRY__

#include "MxExecution.h"

#include <atomic>
#include <cstddef>
#include <functional>
#include <mutex>
#include <thread>

namespace mulberry::async
{

class MainLoop
{
	struct OperationBase;

public:
	class Scheduler;
	struct Attributes;
	class ScheduleSender;

	MainLoop();
	~MainLoop();

	Scheduler GetScheduler() noexcept;

	// Runs the operations queued before this call (work queued while they
	// run waits for the next Poll()); the number run.  Main thread only.
	std::size_t Poll();

	// Called (from any thread) each time work is queued; set by the GUI
	// adapter, before other threads use the loop
	void SetWakeup(std::function<void()> wakeup);

	// The main thread: the one that created the loop, or the one that calls
	// AttachToThisThread() (the application, at start)
	void AttachToThisThread();
	bool InMainThread() const;

	// Queued and later work completes as stopped (at quit)
	void Finish();
	bool IsFinished() const;

private:
	mutable std::mutex				mLock;
	OperationBase*					mHead;
	OperationBase*					mTail;
	bool							mFinished;
	std::function<void()>			mWakeup;
	std::atomic<std::thread::id>	mMainThread;

	void Push(OperationBase* operation);

	MainLoop(const MainLoop&) = delete;
	MainLoop& operator=(const MainLoop&) = delete;

	struct OperationBase
	{
		OperationBase* mNext = nullptr;
		virtual void Run() noexcept = 0;		// on the main thread: set_value, or set_stopped if stop was requested
		virtual void Stop() noexcept = 0;		// set_stopped (finished loop)
	protected:
		~OperationBase() = default;
	};

	template <class Receiver>
	struct Operation final : OperationBase
	{
		using operation_state_concept = mx::operation_state_t;

		Operation(MainLoop* loop, Receiver receiver) : mLoop(loop), mReceiver(static_cast<Receiver&&>(receiver)) {}
		Operation(const Operation&) = delete;
		Operation& operator=(const Operation&) = delete;

		void start() & noexcept
		{
			mLoop->Push(this);
		}

		void Run() noexcept override
		{
			if (mx::get_stop_token(mx::get_env(mReceiver)).stop_requested())
				mx::set_stopped(static_cast<Receiver&&>(mReceiver));
			else
				mx::set_value(static_cast<Receiver&&>(mReceiver));
		}
		void Stop() noexcept override
		{
			mx::set_stopped(static_cast<Receiver&&>(mReceiver));
		}

		MainLoop*	mLoop;
		Receiver	mReceiver;
	};

public:
	// Where a scheduled sender completes with a value: the main loop
	struct Attributes
	{
		MainLoop* mLoop;
		Scheduler query(mx::get_completion_scheduler_t<mx::set_value_t>) const noexcept;
	};

	// What schedule() returns
	class ScheduleSender
	{
	public:
		using sender_concept = mx::sender_t;
		using completion_signatures = mx::completion_signatures<mx::set_value_t(), mx::set_stopped_t()>;

		explicit ScheduleSender(MainLoop* loop) noexcept : mLoop(loop) {}

		template <class Receiver>
		Operation<Receiver> connect(Receiver receiver) const
		{
			return Operation<Receiver>(mLoop, static_cast<Receiver&&>(receiver));
		}

		Attributes get_env() const noexcept
		{
			return Attributes{mLoop};
		}

	private:
		MainLoop* mLoop;
	};

	class Scheduler
	{
	public:
		using scheduler_concept = mx::scheduler_t;

		explicit Scheduler(MainLoop* loop) noexcept : mLoop(loop) {}

		ScheduleSender schedule() const noexcept
		{
			return ScheduleSender(mLoop);
		}

		bool operator==(const Scheduler&) const noexcept = default;

	private:
		MainLoop* mLoop;
	};
};

inline MainLoop::Scheduler MainLoop::Attributes::query(mx::get_completion_scheduler_t<mx::set_value_t>) const noexcept
{
	return Scheduler(mLoop);
}

inline MainLoop::Scheduler MainLoop::GetScheduler() noexcept
{
	return Scheduler(this);
}

// The application's main loop
MainLoop& Main();

// The main thread's work to run only when it is free (async plan 9.7, step
// 3): the GUI adapter polls it from its idle time at the first level, never
// inside a dialog, a busy dialog or a nested wait (PollMainWhenFree,
// MainThread.h).  For completions that open mailboxes, install accounts or
// show their alerts: not in the middle of another command.
MainLoop& MainWhenFree();

} // namespace mulberry::async

#endif
