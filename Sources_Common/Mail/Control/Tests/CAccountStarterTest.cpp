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

// Tests of the account starter (ASYNC-HARMONIZATION-PLAN.md 9.7, step 3)
// with fake starts, no network: the limits (starts at once, logons per
// server shared with another queue), the install run once (its completion
// when the main thread is free, or a wait), stop in each state, suspension.
// This program's main() thread plays Mulberry's main thread.

#include "CAccountStarter.h"
#include "CServerLogons.h"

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

// Polls both main-thread queues until the condition holds or two seconds
// have passed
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

// Polls the queues a little: what is due has run
void Settle()
{
	for (int i = 0; i < 20; ++i)
	{
		async::PollMain();
		async::PollMainWhenFree();
		std::this_thread::sleep_for(2ms);
	}
}

// One fake account's start: its parts count what ran; its connect waits for
// its gate (or its stop)
struct Fake
{
	char						mAccount = 0;	// its address is the account
	std::string					mServer;
	std::atomic<bool>			mGate{false};
	std::atomic<int>			mBefore{0};
	std::atomic<int>			mConnects{0};
	std::atomic<int>			mConnectsOver{0};
	std::atomic<int>			mAborts{0};
	std::atomic<bool>			mSawThreadStop{false};
	int							mCloses = 0;
	int							mInstalls = 0;
	int							mStopped = 0;

	explicit Fake(const std::string& server) : mServer(server) {}

	const CINETProtocol* Account() const
	{
		return reinterpret_cast<const CINETProtocol*>(&mAccount);
	}

	CAccountStarter::SStart Parts()
	{
		CAccountStarter::SStart start;
		start.mServer = mServer;
		start.mBefore = [this]() { mBefore++; };
		start.mConnect = [this](std::stop_token stop)
		{
			mConnects++;
			while (!mGate && !stop.stop_requested())
				std::this_thread::sleep_for(1ms);
			mSawThreadStop = async::ThreadStop().stop_requested();
			mConnectsOver++;
		};
		start.mAbort = [this]() { mAborts++; };
		start.mClose = [this]() { mCloses++; };
		start.mInstall = [this]() { mInstalls++; };
		start.mStopped = [this]() { mStopped++; };
		return start;
	}

	bool Start()
	{
		return CAccountStarter::Start(Account(), Parts());
	}
};

// The main thread's wait: the plain queue polled (as WaitRunningTasks does),
// never the free one
void TestWait(const std::function<bool()>& done)
{
	for (int i = 0; i < 2500 && !done(); ++i)
	{
		async::PollMain();
		std::this_thread::sleep_for(2ms);
	}
}

void TestLimits()
{
	// Six accounts on six servers: four connect at once
	std::vector<std::unique_ptr<Fake>> fakes;
	for (int i = 0; i < 6; ++i)
		fakes.push_back(std::make_unique<Fake>("server" + std::to_string(i)));
	for (auto& fake : fakes)
		CHECK(fake->Start());
	CHECK(!fakes[0]->Start());
	CHECK(PollUntil([&] { int n = 0; for (auto& f : fakes) n += f->mConnects; return n == 4; }));
	Settle();
	int connecting = 0;
	for (auto& fake : fakes)
		connecting += fake->mConnects;
	CHECK(connecting == 4);
	CHECK(CAccountStarter::IsStarting(fakes[5]->Account()));

	// One connect over: installed when the main thread is free, not by a wait
	fakes[0]->mGate = true;
	CHECK(PollUntil([&] { return fakes[0]->mConnectsOver == 1; }));
	for (int i = 0; i < 20; ++i)
	{
		async::PollMain();
		std::this_thread::sleep_for(2ms);
	}
	CHECK(fakes[0]->mInstalls == 0);
	CHECK(PollUntil([&] { return fakes[0]->mInstalls == 1; }));
	CHECK(!CAccountStarter::IsStarting(fakes[0]->Account()));

	// Its place taken by the next one
	CHECK(PollUntil([&] { return fakes[4]->mConnects == 1; }));
	CHECK(fakes[5]->mConnects == 0);

	// All over, each installed once, its part before run once
	for (auto& fake : fakes)
		fake->mGate = true;
	CHECK(PollUntil([&] { int n = 0; for (auto& f : fakes) n += f->mInstalls; return n == 6; }));
	Settle();
	for (auto& fake : fakes)
		CHECK(fake->mInstalls == 1 && fake->mBefore == 1 && fake->mCloses == 0 && fake->mStopped == 0);
}

