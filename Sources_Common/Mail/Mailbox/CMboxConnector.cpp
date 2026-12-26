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

#include "CMboxConnector.h"

#include "AppScope.h"
#include "Blocking.h"
#include "IoContext.h"
#include "MainLoop.h"
#include "MainThread.h"
#include "MxExecution.h"
#include "ThreadStop.h"

#include "CINETAccount.h"
#include "CLog.h"
#include "CLogonRetry.h"
#include "CMbox.h"
#include "CMboxProtocol.h"
#include "CServerLogons.h"
#include "CTimingLog.h"

#include "CMailControl.h"

#include <algorithm>
#include <atomic>
#include <exception>
#include <list>
#include <memory>
#include <stop_token>
#include <string>
#include <vector>

namespace async = mulberry::async;

namespace
{

// One opening asked
struct Opening
{
	CMboxConnector::OpenFunction			open;
	CMboxConnector::NetworkFailedFunction	network_failed;		// empty: the error shown
};

// One mailbox's connection being prepared.  Main thread only, but for what
// the logon's thread reads (conn, stop).
struct Job
{
	CMboxProtocol*						proto = nullptr;	// the account's own protocol
	cdstring							name;				// the mailbox, found again by name
	std::vector<Opening>				opens;				// the openings asked, in order
	std::string							server;				// the logons of one server are limited (CServerLogons)
	CMboxProtocol*						conn = nullptr;		// the connection being logged on
	CMboxProtocol::SOpeningData			opening;			// what its opening's commands are built from (task C8)
	std::stop_source					stop;
	std::shared_ptr<async::IoContext>	io;					// its own thread
	bool								running = false;
	bool								waiting_account = false;	// its account still starting: no logon until StartEnded
	bool								waited_account = false;		// it did wait for its account's start (timing log)
	bool								finishing = false;	// nothing to log on: its completion posted, not started again
	bool								detached = false;	// ended by Stop(): its completion does nothing
	// Set by the logon's thread when its work is over (joining is then quick)
	std::shared_ptr<std::atomic<bool>>	finished = std::make_shared<std::atomic<bool>>(false);
	bool								dropped = false;	// Stop(): its account logs off, never started again
};

std::list<std::shared_ptr<Job>>	sJobs;					// waiting or running, in request order
bool								sSynchronous = false;	// nothing deferred (StSynchronous)
unsigned int						sSuspended = 0;			// no logon started (StSuspend)

// A connection logged on for one mailbox, kept for it (in use in the
// account's cache) until its opening takes it (CMbox::Open)
struct Prepared
{
	CMboxProtocol*	proto;
	cdstring		name;
	CMboxProtocol*	conn;
	bool			held;		// kept after the openings called (Hold)
};
std::list<Prepared>					sPrepared;

std::list<Prepared>::iterator FindPrepared(const CMboxProtocol* proto, const cdstring& name)
{
	for (std::list<Prepared>::iterator it = sPrepared.begin(); it != sPrepared.end(); ++it)
	{
		if ((it->proto == proto) && (it->name == name))
			return it;
	}
	return sPrepared.end();
}

// The openings told the mailbox will not be opened (later, on the main
// thread when it is free: not from inside a logoff, a wait or a dialog)
void Drop(const std::shared_ptr<Job>& job)
{
	std::vector<Opening> opens;
	opens.swap(job->opens);
	if (!opens.empty())
		async::PostWhenFree([opens]()
		{
			for (const Opening& opening : opens)
			{
				try
				{
					opening.open(nullptr);
				}
				catch (...)
				{
					CLOG_LOGCATCH(...);
				}
			}
		});
}

// The openings run with the mailbox found again by name, as the callers
// would have run them had nothing been deferred (the mailbox open meanwhile
// in another place, or a connection kept for it); later, on the main thread
// when it is free.  Listed meanwhile (finishing): its account logging off or
// removed tells its openings instead (Stop)
void OpenLater(const std::shared_ptr<Job>& job)
{
	job->finishing = true;
	async::PostWhenFree([job]()
	{
		if (std::find(sJobs.begin(), sJobs.end(), job) == sJobs.end())
			return;
		sJobs.remove(job);
		CMbox* mbox = job->proto->IsLoggedOn() ? job->proto->FindMbox(job->name) : nullptr;
		std::vector<Opening> opens;
		opens.swap(job->opens);
		CMboxConnector::StSynchronous synchronous;
		for (const Opening& opening : opens)
		{
			try
			{
				opening.open(mbox);
			}
			catch (...)
			{
				CLOG_LOGCATCH(...);
			}
		}
	});
}

// What the opening's commands are built from, as CMbox::Open will have it
// (the deferred openings select: Open's default; no message known)
void SetOpening(const std::shared_ptr<Job>& job, CMbox* mbox)
{
	job->opening.mName = mbox->GetName();
	job->opening.mExamine = false;
	job->opening.mUIDValidity = mbox->GetUIDValidity();
	job->opening.mModSeq = mbox->GetHighestModSeq();
	job->opening.mUsesACLs = job->proto->UsingACLs();
}

// "imap.gmail.com": the account's server, for the logons per server
std::string ServerKey(CMboxProtocol* proto)
{
	return CServerLogons::Key((proto->GetAccount() != nullptr) ? proto->GetAccount()->GetServerIP().c_str() : "");
}

void StartNext();

// A job no longer running: its server's logon given back, and out of the list
void Unlist(const std::shared_ptr<Job>& job)
{
	if (job->running)
	{
		job->running = false;
		CServerLogons::Give(job->server);
	}
	sJobs.remove(job);
}

// The thread is done: joined later, not from its own completion
void ReleaseThread(const std::shared_ptr<Job>& job)
{
	std::shared_ptr<async::IoContext> io;
	io.swap(job->io);
	if (io)
		async::PostToMain([io]() {});
}

// What the job's thread did (the logon, the opening's preparation)
enum EJobResult
{
	eJobNotLoggedOn,				// the logon failed (or there was nothing to log on)
	eJobReady,						// logged on, the opening prepared or not
	eJobPrepareFailed,				// the preparation failed: the connection out of step
	eJobNetworkFailed				// the logon or the preparation failed for a network reason
};

// A network failure: nothing opened, nor tried again here (it would wait
// for the same timeouts on the main thread).  Each opening told, then given
// no mailbox; the alert held is shown once at most: for the openings without
// a handler, or by a handler (a tab's last try).  True: the alert was shown
bool TellNetworkFailed(const std::shared_ptr<Job>& job, std::function<void()> alert)
{
	std::shared_ptr<bool> shown = std::make_shared<bool>(false);
	const std::function<void()> show_error = [alert, shown]()
	{
		if (*shown || !alert)
			return;
		*shown = true;
		alert();
	};

	std::vector<Opening> opens;
	opens.swap(job->opens);
	for (const Opening& opening : opens)
	{
		try
		{
			if (opening.network_failed)
				opening.network_failed(show_error);
			else
				show_error();
			opening.open(nullptr);
		}
		catch (...)
		{
			CLOG_LOGCATCH(...);
		}
	}
	return *shown;
}

// The job's outcome, for the timing log
std::string OutcomeDetails(const std::shared_ptr<Job>& job, EJobResult result, bool stopped, bool cancelled_by_user,
							bool found, size_t openings, bool alert_shown)
{
	std::string details = std::string("mailbox \"") + job->name.c_str() + "\": ";
	if (stopped)
		details += "stopped (the account logging off, or quitting), not opened";
	else if (result == eJobNetworkFailed)
		details += alert_shown ? "no network, not opened, the error shown" :
								 "no network, not opened, the error not shown (a tab: tried again later)";
	else if (!found)
		details += cancelled_by_user ? "sign-in cancelled, not opened" : "the mailbox gone, not opened";
	else if (result == eJobReady)
		details += job->waited_account ? "ready after its account's start, handed to its openings" :
										 "ready, handed to its openings";
	else if (result == eJobPrepareFailed)
		details += "preparation failed, tried again on the main thread";
	else
		details += "not logged on, tried again on the main thread";
	details += " (" + std::to_string(openings) + ((openings == 1) ? " opening)" : " openings)");
	return details;
}

// On the main thread, the job ended: the connection kept for the mailbox
// (or closed), the openings (the first takes it, at once), then the next
// logon of the server.  A preparation that failed: as a failed logon, the
// connection closed and the opening done as before (it shows the error).  A
// network failure: the connection closed, the openings told (TellNetworkFailed)
void Finish(const std::shared_ptr<Job>& job, EJobResult result)
{
	const bool logged_on = (result == eJobReady);
	ReleaseThread(job);

	// Stop() has ended it already (the account may be gone)
	if (job->detached)
		return;
	Unlist(job);

	const bool stopped = job->stop.stop_requested();
	const bool network_failed = (result == eJobNetworkFailed) && !stopped;
	bool cancelled_by_user = false;
	std::function<void()> alert;
	CMboxProtocol* conn = job->conn;
	job->conn = nullptr;
	if (conn != nullptr)
	{
		// The alert held: kept for a network failure (otherwise the opening
		// on the main thread shows its own); alerts shown again from now on
		if (network_failed)
			alert = conn->TakeHeldErrorAlert();
		conn->HoldErrorAlerts(false);
		cancelled_by_user = conn->LogonWasCancelled();
		if (logged_on && !stopped)
			sPrepared.push_back(Prepared{job->proto, job->name, conn, false});
		else
		{
			job->proto->EndConnection(conn, true);
			conn = nullptr;
		}
	}

	// The mailbox, found again (the list may have been reloaded); not when
	// stopped (the account logged off), nor after a sign-in the user
	// cancelled, nor without network
	CMbox* mbox = nullptr;
	if (!stopped && !network_failed && (logged_on || !cancelled_by_user))
		mbox = job->proto->FindMbox(job->name);

	// The usual openings: with the connection kept, at once; after a failed
	// logon (not for a network reason), the first tries again here and shows
	// the error
	const size_t openings = job->opens.size();
	bool alert_shown = false;
	if (network_failed)
		alert_shown = TellNetworkFailed(job, alert);
	else if (mbox != nullptr)
	{
		CMboxConnector::StSynchronous synchronous;
		std::vector<Opening> opens;
		opens.swap(job->opens);
		for (const Opening& opening : opens)
		{
			try
			{
				opening.open(mbox);
			}
			catch (...)
			{
				CLOG_LOGCATCH(...);
			}
		}
	}
	else
		Drop(job);
	if (timinglog::Enabled())
		timinglog::Write("net", "mailbox opening deferred", std::chrono::steady_clock::duration::zero(),
			OutcomeDetails(job, result, stopped, cancelled_by_user, mbox != nullptr, openings, alert_shown));

	// Not taken, nor held: back in the cache, free
	if (conn != nullptr)
	{
		for (std::list<Prepared>::iterator it = sPrepared.begin(); it != sPrepared.end(); ++it)
		{
			if (it->conn == conn)
			{
				if (!it->held)
				{
					sPrepared.erase(it);
					job->proto->EndConnection(conn, false);
				}
				break;
			}
		}
	}

	// The next logons of this server, the account starts' first
	CServerLogons::Wake();
}

// Its server under its limit (StartNext)
void Start(const std::shared_ptr<Job>& job)
{
	job->conn = static_cast<CMboxProtocol*>(job->proto->NewConnection());

	// Nothing to log on (the usual opening shows why): the opening, soon
	if (job->conn == nullptr)
	{
		job->finishing = true;
		async::PostWhenFree([job]() { Finish(job, eJobNotLoggedOn); });
		return;
	}

	// A connection logged on already (a free one): only its opening prepared
	const bool logged_on_already = job->conn->IsLoggedOn();

	job->running = true;
	CServerLogons::Take(job->server);

	// Errors are not shown from the logon's thread (the dialog code is not
	// thread-safe): their alerts held; a network failure's is shown by
	// Finish, another failure is followed by the usual opening, which shows it
	job->conn->HoldErrorAlerts(true);
	job->io = std::make_shared<async::IoContext>("mailbox logon");

	CMboxProtocol* conn = job->conn;
	const CMboxProtocol::SOpeningData opening = job->opening;
	const std::stop_token stop = job->stop.get_token();
	std::shared_ptr<std::atomic<bool>> finished = job->finished;
	auto work = mx::starts_on(job->io->GetScheduler(), async::Blocking(
		[conn, opening, logged_on_already, stop, finished](std::stop_token scope_stop)
		{
			// Set last, after the stop callbacks are gone (WaitFinished)
			struct SetFinished
			{
				std::atomic<bool>& mFlag;
				~SetFinished() { mFlag = true; }
			} set_finished{*finished};

			// Quitting, or the account logging off: the connection is aborted,
			// and what waits deep in the logon ends (a prompt not shown yet, an
			// OAuth2 token request, the pause before a reconnect: ThreadStop)
			std::stop_source either;
			std::stop_callback quitting(scope_stop, [conn, &either]() { either.request_stop(); conn->Abort(true, false); });
			std::stop_callback logging_off(stop, [conn, &either]() { either.request_stop(); conn->Abort(true, false); });
			async::StThreadStop thread_stop(either.get_token());
			bool logging_on = false;		// Open() done: the logon's flags are this logon's
			try
			{
				if (!logged_on_already)
				{
					timinglog::Scope timing("net", "mailbox logon (background)");
					if (timinglog::Enabled())
						timing.SetDetails(std::string("mailbox \"") + opening.mName.c_str() + "\"");
					if (!stop.stop_requested())
						conn->Open();
					logging_on = true;
					if (!stop.stop_requested())
						conn->Logon();
				}
				if (!conn->IsLoggedOn())
					return eJobNotLoggedOn;
				if (stop.stop_requested())
					return eJobReady;

				// The opening's commands sent ahead (task C8)
				timinglog::Scope timing("net", "mailbox opening prepared (background)");
				const CMboxProtocol::EOpeningPrepared prepared = conn->PrepareOpening(opening, stop);
				if (timinglog::Enabled())
					timing.SetDetails(std::string("mailbox \"") + opening.mName.c_str() + "\": " +
						((prepared == CMboxProtocol::eOpeningPrepared) ? "prepared" :
						 (prepared == CMboxProtocol::eOpeningNotPrepared) ? "not prepared" :
						 (prepared == CMboxProtocol::eOpeningLost) ? "connection lost (network)" : "failed"));
				return (prepared == CMboxProtocol::eOpeningFailed) ? eJobPrepareFailed :
						(prepared == CMboxProtocol::eOpeningLost) ? eJobNetworkFailed : eJobReady;
			}
			catch (const std::exception& ex)
			{
				// No network (the logon's exception says it, or its OAuth2
				// token request had none)
				if (CLogonRetry::IsNetworkError(ex) || (logging_on && conn->LogonFailedWithoutNetwork()))
					return eJobNetworkFailed;
				return eJobNotLoggedOn;
			}
			catch (...)
			{
				return eJobNotLoggedOn;
			}
		}))
		| mx::upon_error([](std::exception_ptr) noexcept { return eJobNotLoggedOn; })
		| mx::continues_on(async::MainWhenFree().GetScheduler())
		| mx::then([job](EJobResult result) noexcept
		{
			try
			{
				Finish(job, result);
			}
			catch (...)
			{
				async::ReportException(std::current_exception());
			}
		});
	mx::spawn(std::move(work), async::AppScope().get_token());
}

// Waits until these logons' threads are done (their stop already requested:
// their connections are being aborted), with the task queue run meanwhile: a
// logon waiting for a dialog on the main thread (a password, a certificate,
// an OAuth2 sign-in) gets it instead of both waiting forever.  Over too once
// the main loop is finished (Shutdown waited for all such work already; work
// never started then never sets its flag).
void WaitFinished(const std::vector<std::shared_ptr<Job>>& jobs)
{
	CMailControl::WaitRunningTasks([&jobs]()
	{
		if (async::Main().IsFinished())
			return true;
		for (const std::shared_ptr<Job>& job : jobs)
		{
			if (!job->finished->load())
				return false;
		}
		return true;
	});
}

void StartNext()
{
	if (sSuspended > 0)
		return;
	for (const std::shared_ptr<Job>& job : std::list<std::shared_ptr<Job>>(sJobs))
	{
		if (job->running || job->finishing || job->waiting_account || job->stop.stop_requested())
			continue;
		if (CServerLogons::Running(job->server) >= CServerLogons::cMaxPerServer)
			continue;
		Start(job);
	}
}

} // namespace

