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

// A thread for blocking work (ASYNC-HARMONIZATION-PLAN.md, section 4.3, task
// H2): a std::jthread running a C++26 run_loop.  Mulberry's protocols block
// on sockets; their work runs on such threads, never on the main thread nor
// on the parallel scheduler (a blocked pool thread is lost for everyone).
//
//   async::IoContext io("imap: account");
//   mx::starts_on(io.GetScheduler(), async::Blocking(...))
//
// The destructor finishes the loop (what is queued still runs) and joins
// the thread: whoever owns the context must first stop and join the work
// given to it (its scope).

#ifndef __IOCONTEXT__MULBERRY__
#define __IOCONTEXT__MULBERRY__

#include "MxExecution.h"

#include <string>
#include <thread>
#include <utility>

namespace mulberry::async
{

class IoContext
{
public:
	using Scheduler = decltype(std::declval<mx::run_loop&>().get_scheduler());

	// name: shown by debuggers and ps (first 19 characters on FreeBSD)
	explicit IoContext(std::string name);
	~IoContext();

	Scheduler GetScheduler() noexcept
	{
		return mLoop.get_scheduler();
	}
	const std::string& GetName() const
	{
		return mName;
	}
	std::thread::id GetThreadId() const
	{
		return mThread.get_id();
	}

private:
	std::string		mName;
	mx::run_loop	mLoop;
	std::jthread	mThread;		// last: started once the loop exists

	IoContext(const IoContext&) = delete;
	IoContext& operator=(const IoContext&) = delete;
};

} // namespace mulberry::async

#endif
