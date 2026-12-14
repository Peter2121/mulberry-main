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

#include "CTimingLog.h"

#include "CAppIdentity.h"
#include "MainThread.h"

#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <mutex>
#include <sys/time.h>

namespace timinglog
{

namespace
{

thread_local const char* tContext = nullptr;

struct Output
{
	std::mutex	lock;
	std::FILE*	file = nullptr;
	bool		on = false;

	Output()
	{
		const char* value = std::getenv(CAppIdentity::EnvironmentVariable("TIMING_LOG").c_str());
		if (value == nullptr || *value == 0 || std::string(value) == "0")
			return;
		const std::string target(value);
		if (target == "1" || target == "stderr")
			file = stderr;
		else
			file = std::fopen(target.c_str(), "a");
		on = (file != nullptr);
	}
};

Output& Out()
{
	static Output sOutput;
	return sOutput;
}

} // namespace

bool Enabled()
{
	return Out().on;
}

void Write(const char* kind, const std::string& what, std::chrono::steady_clock::duration took,
	const std::string& details)
{
	Output& out = Out();
	if (!out.on)
		return;

	timeval now;
	::gettimeofday(&now, nullptr);
	std::tm local;
	const std::time_t seconds = now.tv_sec;
	::localtime_r(&seconds, &local);
	const long ms = static_cast<long>(std::chrono::duration_cast<std::chrono::milliseconds>(took).count());
	const bool main = mulberry::async::InMainThread();

	std::lock_guard<std::mutex> guard(out.lock);
	std::fprintf(out.file, "%02d:%02d:%02d.%03ld %-5s %6ld ms  %-5s %s%s%s%s%s%s\n",
		local.tm_hour, local.tm_min, local.tm_sec, static_cast<long>(now.tv_usec / 1000),
		main ? "main" : "other", ms, kind, what.c_str(),
		details.empty() ? "" : "  ", details.c_str(),
		tContext != nullptr ? "  [" : "", tContext != nullptr ? tContext : "", tContext != nullptr ? "]" : "");
	std::fflush(out.file);
}

Scope::Scope(const char* kind, const std::string& what)
	: mOn(Enabled()), mKind(kind)
{
	if (mOn)
	{
		mWhat = what;
		mStart = std::chrono::steady_clock::now();
	}
}

Scope::~Scope()
{
	if (mOn)
		Write(mKind, mWhat, std::chrono::steady_clock::now() - mStart, mDetails);
}

void Scope::SetDetails(const std::string& details)
{
	if (mOn)
		mDetails = details;
}

Context::Context(const char* label)
	: mPrevious(tContext)
{
	tContext = label;
}

Context::~Context()
{
	tContext = mPrevious;
}

} // namespace timinglog