void TestPerServer()
{
	// Two accounts on one server: one logon at a time
	Fake a("imap.example.org");
	Fake b("imap.example.org");
	CHECK(a.Start());
	CHECK(b.Start());
	CHECK(PollUntil([&] { return a.mConnects == 1; }));
	Settle();
	CHECK(b.mConnects == 0);
	a.mGate = true;
	CHECK(PollUntil([&] { return b.mConnects == 1; }));
	CHECK(a.mInstalls == 1);
	b.mGate = true;
	CHECK(PollUntil([&] { return b.mInstalls == 1; }));

	// Shared with another queue (the mailbox logons): its logon running, the
	// start waits; given back and woken, it starts
	CHECK(CServerLogons::Take("imap.example.net"));
	Fake c("imap.example.net");
	CHECK(c.Start());
	Settle();
	CHECK(c.mConnects == 0);
	CServerLogons::Give("imap.example.net");
	CServerLogons::Wake();
	CHECK(PollUntil([&] { return c.mConnects == 1; }));
	c.mGate = true;
	CHECK(PollUntil([&] { return c.mInstalls == 1; }));
	CHECK(CServerLogons::Running("imap.example.net") == 0);
	CHECK(CServerLogons::Running("imap.example.org") == 0);
}

void TestWaitInstalls()
{
	// A wait: its connect waited for, installed there, once
	Fake a("wait.example.org");
	CHECK(a.Start());
	CHECK(PollUntil([&] { return a.mConnects == 1; }));
	std::thread gate([&a] { std::this_thread::sleep_for(50ms); a.mGate = true; });
	CHECK(CAccountStarter::Wait(a.Account()));
	gate.join();
	CHECK(a.mInstalls == 1);
	CHECK(!CAccountStarter::IsStarting(a.Account()));
	Settle();
	CHECK(a.mInstalls == 1);
	CHECK(!CAccountStarter::Wait(a.Account()));

	// Connected, its completion pending: installed by the wait at once
	Fake b("wait.example.net");
	b.mGate = true;
	CHECK(b.Start());
	CHECK(PlainUntil([&] { return b.mConnectsOver == 1; }));
	CHECK(b.mInstalls == 0);
	CHECK(CAccountStarter::Wait(b.Account()));
	CHECK(b.mInstalls == 1);
	Settle();
	CHECK(b.mInstalls == 1);

	// Beyond the limits (its server busy): started by the wait anyway
	CHECK(CServerLogons::Take("busy.example.org"));
	Fake c("busy.example.org");
	c.mGate = true;
	CHECK(c.Start());
	Settle();
	CHECK(c.mConnects == 0);
	CHECK(CAccountStarter::Wait(c.Account()));
	CHECK(c.mConnects == 1 && c.mInstalls == 1);
	CHECK(CServerLogons::Running("busy.example.org") == 1);
	CServerLogons::Give("busy.example.org");
}

