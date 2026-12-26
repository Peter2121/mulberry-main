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

// An account started in the background, for its manager: mail, calendars,
// address books (ASYNC-HARMONIZATION-PLAN.md 9.7 step 3, 9.8 step 1).  Main
// thread.
//
// - Its open and logon (CMulberryApp::BeginINETConnect) on a thread of its
//   own (CAccountStarter), its error alerts held; then what its install will
//   ask sent ahead there, if its manager prepares it (SParts::mPrepare).
// - Installed on the main thread when it is free (or by a command waiting for
//   it, CAccountStarter::Wait): BeginINETAfter, then its manager's part
//   (mInstall), both inside its manager's guard (mGuarded: a check paused
//   while its lists change); then what waited for it (mEnded) and what
//   follows a start (mStarted).
// - A failure for a network reason: tried again later, in the background
//   (CLogonRetry::StartFailed, mRetry), the last try's alert shown.  Another
//   one: its alert shown, unless the user cancelled.
// - Stopped (logoff, removal, offline, quit, CAccountStarter::Stop): its
//   connection closed, nothing installed; what waited for it told (mEnded).
// - While handed over, the protocol is starting (CINETProtocol::IsStarting):
//   its manager's commands wait for it, or stop it.
// - Timing lines (kind "start"): "<kind> logon (background)", "<kind>
//   installed", "<kind> start stopped".

#ifndef __CBACKGROUNDSTART__MULBERRY__
#define __CBACKGROUNDSTART__MULBERRY__

#include "cdstring.h"

#include <functional>
#include <stop_token>

class CINETProtocol;

class CBackgroundStart
{
public:
	// What a preparation after the logon found
	enum EPrepared
	{
		ePrepared,				// done, or nothing to prepare
		eLost,					// the connection lost (network): closed at the install, tried again later
		eOutOfStep				// the connection out of step: closed at the install, the start done there instead
	};

	// A manager's parts (each one may be empty)
	struct SParts
	{
		// In the timing lines: "account", "calendar", "address book"
		const char*									mKind = "account";

		// Main thread, before each connect: what its preparation needs
		std::function<void()>						mBefore;

		// Its thread, the connection logged on: what its install will ask
		// sent ahead
		std::function<EPrepared(std::stop_token)>	mPrepare;

		// Main thread: the install run inside it (a check paused meanwhile)
		std::function<void(const std::function<void()>& install)>	mGuarded;

		// Main thread, the protocol logged on (BeginINETAfter): the rest of
		// its install (its lists)
		std::function<void()>						mInstall;

		// Main thread, its preparation out of step: the start done here, as
		// before (its errors shown as usual)
		std::function<void()>						mStartHere;

		// Main thread, after its install (logged on or not) or at its stop:
		// what waited for its start
		std::function<void()>						mEnded;

		// Main thread, logged on: what follows a start
		std::function<void()>						mStarted;

		// Main thread: a try again, later (no network)
		std::function<void()>						mRetry;

		// Main thread, once: installed or stopped (a set of starts timed)
		std::function<void()>						mDone;
	};

	// Handed over (main thread).  False: not handed over (a start of it there
	// already, or the starter refused it)
	static bool Start(CINETProtocol* proto, SParts parts);
};

#endif
