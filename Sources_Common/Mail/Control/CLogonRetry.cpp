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

#include "CLogonRetry.h"

#include "CAppIdentity.h"
#include "CINETProtocol.h"
#include "CLog.h"
#include "CStatusWindow.h"
#include "CTCPException.h"
#include "CTimingLog.h"
#include "MainThread.h"

#include <atomic>
#include <cerrno>
#include <chrono>
#include <cstdlib>
#include <list>
#include <string>

namespace
{

typedef std::chrono::steady_clock Clock;

// A step's state (StepFailed)
enum EStepState
{
	eStepWaiting,						// its next try at mNext
	eStepTrying,						// tried, its outcome to come
	eStepEnded							// the last try failed (shown): removed when it is over
};

struct SRetry
{
	CINETProtocol*			mProto;
	cdstring				mName;
	std::function<void()>	mStart;			// a start, or a step's retry
	unsigned long			mTries;			// tries made after the first start
	Clock::time_point		mFirst;			// the first start's failure
	Clock::time_point		mNext;
	bool					mEarly = false;	// brought forward (NetworkBack) since its last failure

	// A step (StepFailed), not a start
	bool					mStep = false;
	// A start in the background (StartFailed): its tries' outcome later
	bool					mBackground = false;
	EStepState				mState = eStepWaiting;
	bool					mLast = false;	// the try running is the last
	cdstring				mDone;
	std::function<bool()>	mPending;
	std::function<bool()>	mRunning;
};

std::list<SRetry>		sRetries;
std::atomic<size_t>		sWaiting{0};			// sRetries' size, for NetworkBack off the main thread

// After each change of sRetries (main thread)
void Counted()
{
	sWaiting = sRetries.size();
}

// The network answers: each start waiting tried at the next Poll, once per
// pause (main thread)
void BringForward()
{
	const Clock::time_point now = Clock::now();
	for (SRetry& retry : sRetries)
	{
		if (retry.mEarly || (now >= retry.mNext) ||
			((retry.mStep || retry.mBackground) && (retry.mState != eStepWaiting)))
			continue;
		retry.mEarly = true;
		retry.mNext = now;
		timinglog::Write("net", "logon retry", Clock::duration::zero(),
			std::string(retry.mName.c_str()) + ": a logon succeeded elsewhere, tried now");
	}
}
CLogonRetry::StAttempt*	sAttempt = NULL;		// main thread only
bool					sPolling = false;

// MULBERRY_LOGON_RETRY_SCALE=n: every pause divided by n (tests)
unsigned long Scale()
{
	static const unsigned long sScale = []()
	{
		const char* value = ::getenv(CAppIdentity::EnvironmentVariable("LOGON_RETRY_SCALE").c_str());
		const long scale = (value != NULL) ? ::strtol(value, NULL, 10) : 1;
		return (scale > 1) ? static_cast<unsigned long>(scale) : 1UL;
	}();
	return sScale;
}

// The pause before try n (0: the first after the start): 30 s, 1, 2, then 5 min
std::chrono::milliseconds Pause(unsigned long tries)
{
	static const unsigned long cPauses[] = { 30, 60, 120, 300 };
	const unsigned long seconds = cPauses[(tries < 3) ? tries : 3];
	return std::chrono::milliseconds(seconds * 1000 / Scale());
}

// "Account: restored" (the step done), "Account: logged on"
void ShowDone(const SRetry& retry, const char* done)
{
	cdstring text = retry.mName;
	text += ": ";
	text += done;
	CStatusWindow::SetIMAPStatusStr(text);
	timinglog::Write("net", "logon retry", Clock::duration::zero(), std::string(text.c_str()));
}

void ShowRetry(const SRetry& retry, bool last)
{
	const long long seconds = std::chrono::duration_cast<std::chrono::seconds>(retry.mNext - Clock::now()).count();
	cdstring text = retry.mName;
	if (last)
		text += ": no network, last try in ";
	else
		text += ": no network, next try in ";
	text += cdstring(static_cast<unsigned long>((seconds > 0) ? seconds : 0));
	text += " s";
	CStatusWindow::SetIMAPStatusStr(text);
	timinglog::Write("net", "logon retry", Clock::duration::zero(), std::string(text.c_str()));
}

} // namespace

CLogonRetry::StAttempt::StAttempt()
	: mPrevious(sAttempt), mNetworkFailed(false)
{
	sAttempt = this;
}

CLogonRetry::StAttempt::~StAttempt()
{
	sAttempt = mPrevious;
}