namespace
{

// A deferred opening of proto's mailbox name (main thread): mbox, the
// mailbox when its account is logged on; none while it starts (its list may
// not have it yet).  False: nothing deferred, the caller opens now
bool DeferOpening(CMboxProtocol* proto, const cdstring& name, CMbox* mbox,
	CMboxConnector::OpenFunction open, CMboxConnector::NetworkFailedFunction network_failed)
{
	// Its logons woken when a logon of their server is over (once)
	static const bool sWaiting = []()
	{
		CServerLogons::SetWaiting(CServerLogons::eMailboxLogons, []() { StartNext(); });
		return true;
	}();
	(void) sWaiting;

	// Asked again meanwhile: one logon, the openings in order
	for (const std::shared_ptr<Job>& job : sJobs)
	{
		if ((job->proto == proto) && (job->name == name) && !job->stop.stop_requested())
		{
			job->opens.push_back(Opening{std::move(open), std::move(network_failed)});
			return true;
		}
	}

	// Also with a free connection logged on (task C8): its opening prepared
	// first, the opening taking it then.  For an account still starting: kept
	// until its start ends (StartEnded)
	std::shared_ptr<Job> job = std::make_shared<Job>();
	job->proto = proto;
	job->name = name;
	job->opens.push_back(Opening{std::move(open), std::move(network_failed)});
	job->server = ServerKey(proto);
	if (mbox != nullptr)
		SetOpening(job, mbox);
	else
	{
		job->waiting_account = true;
		job->waited_account = true;
	}
	sJobs.push_back(job);
	StartNext();
	return true;
}

// Neither offline nor disconnected (no network logon), logged on (its
// credentials are known in this run) or starting in the background (async
// plan 9.7, step 4)
bool Deferrable(CMboxProtocol* proto)
{
	return (proto != nullptr) && !proto->IsOffline() && !proto->IsDisconnected() &&
			(proto->IsLoggedOn() || proto->IsStarting());
}

} // namespace

