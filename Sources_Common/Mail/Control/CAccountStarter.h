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

// Accounts started in the background (ASYNC-HARMONIZATION-PLAN.md 9.7, step
// 3).  No GUI; main thread only, but for a start's connect and abort.
//
// An account's start is handed over in parts by its manager: the network
// part (open, logon) runs on an I/O thread of its own, then the account is
// installed on the main thread (its logged-on state, its list, what follows
// a start), when the main thread is free (async::PostWhenFree): never inside
// a dialog or another command's wait.  The starter knows nothing of the
// accounts: it runs the parts, in order, under its limits.
//
// - A few starts at once (cMaxRunning), and one logon per server at a time,
//   shared with the mailboxes' logons (CServerLogons); a place given back as
//   soon as a connect's thread ends (its install may wait for the main
//   thread to be free), the next connects begun then.
// - While an account is handed over (IsStarting), its start's thread owns
//   its connection: the main thread waits (Wait: then installs it there, at
//   once) or stops it (Stop: aborted, its thread waited for, the connection
//   closed) before using the protocol.
// - A start is installed once: by its completion, or by a Wait, whichever
//   comes first.
// - What waits deep in its connect (a prompt not shown yet, an OAuth2 token
//   request, the pause before a reconnect) sees the start's stop
//   (async::ThreadStop()).
// - StSuspend: the connects running are aborted and waited for, their
//   connections closed, and they start again when it ends (the preferences
//   replaced: the connects read the accounts the old ones own).  Those
//   connected already stay connected, to be installed.

#ifndef __CACCOUNTSTARTER__MULBERRY__
#define __CACCOUNTSTARTER__MULBERRY__

#include <functional>
#include <stop_token>
#include <string>
#include <vector>

class CINETProtocol;

class CAccountStarter
{
public:
	// One account's start: its manager's parts
	struct SStart
	{
		// Its server (CServerLogons::Key): one logon per server at a time
		std::string									mServer;

		// Main thread, before each connect (the first, or again after a
		// suspension)
		std::function<void()>						mBefore;

		// Its own I/O thread: the network part; its outcome kept by the
		// manager.  The stop also aborts it (mAbort)
		std::function<void(std::stop_token stop)>	mConnect;

		// Any thread, at a stop while it connects: the connection aborted
		std::function<void()>						mAbort;

		// Main thread, after a connect that is not installed (stopped,
		// suspended): the connection closed
		std::function<void()>						mClose;

		// Main thread, once, after its connect: the account installed, and
		// what follows its start
		std::function<void()>						mInstall;

		// Main thread: stopped for good, never installed (after mClose when
		// it had connected)
		std::function<void()>						mStopped;
	};

	// Hands over a start (main thread).  False: one is there already for
	// this account (nothing done)
	static bool Start(const CINETProtocol* account, SStart start);

	// Handed over, not installed yet (main thread)
	static bool IsStarting(const CINETProtocol* account);

	// The account is needed now (main thread): its start begun if it waits
	// for a place (beyond the limits), its connect waited for (the wait
	// function: dialogs and tasks run, the busy dialog after a delay), then
	// installed here unless another did it meanwhile.  False: no start for it
	static bool Wait(const CINETProtocol* account);

	// Its start stopped for good (main thread): aborted, waited for, its
	// connection closed; nothing of it runs afterwards.  Several at once: none
	// of the others started meanwhile (a place freed)
	static void Stop(const CINETProtocol* account);
	static void Stop(const std::vector<const CINETProtocol*>& accounts);
	static void StopAll();

	// While it exists, no connect runs (see above).  Main thread.
	class StSuspend
	{
	public:
		StSuspend();
		~StSuspend();
		StSuspend(const StSuspend&) = delete;
		StSuspend& operator=(const StSuspend&) = delete;
	};

	// The main thread's wait until done() (the application's
	// CMailControl::WaitRunningTasks; tests: their own)
	typedef std::function<void(const std::function<bool()>& done)> WaitFunction;
	static void SetWait(WaitFunction wait);

	// Starts connecting at once
	static const unsigned int cMaxRunning = 4;
};

#endif
