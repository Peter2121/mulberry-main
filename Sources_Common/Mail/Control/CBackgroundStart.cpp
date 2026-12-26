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

#include "CBackgroundStart.h"

#include "CAccountStarter.h"
#include "CINETAccount.h"
#include "CINETProtocol.h"
#include "CLog.h"
#include "CLogonRetry.h"
#include "CMulberryApp.h"
#include "CServerLogons.h"
#include "CTimingLog.h"

#include <chrono>
#include <memory>
#include <string>

namespace
{

// A start's state: what its connect found, for its install.  Written on the
// main thread before the connect, and by its thread before its work is
// over; read on the main thread after it
struct SState
{
	bool							mDoOpen = false;		// BeginINETBefore: to be opened
	CMulberryApp::EINETConnected	mConnected = CMulberryApp::eINETLogonFailed;
	bool							mNetworkFailed = false;	// failed for a network reason
	bool							mNoErrorAlert = false;	// as before the start (an abort changes it)
	CBackgroundStart::EPrepared		mPrepared = CBackgroundStart::ePrepared;
};

// "account \"Name\"" for the timing log (empty when it is off)
std::string TimingAccount(const cdstring& name)
{
	return timinglog::Enabled() ? std::string("account \"") + name.c_str() + "\"" : std::string();
}

// The connect's outcome, for the timing log
const char* ConnectedDetails(CINETProtocol* proto, const SState& state)
{
	switch (state.mConnected)
	{
	case CMulberryApp::eINETOpenFailed:
		return state.mNetworkFailed ? "not opened, no network" : "not opened";
	case CMulberryApp::eINETNotOpened:
		return "not opened (not allowed)";
	case CMulberryApp::eINETLoggedOnAlready:
		return "logged on already";
	case CMulberryApp::eINETLogonNotAllowed:
		return "logon not allowed";
	case CMulberryApp::eINETLogonFailed:
		return state.mNetworkFailed ? "logon failed, no network" :
				proto->LogonWasCancelled() ? "logon cancelled" : "logon failed";
	case CMulberryApp::eINETConnectionLoggedOn:
	default:
		return "logged on";
	}
}

// A part run, its exception logged (a start's steps go on)
void Run(const std::function<void()>& part)
{
	if (!part)
		return;
	try
	{
		part();
	}
	catch (...)
	{
		CLOG_LOGCATCH(...);
	}
}

} // namespace