bool CMboxConnector::Defer(CMbox* mbox, OpenFunction open, NetworkFailedFunction network_failed)
{
	if (sSynchronous || (mbox == nullptr) || !async::InMainThread())
		return false;

	// Only a remote mailbox not open yet
	CMboxProtocol* proto = mbox->GetProtocol();
	if (mbox->IsOpen() || mbox->IsLocalMbox() || !Deferrable(proto))
		return false;

	// Its account starting: by name (its list is loaded at its install)
	if (!proto->IsLoggedOn())
		return DeferOpening(proto, mbox->GetName(), nullptr, std::move(open), std::move(network_failed));

	// Open already in another place (another instance of it)
	if (proto->FindOpenMbox(mbox->GetName()) != nullptr)
		return false;

	// A connection kept for it: the opening takes it at once
	if (FindPrepared(proto, mbox->GetName()) != sPrepared.end())
		return false;

	return DeferOpening(proto, mbox->GetName(), mbox, std::move(open), std::move(network_failed));
}

bool CMboxConnector::DeferByName(CMboxProtocol* proto, const cdstring& name, OpenFunction open,
	NetworkFailedFunction network_failed)
{
	if (sSynchronous || !async::InMainThread() || !Deferrable(proto))
		return false;

	// Logged on: as Defer() for the mailbox, if it is listed
	if (proto->IsLoggedOn())
	{
		CMbox* mbox = proto->FindMbox(name);
		return (mbox != nullptr) && Defer(mbox, std::move(open), std::move(network_failed));
	}
	return DeferOpening(proto, name, nullptr, std::move(open), std::move(network_failed));
}

