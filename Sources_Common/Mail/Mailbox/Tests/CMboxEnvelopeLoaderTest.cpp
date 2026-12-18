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

// Tests of CMboxEnvelopeLoader (ASYNC-HARMONIZATION-PLAN.md 10.10, task C4)
// with a fake mailbox and connection: the phases and their threads, the
// queue's order, a busy connection, stopping (a batch left to finish, an
// abort after the delay, the answer dropped or replayed), a completion after
// the loader is gone, re-entry from phase 3.  No network, no GUI: this
// program's main() thread plays Mulberry's main thread.

#include "CMboxEnvelopeLoader.h"

#include "AppScope.h"
#include "MainLoop.h"
#include "MainThread.h"

#include <atomic>
#include <chrono>
#include <cstdio>
#include <mutex>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

namespace async = mulberry::async;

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
		std::fprintf(stderr, "FAILED line %d: %s\n", line, what);
	}
}

#define CHECK(x) Check((x), #x, __LINE__)

// The wait Mulberry gives (WaitRunningTasks): here the main loop polled
void Wait(const std::function<bool()>& done)
{
	const std::chrono::steady_clock::time_point limit = std::chrono::steady_clock::now() + std::chrono::seconds(20);
	while (!done() && (std::chrono::steady_clock::now() < limit))
	{
		async::Main().Poll();
		std::this_thread::sleep_for(std::chrono::milliseconds(1));
	}
}

void PollFor(std::chrono::milliseconds duration)
{
	const std::chrono::steady_clock::time_point limit = std::chrono::steady_clock::now() + duration;
	while (std::chrono::steady_clock::now() < limit)
	{
		async::Main().Poll();
		std::this_thread::sleep_for(std::chrono::milliseconds(1));
	}
}

// What the loader did, in order ("P5" Prepare of 5, "C5" its capture, "R",
// "F5" / "F5!" Finish ok / failed, "D" / "D!" Drop / aborted, "A" Abort)
struct SFake : public CMboxEnvelopeLoader::IBackend
{
	std::mutex					mLock;
	std::vector<std::string>	mLog;
	std::thread::id				mMain = std::this_thread::get_id();
	std::atomic<bool>			mCaptureOffMain{true};
	std::atomic<bool>			mOthersOnMain{true};

	// Capture's behaviour
	std::atomic<bool>			mHold{false};		// waits until released or stopped
	std::atomic<bool>			mIgnoreStop{false};	// a capture deaf to stop (until aborted)
	std::atomic<bool>			mAborted{false};
	CMboxEnvelopeLoader::IBackend::ECapture	mResult = eComplete;
	int							mBusyReplays = 0;	// Replay answers eBusy this many times
	std::function<void()>		mOnFinish;

	void Note(const std::string& entry)
	{
		std::lock_guard<std::mutex> lock(mLock);
		mLog.push_back(entry);
	}
	std::vector<std::string> Log()
	{
		std::lock_guard<std::mutex> lock(mLock);
		return mLog;
	}
	void OnMain()
	{
		if (std::this_thread::get_id() != mMain)
			mOthersOnMain = false;
	}

	virtual bool Prepare(unsigned long msg_num, unsigned long, CMboxEnvelopeLoader::SPlan& plan)
	{
		OnMain();
		Note("P" + std::to_string(msg_num));
		if (msg_num == 0)
			return false;
		plan.mNums.assign(1, msg_num);
		return true;
	}

	virtual ECapture Capture(const CMboxEnvelopeLoader::SPlan& plan, std::stop_token stop)
	{
		if (std::this_thread::get_id() == mMain)
			mCaptureOffMain = false;

		// As the real one: a stop, once the capture runs, aborts the connection
		std::stop_callback abort(stop, [this]() { Abort(); });
		while (mHold.load())
		{
			if (stop.stop_requested() && !mIgnoreStop.load())
				break;
			if (mAborted.load())
				break;
			std::this_thread::sleep_for(std::chrono::milliseconds(2));
		}
		Note("C" + std::to_string(plan.mNums.empty() ? 0 : plan.mNums.front()));
		return mAborted.load() ? eBroken : mResult;
	}

	virtual CMboxEnvelopeLoader::EReplay Replay(bool must, std::exception_ptr&)
	{
		OnMain();
		if (!must && (mBusyReplays > 0))
		{
			mBusyReplays--;
			Note("busy");
			return CMboxEnvelopeLoader::eBusy;
		}
		Note("R");
		return CMboxEnvelopeLoader::eReplayed;
	}

	virtual void Finish(const CMboxEnvelopeLoader::SPlan& plan, bool failed)
	{
		OnMain();
		Note("F" + std::to_string(plan.mNums.empty() ? 0 : plan.mNums.front()) + (failed ? "!" : ""));
		if (mOnFinish)
			mOnFinish();
	}

	virtual void Drop(bool aborted)
	{
		OnMain();
		Note(aborted ? "D!" : "D");
	}

	void Abort()
	{
		mAborted = true;
		Note("A");
	}
};

