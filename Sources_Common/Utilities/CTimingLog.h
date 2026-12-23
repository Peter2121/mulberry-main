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

// Timings of what may block the main thread (ASYNC-HARMONIZATION-PLAN.md,
// task C0): server commands, envelope fetches, sorts, mailbox openings.  A
// debug switch: off unless MULBERRY_TIMING_LOG is set in the environment
// ("1" or "stderr": standard error; anything else: a file, appended).  One
// line per item:
//
//   23:22:05.123 main   412 ms  imap  IMAP::MessageFetch  account "Gmail"  [draw]
//
// time, thread (main, or other), duration, kind, what, details, and the
// context the main thread was in (a label set by the caller, e.g. "draw").
// Never a command's arguments: they may carry passwords (one exception: the
// commands of a prepared opening, task C8, built from mailbox names and
// search keys only, shown when their stored answers are not taken).  No GUI.

#ifndef __CTIMINGLOG__MULBERRY__
#define __CTIMINGLOG__MULBERRY__

#include <chrono>
#include <string>

namespace timinglog
{

// The switch is set (read once)
bool Enabled();

// One line
void Write(const char* kind, const std::string& what, std::chrono::steady_clock::duration took,
	const std::string& details = std::string());

// A timed scope: a line at its end (when enabled)
class Scope
{
public:
	Scope(const char* kind, const std::string& what);
	~Scope();
	Scope(const Scope&) = delete;
	Scope& operator=(const Scope&) = delete;

	// Details known only later (a count)
	void SetDetails(const std::string& details);

private:
	bool									mOn;
	const char*								mKind;
	std::string								mWhat;
	std::string								mDetails;
	std::chrono::steady_clock::time_point	mStart;
};

// What the current thread is doing, for the lines written meanwhile (nests)
class Context
{
public:
	explicit Context(const char* label);
	~Context();
	Context(const Context&) = delete;
	Context& operator=(const Context&) = delete;

private:
	const char*	mPrevious;
};

} // namespace timinglog

#endif