void CMboxConnector::StartEnded(CMboxProtocol* proto)
{
	if (!async::InMainThread())
		return;
	const bool logged_on = proto->IsLoggedOn();
	for (const std::shared_ptr<Job>& job : std::list<std::shared_ptr<Job>>(sJobs))
	{
		if ((job->proto != proto) || !job->waiting_account)
			continue;
		job->waiting_account = false;

		// Not logged on (no network, refused, cancelled, stopped): not opened,
		// and not tried again on the main thread (it would log on there, and
		// ask again); the start shows its error, or tries again
		const size_t openings = job->opens.size();
		CMbox* mbox = logged_on ? proto->FindMbox(job->name) : nullptr;
		if (mbox == nullptr)
		{
			sJobs.remove(job);
			Drop(job);
			if (timinglog::Enabled())
				timinglog::Write("net", "mailbox opening deferred", std::chrono::steady_clock::duration::zero(),
					std::string("mailbox \"") + job->name.c_str() + "\": " +
					(logged_on ? "the mailbox gone after its account's start" : "its account not started") +
					", not opened (" + std::to_string(openings) + ((openings == 1) ? " opening)" : " openings)"));
			continue;
		}

		// Open meanwhile in another place, or a connection kept for it: the
		// usual openings, as when nothing is deferred
		if (mbox->IsOpen() || (proto->FindOpenMbox(job->name) != nullptr) ||
			(FindPrepared(proto, job->name) != sPrepared.end()))
		{
			OpenLater(job);
			continue;
		}

		// Its logon and preparation now, in request order
		SetOpening(job, mbox);
		job->server = ServerKey(proto);
	}
	StartNext();
}

