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

// Tests of mulberry::async (ASYNC-HARMONIZATION-PLAN.md, task H2): MainLoop,
// IoContext, Blocking, WaitPumping, AppScope with PostToMain/RunOnMain and
// Shutdown.  No GUI: this program's own main() thread plays Mulberry's main
// thread, polling the main loop as the GUI adapter does.

#include "AppScope.h"
#include "Blocking.h"
#include "IoContext.h"
#include "MainLoop.h"
#include "WaitPumping.h"

#include <atomic>
#include <chrono>
#include <cstdio>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

namespace async = mulberry::async;
using namespace std::chrono_literals;

namespace
{

int sChecks = 0;
int sFailures = 0;

void Check(bool ok, const char* what, int line)
{
	++sChecks;
	if (!ok)
	{
		++sFailures;
		std::printf("FAILED (line %d): %s\n", line, what);
	}
}
#define CHECK(x) Check((x), #x, __LINE__)

// Polls the main loop until the condition holds or a second has passed
template <class Condition>
bool PollUntil(async::MainLoop& loop, Condition condition)
{
	for (int i = 0; i < 200 && !condition(); ++i)
	{
		loop.Poll();
		std::this_thread::sleep_for(5ms);
	}
	return condition();
}

// Starts a sender, recording how it ended
struct Outcome
{
	std::atomic<int> values{0};
	std::atomic<int> stops{0};
};

void TestMainLoop()
{
	async::MainLoop loop;
	CHECK(loop.InMainThread());
	CHECK(loop.Poll() == 0);

	// Work scheduled from other threads runs at the next poll, on this
	// thread, in order; the wake-up function is called for each
	std::atomic<int> wakeups{0};
	loop.SetWakeup([&wakeups] { ++wakeups; });
	mx::counting_scope scope;
	std::vector<int> order;
	std::vector<std::thread::id> threads;
	std::thread producer([&]
	{
		CHECK(!loop.InMainThread());
		for (int i = 0; i < 3; ++i)
			mx::spawn(mx::schedule(loop.GetScheduler()) | mx::then([&order, &threads, i]() noexcept
			{
				order.push_back(i);
				threads.push_back(std::this_thread::get_id());
			}), scope.get_token());
	});
	producer.join();
	CHECK(wakeups == 3);
	CHECK(order.empty());					// nothing runs before a poll
	CHECK(loop.Poll() == 3);
	CHECK((order == std::vector<int>{0, 1, 2}));
	CHECK(threads.size() == 3 && threads[0] == std::this_thread::get_id());

	// Work queued while polling waits for the next poll: a poll always ends
	int again = 0;
	std::function<void()> requeue = [&]
	{
		if (++again < 3)
			mx::spawn(mx::schedule(loop.GetScheduler()) | mx::then([&]() noexcept { requeue(); }), scope.get_token());
	};
	requeue();
	CHECK(again == 1);
	CHECK(loop.Poll() == 1 && again == 2);
	CHECK(loop.Poll() == 1 && again == 3);
	CHECK(loop.Poll() == 0);

	// A stop requested before the poll: completes as stopped
	Outcome outcome;
	mx::inplace_stop_source stop;
	auto stoppable = mx::write_env(mx::schedule(loop.GetScheduler()), mx::prop(mx::get_stop_token, stop.get_token()))
		| mx::then([&outcome]() noexcept { ++outcome.values; })
		| mx::upon_stopped([&outcome]() noexcept { ++outcome.stops; });
	mx::spawn(std::move(stoppable), scope.get_token());
	stop.request_stop();
	loop.Poll();
	CHECK(outcome.values == 0 && outcome.stops == 1);

	// continues_on: back to the main loop from another thread's work (the
	// result of background work, for the user interface)
	async::IoContext io("test-io");
	std::thread::id ran_on;
	std::thread::id came_back_on;
	auto round_trip = mx::starts_on(io.GetScheduler(), mx::just() | mx::then([]() noexcept { return std::this_thread::get_id(); }))
		| mx::continues_on(loop.GetScheduler())
		| mx::then([&](std::thread::id first) noexcept { ran_on = first; came_back_on = std::this_thread::get_id(); });
	mx::spawn(std::move(round_trip), scope.get_token());
	CHECK(PollUntil(loop, [&] { return came_back_on != std::thread::id(); }));
	CHECK(ran_on == io.GetThreadId() && came_back_on == std::this_thread::get_id());

	// Finish: what is queued, and what comes later, completes as stopped
	Outcome late;
	auto queued = mx::schedule(loop.GetScheduler()) | mx::then([&late]() noexcept { ++late.values; })
		| mx::upon_stopped([&late]() noexcept { ++late.stops; });
	mx::spawn(std::move(queued), scope.get_token());
	loop.Finish();
	CHECK(loop.IsFinished() && late.stops == 1 && late.values == 0);
	auto after = mx::schedule(loop.GetScheduler()) | mx::then([&late]() noexcept { ++late.values; })
		| mx::upon_stopped([&late]() noexcept { ++late.stops; });
	mx::spawn(std::move(after), scope.get_token());
	CHECK(late.stops == 2 && late.values == 0);

	mx::this_thread::sync_wait(scope.join());
}

void TestIoContext()
{
	std::thread::id id;
	{
		async::IoContext io("test-io-context");
		CHECK(io.GetName() == "test-io-context");
		id = io.GetThreadId();
		auto where = mx::this_thread::sync_wait(mx::starts_on(io.GetScheduler(),
			mx::just() | mx::then([] { return std::this_thread::get_id(); }))).value();
		CHECK(std::get<0>(where) == id && id != std::this_thread::get_id());

		// Work queued when the context goes still runs (finish, then join)
		std::atomic<int> ran{0};
		mx::counting_scope scope;
		for (int i = 0; i < 4; ++i)
			mx::spawn(mx::starts_on(io.GetScheduler(), mx::just() | mx::then([&ran]() noexcept { ++ran; })),
				scope.get_token());
		mx::this_thread::sync_wait(scope.join());
		CHECK(ran == 4);
	}
	CHECK(id != std::thread::id());
}

void TestBlocking()
{
	async::IoContext io("test-blocking");

	// A value, on the context's thread
	auto value = mx::this_thread::sync_wait(mx::starts_on(io.GetScheduler(), async::Blocking([](std::stop_token)
	{
		return std::string("from ") + (std::this_thread::get_id() != std::thread::id() ? "io" : "?");
	}))).value();
	CHECK(std::get<0>(value) == "from io");

	// void
	int calls = 0;
	auto none = mx::this_thread::sync_wait(async::Blocking([&calls](std::stop_token) { ++calls; }));
	CHECK(none.has_value() && calls == 1);

	// An exception: set_error, rethrown by sync_wait
	bool thrown = false;
	try
	{
		mx::this_thread::sync_wait(async::Blocking([](std::stop_token) -> int { throw std::runtime_error("socket"); }));
	}
	catch (const std::runtime_error& e)
	{
		thrown = std::string(e.what()) == "socket";
	}
	CHECK(thrown);

	// Stop: the receiver's stop token reaches the function's std::stop_token,
	// which ends its wait; the sender completes as stopped
	mx::counting_scope scope;
	std::atomic<bool> waiting{false};
	std::atomic<bool> saw_stop{false};
	Outcome outcome;
	auto slow = mx::starts_on(io.GetScheduler(), async::Blocking([&](std::stop_token stop)
	{
		waiting = true;
		for (int i = 0; i < 1000 && !stop.stop_requested(); ++i)
			std::this_thread::sleep_for(2ms);
		saw_stop = stop.stop_requested();
		return 1;
	}))
		| mx::then([&outcome](int) noexcept { ++outcome.values; })
		| mx::upon_error([](std::exception_ptr) noexcept {})
		| mx::upon_stopped([&outcome]() noexcept { ++outcome.stops; });
	mx::spawn(std::move(slow), scope.get_token());
	for (int i = 0; i < 500 && !waiting; ++i)
		std::this_thread::sleep_for(2ms);
	const auto start = std::chrono::steady_clock::now();
	scope.request_stop();
	mx::this_thread::sync_wait(scope.join());
	CHECK(saw_stop && outcome.stops == 1 && outcome.values == 0);
	CHECK(std::chrono::steady_clock::now() - start < 1s);
}

void TestWaitPumping()
{
	async::IoContext io("test-pumping");

	// The caller pumps while the work runs elsewhere; the result comes back
	int pumps = 0;
	auto result = async::WaitPumping(mx::starts_on(io.GetScheduler(), async::Blocking([](std::stop_token)
	{
		std::this_thread::sleep_for(300ms);
		return 42;
	})), [&pumps] { ++pumps; return false; }, 20ms);
	CHECK(result.has_value() && std::get<0>(*result) == 42);
	CHECK(pumps >= 5);

	// The pump cancels (the user's cancel key): stop requested, the result
	// is empty, and the wait ends at once
	int calls = 0;
	const auto start = std::chrono::steady_clock::now();
	auto cancelled = async::WaitPumping(mx::starts_on(io.GetScheduler(), async::Blocking([](std::stop_token stop)
	{
		for (int i = 0; i < 2500 && !stop.stop_requested(); ++i)
			std::this_thread::sleep_for(2ms);
		return 0;
	})), [&calls] { return ++calls >= 3; }, 20ms);
	CHECK(!cancelled.has_value());
	CHECK(std::chrono::steady_clock::now() - start < 2s);

	// An error is rethrown on the calling thread
	bool thrown = false;
	try
	{
		async::WaitPumping(async::Blocking([](std::stop_token) -> int { throw std::runtime_error("refused"); }),
			[] { return false; });
	}
	catch (const std::runtime_error& e)
	{
		thrown = std::string(e.what()) == "refused";
	}
	CHECK(thrown);

	// Nested: the pump handles an event that waits again
	bool nested_done = false;
	bool nested = false;
	auto outer = async::WaitPumping(async::Blocking([](std::stop_token)
	{
		std::this_thread::sleep_for(150ms);
		return 1;
	}), [&]
	{
		if (!nested)
		{
			nested = true;
			auto inner = async::WaitPumping(async::Blocking([](std::stop_token) { return 2; }), [] { return false; });
			nested_done = inner.has_value() && std::get<0>(*inner) == 2;
		}
		return false;
	}, 10ms);
	CHECK(outer.has_value() && std::get<0>(*outer) == 1 && nested_done);
}

void TestAppScope()
{
	async::MainLoop& main = async::Main();
	main.AttachToThisThread();
	CHECK(main.InMainThread());

	// RunOnMain on the main thread: at once
	int now = 0;
	async::RunOnMain([&now] { ++now; });
	CHECK(now == 1);

	// From another thread: posted, run at the next poll on the main thread
	std::atomic<int> posted{0};
	std::thread::id ran_on;
	std::thread other([&]
	{
		async::RunOnMain([&] { ++posted; ran_on = std::this_thread::get_id(); });
		async::PostToMain([&] { ++posted; });
	});
	other.join();
	CHECK(posted == 0);
	CHECK(PollUntil(main, [&] { return posted == 2; }));
	CHECK(ran_on == std::this_thread::get_id());

	// PostToMain on the main thread still waits for a poll
	int later = 0;
	async::PostToMain([&later] { ++later; });
	CHECK(later == 0);
	main.Poll();
	CHECK(later == 1);

	// An exception goes to the handler, not further
	std::string reported;
	async::SetExceptionHandler([&reported](std::exception_ptr error)
	{
		try
		{
			std::rethrow_exception(error);
		}
		catch (const std::exception& e)
		{
			reported = e.what();
		}
	});
	async::PostToMain([] { throw std::runtime_error("posted work failed"); });
	main.Poll();
	CHECK(reported == "posted work failed");

	// The free queue (async plan 9.7, step 3): not run by PollMain (the
	// waits and dialogs), only by PollMainWhenFree; not from inside its own
	// work; its exceptions to the handler
	int free_runs = 0;
	std::thread other_free([&] { async::PostWhenFree([&free_runs] { ++free_runs; }); });
	other_free.join();
	async::PostWhenFree([&free_runs]
	{
		++free_runs;
		async::PostWhenFree([&free_runs] { ++free_runs; });
		CHECK(async::PollMainWhenFree() == 0);
	});
	CHECK(async::PollMain() == 0);
	CHECK(free_runs == 0);
	CHECK(async::PollMainWhenFree() == 2);
	CHECK(free_runs == 2);
	CHECK(async::PollMainWhenFree() == 1);
	CHECK(free_runs == 3);
	std::size_t from_other = 1;
	std::thread polling([&from_other] { from_other = async::PollMainWhenFree(); });
	polling.join();
	CHECK(from_other == 0);
	async::PostWhenFree([] { throw std::runtime_error("free work failed"); });
	async::PollMainWhenFree();
	CHECK(reported == "free work failed");

	// Shutdown: queued work stops, blocking work sees its stop token, and
	// nothing runs afterwards
	async::IoContext io("test-shutdown");
	int never = 0;
	async::PostToMain([&never] { ++never; });
	async::PostWhenFree([&never] { ++never; });
	std::atomic<bool> stopped_blocking{false};
	std::atomic<bool> started{false};
	mx::spawn(mx::starts_on(io.GetScheduler(), async::Blocking([&](std::stop_token stop)
	{
		started = true;
		for (int i = 0; i < 2500 && !stop.stop_requested(); ++i)
			std::this_thread::sleep_for(2ms);
		stopped_blocking = stop.stop_requested();
	}))
		| mx::upon_error([](std::exception_ptr) noexcept {}), async::AppScope().get_token());
	for (int i = 0; i < 500 && !started; ++i)
		std::this_thread::sleep_for(2ms);
	const auto start = std::chrono::steady_clock::now();
	async::Shutdown();
	CHECK(never == 0 && stopped_blocking && main.IsFinished() && async::MainWhenFree().IsFinished());
	CHECK(std::chrono::steady_clock::now() - start < 2s);
	async::PostToMain([&never] { ++never; });
	async::PostWhenFree([&never] { ++never; });
	main.Poll();
	async::PollMainWhenFree();
	CHECK(never == 0);
	async::SetExceptionHandler(nullptr);
}

} // namespace

int main()
{
	TestMainLoop();
	TestIoContext();
	TestBlocking();
	TestWaitPumping();
	TestAppScope();
	if (sFailures)
	{
		std::printf("async-test: %d of %d checks failed\n", sFailures, sChecks);
		return 1;
	}
	std::printf("async-test: all %d checks passed\n", sChecks);
	return 0;
}
