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

// Work for the main thread, and the application's side of mulberry::async
// (ASYNC-HARMONIZATION-PLAN.md, pattern 6.1, task H2).  A light header,
// without std::execution, for the many files that only post work: code that
// composes senders includes MainLoop.h and AppScope.h.
//
// - PostToMain(fn): fn runs on the main thread at the next poll of the main
//   loop, owned by the application's scope (what CTaskAlwaysQueued did);
// - RunOnMain(fn): at once when already on the main thread, else posted
//   (what CTaskAsync did).
// An exception from fn goes to the exception handler.  After Shutdown()
// nothing runs any more.
//
// The application (GUI layer): AttachMainThread() at start, PollMain() from
// its event loop (with JX: CPeriodicCheck, where CTaskQueue is drained),
// Shutdown() at quit.
//
// PollMain() also runs inside waits and dialogs (WaitRunningTasks, the OAuth2
// sign-in's loop).  Work that must not run there (it opens mailboxes,
// installs an account, shows its alerts) goes to the main thread's free
// queue instead (async plan 9.7, step 3):
// - PostWhenFree(fn): fn runs on the main thread when it is free;
// - PollMainWhenFree(): called by the GUI layer only from its idle time at
//   the first level (no dialog, busy dialog or nested wait); a call from
//   inside that work's run does nothing.

#ifndef __MAINTHREAD__MULBERRY__
#define __MAINTHREAD__MULBERRY__

#include <cstddef>
#include <exception>
#include <functional>

namespace mulberry::async
{

void PostToMain(std::function<void()> fn);
void RunOnMain(std::function<void()> fn);
void PostWhenFree(std::function<void()> fn);

void AttachMainThread();
bool InMainThread();
std::size_t PollMain();
std::size_t PollMainWhenFree();

// Where an exception of posted work goes; by default a line on standard
// error.  Set by the application (its log) at start.
void SetExceptionHandler(std::function<void(std::exception_ptr)> handler);
void ReportException(std::exception_ptr error) noexcept;

// At quit, on the main thread: stop requested on the application's scope, the
// main loop and the free queue finished (what is queued for them completes as
// stopped), then a wait for the scope's work (blocking work ends when it sees
// its stop token)
void Shutdown();

} // namespace mulberry::async

#endif