void CMboxConnector::Stop(CMboxProtocol* proto, bool destroying)
{
	if (!async::InMainThread())
		return;
	std::vector<std::shared_ptr<Job>> running;
	for (const std::shared_ptr<Job>& job : std::list<std::shared_ptr<Job>>(sJobs))
	{
		if (job->proto != proto)
			continue;

		// The logon aborted (its stop callback); not started: nothing to wait for
		job->stop.request_stop();
		job->dropped = true;
		if (!job->running)
		{
			sJobs.remove(job);
			Drop(job);
			continue;
		}

		// Logging off: the logon ends soon, its completion closes the connection
		if (!destroying)
			continue;

		// The protocol is being deleted, and the connection uses it: its
		// completion does nothing; the thread waited for and joined, the
		// connection closed here
		job->detached = true;
		running.push_back(job);
	}
	if (!running.empty())
	{
		WaitFinished(running);
		for (const std::shared_ptr<Job>& job : running)
		{
			job->io.reset();
			Unlist(job);
			Drop(job);
			if (job->conn != nullptr)
			{
				proto->ReleaseConnection(job->conn);
				proto->CloseConnection(job->conn);
				job->conn = nullptr;
			}
		}
	}

	// The connections kept for its mailboxes: closed
	for (std::list<Prepared>::iterator it = sPrepared.begin(); it != sPrepared.end(); )
	{
		if (it->proto == proto)
		{
			CMboxProtocol* conn = it->conn;
			it = sPrepared.erase(it);
			proto->EndConnection(conn, true);
		}
		else
			++it;
	}
	CServerLogons::Wake();
}