bool Contains(const std::vector<std::string>& log, const std::string& entry)
{
	for (const std::string& e : log)
	{
		if (e == entry)
			return true;
	}
	return false;
}

int IndexOf(const std::vector<std::string>& log, const std::string& entry)
{
	for (std::size_t i = 0; i < log.size(); i++)
	{
		if (log[i] == entry)
			return static_cast<int>(i);
	}
	return -1;
}

std::shared_ptr<CMboxEnvelopeLoader> MakeLoader(SFake& fake, const void* account = reinterpret_cast<const void*>(1))
{
	return std::make_shared<CMboxEnvelopeLoader>(&fake, account, "test", Wait);
}

void TestPhases()
{
	SFake fake;
	std::shared_ptr<CMboxEnvelopeLoader> loader = MakeLoader(fake);
	std::exception_ptr failure;
	CHECK(loader->RequestAndWait(7, 0, failure) == CMboxEnvelopeLoader::eDone);
	const std::vector<std::string> log = fake.Log();
	CHECK((log.size() == 4) && (log[0] == "P7") && (log[1] == "C7") && (log[2] == "R") && (log[3] == "F7"));
	CHECK(fake.mCaptureOffMain.load());
	CHECK(fake.mOthersOnMain.load());
	CHECK(!loader->IsBusy());

	// Nothing to fetch: done at once
	CHECK(loader->RequestAndWait(0, 0, failure) == CMboxEnvelopeLoader::eDone);
	loader->Stop(true);
}

void TestQueueOrder()
{
	SFake fake;
	fake.mHold = true;
	std::shared_ptr<CMboxEnvelopeLoader> loader = MakeLoader(fake);
	loader->Request(1);
	PollFor(std::chrono::milliseconds(20));
	CHECK(loader->IsBusy());
	loader->Request(2);
	loader->Request(3);
	loader->Request(2);				// moved to the front again
	fake.mHold = false;
	Wait([&loader]() { return !loader->IsBusy(); });
	PollFor(std::chrono::milliseconds(50));
	Wait([&loader]() { return !loader->IsBusy(); });
	const std::vector<std::string> log = fake.Log();
	// 1 was running; then the newest first: 2, then 3; 2 fetched once
	CHECK((IndexOf(log, "P1") < IndexOf(log, "P2")) && (IndexOf(log, "P2") < IndexOf(log, "P3")));
	int prepares2 = 0;
	for (const std::string& e : log)
		prepares2 += (e == "P2") ? 1 : 0;
	CHECK(prepares2 == 1);
	CHECK(Contains(log, "F3"));
	loader->Stop(true);
}

void TestBusyReplay()
{
	SFake fake;
	fake.mBusyReplays = 2;
	std::shared_ptr<CMboxEnvelopeLoader> loader = MakeLoader(fake);
	std::exception_ptr failure;
	CHECK(loader->RequestAndWait(4, 0, failure) == CMboxEnvelopeLoader::eDone);
	const std::vector<std::string> log = fake.Log();
	CHECK((IndexOf(log, "busy") >= 0) && (IndexOf(log, "R") > IndexOf(log, "busy")) && Contains(log, "F4"));
	loader->Stop(true);
}

void TestNotSent()
{
	SFake fake;
	fake.mResult = CMboxEnvelopeLoader::IBackend::eNotSent;
	std::shared_ptr<CMboxEnvelopeLoader> loader = MakeLoader(fake);
	std::exception_ptr failure;
	CHECK(loader->RequestAndWait(5, 0, failure) == CMboxEnvelopeLoader::eNotSent);
	const std::vector<std::string> log = fake.Log();
	CHECK(!Contains(log, "R") && Contains(log, "F5!"));
	loader->Stop(true);
}

void TestStopLetsBatchFinish()
{
	// Closing: the batch finishes (released 100 ms later), its answer dropped
	SFake fake;
	fake.mHold = true;
	fake.mIgnoreStop = true;
	std::shared_ptr<CMboxEnvelopeLoader> loader = MakeLoader(fake);
	loader->Request(8);
	PollFor(std::chrono::milliseconds(20));
	std::thread releaser([&fake]()
	{
		std::this_thread::sleep_for(std::chrono::milliseconds(100));
		fake.mHold = false;
	});
	loader->Stop(true);
	releaser.join();
	const std::vector<std::string> log = fake.Log();
	CHECK(Contains(log, "C8") && Contains(log, "D") && !Contains(log, "A") && !Contains(log, "R"));
	CHECK(!loader->IsBusy());
}

