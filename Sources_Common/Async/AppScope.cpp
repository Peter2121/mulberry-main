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

#include "AppScope.h"

#include "MainLoop.h"

#include <cstdio>
#include <mutex>
#include <utility>

namespace mulberry::async
{

namespace
{

std::mutex sHandlerLock;
std::function<void(std::exception_ptr)> sHandler;

} // namespace

mx::counting_scope& AppScope()
{
	static mx::counting_scope sScope;
	return sScope;
}

void PostToMain(std::function<void()> fn)
{
	auto work = mx::schedule(Main().GetScheduler()) | mx::then([fn = std::move(fn)]() noexcept
	{
		try
		{
			fn();
		}
		catch (...)
		{
			ReportException(std::current_exception());
		}
	});
	mx::spawn(std::move(work), AppScope().get_token());
}

void PostWhenFree(std::function<void()> fn)
{
	auto work = mx::schedule(MainWhenFree().GetScheduler()) | mx::then([fn = std::move(fn)]() noexcept
	{
		try
		{
			fn();
		}
		catch (...)
		{
			ReportException(std::current_exception());
		}
	});
	mx::spawn(std::move(work), AppScope().get_token());
}

void RunOnMain(std::function<void()> fn)
{
	if (Main().InMainThread() && !Main().IsFinished())
	{
		try
		{
			fn();
		}
		catch (...)
		{
			ReportException(std::current_exception());
		}
	}
	else
		PostToMain(std::move(fn));
}

void AttachMainThread()
{
	Main().AttachToThisThread();
	MainWhenFree().AttachToThisThread();
}

bool InMainThread()
{
	return Main().InMainThread();
}

std::size_t PollMain()
{
	return Main().Poll();
}

std::size_t PollMainWhenFree()
{
	// Not from inside its own work (a nested idle time): that work is not
	// over, the main thread is not free
	static bool sPolling = false;
	if (sPolling || !Main().InMainThread())
		return 0;
	sPolling = true;
	const std::size_t count = MainWhenFree().Poll();		// its operations are noexcept
	sPolling = false;
	return count;
}

void SetExceptionHandler(std::function<void(std::exception_ptr)> handler)
{
	std::lock_guard<std::mutex> guard(sHandlerLock);
	sHandler = std::move(handler);
}

void ReportException(std::exception_ptr error) noexcept
{
	std::function<void(std::exception_ptr)> handler;
	{
		std::lock_guard<std::mutex> guard(sHandlerLock);
		handler = sHandler;
	}
	try
	{
		if (handler)
		{
			handler(error);
			return;
		}
		std::rethrow_exception(error);
	}
	catch (const std::exception& e)
	{
		std::fprintf(stderr, "async work failed: %s\n", e.what());
	}
	catch (...)
	{
		std::fprintf(stderr, "async work failed\n");
	}
}

void Shutdown()
{
	AppScope().request_stop();
	Main().Finish();
	MainWhenFree().Finish();
	// Allowed on the main thread here (rule R5's exception): the main loop is
	// finished, so nothing the scope waits for needs it any more
	mx::this_thread::sync_wait(AppScope().join());
}

} // namespace mulberry::async