void TestStop()
{
	// Stopped while it connects: aborted, its thread's stop seen, waited for,
	// closed, never installed
	Fake a("stop.example.org");
	CHECK(a.Start());
	CHECK(PollUntil([&] { return a.mConnects == 1; }));
	CAccountStarter::Stop(a.Account());
	CHECK(a.mConnectsOver == 1);
	CHECK(a.mAborts == 1 && a.mSawThreadStop);
	CHECK(a.mCloses == 1 && a.mStopped == 1);
	CHECK(!CAccountStarter::IsStarting(a.Account()));
	Settle();
	CHECK(a.mInstalls == 0);
	CHECK(CServerLogons::Running("stop.example.org") == 0);

	// Stopped once connected (its completion pending): closed, not installed
	Fake b("stop.example.net");
	b.mGate = true;
	CHECK(b.Start());
	CHECK(PlainUntil([&] { return b.mConnectsOver == 1; }));
	CAccountStarter::Stop(b.Account());
	CHECK(b.mCloses == 1 && b.mStopped == 1 && b.mAborts == 0);
	Settle();
	CHECK(b.mInstalls == 0);

	// Stopped while waiting for a place: nothing to close
	CHECK(CServerLogons::Take("queued.example.org"));
	Fake c("queued.example.org");
	CHECK(c.Start());
	CAccountStarter::Stop(c.Account());
	CHECK(c.mBefore == 0 && c.mCloses == 0 && c.mStopped == 1);
	CServerLogons::Give("queued.example.org");
	Settle();
	CHECK(c.mConnects == 0 && c.mInstalls == 0);

	// Started again after a stop
	Fake d("again.example.org");
	CHECK(d.Start());
	CHECK(PollUntil([&] { return d.mConnects == 1; }));
	CAccountStarter::Stop(d.Account());
	d.mGate = true;
	CHECK(d.Start());
	CHECK(PollUntil([&] { return d.mInstalls == 1; }));
	CHECK(d.mConnects == 2 && d.mStopped == 1);
}

void TestSuspend()
{
	Fake connecting("suspend.example.org");
	Fake connected("suspend.example.net");
	connected.mGate = true;
	CHECK(connecting.Start());
	CHECK(connected.Start());
	CHECK(PlainUntil([&] { return (connecting.mConnects == 1) && (connected.mConnectsOver == 1); }));
	CHECK(connected.mInstalls == 0);
	{
		CAccountStarter::StSuspend suspend;

		// The one connecting: aborted, closed, waiting to start again; the
		// one connected: kept
		CHECK(connecting.mAborts == 1 && connecting.mCloses == 1 && connecting.mStopped == 0);
		CHECK(CAccountStarter::IsStarting(connecting.Account()));
		connecting.mGate = true;
		Settle();
		CHECK(connecting.mConnects == 1);
		CHECK(connected.mCloses == 0);
	}

	// Again after: its part before, its connect, then installed; the other
	// installed once
	CHECK(PollUntil([&] { return (connecting.mInstalls == 1) && (connected.mInstalls == 1); }));
	CHECK(connecting.mBefore == 2 && connecting.mConnects == 2);
	Settle();
	CHECK(connected.mInstalls == 1 && connected.mCloses == 0);
}

void TestStopAll()
{
	Fake a("all.example.org");
	Fake b("all.example.org");
	CHECK(a.Start());
	CHECK(b.Start());
	CHECK(PollUntil([&] { return a.mConnects == 1; }));
	CAccountStarter::StopAll();
	CHECK(a.mStopped == 1 && b.mStopped == 1);
	CHECK(a.mCloses == 1 && b.mCloses == 0);
	Settle();
	CHECK(a.mInstalls == 0 && b.mInstalls == 0 && b.mConnects == 0);
}

} // namespace

int main()
{
	async::AttachMainThread();
	CAccountStarter::SetWait(TestWait);

	TestLimits();
	TestPerServer();
	TestWaitInstalls();
	TestStop();
	TestSuspend();
	TestStopAll();

	async::Shutdown();
	if (sFailures)
	{
		std::printf("account-starter-test: %d of %d checks failed\n", sFailures, sChecks);
		return 1;
	}
	std::printf("account-starter-test: all %d checks passed\n", sChecks);
	return 0;
}
