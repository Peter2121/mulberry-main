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

// Tests of the background queue (ASYNC-HARMONIZATION-PLAN.md 9.8, step 2)
// with fake jobs: an owner's jobs one at a time and in order, several owners
// at once (a limit), the apply only when the main thread is free, a job asked
// again, a part before refusing, stop and suspension.  This program's main()
// thread plays Mulberry's main thread.

#include "CBackgroundQueue.h"

#include "AppScope.h"
#include "MainLoop.h"
#include "MainThread.h"
#include "ThreadStop.h"

#include <atomic>
#include <chrono>
#include <cstdio>
#include <memory>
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

// Polls both main-thread queues until the condition holds (two seconds at most)
template <class Condition>
bool PollUntil(Condition condition)
{
	for (int i = 0; i < 1000 && !condition(); ++i)
	{
		async::PollMain();
		async::PollMainWhenFree();
		std::this_thread::sleep_for(2ms);
	}
	return condition();
}

// The same with the plain queue only: the free one's work stays pending
template <class Condition>
bool PlainUntil(Condition condition)
{
	for (int i = 0; i < 1000 && !condition(); ++i)
	{
		async::PollMain();
		std::this_thread::sleep_for(2ms);
	}
	return condition();
}

// The plain queue polled a little (its work's end handled), the free one not
void PlainSettle()
{
	for (int i = 0; i < 20; ++i)
	{
		async::PollMain();
		std::this_thread::sleep_for(2ms);
	}
}

void Settle()
{
	for (int i = 0; i < 20; ++i)
	{
		async::PollMain();
		async::PollMainWhenFree();
		std::this_thread::sleep_for(2ms);
	}
}

// One fake job: its parts count what ran; its work waits for its gate (or
// its stop)
struct Fake
{
	std::string			mKey;
	bool				mGo = true;					// its part before's answer
	std::atomic<bool>	mGate{false};
	int					mBefore = 0;
	std::atomic<int>	mWorks{0};
	std::atomic<int>	mWorksOver{0};
	std::atomic<int>	mAborts{0};
	std::atomic<bool>	mSawThreadStop{false};
	int					mApplies = 0;
	int					mDropped = 0;
	std::vector<std::string>* mOrder = nullptr;		// the works' order, if wanted

	explicit Fake(const std::string& key) : mKey(key) {}

	CBackgroundQueue::SJob Job()
	{
		CBackgroundQueue::SJob job;
		job.mKey = mKey;
		job.mBefore = [this]() { mBefore++; return mGo; };
		job.mWork = [this](std::stop_token stop)
		{
			mWorks++;
			while (!mGate && !stop.stop_requested())
				std::this_thread::sleep_for(1ms);
			mSawThreadStop = async::ThreadStop().stop_requested();
			mWorksOver++;
		};
		job.mAbort = [this]() { mAborts++; };
		job.mApply = [this]()
		{
			mApplies++;
			if (mOrder != nullptr)
				mOrder->push_back(mKey);
		};
		job.mDropped = [this]() { mDropped++; };
		return job;
	}
};

void TestWait(const std::function<bool()>& done)
{
	for (int i = 0; i < 2500 && !done(); ++i)
	{
		async::PollMain();
		std::this_thread::sleep_for(2ms);
	}
}

const char sOwnerA = 0;
const char sOwnerB = 0;

void TestOrderAndOwners()
{
	CBackgroundQueue queue;
	std::vector<std::string> order;
	Fake a1("a1"), a2("a2"), b1("b1");
	a1.mOrder = &order;
	a2.mOrder = &order;
	queue.Add(&sOwnerA, a1.Job());
	queue.Add(&sOwnerA, a2.Job());
	queue.Add(&sOwnerB, b1.Job());

	// One job of an owner at a time; another owner's at once
	CHECK(PollUntil([&] { return (a1.mWorks == 1) && (b1.mWorks == 1); }));
	Settle();
	CHECK(a2.mWorks == 0);
	CHECK(queue.IsBusy(&sOwnerA, "a2"));

	// Its work over: the next of its owner begun at once, its apply only when
	// the main thread is free
	a1.mGate = true;
	CHECK(PlainUntil([&] { return a2.mWorks == 1; }));
	CHECK(a1.mApplies == 0);
	CHECK(PollUntil([&] { return a1.mApplies == 1; }));
	a2.mGate = true;
	b1.mGate = true;
	CHECK(PollUntil([&] { return (a2.mApplies == 1) && (b1.mApplies == 1); }));
	CHECK((order.size() == 2) && (order[0] == "a1") && (order[1] == "a2"));
	CHECK(!queue.IsBusy(&sOwnerA, "a1") && !queue.IsBusy(&sOwnerB, "b1"));
	CHECK(a1.mBefore == 1 && a1.mDropped == 0);
}

