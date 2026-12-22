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
// the loader is gone, re-entry from phase 3; the background load (10.11,
// task C5): its batches and their size, its steps and passes, requests going
// first, retries, stop and retarget.  No network, no GUI: this program's
// main() thread plays Mulberry's main thread.

#include "CMboxEnvelopeLoader.h"

#include "AppScope.h"
#include "MainLoop.h"
#include "MainThread.h"

#include <atomic>
#include <chrono>
#include <cstdio>
#include <mutex>
#include <set>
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

	// The mailbox of the background load: messages 1..mCount, what each has
	unsigned long				mCount = 0;
	std::vector<bool>			mHave[2];			// per kind: envelopes, References
	std::vector<int>			mPlanned;			// times planned (both kinds)
	std::set<unsigned long>		mLoseOnce;			// filled only by their second fetch
	std::set<unsigned long>		mNeverFill;			// never filled
	std::vector<unsigned long>	mLoadSizes;			// each load batch's size, in order

	// Capture's behaviour
	std::atomic<bool>			mHold{false};		// waits until released or stopped
	std::atomic<int>			mHoldKind{-1};		// only batches of this kind held (-1: all)
	std::atomic<unsigned long>	mHoldFrom{0};		// only batches starting from this number held
	std::atomic<int>			mNotSentCount{0};	// captures answering eNotSent first
	std::atomic<int>			mCaptureSleep{0};	// ms each capture lasts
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

	void SetCount(unsigned long count)
	{
		mCount = count;
		mHave[0].assign(count + 1, false);
		mHave[1].assign(count + 1, false);
		mPlanned.assign(count + 1, 0);
	}

	bool HasAll(CMboxEnvelopeLoader::EKind kind) const
	{
		for (unsigned long i = 1; i <= mCount; i++)
		{
			if (!mHave[kind][i] && (mNeverFill.count(i) == 0))
				return false;
		}
		return true;
	}

	// The cursor is the next number to look at, minus one
	virtual bool PrepareLoad(unsigned long& cursor, unsigned long count, CMboxEnvelopeLoader::SPlan& plan)
	{
		OnMain();
		plan.mNums.clear();
		unsigned long num = cursor + 1;
		for (; (num <= mCount) && (plan.mNums.size() < count); num++)
		{
			if (!mHave[plan.mKind][num])
			{
				plan.mNums.push_back(num);
				mPlanned[num]++;
			}
		}
		cursor = num - 1;
		if (!plan.mNums.empty())
		{
			mLoadSizes.push_back(plan.mNums.size());
			Note(std::string(plan.mKind == CMboxEnvelopeLoader::eReferences ? "LR" : "LE") +
				std::to_string(plan.mNums.front()) + "x" + std::to_string(plan.mNums.size()));
		}
		return !plan.mNums.empty();
	}

	virtual unsigned long CountMissing(CMboxEnvelopeLoader::EKind kind)
	{
		OnMain();
		unsigned long missing = 0;
		for (unsigned long i = 1; i <= mCount; i++)
			missing += mHave[kind][i] ? 0 : 1;
		return missing;
	}

	virtual ECapture Capture(const CMboxEnvelopeLoader::SPlan& plan, std::stop_token stop)
	{
		if (std::this_thread::get_id() == mMain)
			mCaptureOffMain = false;
		if (mCaptureSleep.load() > 0)
			std::this_thread::sleep_for(std::chrono::milliseconds(mCaptureSleep.load()));
		if (mNotSentCount.load() > 0)
		{
			mNotSentCount--;
			Note("N");
			return eNotSent;
		}

		// As the real one: a stop, once the capture runs, aborts the connection
		std::stop_callback abort(stop, [this]() { Abort(); });
		const unsigned long first = plan.mNums.empty() ? 0 : plan.mNums.front();
		while (mHold.load() && ((mHoldKind.load() < 0) || (mHoldKind.load() == plan.mKind)) && (first >= mHoldFrom.load()))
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

		// The background load's messages filled (but those lost once or never)
		if (!failed && (mCount > 0))
		{
			for (unsigned long num : plan.mNums)
			{
				if ((num > mCount) || (mNeverFill.count(num) != 0))
					continue;
				if ((mLoseOnce.count(num) != 0) && (mPlanned[num] < 2))
					continue;
				mHave[plan.mKind][num] = true;
			}
		}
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

// The background load's notifications, as the main thread receives them
struct SEvents
{
	std::vector<CMboxEnvelopeLoader::ELoadEvent>	mEvents;
	std::vector<CMboxEnvelopeLoader::SLoadProgress>	mProgress;
	bool											mOnMain = true;
	std::thread::id									mMain = std::this_thread::get_id();

	CMboxEnvelopeLoader::LoadNotify Notify()
	{
		return [this](CMboxEnvelopeLoader::ELoadEvent event, const CMboxEnvelopeLoader::SLoadProgress& progress)
		{
			if (std::this_thread::get_id() != mMain)
				mOnMain = false;
			mEvents.push_back(event);
			mProgress.push_back(progress);
		};
	}
	bool Ended() const
	{
		return !mEvents.empty() && (mEvents.back() != CMboxEnvelopeLoader::eLoadBatch);
	}
	int Count(CMboxEnvelopeLoader::ELoadEvent event) const
	{
		int count = 0;
		for (CMboxEnvelopeLoader::ELoadEvent e : mEvents)
			count += (e == event) ? 1 : 0;
		return count;
	}
};

const std::vector<CMboxEnvelopeLoader::EKind> kEnvelopes{CMboxEnvelopeLoader::eEnvelopes};
const std::vector<CMboxEnvelopeLoader::EKind> kBoth{CMboxEnvelopeLoader::eEnvelopes, CMboxEnvelopeLoader::eReferences};

void TestLoadAll()
{
	// 1000 messages: batches of 250, 500 (a fast batch doubles), the rest
	SFake fake;
	fake.SetCount(1000);
	SEvents events;
	std::shared_ptr<CMboxEnvelopeLoader> loader = MakeLoader(fake);
	const std::uint64_t job = loader->StartLoad(kEnvelopes, events.Notify());
	CHECK(job != 0);
	CHECK(loader->IsLoading() && (loader->GetLoadJob() == job));
	Wait([&events]() { return events.Ended(); });
	CHECK(fake.HasAll(CMboxEnvelopeLoader::eEnvelopes));
	CHECK((fake.mLoadSizes.size() == 3) && (fake.mLoadSizes[0] == 250) && (fake.mLoadSizes[1] == 500) &&
		(fake.mLoadSizes[2] == 250));
	CHECK((events.mEvents.back() == CMboxEnvelopeLoader::eLoadDone) && (events.Count(CMboxEnvelopeLoader::eLoadBatch) == 3));
	CHECK((events.mProgress.back().mDone == 1000) && (events.mProgress.back().mTotal == 1000) &&
		(events.mProgress.back().mJob == job));
	CHECK(events.mOnMain && fake.mCaptureOffMain.load() && fake.mOthersOnMain.load());
	CHECK(!loader->IsLoading() && !loader->IsBusy());

	// Nothing missing: done at once, a new job
	SEvents again;
	const std::uint64_t job2 = loader->StartLoad(kEnvelopes, again.Notify());
	CHECK((job2 != 0) && (job2 != job));
	Wait([&again]() { return again.Ended(); });
	CHECK((again.mEvents.size() == 1) && (again.mEvents[0] == CMboxEnvelopeLoader::eLoadDone));
	loader->Stop(true);
}

void TestLoadSteps()
{
	// Envelopes, then References
	SFake fake;
	fake.SetCount(300);
	SEvents events;
	std::shared_ptr<CMboxEnvelopeLoader> loader = MakeLoader(fake);
	loader->StartLoad(kBoth, events.Notify());
	Wait([&events]() { return events.Ended(); });
	const std::vector<std::string> log = fake.Log();
	CHECK(fake.HasAll(CMboxEnvelopeLoader::eEnvelopes) && fake.HasAll(CMboxEnvelopeLoader::eReferences));
	CHECK((IndexOf(log, "LE1x250") >= 0) && (IndexOf(log, "LE251x50") > IndexOf(log, "LE1x250")) &&
		(IndexOf(log, "LR1x300") > IndexOf(log, "LE251x50")));
	CHECK((events.mEvents.back() == CMboxEnvelopeLoader::eLoadDone) &&
		(events.mProgress.back().mKind == CMboxEnvelopeLoader::eReferences) && (events.mProgress.back().mStep == 1) &&
		(events.mProgress.back().mSteps == 2));
	loader->Stop(true);
}

void TestLoadRequestsFirst()
{
	// A row asked during a load batch goes before the next one
	SFake fake;
	fake.SetCount(1000);
	fake.mHold = true;
	SEvents events;
	std::shared_ptr<CMboxEnvelopeLoader> loader = MakeLoader(fake);
	loader->StartLoad(kEnvelopes, events.Notify());
	PollFor(std::chrono::milliseconds(20));
	CHECK(loader->IsBusy());
	loader->Request(5);
	fake.mHold = false;
	Wait([&events]() { return events.Ended(); });
	const std::vector<std::string> log = fake.Log();
	CHECK((IndexOf(log, "LE1x250") < IndexOf(log, "P5")) && (IndexOf(log, "P5") < IndexOf(log, "LE251x500")));
	CHECK(events.mEvents.back() == CMboxEnvelopeLoader::eLoadDone);
	loader->Stop(true);
}

void TestLoadRequestRedraw()
{
	// A row asked during a load (drawn without waiting, tasks C5, C6): its
	// batch, fetched, notified by the fetched notification (not as a load
	// batch)
	SFake fake;
	fake.SetCount(1000);
	fake.mHold = true;
	SEvents events;
	int fetched = 0;
	std::shared_ptr<CMboxEnvelopeLoader> loader = MakeLoader(fake);
	loader->SetFetchedNotify([&fetched]() { fetched++; });
	loader->StartLoad(kEnvelopes, events.Notify());
	PollFor(std::chrono::milliseconds(20));
	CHECK(loader->IsBusy());
	loader->Request(5);
	fake.mHold = false;
	Wait([&events]() { return events.Ended(); });
	PollFor(std::chrono::milliseconds(10));
	CHECK(Contains(fake.Log(), "F5"));
	CHECK(events.Count(CMboxEnvelopeLoader::eLoadBatch) == static_cast<int>(fake.mLoadSizes.size()));
	CHECK(fetched == 1);
	CHECK(events.mEvents.back() == CMboxEnvelopeLoader::eLoadDone);
	loader->Stop(true);

	// Its batch not sent: no notification (the redraw would ask again, and
	// fail again, without end)
	SFake fake2;
	fake2.SetCount(1000);
	fake2.mHold = true;
	SEvents events2;
	int fetched2 = 0;
	std::shared_ptr<CMboxEnvelopeLoader> loader2 = MakeLoader(fake2, reinterpret_cast<const void*>(5));
	loader2->SetFetchedNotify([&fetched2]() { fetched2++; });
	loader2->StartLoad(kEnvelopes, events2.Notify());
	PollFor(std::chrono::milliseconds(20));
	CHECK(loader2->IsBusy());
	loader2->Request(5);
	fake2.mNotSentCount = 1;		// the held load batch is past its check: the request's capture
	fake2.mHold = false;
	Wait([&events2]() { return events2.Ended(); });
	PollFor(std::chrono::milliseconds(10));
	const std::vector<std::string> log2 = fake2.Log();
	CHECK(Contains(log2, "P5") && Contains(log2, "N") && !Contains(log2, "F5"));
	CHECK(events2.Count(CMboxEnvelopeLoader::eLoadBatch) == static_cast<int>(fake2.mLoadSizes.size()));
	CHECK(fetched2 == 0);
	CHECK(events2.mEvents.back() == CMboxEnvelopeLoader::eLoadDone);
	loader2->Stop(true);
}

// The main loop polled and the drawing requests' tick run (CMailControl's
// idle call in Mulberry)
void TickUntil(const std::function<bool()>& done, std::chrono::milliseconds limit)
{
	const std::chrono::steady_clock::time_point end = std::chrono::steady_clock::now() + limit;
	while (!done() && (std::chrono::steady_clock::now() < end))
	{
		async::Main().Poll();
		CMboxEnvelopeLoader::TickAll();
		std::this_thread::sleep_for(std::chrono::milliseconds(1));
	}
}

void TickFor(std::chrono::milliseconds duration)
{
	TickUntil([]() { return false; }, duration);
}

void TestDrawRequests()
{
	// Drawing requests (task C6): sent at once when the table is calm, held
	// while it is not, one per table, replaced by its latest
	const std::chrono::milliseconds delay = CMboxEnvelopeLoader::sDrawDelay;
	CMboxEnvelopeLoader::sDrawDelay = std::chrono::milliseconds(40);
	const void* table = reinterpret_cast<const void*>(0x10);
	const void* other = reinterpret_cast<const void*>(0x20);
	SFake fake;
	int fetched = 0;
	std::shared_ptr<CMboxEnvelopeLoader> loader = MakeLoader(fake, reinterpret_cast<const void*>(6));
	loader->SetFetchedNotify([&fetched]() { fetched++; });

	// Calm: planned at once (no tick), its batch notified once fetched
	loader->RequestDraw(table, 10, 15);
	CHECK(Contains(fake.Log(), "P10"));
	Wait([&fetched]() { return fetched == 1; });
	CHECK(fetched == 1);

	// A burst: the first at once, the others held, only the last sent, once
	// the table has been calm
	PollFor(std::chrono::milliseconds(60));		// calm again (> sDrawDelay)
	loader->RequestDraw(table, 20, 15);
	loader->RequestDraw(table, 30, 15);
	loader->RequestDraw(table, 40, 15);
	CHECK(Contains(fake.Log(), "P20") && !Contains(fake.Log(), "P30") && !Contains(fake.Log(), "P40"));
	TickUntil([&fake]() { return Contains(fake.Log(), "P40"); }, std::chrono::milliseconds(2000));
	TickFor(std::chrono::milliseconds(90));
	CHECK(Contains(fake.Log(), "P40") && !Contains(fake.Log(), "P30"));

	// Queued behind a batch, not started: replaced by the table's next
	PollFor(std::chrono::milliseconds(60));		// calm again (> sDrawDelay)
	fake.mHold = true;
	loader->Request(1);
	PollFor(std::chrono::milliseconds(10));
	CHECK(loader->IsBusy());
	loader->RequestDraw(table, 50, 15);
	PollFor(std::chrono::milliseconds(60));		// calm again (> sDrawDelay)
	loader->RequestDraw(table, 60, 15);
	fake.mHold = false;
	TickUntil([&fake]() { return Contains(fake.Log(), "F60"); }, std::chrono::milliseconds(2000));
	CHECK(Contains(fake.Log(), "P60") && !Contains(fake.Log(), "P50"));

	// Two tables: each its own request
	PollFor(std::chrono::milliseconds(60));		// calm again (> sDrawDelay)
	loader->RequestDraw(table, 70, 15);
	loader->RequestDraw(other, 80, 15);
	TickUntil([&fake]() { return Contains(fake.Log(), "F70") && Contains(fake.Log(), "F80"); }, std::chrono::milliseconds(2000));
	CHECK(Contains(fake.Log(), "P70") && Contains(fake.Log(), "P80"));

	// A table forgotten: its held request dropped
	PollFor(std::chrono::milliseconds(60));		// calm again (> sDrawDelay)
	loader->RequestDraw(table, 90, 15);
	loader->RequestDraw(table, 100, 15);
	loader->ForgetRequester(table);
	TickFor(std::chrono::milliseconds(90));
	CHECK(Contains(fake.Log(), "P90") && !Contains(fake.Log(), "P100"));

	// Stopped: the held request dropped
	PollFor(std::chrono::milliseconds(60));		// calm again (> sDrawDelay)
	loader->RequestDraw(table, 110, 15);
	loader->RequestDraw(table, 120, 15);
	loader->Stop(true);
	TickFor(std::chrono::milliseconds(90));
	CHECK(Contains(fake.Log(), "P110") && !Contains(fake.Log(), "P120"));

	CMboxEnvelopeLoader::sDrawDelay = delay;
}

void TestFetchedNotify()
{
	// The fetched notification (task C6): after a Request's batch, load or
	// not; never after a waited request's, a load's, or a batch not sent
	SFake fake;
	fake.SetCount(300);
	int fetched = 0;
	std::shared_ptr<CMboxEnvelopeLoader> loader = MakeLoader(fake, reinterpret_cast<const void*>(7));
	loader->SetFetchedNotify([&fetched]() { fetched++; });

	loader->Request(5);
	Wait([&fetched]() { return fetched == 1; });
	CHECK(fetched == 1);

	std::exception_ptr failure;
	CHECK(loader->RequestAndWait(7, 0, failure) == CMboxEnvelopeLoader::eDone);
	PollFor(std::chrono::milliseconds(20));
	CHECK(fetched == 1);

	SEvents events;
	loader->StartLoad(kEnvelopes, events.Notify());
	Wait([&events]() { return events.Ended(); });
	PollFor(std::chrono::milliseconds(20));
	CHECK((events.Count(CMboxEnvelopeLoader::eLoadBatch) > 0) && (fetched == 1));

	fake.mNotSentCount = 1;
	loader->Request(9);
	Wait([&fake]() { return Contains(fake.Log(), "N"); });
	PollFor(std::chrono::milliseconds(20));
	CHECK(fetched == 1);
	loader->Stop(true);
}

void TestLoadStop()
{
	// StopLoad: the running batch ends normally, no other one
	SFake fake;
	fake.SetCount(1000);
	fake.mHold = true;
	SEvents events;
	std::shared_ptr<CMboxEnvelopeLoader> loader = MakeLoader(fake);
	loader->StartLoad(kEnvelopes, events.Notify());
	PollFor(std::chrono::milliseconds(20));
	loader->StopLoad();
	CHECK(!loader->IsLoading());
	fake.mHold = false;
	Wait([&loader]() { return !loader->IsBusy(); });
	PollFor(std::chrono::milliseconds(30));
	const std::vector<std::string> log = fake.Log();
	CHECK(Contains(log, "F1") && !Contains(log, "LE251x500"));
	CHECK((events.mEvents.size() == 1) && (events.mEvents[0] == CMboxEnvelopeLoader::eLoadStopped));

	// Stopped, a new load started while the old job's second batch still
	// runs: that batch, ending, is not counted in the new job (which then
	// finds nothing left and reports only its end)
	SFake fake2;
	fake2.SetCount(600);
	fake2.mHold = true;
	fake2.mHoldFrom = 251;
	std::shared_ptr<CMboxEnvelopeLoader> loader2 = MakeLoader(fake2, reinterpret_cast<const void*>(4));
	SEvents old_events;
	loader2->StartLoad(kEnvelopes, old_events.Notify());
	Wait([&fake2]() { return Contains(fake2.Log(), "LE251x350"); });	// the second batch held
	loader2->StopLoad();
	SEvents new_events;
	const std::uint64_t new_job = loader2->StartLoad(kEnvelopes, new_events.Notify());
	fake2.mHold = false;
	Wait([&new_events]() { return new_events.Ended(); });
	CHECK(fake2.HasAll(CMboxEnvelopeLoader::eEnvelopes));
	CHECK((new_events.mEvents.size() == 1) && (new_events.mEvents[0] == CMboxEnvelopeLoader::eLoadDone) &&
		(new_events.mProgress[0].mDone == 0) && (new_events.mProgress[0].mJob == new_job));
	CHECK((old_events.mEvents.size() == 2) && (old_events.mEvents[1] == CMboxEnvelopeLoader::eLoadStopped));
	loader2->Stop(true);
	loader->Stop(true);
}

void TestLoadRetarget()
{
	// The References step added while the envelopes load: the same job
	SFake fake;
	fake.SetCount(600);
	fake.mHold = true;
	SEvents events;
	std::shared_ptr<CMboxEnvelopeLoader> loader = MakeLoader(fake);
	const std::uint64_t job = loader->StartLoad(kEnvelopes, events.Notify());
	PollFor(std::chrono::milliseconds(20));
	SEvents events2;
	CHECK(loader->StartLoad(kBoth, events2.Notify()) == job);
	fake.mHold = false;
	Wait([&events2]() { return events2.Ended(); });
	CHECK(fake.HasAll(CMboxEnvelopeLoader::eReferences) && (events2.mEvents.back() == CMboxEnvelopeLoader::eLoadDone));

	// The References step dropped while it runs: done
	SFake fake2;
	fake2.SetCount(600);
	fake2.mHold = true;
	fake2.mHoldKind = CMboxEnvelopeLoader::eReferences;
	SEvents events3;
	std::shared_ptr<CMboxEnvelopeLoader> loader2 = MakeLoader(fake2, reinterpret_cast<const void*>(3));
	const std::uint64_t job2 = loader2->StartLoad(kBoth, events3.Notify());
	Wait([&fake2]() { return Contains(fake2.Log(), "LR1x250") || Contains(fake2.Log(), "LR1x500") ||
		Contains(fake2.Log(), "LR1x600"); });
	SEvents events4;
	CHECK(loader2->StartLoad(kEnvelopes, events4.Notify()) == job2);
	CHECK(!loader2->IsLoading());
	PollFor(std::chrono::milliseconds(20));
	CHECK((events4.mEvents.size() == 1) && (events4.mEvents[0] == CMboxEnvelopeLoader::eLoadDone));
	fake2.mHold = false;
	Wait([&loader2]() { return !loader2->IsBusy(); });
	loader->Stop(true);
	loader2->Stop(true);
}

void TestLoadRetries()
{
	// Not sent twice: tried again after the pause, then done
	CMboxEnvelopeLoader::sLoadRetryPause = std::chrono::milliseconds(10);
	SFake fake;
	fake.SetCount(200);
	fake.mNotSentCount = 2;
	SEvents events;
	std::shared_ptr<CMboxEnvelopeLoader> loader = MakeLoader(fake);
	loader->StartLoad(kEnvelopes, events.Notify());
	Wait([&events]() { return events.Ended(); });
	CHECK(fake.HasAll(CMboxEnvelopeLoader::eEnvelopes) && (events.mEvents.back() == CMboxEnvelopeLoader::eLoadDone));

	// Never sent: failed after the retries
	SFake fake2;
	fake2.SetCount(200);
	fake2.mNotSentCount = 100;
	SEvents events2;
	std::shared_ptr<CMboxEnvelopeLoader> loader2 = MakeLoader(fake2);
	loader2->StartLoad(kEnvelopes, events2.Notify());
	Wait([&events2]() { return events2.Ended(); });
	CHECK(events2.mEvents.back() == CMboxEnvelopeLoader::eLoadFailed);
	int not_sent = 0;
	for (const std::string& e : fake2.Log())
		not_sent += (e == "N") ? 1 : 0;
	CHECK(not_sent == static_cast<int>(CMboxEnvelopeLoader::sLoadMaxRetries) + 1);
	CMboxEnvelopeLoader::sLoadRetryPause = std::chrono::milliseconds(500);
	loader->Stop(true);
	loader2->Stop(true);
}

void TestLoadPasses()
{
	// Missed once: taken by the second pass; never filled: within the limit
	SFake fake;
	fake.SetCount(400);
	fake.mLoseOnce = {10, 20};
	fake.mNeverFill = {30};
	SEvents events;
	std::shared_ptr<CMboxEnvelopeLoader> loader = MakeLoader(fake);
	loader->StartLoad(kEnvelopes, events.Notify());
	Wait([&events]() { return events.Ended(); });
	CHECK(fake.mHave[0][10] && fake.mHave[0][20] && !fake.mHave[0][30]);
	CHECK(fake.mPlanned[30] == static_cast<int>(CMboxEnvelopeLoader::sLoadMaxPasses));
	CHECK(events.mEvents.back() == CMboxEnvelopeLoader::eLoadDone);
	loader->Stop(true);
}

void TestLoadLoaderStopped()
{
	// Closing during a load: stopped, notified (the owner checks its target)
	SFake fake;
	fake.SetCount(1000);
	fake.mHold = true;
	SEvents events;
	std::shared_ptr<CMboxEnvelopeLoader> loader = MakeLoader(fake);
	loader->StartLoad(kEnvelopes, events.Notify());
	PollFor(std::chrono::milliseconds(20));
	std::thread releaser1([&fake]()				// the batch left to finish (C4)
	{
		std::this_thread::sleep_for(std::chrono::milliseconds(30));
		fake.mHold = false;
	});
	loader->Stop(true);
	releaser1.join();
	PollFor(std::chrono::milliseconds(30));
	CHECK((events.mEvents.size() == 1) && (events.mEvents[0] == CMboxEnvelopeLoader::eLoadStopped) && !loader->IsLoading());
	CHECK(!Contains(fake.Log(), "F1"));			// closing: its answer dropped
	CHECK(loader->StartLoad(kEnvelopes, events.Notify()) == 0);

	// Staying open (the preferences): stopped, notified
	SFake fake2;
	fake2.SetCount(1000);
	fake2.mHold = true;
	SEvents events2;
	std::shared_ptr<CMboxEnvelopeLoader> loader2 = MakeLoader(fake2);
	loader2->StartLoad(kEnvelopes, events2.Notify());
	PollFor(std::chrono::milliseconds(20));
	std::thread releaser([&fake2]()
	{
		std::this_thread::sleep_for(std::chrono::milliseconds(30));
		fake2.mHold = false;
	});
	loader2->Stop(false);
	releaser.join();
	PollFor(std::chrono::milliseconds(30));
	CHECK((events2.mEvents.size() == 1) && (events2.mEvents[0] == CMboxEnvelopeLoader::eLoadStopped));
	CHECK(Contains(fake2.Log(), "F1"));		// the running batch's answer applied
	loader2->Stop(true);
}

void TestLoadAdaptive()
{
	// Slow batches halve the size down to the minimum
	const unsigned long first = CMboxEnvelopeLoader::sLoadBatchFirst;
	const std::chrono::milliseconds grow = CMboxEnvelopeLoader::sLoadGrowBelow;
	const std::chrono::milliseconds shrink = CMboxEnvelopeLoader::sLoadShrinkAbove;
	CMboxEnvelopeLoader::sLoadBatchFirst = 400;
	CMboxEnvelopeLoader::sLoadGrowBelow = std::chrono::milliseconds(2);
	CMboxEnvelopeLoader::sLoadShrinkAbove = std::chrono::milliseconds(10);
	SFake fake;
	fake.SetCount(900);
	fake.mCaptureSleep = 25;
	SEvents events;
	std::shared_ptr<CMboxEnvelopeLoader> loader = MakeLoader(fake);
	loader->StartLoad(kEnvelopes, events.Notify());
	Wait([&events]() { return events.Ended(); });
	CHECK((fake.mLoadSizes.size() >= 4) && (fake.mLoadSizes[0] == 400) && (fake.mLoadSizes[1] == 200) &&
		(fake.mLoadSizes[2] == 100) && (fake.mLoadSizes[3] == 100));
	CHECK(fake.HasAll(CMboxEnvelopeLoader::eEnvelopes));
	CMboxEnvelopeLoader::sLoadBatchFirst = first;
	CMboxEnvelopeLoader::sLoadGrowBelow = grow;
	CMboxEnvelopeLoader::sLoadShrinkAbove = shrink;
	loader->Stop(true);
}

// The trace's lines ("what|details"), from any thread; set once in main
std::mutex sTraceLock;
std::vector<std::string> sTrace;

std::vector<std::string> TraceLines(const std::string& prefix)
{
	std::lock_guard<std::mutex> lock(sTraceLock);
	std::vector<std::string> lines;
	for (const std::string& line : sTrace)
	{
		if (line.compare(0, prefix.size(), prefix) == 0)
			lines.push_back(line);
	}
	return lines;
}

bool Has(const std::string& line, const std::string& part)
{
	return line.find(part) != std::string::npos;
}

void TestLoadTrace()
{
	// The timing log's lines of a load (task C5 step 6): its start, each
	// step's start and end (a second pass checks the first), its end
	{
		std::lock_guard<std::mutex> lock(sTraceLock);
		sTrace.clear();
	}
	SFake fake;
	fake.SetCount(600);
	SEvents events;
	std::shared_ptr<CMboxEnvelopeLoader> loader = MakeLoader(fake);
	const std::uint64_t job = loader->StartLoad(kBoth, events.Notify());
	Wait([&events]() { return events.Ended(); });
	const std::string tag = "job " + std::to_string(job) + ": ";

	const std::vector<std::string> start = TraceLines("load start|");
	CHECK((start.size() == 1) && Has(start[0], tag + "envelopes, References"));
	const std::vector<std::string> steps = TraceLines("load step|");
	CHECK((steps.size() == 2) && Has(steps[0], tag + "envelopes, 600 missing") && Has(steps[1], tag + "References, 600 missing"));
	const std::vector<std::string> passes = TraceLines("load pass|");
	CHECK((passes.size() == 2) && Has(passes[0], "envelopes, pass 2") && Has(passes[1], "References, pass 2"));
	const std::vector<std::string> ends = TraceLines("load step end|");
	CHECK((ends.size() == 2) && Has(ends[0], tag + "envelopes, 600 of 600 fetched in ") && Has(ends[0], ", 2 passes") &&
		Has(ends[1], tag + "References, 600 of 600 fetched in "));
	const std::vector<std::string> end = TraceLines("load end|");
	CHECK((end.size() == 1) && Has(end[0], "done, " + tag + "1200 messages in ") && Has(end[0], ", 0 row requests"));
	loader->Stop(true);
}

// A test run, reported when slow (a wait reaching its limit instead of its
// condition shows here)
void Run(void (*test)(), const char* name)
{
	const std::chrono::steady_clock::time_point start = std::chrono::steady_clock::now();
	test();
	const long long took = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - start).count();
	if (took > 1000)
		std::fprintf(stderr, "slow: %s took %lld ms\n", name, took);
}

} // namespace