void TestStopAbortsAfterDelay()
{
	// A capture that does not finish: aborted after sAbortAfter, dropped as
	// broken (the connection out of step)
	SFake fake;
	fake.mHold = true;
	fake.mIgnoreStop = true;
	CMboxEnvelopeLoader::sAbortAfter = std::chrono::milliseconds(150);
	std::shared_ptr<CMboxEnvelopeLoader> loader = MakeLoader(fake);
	loader->Request(9);
	PollFor(std::chrono::milliseconds(20));
	const std::chrono::steady_clock::time_point start = std::chrono::steady_clock::now();
	loader->Stop(true);
	const auto took = std::chrono::steady_clock::now() - start;
	const std::vector<std::string> log = fake.Log();
	CHECK(took >= std::chrono::milliseconds(140));
	CHECK(took < std::chrono::seconds(5));
	CHECK(Contains(log, "D!"));
	CMboxEnvelopeLoader::sAbortAfter = std::chrono::milliseconds(10000);
}

void TestStopStayingOpenReplays()
{
	// The mailbox stays open (the preferences replaced): the answer replayed
	SFake fake;
	fake.mHold = true;
	fake.mIgnoreStop = true;
	std::shared_ptr<CMboxEnvelopeLoader> loader = MakeLoader(fake);
	loader->Request(6);
	PollFor(std::chrono::milliseconds(20));
	std::thread releaser([&fake]()
	{
		std::this_thread::sleep_for(std::chrono::milliseconds(50));
		fake.mHold = false;
	});
	loader->Stop(false);
	releaser.join();
	std::vector<std::string> log = fake.Log();
	CHECK(Contains(log, "R") && Contains(log, "F6") && !Contains(log, "D"));
	CHECK(loader->IsStopped());

	// Stopped: requests wait; resumed: they run
	loader->Request(10);
	PollFor(std::chrono::milliseconds(20));
	CHECK(!Contains(fake.Log(), "P10"));
	loader->Resume();
	loader->Request(10);
	Wait([&fake]() { return Contains(fake.Log(), "F10"); });
	CHECK(Contains(fake.Log(), "F10"));
	loader->Stop(true);
}

void TestCompletionAfterDestruction()
{
	// Stopped and gone while its completion is still to be polled
	SFake fake;
	{
		std::shared_ptr<CMboxEnvelopeLoader> loader = MakeLoader(fake);
		loader->Request(11);
		Wait([&fake]() { return Contains(fake.Log(), "C11"); });
		loader->Stop(true);
	}
	PollFor(std::chrono::milliseconds(30));		// the completion finds nothing
	CHECK(!Contains(fake.Log(), "F11"));
}

void TestReentry()
{
	// A fetch asked from phase 3 (a replay's _PostProcess, a sort): eNotHere
	SFake fake;
	std::shared_ptr<CMboxEnvelopeLoader> loader = MakeLoader(fake);
	CMboxEnvelopeLoader::EResult nested = CMboxEnvelopeLoader::eDone;
	fake.mOnFinish = [&loader, &nested]()
	{
		std::exception_ptr inner;
		nested = loader->RequestAndWait(12, 0, inner);
	};
	std::exception_ptr failure;
	CHECK(loader->RequestAndWait(13, 0, failure) == CMboxEnvelopeLoader::eDone);
	CHECK(nested == CMboxEnvelopeLoader::eNotHere);
	fake.mOnFinish = nullptr;
	loader->Stop(true);
}

void TestStopAll()
{
	SFake fake1;
	SFake fake2;
	fake1.mHold = true;
	std::shared_ptr<CMboxEnvelopeLoader> loader1 = MakeLoader(fake1, reinterpret_cast<const void*>(1));
	std::shared_ptr<CMboxEnvelopeLoader> loader2 = MakeLoader(fake2, reinterpret_cast<const void*>(2));
	loader1->Request(14);
	PollFor(std::chrono::milliseconds(20));
	CMboxEnvelopeLoader::StopAccount(reinterpret_cast<const void*>(2), false);
	CHECK(loader2->IsStopped() && !loader1->IsStopped());
	std::thread releaser([&fake1]()
	{
		std::this_thread::sleep_for(std::chrono::milliseconds(50));
		fake1.mHold = false;
	});
	CMboxEnvelopeLoader::StopAll(false);		// fake1's batch left to finish
	releaser.join();
	CHECK(loader1->IsStopped() && !loader1->IsBusy());
	CMboxEnvelopeLoader::ResumeAll();
	CHECK(!loader1->IsStopped() && !loader2->IsStopped());

	// Stopped for closing: never resumed (its mailbox may be gone)
	CMboxEnvelopeLoader::StopAll(true);
	CMboxEnvelopeLoader::ResumeAll();
	CHECK(loader1->IsStopped() && loader2->IsStopped());
}

} // namespace

int main()
{
	async::Main().AttachToThisThread();

	TestPhases();
	TestQueueOrder();
	TestBusyReplay();
	TestNotSent();
	TestStopLetsBatchFinish();
	TestStopAbortsAfterDelay();
	TestStopStayingOpenReplays();
	TestCompletionAfterDestruction();
	TestReentry();
	TestStopAll();

	async::Shutdown();

	if (sFailures)
	{
		std::fprintf(stderr, "mbox-loader-test: %d of %d checks failed\n", sFailures, sChecks);
		return 1;
	}
	std::printf("mbox-loader-test: all %d checks passed\n", sChecks);
	return 0;
}