void TestLimit()
{
	CBackgroundQueue queue;
	std::vector<std::unique_ptr<Fake>> fakes;
	std::vector<std::unique_ptr<char>> owners;
	for (int i = 0; i < 6; ++i)
	{
		fakes.push_back(std::make_unique<Fake>("job"));
		owners.push_back(std::make_unique<char>(0));
		queue.Add(owners.back().get(), fakes.back()->Job());
	}
	CHECK(PollUntil([&] { int n = 0; for (auto& f : fakes) n += f->mWorks; return n == 4; }));
	Settle();
	int working = 0;
	for (auto& fake : fakes)
		working += fake->mWorks;
	CHECK(working == 4);
	for (auto& fake : fakes)
		fake->mGate = true;
	CHECK(PollUntil([&] { int n = 0; for (auto& f : fakes) n += f->mApplies; return n == 6; }));
}

void TestAgain()
{
	CBackgroundQueue queue;
	Fake waiting("w"), first("x");

	// Asked twice while it waits (its owner busy): one job
	queue.Add(&sOwnerA, first.Job());
	CHECK(PollUntil([&] { return first.mWorks == 1; }));
	queue.Add(&sOwnerA, waiting.Job());
	queue.Add(&sOwnerA, waiting.Job());

	// Asked again while it runs: again once after its apply
	queue.Add(&sOwnerA, first.Job());
	queue.Add(&sOwnerA, first.Job());
	first.mGate = true;
	waiting.mGate = true;
	CHECK(PollUntil([&] { return (first.mApplies == 2) && (waiting.mApplies == 1); }));
	Settle();
	CHECK(first.mApplies == 2 && first.mBefore == 2 && first.mWorks == 2);
	CHECK(waiting.mApplies == 1 && waiting.mWorks == 1);

	// Its part before refusing: dropped, nothing worked
	Fake refused("r");
	refused.mGo = false;
	queue.Add(&sOwnerB, refused.Job());
	Settle();
	CHECK(refused.mBefore == 1 && refused.mWorks == 0 && refused.mDropped == 1 && refused.mApplies == 0);
	CHECK(!queue.IsBusy(&sOwnerB, "r"));
}

void TestStop()
{
	CBackgroundQueue queue;
	Fake running("run"), waiting("wait"), other("other"), applying("apply");

	// One applying (its apply pending in the free queue)
	applying.mGate = true;
	queue.Add(&sOwnerB, applying.Job());
	CHECK(PlainUntil([&] { return applying.mWorksOver == 1; }));
	PlainSettle();
	queue.Add(&sOwnerA, running.Job());
	queue.Add(&sOwnerA, waiting.Job());
	queue.Add(&sOwnerB, other.Job());
	CHECK(PlainUntil([&] { return (running.mWorks == 1) && (other.mWorks == 1); }));

	// Owner A stopped: its running work aborted, its thread's stop seen,
	// waited for; its waiting job dropped; nothing applied
	queue.StopOwner(&sOwnerA);
	CHECK(running.mWorksOver == 1 && running.mAborts == 1 && running.mSawThreadStop);
	CHECK(running.mDropped == 1 && waiting.mDropped == 1 && waiting.mWorks == 0);
	CHECK(!queue.IsBusy(&sOwnerA, "run") && !queue.IsBusy(&sOwnerA, "wait"));
	Settle();
	CHECK(running.mApplies == 0 && waiting.mApplies == 0);

	// Owner B untouched
	other.mGate = true;
	CHECK(PollUntil([&] { return other.mApplies == 1; }));
	CHECK(applying.mApplies == 1);

	// An applying job stopped: never applied
	Fake late("late");
	late.mGate = true;
	queue.Add(&sOwnerA, late.Job());
	CHECK(PlainUntil([&] { return late.mWorksOver == 1; }));
	PlainSettle();
	queue.StopOwner(&sOwnerA);
	Settle();
	CHECK(late.mApplies == 0 && late.mDropped == 1);
}

void TestSuspend()
{
	CBackgroundQueue queue;
	Fake job("s");
	queue.Add(&sOwnerA, job.Job());
	CHECK(PollUntil([&] { return job.mWorks == 1; }));
	{
		CBackgroundQueue::StSuspend suspend(queue);

		// Aborted and waited for, waiting again, not begun while suspended
		CHECK(job.mAborts == 1 && job.mWorksOver == 1);
		CHECK(queue.IsBusy(&sOwnerA, "s"));
		job.mGate = true;
		Settle();
		CHECK(job.mWorks == 1);
	}

	// Begun again after, its part before again, applied once
	CHECK(PollUntil([&] { return job.mApplies == 1; }));
	CHECK(job.mBefore == 2 && job.mWorks == 2 && job.mDropped == 0);
}

} // namespace

int main()
{
	async::AttachMainThread();
	CBackgroundQueue::SetWait(TestWait);

	TestOrderAndOwners();
	TestLimit();
	TestAgain();
	TestStop();
	TestSuspend();

	async::Shutdown();
	if (sFailures)
	{
		std::printf("background-queue-test: %d of %d checks failed\n", sFailures, sChecks);
		return 1;
	}
	std::printf("background-queue-test: all %d checks passed\n", sChecks);
	return 0;
}
