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

// Transitional (ASYNC-HARMONIZATION-PLAN.md, section 4.5, task H2): old
// synchronous code on the main thread waiting for work that may take long
// (the system keyring's unlock prompt), while the user interface stays alive.
// Not a C++26 facility: removed when its last caller is made asynchronous.
//
//   auto result = async::WaitPumping(std::move(sender), pump);
//
// The sender runs on a helper thread (through this_thread::sync_wait, so
// starts_on/continues_on inside it work as usual); meanwhile the calling
// thread runs pump() about every 50 ms.  The pump comes from the GUI layer
// (rule R6): it handles window events and returns true when the user asked to
// cancel, which requests stop on the sender (its receiver's stop token).
// The result is sync_wait's: an optional of the values (empty when the
// sender stopped); an error is rethrown on the calling thread.
//
// The pump may itself start another WaitPumping (an event handled meanwhile):
// they nest; the inner one ends first.

#ifndef __WAITPUMPING__MULBERRY__
#define __WAITPUMPING__MULBERRY__

#include "MxExecution.h"

#include <chrono>
#include <condition_variable>
#include <exception>
#include <mutex>
#include <optional>
#include <thread>
#include <utility>

namespace mulberry::async
{

template <class Sender, class Pump>
auto WaitPumping(Sender&& sender, Pump&& pump,
	std::chrono::milliseconds interval = std::chrono::milliseconds(50))
{
	mx::inplace_stop_source stop;
	auto stoppable = mx::write_env(std::forward<Sender>(sender), mx::prop(mx::get_stop_token, stop.get_token()));
	using Result = decltype(mx::this_thread::sync_wait(std::move(stoppable)));

	std::mutex lock;
	std::condition_variable signal;
	bool done = false;
	std::optional<Result> result;
	std::exception_ptr error;

	std::jthread worker([&]()
	{
		std::optional<Result> got;
		std::exception_ptr failed;
		try
		{
			got.emplace(mx::this_thread::sync_wait(std::move(stoppable)));
		}
		catch (...)
		{
			failed = std::current_exception();
		}
		std::lock_guard<std::mutex> guard(lock);
		result = std::move(got);
		error = failed;
		done = true;
		signal.notify_one();
	});

	{
		std::unique_lock<std::mutex> wait(lock);
		while (!done)
		{
			signal.wait_for(wait, interval);
			if (done)
				break;
			wait.unlock();
			const bool cancel = pump();
			if (cancel)
				stop.request_stop();
			wait.lock();
		}
	}
	worker.join();

	if (error)
		std::rethrow_exception(error);
	return std::move(*result);
}

} // namespace mulberry::async

#endif
