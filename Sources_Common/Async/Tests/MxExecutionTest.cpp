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

// Tests of the C++26 std::execution facilities Mulberry uses, through
// MxExecution.h (ASYNC-HARMONIZATION-PLAN.md, task H1): mx:: names only.
// No GUI, no network.

#include "MxExecution.h"

#include <atomic>
#include <chrono>
#include <cstdio>
#include <optional>
#include <stdexcept>
#include <string>
#include <thread>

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

template <class Sender>
auto Value(Sender&& sender)
{
	return std::get<0>(mx::this_thread::sync_wait(std::forward<Sender>(sender)).value());
}

// A run_loop on its own thread, as Mulberry's I/O threads will be (task H2)
class LoopThread
{
public:
	LoopThread() : mThread([this] { mLoop.run(); }) {}
	~LoopThread()
	{
		mLoop.finish();
		mThread.join();
	}
	auto GetScheduler() { return mLoop.get_scheduler(); }
	std::thread::id GetId() const { return mThread.get_id(); }

private:
	mx::run_loop	mLoop;
	std::thread		mThread;
};

void TestBasics()
{
	CHECK(Value(mx::just(42)) == 42);
	CHECK(Value(mx::just(20) | mx::then([](int v) { return v + 1; })) == 21);
	CHECK(Value(mx::just(5) | mx::let_value([](int v) { return mx::just(v * 2); })) == 10);

	auto [a, b, c] = mx::this_thread::sync_wait(mx::when_all(mx::just(1), mx::just(std::string("two")),
		mx::just(3.0))).value();
	CHECK(a == 1 && b == "two" && c == 3.0);
}

void TestErrorsAndStopped()
{
	// An exception: caught by upon_error, or rethrown by sync_wait
	auto failing = mx::just() | mx::then([]() -> int { throw std::runtime_error("broken"); });
	CHECK(Value(std::move(failing) | mx::upon_error([](std::exception_ptr) { return -1; })) == -1);
	bool thrown = false;
	try
	{
		mx::this_thread::sync_wait(mx::just() | mx::then([]() -> int { throw std::runtime_error("broken"); }));
	}
	catch (const std::runtime_error& e)
	{
		thrown = std::string(e.what()) == "broken";
	}
	CHECK(thrown);

	// Stopped: no value (an empty optional), or turned into a value.
	// sync_wait needs a sender that can produce a value: work given to a
	// closed scope (a window being closed) is refused, so spawn_future
	// completes as stopped
	mx::counting_scope closed;
	closed.close();
	auto refused = mx::spawn_future(mx::just(1), closed.get_token());
	CHECK(!mx::this_thread::sync_wait(std::move(refused)).has_value());
	mx::this_thread::sync_wait(closed.join());
	CHECK(Value(mx::just_stopped() | mx::upon_stopped([] { return 7; })) == 7);
}

void TestThreads()
{
	LoopThread io;
	const std::thread::id main_id = std::this_thread::get_id();

	// starts_on: the work runs on the loop's thread
	auto where = Value(mx::starts_on(io.GetScheduler(), mx::just() | mx::then([] { return std::this_thread::get_id(); })));
	CHECK(where == io.GetId() && where != main_id);

	// continues_on: back to another loop afterwards (as background work
	// continues on Mulberry's main loop in H2)
	LoopThread other;
	auto hop = mx::starts_on(io.GetScheduler(), mx::just() | mx::then([] { return std::this_thread::get_id(); }))
		| mx::continues_on(other.GetScheduler())
		| mx::then([](std::thread::id first) { return first != std::this_thread::get_id(); });
	CHECK(Value(std::move(hop)));

	// when_all of work on two threads
	auto both = mx::when_all(mx::starts_on(io.GetScheduler(), mx::just(20)),
		mx::starts_on(other.GetScheduler(), mx::just(22)));
	auto [x, y] = mx::this_thread::sync_wait(std::move(both)).value();
	CHECK(x + y == 42);
}

void TestScope()
{
	LoopThread io;
	mx::counting_scope scope;

	// spawn: work started without waiting, owned by the scope.  It must not
	// fail (C++26): errors are handled before spawning.
	std::atomic<int> ran{0};
	for (int i = 0; i < 5; ++i)
		mx::spawn(mx::starts_on(io.GetScheduler(), mx::just() | mx::then([&ran]() noexcept { ++ran; })),
			scope.get_token());

	// spawn_future: started at once, its result awaited later
	auto future = mx::spawn_future(mx::starts_on(io.GetScheduler(), mx::just(7)), scope.get_token());
	CHECK(Value(std::move(future)) == 7);

	mx::this_thread::sync_wait(scope.join());
	CHECK(ran == 5);

	// request_stop: work spawned in the scope sees the stop request through
	// its receiver's stop token (read_env)
	mx::counting_scope stopping;
	std::atomic<bool> saw_stop{false};
	std::atomic<bool> started{false};
	auto waits = mx::read_env(mx::get_stop_token)
		| mx::then([&](auto token) noexcept {
			started = true;
			for (int i = 0; i < 500 && !token.stop_requested(); ++i)
				std::this_thread::sleep_for(std::chrono::milliseconds(2));
			saw_stop = token.stop_requested();
		});
	mx::spawn(mx::starts_on(io.GetScheduler(), std::move(waits)), stopping.get_token());
	for (int i = 0; i < 500 && !started; ++i)
		std::this_thread::sleep_for(std::chrono::milliseconds(2));
	stopping.request_stop();
	mx::this_thread::sync_wait(stopping.join());
	CHECK(saw_stop);
}

void TestStopTokens()
{
	mx::inplace_stop_source source;
	mx::inplace_stop_token token = source.get_token();
	int called = 0;
	{
		mx::inplace_stop_callback callback(token, [&called] { ++called; });
		CHECK(!token.stop_requested() && token.stop_possible());
		CHECK(source.request_stop());
		CHECK(!source.request_stop());				// only the first request counts
	}
	CHECK(called == 1 && token.stop_requested());

	// A callback registered after the request runs at once
	int late = 0;
	mx::inplace_stop_callback after(token, [&late] { ++late; });
	CHECK(late == 1);
}

void TestParallelScheduler()
{
	auto pool = mx::get_parallel_scheduler();
	auto result = Value(mx::starts_on(pool, mx::just(6) | mx::then([](int v) { return v * 7; })));
	CHECK(result == 42);
}

mx::task<int> Twice(int value)
{
	co_return 2 * value;
}

mx::task<int> Sum()
{
	const int a = co_await Twice(10);
	const int b = co_await mx::just(22);
	co_return a + b;
}

void TestTask()
{
	CHECK(Value(Twice(21)) == 42);
	CHECK(Value(Sum()) == 42);
}

} // namespace

int main()
{
	TestBasics();
	TestErrorsAndStopped();
	TestThreads();
	TestScope();
	TestStopTokens();
	TestParallelScheduler();
	TestTask();
	if (sFailures)
	{
		std::printf("mx-execution-test: %d of %d checks failed\n", sFailures, sChecks);
		return 1;
	}
	std::printf("mx-execution-test: all %d checks passed\n", sChecks);
	return 0;
}
