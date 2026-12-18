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

#include "CINETAccount.h"
#include "CLog.h"
#include "CMbox.h"
#include "CMboxProtocol.h"
#include "CTimingLog.h"

#include "CMailControl.h"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <exception>
#include <list>
#include <map>
#include <memory>
#include <stop_token>
#include <string>
#include <vector>

namespace async = mulberry::async;

namespace
{

// One mailbox's connection being prepared.  Main thread only, but for what
// the logon's thread reads (conn, stop).
struct Job
{
	CMboxProtocol*						proto = nullptr;	// the account's own protocol
	cdstring							name;				// the mailbox, found again by name
	std::vector<CMboxConnector::OpenFunction>	opens;		// the openings asked, in order
	std::string							server;				// the logons of one server are limited
	CMboxProtocol*						conn = nullptr;		// the connection being logged on
	std::stop_source					stop;
	std::shared_ptr<async::IoContext>	io;					// its own thread
	bool								running = false;
	bool								detached = false;	// ended by Stop(): its completion does nothing
	// Set by the logon's thread when its work is over (joining is then quick)
	std::shared_ptr<std::atomic<bool>>	finished = std::make_shared<std::atomic<bool>>(false);
	bool								dropped = false;	// Stop(): its account logs off, never started again
};

std::list<std::shared_ptr<Job>>	sJobs;					// waiting or running, in request order
std::map<std::string, unsigned int>	sRunning;				// logons running per server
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
// thread: not from inside a logoff)
void Drop(const std::shared_ptr<Job>& job)
{
	std::vector<CMboxConnector::OpenFunction> opens;
	opens.swap(job->opens);
	if (!opens.empty())
		async::PostToMain([opens]()
		{
			for (const CMboxConnector::OpenFunction& open : opens)
			{
				try
				{
					open(nullptr);
				}
				catch (...)
				{
					CLOG_LOGCATCH(...);
				}
			}
		});
}

// "imap.gmail.com": the server field's host, without port, in lower case
std::string ServerKey(CMboxProtocol* proto)
{
	std::string host = (proto->GetAccount() != nullptr) ? proto->GetAccount()->GetServerIP().c_str() : "";
	const std::string::size_type bracket = host.find(']');
	const std::string::size_type colon = host.rfind(':');
	if ((colon != std::string::npos) && ((bracket == std::string::npos) || (colon > bracket)))
		host.erase(colon);
	for (char& c : host)
		c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
	return host;
}

void StartNext();

// A job no longer running: its server's count, and out of the list
void Unlist(const std::shared_ptr<Job>& job)
{
	if (job->running)
	{
		job->running = false;
		if (sRunning[job->server] > 0)
			sRunning[job->server]--;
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

// On the main thread, the logon ended: the connection kept for the mailbox
// (or closed), the openings (the first takes it, at once), then the next
// logon of the server
void Finish(const std::shared_ptr<Job>& job, bool logged_on)
{
	ReleaseThread(job);

	// Stop() has ended it already (the account may be gone)
	if (job->detached)
		return;
	Unlist(job);

	const bool stopped = job->stop.stop_requested();
	bool cancelled_by_user = false;
	CMboxProtocol* conn = job->conn;
	job->conn = nullptr;
	if (conn != nullptr)
	{
		conn->SetNoErrorAlert(false);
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
	// stopped (the account logged off), nor after a sign-in the user cancelled
	CMbox* mbox = nullptr;
	if (!stopped && (logged_on || !cancelled_by_user))
		mbox = job->proto->FindMbox(job->name);

	// The usual openings: with the connection kept, at once; after a failed
	// logon, the first tries again here and shows the error
	if (mbox != nullptr)
	{
		CMboxConnector::StSynchronous synchronous;
		std::vector<CMboxConnector::OpenFunction> opens;
		opens.swap(job->opens);
		for (const CMboxConnector::OpenFunction& open : opens)
		{
			try
			{
				open(mbox);
			}
			catch (...)
			{
				CLOG_LOGCATCH(...);
			}
		}
	}
	else
		Drop(job);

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

	StartNext();
}

void Start(const std::shared_ptr<Job>& job)
{
	job->conn = static_cast<CMboxProtocol*>(job->proto->NewConnection());

	// Nothing to log on (the usual opening shows why), or logged on already
	// (freed meanwhile by a window closed): the opening, at once
	if ((job->conn == nullptr) || job->conn->IsLoggedOn())
	{
		const bool logged_on = (job->conn != nullptr);
		async::PostToMain([job, logged_on]() { Finish(job, logged_on); });
		return;
	}

	job->running = true;
	sRunning[job->server]++;

	// Errors are not shown from the logon's thread (the dialog code is not
	// thread-safe): a failure is followed by the usual opening, which shows it
	job->conn->SetNoErrorAlert(true);
	job->io = std::make_shared<async::IoContext>("mailbox logon");

	CMboxProtocol* conn = job->conn;
	const std::stop_token stop = job->stop.get_token();
	std::shared_ptr<std::atomic<bool>> finished = job->finished;
	auto work = mx::starts_on(job->io->GetScheduler(), async::Blocking(
		[conn, stop, finished](std::stop_token scope_stop)
		{
			// Set last, after the stop callbacks are gone (WaitFinished)
			struct SetFinished
			{
				std::atomic<bool>& mFlag;
				~SetFinished() { mFlag = true; }
			} set_finished{*finished};

			// Quitting, or the account logging off: the connection is aborted
			std::stop_callback quitting(scope_stop, [conn]() { conn->Abort(true, false); });
			std::stop_callback logging_off(stop, [conn]() { conn->Abort(true, false); });
			timinglog::Scope timing("net", "mailbox logon (background)");
			try
			{
				if (!stop.stop_requested())
					conn->Open();
				if (!stop.stop_requested())
					conn->Logon();
				return conn->IsLoggedOn();
			}
			catch (...)
			{
				return false;
			}
		}))
		| mx::upon_error([](std::exception_ptr) noexcept { return false; })
		| mx::continues_on(async::Main().GetScheduler())
		| mx::then([job](bool logged_on) noexcept
		{
			try
			{
				Finish(job, logged_on);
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
		if (job->running || job->stop.stop_requested())
			continue;
		if (sRunning[job->server] >= CMboxConnector::cMaxLogonsPerServer)
			continue;
		Start(job);
	}
}

} // namespace

bool CMboxConnector::Defer(CMbox* mbox, OpenFunction open, bool reserve)
{
	if (sSynchronous || (mbox == nullptr) || !async::InMainThread())
		return false;

	// Only a remote mailbox not open yet, of an account whose own connection
	// is logged on (its credentials are known in this run)
	CMboxProtocol* proto = mbox->GetProtocol();
	if ((proto == nullptr) || mbox->IsOpen() || mbox->IsLocalMbox() ||
		proto->IsOffline() || proto->IsDisconnected() || !proto->IsLoggedOn())
		return false;

	// Open already in another place (another instance of it)
	if (proto->FindOpenMbox(mbox->GetName()) != nullptr)
		return false;

	// A connection kept for it: the opening takes it at once
	if (FindPrepared(proto, mbox->GetName()) != sPrepared.end())
		return false;

	// Asked again meanwhile: one logon, the openings in order
	for (const std::shared_ptr<Job>& job : sJobs)
	{
		if ((job->proto == proto) && (job->name == mbox->GetName()) && !job->stop.stop_requested())
		{
			job->opens.push_back(std::move(open));
			return true;
		}
	}

	// A free connection logged on: the opening takes it at once (unless it
	// must be kept for this mailbox)
	if (!reserve && proto->HasFreeConnection())
		return false;

	std::shared_ptr<Job> job = std::make_shared<Job>();
	job->proto = proto;
	job->name = mbox->GetName();
	job->opens.push_back(std::move(open));
	job->server = ServerKey(proto);
	sJobs.push_back(job);
	StartNext();
	return true;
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
	StartNext();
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
			if (sRunning[job->server] > 0)
				sRunning[job->server]--;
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
		StartNext();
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