int main()
{
	async::Main().AttachToThisThread();

	// Before any loader (the hook is set once)
	CMboxEnvelopeLoader::SetTrace([](const std::string& what, std::chrono::steady_clock::duration, const std::string& details)
	{
		std::lock_guard<std::mutex> lock(sTraceLock);
		sTrace.push_back(what + "|" + details);
	});

	Run(TestPhases, "TestPhases");
	Run(TestQueueOrder, "TestQueueOrder");
	Run(TestBusyReplay, "TestBusyReplay");
	Run(TestNotSent, "TestNotSent");
	Run(TestStopLetsBatchFinish, "TestStopLetsBatchFinish");
	Run(TestStopAbortsAfterDelay, "TestStopAbortsAfterDelay");
	Run(TestStopStayingOpenReplays, "TestStopStayingOpenReplays");
	Run(TestCompletionAfterDestruction, "TestCompletionAfterDestruction");
	Run(TestReentry, "TestReentry");
	Run(TestStopAll, "TestStopAll");
	Run(TestLoadAll, "TestLoadAll");
	Run(TestLoadSteps, "TestLoadSteps");
	Run(TestLoadRequestsFirst, "TestLoadRequestsFirst");
	Run(TestLoadRequestRedraw, "TestLoadRequestRedraw");
	Run(TestDrawRequests, "TestDrawRequests");
	Run(TestFetchedNotify, "TestFetchedNotify");
	Run(TestLoadStop, "TestLoadStop");
	Run(TestLoadRetarget, "TestLoadRetarget");
	Run(TestLoadRetries, "TestLoadRetries");
	Run(TestLoadPasses, "TestLoadPasses");
	Run(TestLoadLoaderStopped, "TestLoadLoaderStopped");
	Run(TestLoadAdaptive, "TestLoadAdaptive");
	Run(TestLoadTrace, "TestLoadTrace");

	async::Shutdown();

	if (sFailures)
	{
		std::fprintf(stderr, "mbox-loader-test: %d of %d checks failed\n", sFailures, sChecks);
		return 1;
	}
	std::printf("mbox-loader-test: all %d checks passed\n", sChecks);
	return 0;
}
