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

// Accounts started without network, tried again (no GUI).
//
// An account set to log on at start (mail, calendar, contacts) whose start
// fails for a network reason (the network not up yet after a boot or a
// wake: no route, refused, timed out, name lookup to try again, OAuth2 token
// request without network) is not shown an alert: the status line says it,
// and the start is tried again after 30 s, 1, 2 then every 5 min, for 30 min
// in all; the last try shows the usual alert.  Other failures (credentials,
// certificates, a cancelled sign-in) are shown at once, as before.  The
// start's logon runs on the main thread, as the first one did.
//
// The error display asks QuietNetworkError() (or QuietNetworkFailure() for
// a failure classified by its caller): within a StAttempt, a network
// failure is recorded there and not shown.
//
// A step of a start done off the main thread may fail for a network reason
// while its account stays logged on (its saved 3-pane tabs: a mailbox's own
// connection, task C8).  Tried again the same way (StepFailed): the same
// pauses and status line, brought forward by NetworkBack(); its outcome
// comes later, and the last try's failure is shown.
//
// A start done in the background (async plan 9.7, step 3) is tried again the
// same way too (StartFailed): its tries in the background, their outcome
// later.

#ifndef __CLOGONRETRY__MULBERRY__
#define __CLOGONRETRY__MULBERRY__

#include "cdstring.h"

#include <exception>
#include <functional>

class CINETProtocol;

class CLogonRetry
{
public:
	// Around a start (main thread): network failures recorded, not shown
	class StAttempt
	{
	public:
		StAttempt();
		~StAttempt();
		StAttempt(const StAttempt&) = delete;
		StAttempt& operator=(const StAttempt&) = delete;

		bool NetworkFailed() const
			{ return mNetworkFailed; }

	private:
		friend class CLogonRetry;
		StAttempt*	mPrevious;
		bool		mNetworkFailed;
	};

	// A network failure of this kind (TCP failure or timeout, no route,
	// refused, reset, name lookup to try again)
	static bool IsNetworkError(const std::exception& ex);

	// From the error display: true when a StAttempt records this network
	// error (not shown)
	static bool QuietNetworkError(const std::exception& ex);

	// The same for a failure its caller knows is a network one (an OAuth2
	// token request without network)
	static bool QuietNetworkFailure();

	// After a start that failed for a network reason: start() is called
	// again later, from Poll(), until proto is logged on (start() logs it
	// on, and does what follows a logon at start).  name: for the status line.
	static void Schedule(CINETProtocol* proto, const cdstring& name, std::function<void()> start);

	// A step of an account's start, done off the main thread (main thread
	// for these functions)
	struct SStep
	{
		cdstring				mName;		// for the status line
		cdstring				mDone;		// the status line's word when done ("restored")
		std::function<void()>	mRetry;		// tries it again
		std::function<bool()>	mPending;	// still to be done
		std::function<bool()>	mRunning;	// a try not over yet
	};

	// Called at each network failure of a step (main thread): the step is
	// tried again later from Poll(), after the pauses of a start, while its
	// account is logged on and the step pending; a failure while waiting, or
	// a second of the same try, changes nothing; a try is over when no longer
	// running.  True: the failure is the last try's, its alert to be shown by
	// the caller.  step: used when the first failure schedules it
	static bool StepFailed(CINETProtocol* proto, const SStep& step);

	// A start in the background failed for a network reason (main thread, at
	// its install): tried again later from Poll(), after the pauses of a
	// start, while its account is not logged on (mPending); a try is over when
	// no longer running (mRunning: still starting), logged on ("logged on"
	// shown: mDone) or not (another failure, shown by its install).  True:
	// the failure is the last try's, its alert to be shown by the caller.
	// start: used when the first failure schedules it
	static bool StartFailed(CINETProtocol* proto, const SStep& start);

	// The protocol deleted: nothing more for it
	static void Cancel(CINETProtocol* proto);

	// Idle time, main thread (CMailControl::SpendTime)
	static void Poll();

	// A logon succeeded (any thread): the network answers again, so the
	// starts waiting are tried at once instead of after their pause; each
	// once per pause (a server still unreachable keeps its schedule)
	static void NetworkBack();

	// The pauses before each try (seconds) and the time tried in all; the
	// debug switch MULBERRY_LOGON_RETRY_SCALE divides them (tests)
	static const unsigned long cTotalSeconds = 30 * 60;
};

#endif