bool CLogonRetry::IsNetworkError(const std::exception& ex)
{
	// A timeout (the network half up: no answer)
	if (dynamic_cast<const CTCPTimeoutException*>(&ex) != NULL)
		return true;

	const CTCPException* tex = dynamic_cast<const CTCPException*>(&ex);
	if (tex == NULL)
		return false;
	switch (const_cast<CTCPException*>(tex)->error())
	{
	case CTCPException::err_TCPFailed:
	case ENETDOWN:
	case ENETUNREACH:
	case EHOSTUNREACH:
	case EHOSTDOWN:
	case ETIMEDOUT:
	case ECONNREFUSED:
	case ECONNRESET:
	case ECONNABORTED:
	case ENETRESET:		// also the connection check's abort (the computer's addresses changed)
	case EADDRNOTAVAIL:
	case ENOTCONN:
	case EPIPE:
	case 11003:		// name lookup: no recovery (no server answered)
	case 11004:		// name lookup: try again
		return true;
	default:
		// The user's abort, a name not found, certificates, TLS: not a
		// network failure to wait out
		return false;
	}
}

// Main thread only: an attempt is the main thread's (a logon on another
// thread, C1's connector, is not inside it and shows nothing itself)
bool CLogonRetry::QuietNetworkError(const std::exception& ex)
{
	if (!mulberry::async::InMainThread() || (sAttempt == NULL) || !IsNetworkError(ex))
		return false;
	sAttempt->mNetworkFailed = true;
	return true;
}

bool CLogonRetry::QuietNetworkFailure()
{
	if (!mulberry::async::InMainThread() || (sAttempt == NULL))
		return false;
	sAttempt->mNetworkFailed = true;
	return true;
}

void CLogonRetry::Schedule(CINETProtocol* proto, const cdstring& name, std::function<void()> start)
{
	Cancel(proto);
	SRetry retry;
	retry.mProto = proto;
	retry.mName = name;
	retry.mStart = std::move(start);
	retry.mTries = 0;
	retry.mFirst = Clock::now();
	retry.mNext = retry.mFirst + Pause(0);
	sRetries.push_back(retry);
	Counted();
	ShowRetry(sRetries.back(), false);
}

bool CLogonRetry::StepFailed(CINETProtocol* proto, const SStep& step)
{
	const std::chrono::milliseconds total(cTotalSeconds * 1000 / Scale());
	for (SRetry& retry : sRetries)
	{
		if (!retry.mStep || (retry.mProto != proto))
			continue;

		// Waiting already, or this try's failure counted
		if (retry.mState != eStepTrying)
			return false;

		// The last try: its failure shown, the step removed once it is over
		if (retry.mLast)
		{
			retry.mState = eStepEnded;
			timinglog::Write("net", "logon retry", Clock::duration::zero(),
				std::string(retry.mName.c_str()) + ": no network, the last try failed");
			return true;
		}

		// Again later; may be brought forward again
		retry.mTries++;
		retry.mEarly = false;
		retry.mState = eStepWaiting;
		retry.mNext = Clock::now() + Pause(retry.mTries);
		ShowRetry(retry, retry.mNext - retry.mFirst + Pause(retry.mTries + 1) > total);
		return false;
	}

	// The first failure
	SRetry retry;
	retry.mProto = proto;
	retry.mName = step.mName;
	retry.mStart = step.mRetry;
	retry.mTries = 0;
	retry.mFirst = Clock::now();
	retry.mNext = retry.mFirst + Pause(0);
	retry.mStep = true;
	retry.mDone = step.mDone;
	retry.mPending = step.mPending;
	retry.mRunning = step.mRunning;
	sRetries.push_back(retry);
	Counted();
	ShowRetry(sRetries.back(), false);
	return false;
}

bool CLogonRetry::StartFailed(CINETProtocol* proto, const SStep& start)
{
	const std::chrono::milliseconds total(cTotalSeconds * 1000 / Scale());
	for (SRetry& retry : sRetries)
	{
		if (!retry.mBackground || (retry.mProto != proto))
			continue;

		// Waiting already, or this try's failure counted
		if (retry.mState != eStepTrying)
			return false;

		// The last try: its failure shown, removed once it is over
		if (retry.mLast)
		{
			retry.mState = eStepEnded;
			timinglog::Write("net", "logon retry", Clock::duration::zero(),
				std::string(retry.mName.c_str()) + ": no network, the last try failed");
			return true;
		}

		// Again later; may be brought forward again
		retry.mTries++;
		retry.mEarly = false;
		retry.mState = eStepWaiting;
		retry.mNext = Clock::now() + Pause(retry.mTries);
		ShowRetry(retry, retry.mNext - retry.mFirst + Pause(retry.mTries + 1) > total);
		return false;
	}

	// The first failure
	SRetry retry;
	retry.mProto = proto;
	retry.mName = start.mName;
	retry.mStart = start.mRetry;
	retry.mTries = 0;
	retry.mFirst = Clock::now();
	retry.mNext = retry.mFirst + Pause(0);
	retry.mBackground = true;
	retry.mDone = start.mDone;
	retry.mPending = start.mPending;
	retry.mRunning = start.mRunning;
	sRetries.push_back(retry);
	Counted();
	ShowRetry(sRetries.back(), false);
	return false;
}