bool CBackgroundStart::Start(CINETProtocol* proto, SParts parts)
{
	const cdstring name = proto->GetAccountName();
	const std::string kind = parts.mKind;
	const std::shared_ptr<SState> state = std::make_shared<SState>();
	const std::shared_ptr<SParts> hooks = std::make_shared<SParts>(std::move(parts));
	CAccountStarter::SStart start;
	start.mServer = CServerLogons::Key(proto->GetAccount()->GetServerIP().c_str());

	// Main thread, before its connect: closed if its server changed; its
	// error alerts held (one is shown at its install, or by the last retry)
	start.mBefore = [proto, state, hooks]()
	{
		state->mDoOpen = CMulberryApp::sApp->BeginINETBefore(proto);
		state->mNoErrorAlert = proto->GetNoErrorAlert();
		state->mPrepared = ePrepared;
		if (hooks->mBefore)
			hooks->mBefore();
		proto->HoldErrorAlerts(true);
	};

	// Its thread: open and logon (BeginINETConnect), nothing else changed;
	// then what its install will ask sent ahead (a network failure there: as
	// its logon's)
	start.mConnect = [proto, state, hooks, name, kind](std::stop_token stop)
	{
		{
			timinglog::Scope timing("start", kind + " logon (background)");
			state->mConnected = CMulberryApp::BeginINETConnect(proto, state->mDoOpen, &state->mNetworkFailed);
			if (timinglog::Enabled())
				timing.SetDetails(TimingAccount(name) + ": " + ConnectedDetails(proto, *state));
		}
		if ((state->mConnected != CMulberryApp::eINETConnectionLoggedOn) || stop.stop_requested() || !hooks->mPrepare)
			return;
		state->mPrepared = hooks->mPrepare(stop);
		if (state->mPrepared == eLost)
		{
			state->mConnected = CMulberryApp::eINETLogonFailed;
			state->mNetworkFailed = true;
		}
	};

	// Any thread, when stopped while it connects
	start.mAbort = [proto]() { proto->Abort(true, false); };

	// Main thread, a connect not installed (stopped, suspended): its
	// connection closed, its alerts dropped, as before the start
	start.mClose = [proto, state]()
	{
		proto->TakeHeldErrorAlert();
		proto->HoldErrorAlerts(false);
		try
		{
			proto->Close();
		}
		catch (...)
		{
			CLOG_LOGCATCH(...);
		}
		proto->SetNoErrorAlert(state->mNoErrorAlert);
	};

	// Main thread: stopped for good (logged off, removed, offline, quitting)
	start.mStopped = [proto, hooks, name, kind]()
	{
		proto->SetStarting(false);

		// What waited for it: not done
		Run(hooks->mEnded);
		if (timinglog::Enabled())
			timinglog::Write("start", kind + " start stopped", std::chrono::steady_clock::duration::zero(), TimingAccount(name));
		Run(hooks->mDone);
	};

	// Main thread, when it is free (or for a command waiting for it): the
	// account installed, then what follows a start; a failure tried again
	// later (network) or shown
	start.mInstall = [proto, state, hooks, name, kind]()
	{
		proto->SetStarting(false);
		struct StDone
		{
			const std::function<void()>& mDone;
			~StDone() { Run(mDone); }
		} tell_done{hooks->mDone};

		// The alert held by its logon (taken before the hold ends, which drops it)
		const std::function<void()> alert = proto->TakeHeldErrorAlert();
		proto->HoldErrorAlerts(false);
		const bool cancelled = proto->LogonWasCancelled();
		const bool out_of_step = (state->mPrepared == eOutOfStep);

		{
			timinglog::Scope timing("start", kind + " installed");
			timing.SetDetails(TimingAccount(name) + ": failed");
			const std::function<void()> install = [proto, state, hooks, out_of_step]()
			{
				// Its preparation lost the connection, or put it out of step:
				// closed (a try again opens a new one); out of step, the start
				// done here, as before
				if (out_of_step || (state->mPrepared == eLost))
				{
					try
					{
						proto->Close();
					}
					catch (...)
					{
						CLOG_LOGCATCH(...);
					}
				}
				if (out_of_step)
					Run(hooks->mStartHere);

				// The protocol logged on, then its manager's part
				else if (CMulberryApp::sApp->BeginINETAfter(proto, state->mDoOpen, state->mConnected) && hooks->mInstall)
					hooks->mInstall();
			};
			try
			{
				if (hooks->mGuarded)
					hooks->mGuarded(install);
				else
					install();
			}
			catch (...)
			{
				CLOG_LOGCATCH(...);
			}
			if (timinglog::Enabled())
				timing.SetDetails(TimingAccount(name) + (proto->IsLoggedOn() ? ": logged on" :
					state->mNetworkFailed ? ": no network, tried again later" :
					cancelled ? ": cancelled" : ": not logged on") +
					(out_of_step ? " (started again here: its preparation failed)" : ""));
		}

		// What waited for its start: done now, or not
		Run(hooks->mEnded);

		// Logged on: what follows a start
		if (proto->IsLoggedOn())
		{
			Run(hooks->mStarted);
			return;
		}

		// No network: tried again later, in the background; the last try's
		// failure shown
		if (state->mNetworkFailed)
		{
			CLogonRetry::SStep retry;
			retry.mName = name;
			retry.mDone = "logged on";
			retry.mRetry = hooks->mRetry;
			retry.mPending = [proto]() { return !proto->IsLoggedOn(); };
			retry.mRunning = [proto]() { return proto->IsStarting(); };
			if (CLogonRetry::StartFailed(proto, retry) && alert)
				alert();
			return;
		}

		// Another failure: its alert, unless the user cancelled (started again
		// here: shown by that start)
		if (alert && !cancelled && !out_of_step)
			alert();
	};

	proto->SetStarting(true);
	if (!CAccountStarter::Start(proto, std::move(start)))
	{
		proto->SetStarting(false);
		return false;
	}
	return true;
}