CMboxProtocol* CMboxConnector::TakePrepared(CMbox* mbox)
{
	if ((mbox == nullptr) || !async::InMainThread())
		return nullptr;
	std::list<Prepared>::iterator it = FindPrepared(mbox->GetProtocol(), mbox->GetName());
	if (it == sPrepared.end())
		return nullptr;
	CMboxProtocol* conn = it->conn;
	sPrepared.erase(it);
	return conn;
}

void CMboxConnector::Hold(CMbox* mbox)
{
	if ((mbox == nullptr) || !async::InMainThread())
		return;
	std::list<Prepared>::iterator it = FindPrepared(mbox->GetProtocol(), mbox->GetName());
	if (it != sPrepared.end())
		it->held = true;
}

void CMboxConnector::Release(CMbox* mbox)
{
	if ((mbox == nullptr) || !async::InMainThread())
		return;
	std::list<Prepared>::iterator it = FindPrepared(mbox->GetProtocol(), mbox->GetName());
	if (it == sPrepared.end())
		return;
	CMboxProtocol* proto = it->proto;
	CMboxProtocol* conn = it->conn;
	sPrepared.erase(it);
	proto->EndConnection(conn, false);
}

bool CMboxConnector::IsPending(CMbox* mbox)
{
	for (const std::shared_ptr<Job>& job : sJobs)
	{
		if ((job->proto == mbox->GetProtocol()) && (job->name == mbox->GetName()) && !job->stop.stop_requested())
			return true;
	}
	return false;
}