void CLogonRetry::Cancel(CINETProtocol* proto)
{
	for (std::list<SRetry>::iterator it = sRetries.begin(); it != sRetries.end(); )
	{
		if (it->mProto == proto)
			it = sRetries.erase(it);
		else
			++it;
	}
	Counted();
}

void CLogonRetry::Poll()
{
	if (sRetries.empty() || sPolling || (sAttempt != NULL))
		return;
	sPolling = true;

	const Clock::time_point now = Clock::now();
	const std::chrono::milliseconds total(cTotalSeconds * 1000 / Scale());
	for (std::list<SRetry>::iterator it = sRetries.begin(); it != sRetries.end(); )
	{
		// A start in the background
		if (it->mBackground)
		{
			// Logged on (by its try: shown; or by the user meanwhile): over
			if (!it->mPending())
			{
				if (it->mState == eStepTrying)
					ShowDone(*it, it->mDone.c_str());
				it = sRetries.erase(it);
				Counted();
				continue;
			}

			// Started meanwhile (its try, or the accounts synchronised
			// again): its outcome to come
			if (it->mRunning())
			{
				++it;
				continue;
			}

			// A try over, not logged on: failed otherwise (shown by its
			// install), or the last one's (shown): over
			if (it->mState != eStepWaiting)
			{
				it = sRetries.erase(it);
				Counted();
				continue;
			}
			if (now < it->mNext)
			{
				++it;
				continue;
			}

			// Tried again (one per call): its outcome comes later
			// (StartFailed, or the try over)
			it->mLast = (now - it->mFirst + Pause(it->mTries + 1) > total);
			it->mState = eStepTrying;
			const std::function<void()> retry_start = it->mStart;
			timinglog::Write("net", "logon retry", Clock::duration::zero(),
				std::string(it->mName.c_str()) + (it->mLast ? ": the last try" : ": tried again"));
			try
			{
				retry_start();
			}
			catch (...)
			{
				CLOG_LOGCATCH(...);
			}
			break;
		}

		// A step
		if (it->mStep)
		{
			// Its account logged off (its start, or its reconnect, does the
			// step), or nothing left to do (done another way): over
			if (!it->mProto->IsLoggedOn() || ((it->mState == eStepWaiting) && !it->mPending()))
			{
				it = sRetries.erase(it);
				Counted();
				continue;
			}

			// A try over: without a network failure (done), or the last one's
			// (shown)
			if (it->mState != eStepWaiting)
			{
				if (it->mRunning())
				{
					++it;
					continue;
				}
				if (it->mState == eStepTrying)
					ShowDone(*it, it->mDone.c_str());
				it = sRetries.erase(it);
				Counted();
				continue;
			}
			if (now < it->mNext)
			{
				++it;
				continue;
			}

			// Tried again (one per call): its outcome comes later
			// (StepFailed, or the try over)
			it->mLast = (now - it->mFirst + Pause(it->mTries + 1) > total);
			it->mState = eStepTrying;
			const std::function<void()> retry_step = it->mStart;
			timinglog::Write("net", "logon retry", Clock::duration::zero(),
				std::string(it->mName.c_str()) + (it->mLast ? ": the last try" : ": tried again"));
			try
			{
				retry_step();
			}
			catch (...)
			{
				CLOG_LOGCATCH(...);
			}
			break;
		}

		// Logged on meanwhile (the user's Logon): done
		if (it->mProto->IsLoggedOn())
		{
			it = sRetries.erase(it);
			Counted();
			continue;
		}
		if (now < it->mNext)
		{
			++it;
			continue;
		}

		// The last try: its failure is shown as usual
		const bool last = (now - it->mFirst + Pause(it->mTries + 1) > total);
		SRetry retry = *it;
		it = sRetries.erase(it);
		Counted();
		bool network_failed = false;
		try
		{
			if (last)
				retry.mStart();
			else
			{
				StAttempt attempt;
				retry.mStart();
				network_failed = attempt.NetworkFailed();
			}
		}
		catch (...)
		{
			CLOG_LOGCATCH(...);
		}

		// One start per call: what it posts to the main thread (a tab to add
		// after a mailbox's background logon) is run before the next start
		// Logged on, or failed otherwise (shown), or the last: done
		if (retry.mProto->IsLoggedOn())
		{
			ShowDone(retry, "logged on");
			break;
		}
		if (last || !network_failed)
			break;

		// Again later (the list may have changed during the start); may be
		// brought forward again
		retry.mTries++;
		retry.mEarly = false;
		retry.mNext = Clock::now() + Pause(retry.mTries);
		const bool next_last = (retry.mNext - retry.mFirst + Pause(retry.mTries + 1) > total);
		ShowRetry(retry, next_last);
		sRetries.push_back(retry);
		Counted();
		break;
	}

	sPolling = false;
}

void CLogonRetry::NetworkBack()
{
	// Nothing waiting: nothing posted (most logons)
	if (sWaiting.load() == 0)
		return;
	mulberry::async::PostToMain([]() { BringForward(); });
}
