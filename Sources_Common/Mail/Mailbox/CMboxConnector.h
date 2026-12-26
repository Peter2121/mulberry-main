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

// A mailbox opened without waiting for its connection's logon
// (ASYNC-HARMONIZATION-PLAN.md, task C1).  No GUI.
//
// Opening a remote mailbox takes a connection of its account
// (CINETProtocol::NewConnection: a free one logged on already, else a new
// one) and logs it on, then SELECTs the mailbox: all on the main thread, from
// under a second to ten seconds as the server answers.  Here the logon of a
// new connection is done first, on a thread of its own; the connection is
// then kept for that mailbox, and the usual opening runs on the main thread:
// CMbox::Open takes it (TakePrepared) instead of a new one.  Not taken by the
// openings (nor held), it goes back to the account's cache, free.
//
// - Only when the account's own connection is logged on (its credentials are
//   known in this run: a dialog is unlikely; if one comes, it is shown on the
//   main thread, as for any logon off it), or while it starts in the
//   background (async plan 9.7, step 4: the opening waits, by the mailbox's
//   name, until its start ends: StartEnded); otherwise the opening is done at
//   once, as before.
// - An account's start that ends without a logon (no network, refused,
//   cancelled, stopped): its waiting openings are told the mailbox will not
//   be opened, and not tried on the main thread (the start shows its error,
//   or tries again).
// - Then the opening is prepared on that thread (task C8, ASYNC-HARMONIZATION-
//   PLAN.md 10.13): its SELECT, SEARCHes and MYRIGHTS sent ahead, their
//   answers stored; the opening takes them instead of the network.  Also for
//   a free connection logged on already (only the preparation then).  A
//   preparation that fails: as a failed logon (the connection closed).
// - The opening must be synchronous: it takes the connection just freed
//   before the next logon of the server can.
// - Logons to one server go one at a time, the account starts' counted too
//   (CServerLogons: not a burst of AUTHENTICATEs).
// - Its completions run on the main thread when it is free (async::
//   PostWhenFree): never inside a dialog (an OAuth2 sign-in), a busy dialog
//   or another command's wait.
// - Errors are not shown from the logon's thread: their alerts are held.  A
//   logon that fails for a network reason (no route, refused, timed out,
//   reset, name lookup, an OAuth2 token request without network; the
//   preparation's commands too) opens nothing and is not tried again on the
//   main thread (it would wait there for the same timeouts): each opening is
//   told, and the alert held is shown unless the openings handle it (a tab
//   restored later).  Another failure (credentials, certificate, a refusal)
//   is followed by the usual opening, which tries again on the main thread
//   and shows the error (or asks); not when the user cancelled a sign-in.
// - The account logging off, or the application quitting, stops what waits
//   or runs for it; the mailbox is then not opened.
// - The mailbox is looked up again by name when its connection is ready (the
//   account's list may have been reloaded meanwhile).

#ifndef __CMBOXCONNECTOR__MULBERRY__
#define __CMBOXCONNECTOR__MULBERRY__

#include "cdstring.h"

#include <functional>

class CMbox;
class CMboxProtocol;

class CMboxConnector
{
public:
	// The opening to run once the connection is ready, given the mailbox
	// found again; nullptr: it will not be opened (stopped, cancelled, gone,
	// no network)
	typedef std::function<void(CMbox* mbox)> OpenFunction;

	// After a network failure, before open(nullptr): show_error() shows the
	// alert of the failure, the one the opening on the main thread would
	// have shown (once for all the openings of the mailbox; nothing after)
	typedef std::function<void(const std::function<void()>& show_error)> NetworkFailedFunction;

	// Main thread.  True: the opening was deferred, open() will be called on
	// the main thread later; false: nothing deferred, the caller opens now as
	// before.  Its connection is logged on if needed and its opening prepared
	// (task C8: SELECT, the SEARCHes, MYRIGHTS sent ahead, their answers
	// stored), also when a free connection is logged on already.  After a
	// network failure network_failed() is called; without it, the error is
	// shown (an opening the user asked for)
	static bool Defer(CMbox* mbox, OpenFunction open, NetworkFailedFunction network_failed = NetworkFailedFunction());

	// The same for a mailbox known by its name (a saved tab): one of an
	// account still starting, which may not be listed yet; for an account
	// logged on, Defer() for the mailbox found (false when it is not listed)
	static bool DeferByName(CMboxProtocol* proto, const cdstring& name, OpenFunction open,
		NetworkFailedFunction network_failed = NetworkFailedFunction());

	// The account's start in the background has ended (main thread, at its
	// install or its stop): its waiting openings logged on and prepared in
	// request order, the mailbox found by name; when it is not logged on, or
	// the mailbox is not listed, told it will not be opened
	static void StartEnded(CMboxProtocol* proto);

	// The connection kept for this mailbox, out of the keeping (CMbox::Open,
	// main thread); nullptr when none
	static CMboxProtocol* TakePrepared(CMbox* mbox);

	// From an opening: the connection kept for this mailbox stays kept after
	// it (it opens the mailbox later); Release() gives it back, free
	static void Hold(CMbox* mbox);
	static void Release(CMbox* mbox);

	// The account (its own protocol) logs off, or is being deleted: what
	// waits or runs for it is stopped (when deleted, its logons' threads are
	// joined).  Main thread.
	static void Stop(CMboxProtocol* proto, bool destroying = false);

	// A mailbox being connected for (a second request's opening is run too,
	// after the first's)
	static bool IsPending(CMbox* mbox);

	// A mailbox of this account (its own protocol) being connected for
	static bool IsConnecting(const CMboxProtocol* proto);

	// While it exists, nothing is deferred (the opening after a logon: a
	// failed one is tried again on the main thread)
	class StSynchronous
	{
	public:
		explicit StSynchronous(bool on = true);
		~StSynchronous();
	private:
		bool	mPrevious;
	};

	// While it exists, no logon runs: those running are aborted and their
	// threads joined, and they start again, with their openings, when it
	// ends.  For the preferences being replaced: the logons read the
	// accounts the old preferences own.  Main thread.
	class StSuspend
	{
	public:
		StSuspend();
		~StSuspend();
		StSuspend(const StSuspend&) = delete;
		StSuspend& operator=(const StSuspend&) = delete;
	};
};

#endif