bool CMboxConnector::IsConnecting(const CMboxProtocol* proto)
{
	for (const std::shared_ptr<Job>& job : sJobs)
	{
		if ((job->proto == proto) && !job->stop.stop_requested())
			return true;
	}
	return false;
}

CMboxConnector::StSuspend::StSuspend()
{
	if (!async::InMainThread())
		return;
	sSuspended++;

	// Each running logon: aborted (its stop callback); its completion, still
	// to come, does nothing (detached)
	std::vector<std::shared_ptr<Job>> running;
	for (const std::shared_ptr<Job>& job : sJobs)
	{
		if (!job->running)
			continue;
		job->stop.request_stop();
		job->detached = true;
		running.push_back(job);
	}
	if (running.empty())
		return;

	// Their threads waited for (the task queue runs meanwhile: Stop() may be
	// called for their accounts, other completions run), then joined, their
	// connections closed; a new job in each one's place, not running, with
	// the same openings, unless its account logged off meanwhile
	WaitFinished(running);
	for (const std::shared_ptr<Job>& job : running)
	{
		job->io.reset();
		if (job->running)
		{
			job->running = false;
			CServerLogons::Give(job->server);
		}
		if (job->conn != nullptr)
		{
			job->proto->ReleaseConnection(job->conn);
			job->proto->CloseConnection(job->conn);
			job->conn = nullptr;
		}

		// Already removed by Stop() (its account deleted)
		std::list<std::shared_ptr<Job>>::iterator it = std::find(sJobs.begin(), sJobs.end(), job);
		if (it == sJobs.end())
			continue;

		// Its account logged off meanwhile: not started again
		if (job->dropped)
		{
			sJobs.erase(it);
			Drop(job);
			continue;
		}

		std::shared_ptr<Job> again = std::make_shared<Job>();
		again->proto = job->proto;
		again->name = job->name;
		again->opening = job->opening;
		again->opens.swap(job->opens);
		again->server = job->server;
		*it = again;
	}
}

CMboxConnector::StSuspend::~StSuspend()
{
	if (!async::InMainThread() || (sSuspended == 0))
		return;
	if (--sSuspended > 0)
		return;

	// Nothing may leave a destructor (starting a logon creates a thread)
	try
	{
		// The accounts may have changed (their server): the logons per server
		// counted again
		for (const std::shared_ptr<Job>& job : sJobs)
			job->server = ServerKey(job->proto);
		CServerLogons::Wake();
	}
	catch (...)
	{
		CLOG_LOGCATCH(...);
	}
}

CMboxConnector::StSynchronous::StSynchronous(bool on)
	: mPrevious(sSynchronous)
{
	if (on)
		sSynchronous = true;
}

CMboxConnector::StSynchronous::~StSynchronous()
{
	sSynchronous = mPrevious;
}
