# Mulberry asynchronous code: harmonization plan

*Written 2026-11-29 on the `oauth2` branch. It collects the inventory of the
existing asynchronous code, the analysis of Async++ (libasync++), and the
decisions taken for a separate sub-project: one model for all asynchronous
work, following C++26 `std::execution`, done before the migration to a new
GUI toolkit (GUI-TOOLKIT-ANALYSIS.md). Section 9, the background start of
accounts, was added on 2026-12-10.*

## 1. Decisions

1. **GUI toolkit primitives are kept to a minimum.** Asynchronous work outside
   the GUI layer never calls GUI toolkit functions: no event pumping, no
   dialogs, no toolkit timers, no toolkit "post to main thread". The GUI
   layer has **one** adapter that connects the main-thread scheduler (section
   4.1) to the toolkit's event loop. Everything else is toolkit-independent.
2. **All new asynchronous code follows the C++26 `std::execution` model**
   (senders, receivers, schedulers, stop tokens, async scopes), so that the
   switch to the standard library is a change of namespace, not a rewrite.
3. **All existing asynchronous code is reviewed and refactored the same way.**
   This is a separate project, done before the GUI toolkit migration (section 8).
4. **Async++ is not used**, in favour of C++26 facilities (section 12).

## 2. Rules for asynchronous code

These rules apply to every new piece of code now, and to old code as it is
refactored.

- **R1. Work is described as senders and started on a named scheduler.** The
  schedulers are Mulberry's execution contexts (section 4): the main thread,
  the parallel scheduler, I/O threads. No `new SomeTask(...)->Go()`, no raw
  `std::thread`, `ACE_Thread::spawn`, `cdthread`.
- **R2. Only names that exist in C++26 `std::execution` are used**, through
  the `mx::` namespace (section 3.2). Extensions of the implementation
  (stdexec's `exec::` namespace) are not used directly. If Mulberry needs
  something C++26 does not have, it is written in Mulberry's own namespace
  (`mulberry::async`) on top of standard concepts, and listed in section 3.3.
- **R3. Cancellation uses stop tokens.** Senders get it from their receiver's
  environment (`get_stop_token`). Blocking functions (libraries, protocol
  code) take a `std::stop_token` (C++20) instead of `const std::atomic<bool>*`
  flags. The bridge between the two is the `Blocking` adapter (section 4.4).
- **R4. Work started without waiting is owned by an async scope**
  (`counting_scope`): the application's scope, a window's or a dialog's.
  Closing the owner requests stop and joins the scope, so no work outlives
  the objects it uses. Detached work without a scope is not allowed.
- **R5. The main thread never blocks waiting for async work.** It starts the
  work and continues when the result arrives (`continues_on(main)`). In
  particular `sync_wait` is never called on the main thread: it would wait
  for itself. A thread other than the main thread may `sync_wait`, e.g. a
  protocol thread asking the user for a password.
- **R6. Core code reports, the GUI decides.** Progress, "busy" state and
  cancel requests go through callbacks and stop tokens set by the GUI layer.
  Core code never opens a cancel dialog or reads key presses itself.
- **R7. Locks and threads are standard C++**: `std::mutex`,
  `std::condition_variable(_any)`, `std::jthread`, `std::atomic`. No ACE, no
  `cdmutex`/`cdcond` in new code.
- **R8. Every async helper has a test without a GUI**, run by `gmake check`.

## 3. Implementation of `std::execution`

### 3.1 Where C++26 stands

- `std::execution` (P2300) is part of C++26: senders, receivers, schedulers,
  `run_loop`, `when_all`, `then`, `let_value`, `starts_on`, `continues_on`,
  `this_thread::sync_wait`, stop tokens (`inplace_stop_token`), and later
  additions also adopted for C++26: `task` (a coroutine type that is a
  sender), `counting_scope` and `spawn`/`spawn_future` (async scopes), and
  `parallel_scheduler` (a shared system thread pool).
- **No compiler ships it yet.** GCC 16's release notes (September 2026) list
  other C++26 library features but not `<execution>`; Mulberry builds with
  GCC 14 (FreeBSD `g++14`, Debian 13). The standard version will come with a
  later GCC; until then an implementation is bundled.

### 3.2 Choice: NVIDIA stdexec, bundled, behind `mx::`

| | **stdexec** (NVIDIA) | **beman.execution** |
|---|---|---|
| Role | the reference implementation of `std::execution` | an implementation of P2300R10 by the Beman project |
| Language | C++20 | C++23 |
| Compilers | GCC 12+, Clang 16+ | GCC 14–15, Clang 19–22 |
| Form | header-only, no dependencies (the parallel scheduler can be header-only with a macro) | a CMake package (CMake 3.30+) |
| Licence | Apache 2.0 with LLVM exception | Apache 2.0 with LLVM exception |
| Status | "experimental and tracks an evolving standard" | "not yet ready for production use" |
| Standard names | `stdexec::` = in, or proposed for, the standard; `exec::` = extensions | follows P2300R10 |

**stdexec** is chosen: it needs only C++20, is header-only, and is the
reference used by the standard's authors. Neither is packaged for FreeBSD or
Debian. **Bundled (task H1, 2026-12-01):** release v0.11.0 with five later
upstream fixes (`spawn_future`, the thread pool's work stealing, `task`,
`sync_wait`, `unstoppable_token`), as a temporary **copy** of its headers in
`Libraries/vendor/stdexec` until stdexec 0.12 is released; its README lists
the fixes, the tests run and two known FreeBSD problems.

All Mulberry code includes one header, `Sources_Common/Async/MxExecution.h`,
and uses the `mx::` namespace:

```cpp
// MxExecution.h: the only place that names the implementation
#define STDEXEC_PARALLEL_SCHEDULER_HEADER_ONLY 1	// parallel_scheduler's backend
#include <stdexec/execution.hpp>

namespace mx
{
	using namespace ::stdexec;					// later: using namespace std::execution;
	namespace this_thread
	{
		using ::stdexec::sync_wait;				// std::this_thread::sync_wait in C++26
		using ::stdexec::sync_wait_with_variant;
	}
}
```

When GCC provides `<execution>`, only this header changes. Names that sit in a
different place in stdexec than in C++26 (like `sync_wait` above) are mapped
here, with the C++26 name.

### 3.3 Facilities used, and where they are

Checked against the bundled copy (task H1, 2026-12-01): every name below is in
`stdexec::`, and `Sources_Common/Async/Tests/MxExecutionTest.cpp` exercises
them. "C++26 name" is what Mulberry code writes after `mx::`.

| C++26 name | Use in Mulberry | Note |
|---|---|---|
| `schedule`, `just`, `then`, `let_value`, `upon_error`, `upon_stopped` | composing work | core P2300 |
| `starts_on`, `continues_on` | moving work between threads | |
| `when_all` | waiting for several operations (e.g. several accounts' token refresh) | |
| `this_thread::sync_wait` | a non-main thread waiting for a result | never on the main thread (R5) |
| `run_loop` | the loop of an I/O thread (section 4.3) | |
| `counting_scope`, `spawn`, `spawn_future` | owning started work (R4) | in `stdexec::`. `spawn` only takes work that cannot fail: errors are handled before spawning. A closed scope refuses new work (`spawn_future` completes as stopped) |
| `parallel_scheduler`, `get_parallel_scheduler` | short CPU work (parsing, decoding, HTML layout) | header-only backend enabled in `MxExecution.h`; the data race of its work stealing is fixed in the bundled copy |
| `inplace_stop_source`, `inplace_stop_token`, `get_stop_token`, `read_env` | cancellation; a sender reads its receiver's stop token with `read_env(get_stop_token)` | `<stop_token>` part of C++26 |
| `task` | coroutines | in `stdexec::`, tested |

Found while checking (H1):

- **`split` is not in C++26:** removed from the draft by P3682 before C++26
  shipped (stdexec keeps it as the extension `exec::split`, not used). Pattern
  6.4 no longer uses it.
- **`affine_on` was renamed `affine`.**
- **`sync_wait` needs a sender that can produce a value** (one that can only
  stop or fail is refused at compile time).

Mulberry's own additions (R2), all GUI-free and in `mulberry::async`:

- `MainLoop` and its scheduler (4.1);
- `IoContext`, a thread running a `run_loop` (4.3);
- `Blocking`, the adapter for blocking functions taking a `std::stop_token` (4.4);
- `WaitPumping`, a transitional bridge for old synchronous callers on the main thread (4.5).

## 4. Execution contexts

### 4.1 The main thread: `MainLoop`

C++26's `run_loop` has `run()`, which blocks until `finish()`; a GUI event
loop needs instead to run what is queued and return. So Mulberry has its own
scheduler, written against the standard scheduler concept (the way
`run_loop` itself is built): an intrusive queue of operations protected by a
mutex, and two entry points.

```cpp
namespace mulberry::async
{
class MainLoop
{
public:
	class Scheduler;							// models the scheduler concept
	Scheduler	GetScheduler();
	std::size_t	Poll();							// runs what is queued; main thread only
	void		SetWakeup(std::function<void()> wakeup);	// set by the GUI adapter
	bool		InMainThread() const;
	void		Finish();						// queued and later work completes as "stopped"
};
MainLoop& Main();
}
```

- Scheduling onto it queues the operation and calls the wake-up function.
- **The GUI adapter is the only toolkit-specific code** (decision 1). It does
  two things: it sets the wake-up function, and it calls `Poll()` from the
  toolkit's loop.
  - **JX (today):** `CPeriodicCheck` calls `Poll()` where it now calls
    `CTaskQueue::DoNextWork()`, and the wake-up is empty (JX polls at idle).
  - **Qt:** the wake-up is `QMetaObject::invokeMethod(app, poll, Qt::QueuedConnection)`.
  - **FLTK:** the wake-up is `Fl::awake(poll_callback)`.
- **Built standalone** (decided in H2, 2026-12-01, instead of on top of
  `CTaskQueue`): standard C++ only, so it stays free of GUI and ACE and is
  tested without Mulberry. `CPeriodicCheck` polls both queues, and so do the
  two places in `CMailAccountManager` that drain `CTaskQueue`; during the
  migration, old tasks and new posts do not share one order. `CTaskQueue` is
  removed at the end (H10).

### 4.2 Short CPU work: `parallel_scheduler`

Parsing, decoding, HTML layout of large mails. It must not block on I/O: a
blocked pool thread is lost for everyone.

### 4.3 Blocking I/O: `IoContext`

Mulberry's protocol code (IMAP, SMTP, POP3, CalDAV, the OAuth2 library,
D-Bus) is synchronous and blocks on sockets. Rewriting it as non-blocking I/O
is out of scope. Blocking work runs on dedicated threads:

```cpp
class IoContext									// a std::jthread running a run_loop
{
public:
	explicit IoContext(std::string name);
	mx::run_loop::scheduler GetScheduler();
	~IoContext();								// finish(), request_stop(), join
};
```

An account connection, the mail check and the calendar check each get one;
short one-off blocking calls (a keyring read, a token refresh, a sign-in) use
a small shared set of them.

### 4.4 Blocking functions as senders: `Blocking`

Libraries stay synchronous and Mulberry-independent; they take a
`std::stop_token` (R3). `Blocking` turns such a function into a sender: it
reads the receiver's stop token, links it to a `std::stop_source` with a stop
callback, calls the function, and completes with its value, its exception,
or "stopped" when stop was requested.

```cpp
template <class Fn>		// Fn: R(std::stop_token)
auto Blocking(Fn fn);	// a sender of R, to be started on an IoContext
```

### 4.5 Transitional: `WaitPumping`

Old code on the main thread calls synchronous functions that may now wait
(e.g. `CPasswordManager::GetPassword` going to the system keyring). Until
those callers become asynchronous, `WaitPumping(sender, pump)` starts the
sender on an I/O context and runs `pump` every 50 ms until it completes; the
pump returning true requests stop. It replaces
`CThreadedSecretServiceStore::Run()` and `CMailControl::ProcessBusy` loops.
The pump is supplied by the GUI layer (R6). It is not a C++26 facility and is
removed when its last caller is refactored.

## 5. Inventory of the existing asynchronous code

As of 2026-11-29.

### 5.1 Work posted to the main thread: `CTaskQueue`

- `Sources_Common/Tasks/CTaskQueue.h/.cpp`: one queue, drained at idle time
  by `CPeriodicCheck::SpendTime` (`while (DoNextWork())`), and in two places in
  `CMailAccountManager.cpp` (lines 298 and 335).
- Three behaviours:
  - `CTaskAsync`: run at once on the main thread, queued otherwise;
  - `CTaskAlwaysQueued`: always queued;
  - `CTaskSync`: the calling thread blocks on a `cdcond` until the main thread
    has run it.
- **52 task classes**: 48 in `CTaskClasses.h`, 1 in `CNewMailTask.h`, plus the
  3 base classes. Of the 49 subclasses, 29 are `CTaskAsync`, 16
  `CTaskAlwaysQueued` and 4 `CTaskSync` (`CUserPswdTask`, `CAcceptCertTask`,
  `CErrorDialogTask`, `CCautionAlertTxtTask`).
- Each class is a constructor, members and a `Work()` method, and `Work()`
  must check that its window still exists (`CMailboxView::ViewExists`).
- `CTaskQueue::InMainThread()` uses each platform's GUI framework
  (`LThread`, `AfxGetApp`) or ACE: called 33 times.

### 5.2 Threads

| Thread | File | Mechanism |
|---|---|---|
| Mail check | `Mail/Control/CMailCheckThread.cpp` | `ACE_Thread::spawn`, pause/resume (`CMailAccountManager` calls `Pause` 12 times) |
| Calendar check | `Mail/Control/CCalendarCheckThread.cpp` | `ACE_Thread::spawn` |
| SMTP send queue | `Mail/Control/CSMTPSendThread.cpp` | `ACE_Thread::spawn` |
| Search | `Mail/Search/CSearchEngine.h`, `CSearchThread.h` | `cdthread` subclasses |
| Logging | `Mail/CLog.cpp` | uses `cdthread` |
| Keyring wait (2.4b) | `Mail/Control/CThreadedSecretServiceStore.cpp` | `std::thread` per call, the caller pumping (H4, 2026-12-28: `WaitPumping` of `Blocking`, stop tokens) |
| Pausing helper | `Linux/Sources/Support/CThreadPauser.h` | ACE mutex and condition |

`cdthread` (`Sources_Common/Utilities/cdthread.h`) is a base class with
`Execute()`, repeat/sleep/exit flags and an exit lock, on ACE threads.

### 5.3 Blocking with pumping, and GUI calls from core code

- `CMailControl::ProcessBusy` (`Sources_Common/Mail/Control/CMailControl.cpp`
  line 1922): on the main thread it pumps GUI events and checks the cancel
  key; elsewhere it yields. Its helpers in the same file contain per-platform
  GUI code (Mac `WaitNextEvent`, JX `HandleOneBusyEvent`, `CCancelDialog`).
  This is GUI code inside `Sources_Common` (decision 1).
- Callers: `CTCPSocket.cpp` (3, through `TCPYield`, i.e. every network wait),
  `CLDAPClient.cpp`, `CRFC822Parser.cpp`, `cdmutex.cpp` (2, while waiting for a
  lock), `CMailboxListPanel.cpp`, `CPasswordManagerSecretService.cpp` (2.4b).
- Global flags `sBlockBusy`, `sCancelOthers` coordinate the cancellation of
  other threads ("cancel others after 5 seconds").

### 5.4 Locks

`cdmutex` (recursive, with owner tracking), `cdrwmutex` and `cdcond`, on ACE,
used in 64 files.

### 5.5 Newer code (2026)

- **OAuth2 library** (`Libraries/OAuth2`): blocking calls with a time limit and
  `const std::atomic<bool>* cancel` (`Http.h`, `Listener.h`), polling loops
  (`WaitForDeviceToken`). Mulberry-independent, no threads of its own.
- **Secret Service** (`CSecretServiceStore`): blocking D-Bus calls with a time
  limit and a cancel flag; `CThreadedSecretServiceStore` moves each call to a
  thread and pumps (5.2).
- **HTML viewer** (`Libraries/HTMLView`, `Fetcher`): libcurl's multi interface
  without threads; the host calls `Pump()`. Non-blocking already: the target
  is a sender that completes when a fetch ends, driven from `MainLoop`.

## 6. Patterns: before and after

All "after" examples use only `mx::` (C++26 names) and `mulberry::async`.

### 6.1 Post to the main thread (`CTaskAsync`, `CTaskAlwaysQueued`)

Before: a class in `CTaskClasses.h`, its `Work()` in `CTaskClasses.cpp`, and
the call site:

```cpp
class CMailboxRefreshTask : public CTaskAsync
{
public:
	CMailboxRefreshTask(CMailboxView* view) : mView(view) {}
protected:
	CMailboxView* mView;
	virtual void Work();
};
void CMailboxRefreshTask::Work()
{
	if (CMailboxView::ViewExists(mView))
		FRAMEWORK_REFRESH_WINDOW(mView)
}
// CMailControl.cpp
CMailboxRefreshTask* task = new CMailboxRefreshTask(*iter);
task->Go();
```

After: at the call site only.

```cpp
mx::spawn(mx::schedule(async::Main().GetScheduler())
		| mx::then([view = *iter] { if (CMailboxView::ViewExists(view)) FRAMEWORK_REFRESH_WINDOW(view) }),
	async::AppScope().get_token());
```

This is the `CTaskAlwaysQueued` behaviour; `CTaskAsync`'s "at once when
already on the main thread" is a plain call guarded by `InMainThread()`. A
helper `async::PostToMain(fn)` may wrap the line above; it stays a sender
underneath.

Later step: views own a `counting_scope`, so the `ViewExists` check goes away —
closing the view requests stop and waits for its queued work.

### 6.2 A non-main thread asks the user (`CTaskSync`)

Before: `CUserPswdTask` blocks the protocol thread on a `cdcond` until the
main thread has shown the dialog.

After, on the protocol thread:

```cpp
auto answer = mx::this_thread::sync_wait(
	mx::schedule(async::Main().GetScheduler())
	| mx::then([&] { return AskUserPassword(account, reason); }));	// GUI callback (R6)
```

Allowed because the protocol thread is not the main thread (R5). The dialog
itself is reached through a callback the GUI layer registered: the protocol
code does not include dialog headers.

### 6.3 Background work, result on the main thread (OAuth2 sign-in, task 3.4)

```cpp
auto signin = mx::starts_on(async::Io().GetScheduler(),
		async::Blocking([config](std::stop_token stop) { return oauth2::SignIn(config, stop); }))
	| mx::continues_on(async::Main().GetScheduler())
	| mx::then([dialog](oauth2::Result result) { dialog->ShowResult(result); });
mx::spawn(std::move(signin), dialog->Scope().get_token());
// The dialog's Cancel button: dialog->Scope().request_stop();
```

The device-code flow (task 6.1) has the same shape, with progress (the code to
show, the remaining time) posted to the main scheduler.

### 6.4 One refresh, several waiters (task 3.3)

C++26 has no sender that several waiters can share (`split` was removed,
section 3.3). The token manager keeps, per (provider, user), the refresh in
progress as a `std::shared_future` (C++11) of its result: the refresh itself is
one sender spawned in the manager's scope on an I/O context, which fills a
`std::promise`; each connection thread waiting for a token waits on the shared
future (a protocol thread, never the main thread: R5). Only one HTTP request is
made, and all waiters get the same result or error. When it completes, the
entry is removed. If this shape recurs, H2 or H3 wraps it in a small
`mulberry::async` helper.

### 6.5 Cancellation

Before: `std::atomic<bool> cancel` passed by pointer, polled in loops;
`ProcessBusy` returning true.

After: `std::stop_token` in blocking functions, `stop.stop_requested()` in
loops, `std::stop_callback` to interrupt a blocking wait (close a socket, send
a D-Bus `Dismiss`). The source of the stop is the scope or the receiver, never
a GUI call made by core code.

### 6.6 The keyring wait (2.4b) rewritten

`CThreadedSecretServiceStore::Run()` becomes
`async::WaitPumping(async::Blocking(call), pump)` (4.5; done in H4,
2026-12-28), and later, when
`CPasswordManager`'s callers are asynchronous, a plain sender started on an
`IoContext`.

## 7. GUI dependence to remove from core code (decision 1)

| Where | What | Target |
|---|---|---|
| `CMailControl::ProcessBusy` and its busy helpers (`Sources_Common`) | GUI event pumping, cancel dialog, key checks | the GUI layer provides a "busy" pump and a stop source; core code receives a callback and a stop token |
| `CTCPSocket::TCPYield` | calls `ProcessBusy` on every wait | waits with the stop token (`std::stop_callback` closes the socket); progress through a callback |
| `CTaskQueue::InMainThread` | `LThread`, `AfxGetApp` | `MainLoop::InMainThread()`, a recorded `std::thread::id` |
| task classes calling `FRAMEWORK_*` macros and dialogs from `Sources_Common` | GUI calls inside queued work | the lambdas run on the main scheduler, but the GUI calls move behind GUI-layer interfaces as the files are refactored |
| `cdmutex.cpp` | calls `ProcessBusy` while waiting for a lock | plain `std::mutex` waits |

## 8. Project tasks

H0–H3 are needed before new asynchronous code is written: **OAuth2 stage 3
is delayed until they are done** (decided 2026-11-29, noted in
OAUTH2-PLAN.md). H4–H10 are the refactoring of the existing code, before the
GUI toolkit migration. Task 2.4b (`CThreadedSecretServiceStore`) was
committed before these rules, and is converted in H4.

| Task | Content | Done when |
|---|---|---|
| **H0** | Build Mulberry, JX, ACE and the libraries with `-std=gnu++20` (today GCC 14's default, `gnu++17`); fix what breaks. **Done 2026-12-01:** no source change was needed (syntax check of every source in both standards: Mulberry 882, CICalendar/vCard/XMLLib/OAuth2/HTMLView 112, JX 391, ACE 294; no error, identical warnings). `configure.in` checks the compiler and adds `-std=gnu++20` (Mulberry, CICalendar, vCard, XMLLib, tests); `Libraries/Makefile.in` passes it to JX and ACE through `JX_CXX` (no change in the JX submodule); OAuth2 and HTMLView set it in their makefiles; litehtml is built as C++20 too (64 sources checked in both standards first, no error, no warning): its CMakeLists.txt forces `CXX_STANDARD 17` on its target, so `Libraries/litehtml-cxx20.cmake`, given to CMake as `CMAKE_PROJECT_litehtml_INCLUDE`, changes the property afterwards with a deferred call (CMake 3.19 or later; the litehtml submodule is unchanged), and litehtml is configured again when that file changes; the litehtml container sources compiled by HTMLView are C++20 as well; HarfBuzz is built as C++20 too (57 sources checked first in C++11 and C++20, no error, no warning; `-Dcpp_std=c++20` overrides its default C++11, and `Libraries/Makefile.in` reconfigures an existing build whose recorded standard differs); pixman and Cairo are C only. Clean full build and `gmake check` passed | the full build and `gmake check` pass in C++20 |
| **H1** | Bundle stdexec (a pinned commit, licence file) in `Libraries/vendor/stdexec`; `MxExecution.h`; check the table of 3.3 against the commit; a test program with `run_loop`, `when_all`, `sync_wait`, the scope, stop tokens (`split` dropped: not in C++26). **Done on FreeBSD 2026-12-01:** v0.11.0 plus five upstream fixes, copied (temporary, until 0.12); `Sources_Common/Async/MxExecution.h`; `mx-execution-test` (22 checks: threads, errors and stopped, scope with spawn, spawn_future, close and request_stop, stop tokens, parallel_scheduler, task) in `gmake check`; stdexec's own tests built from the copy: 672 of 673 and 473 of 473 (README); the Debian 13 build is still to be tried | the test passes with `g++14` on FreeBSD, and in a Debian 13 build |
| **H2** | `mulberry::async`: `MainLoop` (on `CTaskQueue` at first) and the JX adapter, `IoContext`, `Blocking`, `WaitPumping`, `AppScope`; tests without a GUI **Done 2026-12-01:** in `Sources_Common/Async`: `MainLoop` (a C++26 scheduler; `Poll()`, wake-up, `Finish()`), `IoContext` (a `std::jthread` with a `run_loop`, named thread), `Blocking` (a sender around a function taking a `std::stop_token`), `WaitPumping` (the transitional wait with a pump; nests), `AppScope()`; the light header `MainThread.h` (no std::execution) with `PostToMain`/`RunOnMain` (the `CTaskAlwaysQueued`/`CTaskAsync` behaviours), `AttachMainThread`, `PollMain`, the exception handler and `Shutdown()`. JX adapter: `CMulberryApp` attaches the main thread and sends exceptions to the log; `CPeriodicCheck` and `CMailAccountManager` poll; `Shutdown()` at the real quit, in `CMulberryApp::Close()` after `CloseDown()` (not in the administrator's no-quit cycle). Pilot: `CMailboxRefreshTask` removed, its one use in `CMailControl` is a `RunOnMain` lambda. `async-test` (43 checks) in `gmake check`, also clean under the address and undefined-behaviour sanitizers (GCC has no thread sanitizer on FreeBSD) | tests pass; one task class (6.1) migrated as a pilot |
| **H3** | Write the rules (section 2) into the coding notes; `std::stop_token` instead of `std::atomic<bool>*` in the OAuth2 library (`Http.h`, `Listener.h`, device-code polling), which stage 3 calls; then OAuth2 stage 3 (3.3, 3.4) and 6.1 written this way **First two parts done 2026-12-01:** the rules are in `CODING-NOTES.md` (section "Asynchronous code": the model, where work runs, the rules the compiler and runtime enforce); the OAuth2 library takes `std::stop_token` (`HttpSettings::stop`, `ListenerSettings::stop`; the wait between device-code polls is woken at once by a stop request; oauth2-tool turns its Ctrl-C flag into a stop request through a watcher thread), all its tests pass. Stage 3 follows | the OAuth2 library tests pass with stop tokens; first new feature uses the model |
| **H4** | Cancellation in `CSecretServiceStore`: `std::stop_token` instead of `std::atomic<bool>*`; 2.4b's `CThreadedSecretServiceStore` replaced by `Blocking` + `WaitPumping` **Done 2026-12-28:** the store's calls that may wait at the provider's prompt take a `std::stop_token` (`Get`, `Set`, `Remove` overloads, virtual for the tests' fake; `ListKeys`, `UnlockKeyring`), passed down to `WaitForPrompt` (`Unlock`, `UnlockCollection`, `FindItems`, `ReadSecret`); `SetCancelFlag`, the flag and `Cancelled()` removed. `CThreadedSecretServiceStore` keeps its interface: `Run` is `WaitPumping(Blocking(...), pump)`; the call's lock (`std::timed_mutex`) is taken on the helper thread, looking at the stop every 50 ms (a cancel while another thread's call runs ends the wait at once, the call not made: before, ignored); the result kept by the function itself (Blocking's "a stop wins" cannot lose a call that succeeded); the nested call refused by a `thread_local` marker of the store waited for (the wait for the lock too); the outcome (error, message, algorithm) under its own lock, never held across a wait, its accessors returning copies (`CPasswordManagerSecretService::GetSessionAlgorithm` too: it returned a reference); the pump count atomic. Tests: the threaded ones kept, the token in the fake and in the locked collection's cancel, and two more (a cancel while waiting for another thread's call; a nested call during that wait); 8 runs of `threaded` passed; the test program built with `MX_CPPFLAGS`. `gmake check` 21 suites passed | secret-service tests pass |
| **H5** | The 29 `CTaskAsync` and 16 `CTaskAlwaysQueued` classes moved to lambdas on the main scheduler, in batches by file area. **Inventory and design 2026-12-29:** 29 `CTaskAsync` (one of them `CNewMailAlertTask`, `CNewMailTask.h`; `COSErrAlertTxtTask` unused: removed) and 15 `CTaskAlwaysQueued` (`CCalendarViewResetTask` became a `CTaskAsync` in 9.8 step 5); `CDragTask` is not a queue task (the GUI's pending drag action): not in H5. Each class becomes a function of `Sources_Common/Tasks/CMainTasks.h/.cpp` (namespace `maintask`): `async::RunOnMain` (CTaskAsync) or `async::PostToMain` (CTaskAlwaysQueued) of a lambda capturing what the class held (mailbox and message references taken at the call, on the calling thread), with the same existence checks; the header has forward declarations only, the GUI calls stay in its `.cpp` (lambdas at the call sites would bring GUI headers and calls into core code: `CMailControl`, `CMbox`, the clients). Checked: every drain of `CTaskQueue` polls `PollMain` right after (`CPeriodicCheck`, `WaitRunningTasks`, two waits of `CMailAccountManager`); `PollMain` alone also runs in the OAuth2 sign-in's two waits on the main thread (as `WaitRunningTasks`, which runs these tasks already); `CTaskQueue::Pause` is never called; an exception goes to the async handler (logged) instead of out of the drain. Order: a drain runs the old queue first: tasks posted around each other converted in one batch. Batches: (a) mail windows, 18; (b) search, 5; (c) address books and the calendar view reset, 8; (d) alerts, status, the new mail alert, 8; (e) letter creation, 4. Then `CTaskAlwaysQueued` removed (`CTaskAsync` stays until H6: `CTaskSync` derives from it). **Batch a done 2026-12-29:** servers, mailboxes, messages, letters (18 classes, 38 call sites); `CTaskClasses.h` included no more by the 9 files that used only them. `gmake check` 21 suites passed. **Batch b done 2026-12-29:** search (5 classes, 5 call sites in `CSearchEngine.cpp`, which includes `CMainTasks.h` instead of `CTaskClasses.h`); the open-target task's unused `recycle` argument dropped, its target a `long` as `OpenTarget` takes. `gmake check` 21 suites passed | `CTaskClasses.h` holds only the `CTaskSync` classes |
| **H6** | The 4 `CTaskSync` classes moved to `sync_wait` on protocol threads (6.2), dialogs behind GUI-layer callbacks | no `CTaskSync` left |
| **H7** | Threads: mail check, calendar check, SMTP send, search, log moved to `IoContext`/`std::jthread` with stop tokens; `cdthread`, `CThreadPauser` removed | no `ACE_Thread::spawn` left in Mulberry code |
| **H8** | Locks: `cdmutex`/`cdrwmutex`/`cdcond` replaced by `std::recursive_mutex`, `std::shared_mutex`, `std::condition_variable_any` after reviewing each use (recursion, owner checks) | no ACE in `Sources_Common/Utilities` |
| **H9** | GUI out of core code (section 7): the busy/cancel UI moves to the GUI layer; `TCPYield` uses stop tokens | `Sources_Common` has no GUI calls in async paths |
| **H10** | `CTaskQueue` removed; `MainLoop` stands alone | the JX adapter is the only toolkit-specific async code |

After H10, porting to Qt or FLTK touches only the adapter of 4.1, and ACE is
no longer used by Mulberry's own code (it stays as long as JX needs it).

Decided 2026-12-28: H4-H10 are done on this branch, before
`async-harmonization` is merged (section 9 closed at the merge).

Section 9 is the first feature built on these tasks: it needs H0–H3, and its
task B2 does the part of H6 that the start of accounts uses.

## 9. Background start of accounts

*Added 2026-12-10. Not started.*

### 9.1 Problem

At start-up, `CMulberryApp::DoPostPrefsStartup`
(`Linux/Sources/Application/General/CMulberryAppInit.cpp`) calls
`StartAddressBooks()`, `StartNetworkMail()` and `StartCalendars()` on the main
thread, and each of them starts its accounts one after another:

- **mail** (`CMailAccountManager::SyncAccounts` → `StartProtocol` →
  `CMulberryApp::BeginINET`): DNS lookup, connect, TLS, sign-in (keyring,
  OAuth2 token, password dialog), namespace, mailbox list (`LoadList`),
  auto-creates; then the "open at login" mailboxes (`StartedProtocol`) and the
  3-pane restore (`C3PaneWindow::DoneInitMailAccounts`);
- **address books** (`CAddressBookManager::StartProtocol`): sign-in, `LoadList`;
- **calendars** (`CCalendarStoreManager::StartProtocol`): sign-in, `LoadList`,
  `SyncList`; then the 3-pane reopens its calendars.

The time is the sum over all accounts, and the event loop does not run until
the end:

- every network wait goes through `TCPYield` → `CMailControl::ProcessBusy` →
  `JXApplication::HandleOneBusyEvent`, which repaints but **discards mouse and
  keyboard input** (only Escape is read);
- the wait dialog appears only after `mWaitDialogStart` seconds (5) of a
  single operation, and start-up is made of many shorter ones;
- `CTCPSocket::TCPNameToIP` calls `gethostbyname()` without pumping: no repaint
  during a slow DNS lookup;
- an unreachable server costs up to 15 s × 3 connect attempts
  (`sConnectRetryTimeout`, `sConnectRetryMaxCount`);
- the `SSL_connect` loop (`CTLSSocket::TLSStartConnection`) yields without
  `select()`, using a whole CPU during each handshake.

### 9.2 Goal and scope

- The network part of an account's start runs on an I/O thread, several
  accounts in parallel (at most 4 at first). The main window is usable at
  once. Start-up takes as long as the slowest account, not the sum.
- Each account shows its state (starting, ready, failed) and can be stopped.
- Behaviour is kept: the same dialogs (password, certificate, namespace,
  errors), the same "open at login" mailboxes, the same 3-pane restore, the
  same error messages.
- **In scope:** the starts made by `SyncAccounts` of the three managers, at
  start-up and after the account preferences change.
- **Out of scope** (later projects): opening a mailbox (SELECT, headers) and
  reading a calendar's events, which stay main-thread work when the user asks
  for them; a start made on demand by a user action, and going back online
  (`DoOfflineSync`), which keep the synchronous path at first; the remote
  preferences (`BeginRemote`), read before any window; SMTP; LDAP.

### 9.3 Design

**Phases of one account's start.** `BeginINET` and the three `StartProtocol`
functions mix network work with main-thread work. They are split:

| Phase | Thread | Content |
|---|---|---|
| 1. Connect, sign in | I/O | `Open()` (DNS, connect, TLS), `Logon()` (keyring, OAuth2 token, password through a callback), namespace query |
| 2. Fetch lists | I/O | mailbox lists (LIST/LSUB), address book list, calendar list and `SyncList`: into a detached result, no change to shared lists, no broadcast |
| 3. Install | main | the bookkeeping of `BeginINET` (`CAdminLock` login and server IDs, multi-user preferences, server window title); the result swapped into the protocol between `eBroadcast_BeginListUpdate` and `eBroadcast_EndListUpdate`; SPECIAL-USE auto-configuration |
| 4. After start | main | admin auto-creates (as today), the account's "open at login" mailboxes and 3-pane restore, a mail check |

One account's start, in the pattern of 6.3:

```cpp
auto start = mx::starts_on(io.GetScheduler(),
		async::Blocking([proto](std::stop_token stop) { return ConnectAndFetch(proto, stop); }))	// phases 1–2
	| mx::continues_on(async::Main().GetScheduler())
	| mx::then([proto](StartResult result) { Install(proto, std::move(result)); AfterStart(proto); })	// phases 3–4
	| mx::upon_error([proto](std::exception_ptr error) { StartFailed(proto, error); })
	| mx::upon_stopped([proto] { StartStopped(proto); });
mx::spawn(std::move(start), starter.Scope().get_token());
```

**The starter.** A new class `CAccountStarter`
(`Sources_Common/Mail/Control/`, next to the managers) owns:
- a `counting_scope`, stopped and joined by `async::Shutdown()` at quit (R4);
- a small set of `IoContext`s (4.3);
- a queue for the accounts above the limit.

Its interface: `Start(proto)`, `Stop(proto)`, `StopAll()`, `IsStarting(proto)`.
The three managers' `SyncAccounts` call it instead of their `StartProtocol`
loops.

**Account state.** `CINETProtocol` gets a start state (`eStartIdle`,
`eStartRunning`, `eStartReady`, `eStartFailed`, `eStartStopped`) in a
`std::atomic`. It is changed on the main thread only and announced there by a
new broadcast message. Rule: **while an account is starting, the main thread
never calls its protocol.** Such a call would wait on the protocol's `_mutex`
in `cdmutex::yield`, which pumps without input, and the blocking would come
back. So:
- the commands on the account and its mailboxes are disabled (the `OnUpdate…`
  handlers check the state);
- `CMailCheckThread` and `CCalendarCheckThread` skip accounts that are not
  ready;
- the idle work of protocols (`ForceoffWhenIdle`, NOOP, IDLE) skips them;
- the protocol's lock helper logs a main-thread lock on a starting account
  (debug check).

**Stopping.** The chain's stop token is linked to the protocol by a
`std::stop_callback` that aborts the connection (`CINETClient::Abort`, the
socket shut down from another thread). This is safe since the fix of race 2
(`CTCPSocket::DeferCloseToIOThread`). `TCPYield` on the I/O thread sees
`mAbort`, the blocked call ends with an exception, and the chain completes as
stopped. Stop comes from:
- the user: a Stop command on a starting account;
- `SyncAccounts` again (account preferences changed), for an account to
  restart or remove: stop, then wait for its chain with `WaitPumping` (4.5;
  transitional, as the callers of `SyncAccounts` are synchronous), then
  `StopProtocol`;
- Quit: `async::Shutdown()`, already called in `CMulberryApp::Close()`.

Until H4, a keyring (Secret Service) call is not interrupted by a stop: it ends
at its own time limit.

**Dialogs from the I/O thread.** Phase 1 may ask the user:
- password: `CMailControl` → `CUserPswdTask`;
- certificate: `CTLSSocket`, `CCertificateManager` → `CAcceptCertTask`,
  `CCautionAlertTxtTask`;
- namespace choice: `CMailAccountManager::InitNamespace` →
  `CNamespaceDialog::PoseDialog`, called directly today (main thread only);
- errors: `CErrorDialogTask`.

They go through GUI-layer callbacks, run on the main thread with `sync_wait`
from the I/O thread (pattern 6.2; this is H6 for these classes). Two rules:
- **one prompt at a time:** the callback layer queues prompts, and a second
  account waits for its turn (today they also come one after another);
- **each prompt names its account**, since it is no longer obvious which start
  asks.

**Errors.** An exception in phases 1–2 completes the chain with an error. On
the main thread the account goes to "failed" and the error is reported as
today (`CErrorHandler`), once per account, without a wait dialog. The user
starts the account again with the existing commands.

**Shared state used by phases 1–2** (audited in B1):
- `CTCPSocket::sLocalName`, guarded by `sLockLocalName`: check every access;
- `CAdminLock` login and server IDs, multi-user preferences: moved to phase 3;
- preferences marked dirty after a password change (`CMailControl`, after
  `CUserPswdTask`): moved to the main thread (`PostToMain`);
- the certificate store (`CCertificateManager`, no lock today) when a
  certificate is accepted;
- the OAuth2 token manager (built for several threads, 6.4) and the keyring
  store (`CPasswordManagerSecretService`);
- status messages of the clients (`BumpItemCtr`, e.g.
  "Status::IMAP::MailboxFind"): they must reach the status window through the
  main thread;
- `CConnectionManager` (the connected state), read from I/O threads.

**Lists fetched apart (phase 2).** Today the IMAP client adds each LIST
response straight into the protocol's lists (`CIMAPClient`: `new CMbox(...)`,
then `AddMbox()` into `mCurrentWD`), between broadcasts that views receive at
once. In phase 2 the client fills a detached set of hierarchies instead. Phase
3 moves the open mailboxes to singletons (as `CMboxProtocol::LoadRemoteList`
does), swaps the hierarchies in and broadcasts. The same split is made in
`CAdbkProtocol::LoadList` and in `CCalendarProtocol::LoadList` and `SyncList`.

**After start, per account (phase 4).** `StartedProtocol` (open at login) and
the 3-pane restore (`C3PaneItems::DoneInitMailAccounts`,
`DoneInitCalendarAccounts`) run once today, after all accounts. They become
per account: when an account is ready, its "open at login" mailboxes open in
favourites order and the 3-pane reopens that account's mailboxes and
calendars. Opening them (SELECT, headers, events) is still main-thread network
work, as when the user opens a mailbox (9.2). The mail check runs when the
first account is ready, and again for each later one.
`CMailCheckThread::Pause` around `SyncAccounts` stays only for its synchronous
part.

**Display (JX now, the new toolkit later).** Core code publishes the state of
each account (R6), and the GUI layer shows it:
- server list and 3-pane account tree: the account row greyed, with
  "connecting…" or "failed"; its commands disabled;
- calendar and address book managers: the same;
- status window: "Starting accounts: 2 of 5";
- a Stop command in the account's context menu.

With another toolkit, only this display is rewritten.

**The splash screen** (noted 2026-12-11, at the developer's request: the
splash should stay until the main window is shown). Today:

- `CMulberryApp::StartUp` (`CMulberryAppInit.cpp`) first calls
  `CSplashScreen::PoseDialog()` (`Linux/Sources/Application/General/CSplashScreen.cpp`),
  which shows the splash, handles its events for exactly 3 seconds and
  closes it. Only then are the preferences read, the keyring opened and the
  accounts started (9.1), with the "Mulberry Status" window
  (`CStatusWindow`, bottom left of the monitor by default) showing their
  progress; the main window comes last.
- So the splash is gone during the longest part of the start-up, and on a
  fast start-up it costs 3 seconds of blocking for nothing.
- Its close request is only buffered by Xlib: while the start-up blocks
  without talking to the X server (the account starts, 9.1), the splash may
  stay on screen until the next flush, so how long it is seen depends on the
  servers (seen 2026-12-11: much shorter on a start where every account
  logged on at once).
- It is an **overlay** window (`new JXWindow(..., kTrue)`: override-redirect,
  not managed by the window manager, above every other window). Kept open
  longer as it is, it would cover every dialog of the start-up, and the
  application would look hung: the keyring's passphrase or unlock prompt,
  the password migration (task 2.7 of OAUTH2-PLAN.md), the default mail
  client and disconnected-mode questions, the screen-size check, password
  prompts, certificates, the OAuth2 sign-in, error alerts.

Proposed (task B9):

1. `PoseDialog()` only shows the splash and returns; the start-up goes on
   under it (no 3-second wait).
2. It is closed just before the main window is shown, at the end of
   `StartUp()`, after the account starts and their status messages.
3. It is closed earlier at the first dialog: one hook where every dialog
   starts (`CDialogDirector`, which `CErrorDialog` uses too) closes it before
   the dialog appears, so no prompt is ever hidden.
4. The status window is not covered in practice (a screen corner, the splash
   centred); a status window moved to the middle and saved there would be
   hidden until the main window, which is harmless.

With 9.3 done, the main window comes at once and the account starts follow
it, so the splash closes almost immediately; the rules above stay right.
Until then they also give the splash its intended role. The same rules apply
with the new toolkit (a splash above the other windows: closed at the first
dialog and before the main window).

### 9.4 Tasks

| Task | Content | Done when |
|---|---|---|
| **B0** | Measure: a log line with the elapsed time of each phase per account (DNS, connect, TLS, sign-in, lists, after start) | a start-up log shows where the time goes; kept to compare after B6 |
| **B1** | Audit of the shared state of phases 1–2 (9.3), each item made thread-safe or moved to the main thread; the main-thread bookkeeping moved out of `BeginINET`. **Audit done 2026-12-17, with C2 (10.7):** the R items and B1.1–B1.8; the fixes are to do | every item of the list fixed or shown safe |
| **B2** | The dialogs of phase 1 behind GUI-layer callbacks, run with `sync_wait` from I/O threads, one at a time, naming the account (H6 for `CUserPswdTask`, `CAcceptCertTask`, `CCautionAlertTxtTask`, `CErrorDialogTask`, plus the namespace dialog) | the dialogs work from a non-main thread; a test with a fake GUI layer |
| **B3** | Lists fetched apart and installed on the main thread: IMAP first, then address books and calendars | the same lists as before; list broadcasts only on the main thread |
| **B4** | Start state per protocol and its broadcast; the main-thread rule (commands, checks, idle work skip starting accounts; debug check); stop through `std::stop_callback` | state and stop tested without network (a fake protocol) |
| **B5** | `CAccountStarter` (scope, I/O contexts, limit, queue); the three managers' `SyncAccounts` use it; stopped chains awaited with `WaitPumping` | accounts start in parallel; Quit and preference changes during a start are clean |
| **B6** | After start per account: auto-creates, open at login, 3-pane restore per account, mail check | the same windows and mailboxes reopen as before |
| **B7** | JX display: states, disabled commands, status text, Stop command | the manual checks of 9.5 |
| **B8** | Tests (R8); CODING-NOTES.md and CHANGELOG.md | `gmake check` passes |
| **B9** | The splash (9.3): shown without blocking, closed before the main window, or at the first dialog | can be done before B0–B8; the checks of 9.5 |

Order: B0 first; then B1–B4, independent of each other; then B5, B6, B7, B8.
B9 is independent and may come first.
H0–H3 are done. H4 is recommended before B5, so that a stop interrupts a
keyring wait at once.

### 9.5 Checks

By hand, with the B0 timings before and after:
- several accounts, one unreachable (a non-routed address) and one behind a
  slow DNS: the main window reacts at once, and the other accounts are ready
  without waiting for them;
- an account without a saved password, then two at once: one dialog after the
  other, each naming its account;
- a new or changed server certificate; an OAuth2 account whose token must be
  refreshed;
- the namespace dialog of a new IMAP account;
- Quit, and a change of account preferences, while accounts are starting;
- Stop on a starting account, then starting it again;
- started disconnected, then connecting (`DoOfflineSync`, unchanged);
- a click on a mailbox of an account still starting: disabled, no wait;
- the open-at-login mailboxes and the 3-pane restore as before; the mail check
  finds new mail in every account;
- the splash (B9): it stays until the main window; a start-up with a keyring
  prompt, a password prompt or an OAuth2 sign-in closes it at that dialog,
  which is never hidden; the status window stays visible.

### 9.6 Risks

- **Main-thread calls on a starting account** missed by B4 bring the blocking
  back (a wait in `cdmutex::yield`). Mitigation: the debug check of B4 and the
  checks of 9.5.
- **Broadcasts from I/O threads** reaching views: B3 removes those of the
  lists; the B1 audit looks for others (status messages, `CMbox` changes
  during sign-in).
- **Several prompts at once**, if a modal dialog's event loop runs posted work
  and the one-at-a-time rule of B2 is bypassed.
- **Servers limiting connections:** each account still opens one connection,
  as today. The limit of 4 also bounds simultaneous TLS handshakes.
- **Size:** B3 changes list loading in three protocols; it is done and checked
  one protocol at a time, IMAP first.

### 9.7 Analysis again, for the mail accounts (2026-12-23)

Sections 9.1–9.6 were written on 2026-12-10, before C1, C1c, C3 and C8.
Measured again, then compared with the code as it is now. Calendars and
address books get an analysis of their own next (HTTP: their lists and the
3-pane's events, 9.3's B3 for them).

#### Where the start's time goes (timing log, 2026-12-23 13:46)

The main thread, from the first account to the tabs: about 16 s, no input.

| Time | Main thread busy with | About |
|---|---|---|
| 03.0–04.8 | address books (Flytrace, GMail CardDAV) | 1.8 s |
| 05.4–06.5 | Flytrace IMAP: connect, AUTHENTICATE, ID, ENABLE, LSUB, two LISTs | 1.2 s |
| 06.6–12.0 | GMail IMAP: OAuth2 token, connect, AUTHENTICATE hung until the connection check cut it | 5.4 s |
| 12.0–14.2 | Microsoft IMAP: OAuth2 token 0.7 s, connect, AUTHENTICATE 0.8 s, CAPABILITY, ID, LSUB | 2.1 s |
| 14.3–19.4 | calendars (Flytrace, GMail CalDAV), with the 3-pane's events | 5.1 s |

C8's openings were ready in the background at 15.7 s and taken at 19.46 s,
when the calendars let the main thread go; then in milliseconds.

#### What exists now that 9.3 did not know

- **Logons on I/O threads** (C1, `CMboxConnector`): `Open` and `Logon` of a
  connection on a thread of its own, one logon per server at a time, stop
  on logoff, suspend around the preferences (`StSuspend`), threads joined
  while the task queue runs (`WaitRunningTasks`). The password and
  certificate dialogs come from such a thread through `CTaskSync` tasks
  (`CUserPswdTask`, `CAcceptCertTask`): they work, and need no new GUI
  callbacks (9.3's B2 shrinks).
- **Held alerts** (C8 step 3): a thread's error alert held, shown or
  dropped on the main thread; the network failure told apart
  (`CLogonRetry::IsNetworkError`, `LogonFailedWithoutNetwork`).
- **Retry without network** (C1c, `CLogonRetry`): a start failing for a
  network reason tried again, and its completion already does what 9.3's
  B6 asks, per account: `StartedProtocol` (open at login) and
  `RestoreTabsOf` (its 3-pane tabs).
- **Prepared commands** (C8): commands sent ahead on a thread, their
  answers stored, then the unchanged main-thread code answered from storage
  (exact text match, else sent live: a wrong guess costs time, never
  correctness).
- R1–R4, R8, R10–R16 done (10.7); B1.1–B1.8 and R17 still to do.

#### Design: a prepared start

The same idea as C8, for the account's own connection: the network part on
a thread, the main thread then runs today's code, fed from storage.

| Phase | Thread | Content |
|---|---|---|
| A. Logon | I/O | `Open` (DNS, connect, TLS), the client's logon (keyring, OAuth2 token, password or certificate dialog as C1), the hierarchy delimiter (`LIST "" ""`), the `NAMESPACE` query when asked; the results kept, nothing installed |
| A'. List prepared | I/O | `LoadRemoteList`'s `LSUB`/`LIST` commands sent ahead, answers stored. Their order depends only on the account's hierarchies, its delimiter and the deep flag (`CMboxList::NeedsHierarchyDescovery` always returns true), so it is built exactly |
| B. Install | main | what the logon does on the main thread today: `BeginINET`'s bookkeeping (B1.8), logged-on state, `RegisterPeriodic` (B1.1), the broadcasts (B1.2), delimiter (B1.4), the namespace dialog or WD changes (B1.3); then `LoadList`, answered from storage (milliseconds); the auto-creates (admin), SPECIAL-USE |
| C. After start | main | `StartedProtocol`, the account's tabs, a mail check: the openings through C1/C8's connector, as now |

- **B3 replaced.** No detached lists (9.3's "L" change of the IMAP client):
  the lists are built by today's code on the main thread from stored
  answers. A detached set would change the parser and the hierarchies for
  the same result.
- **Rejected too:** logging on a clone and handing its client to the
  account's protocol (a client belongs to its protocol, its mailboxes and
  caches; swapping it touches everything); the whole `Logon` and
  `LoadList` on the thread (they broadcast to views and change lists the
  main thread draws).

**The starter.** `CAccountStarter` (`Sources_Common/Mail/Control/`, no GUI),
built like the connector: one I/O context per start, at most one logon per
server at a time shared with the connector's (the same host's mailbox
logons and account start are not a burst of `AUTHENTICATE`s), a few starts
at once (4), a queue. `SyncAccounts` hands it its starts instead of calling
`StartProtocol` one after another, and returns at once.

**The state "starting".** Set on the main thread before phase A, cleared
in phase B. While it is set, the main thread never calls the protocol:
- `StartProtocol` (all its callers: the user's logon, Send's Copy To, the
  mailbox popup, copy and move, the browse dialog) waits for the start
  running (`WaitRunningTasks`: dialogs and tasks run, the busy dialog after
  its delay, Cancel stops the start), then goes on as today with its
  outcome;
- an opening through the connector (a 3-pane tab, open at login, a
  preview, a mailbox window) waits in the connector for the start, without
  blocking, then is logged on and prepared as now. The tabs keep their
  saved order (restored together, as in C1), instead of being missed and
  appended when their account comes;
- the mail check, IDLE and NOOP see an account not logged on: skipped as
  now (the state is set logged on only in phase B).

**Failures.** The alerts held in phase A. A network failure: no alert, the
start given to `CLogonRetry` (whose tries run through the starter too, so
they do not block either); its last try shows the alert held. Another
failure: the alert shown, the account left logged off (as today). A
sign-in cancelled: nothing shown. Its waiting openings are told as in C8
(a tab missed and restored by the retry's completion).

**Stopping.** Logoff or removal of the account, the preferences
(`StPauseAccountThreads`: stopped and joined, started again after, as
`StSuspend`), Quit (`async::Shutdown`, joined with `WaitRunningTasks`):
the connection aborted (`Abort`, as the connector), the start dropped.
`PauseBeforeReconnect` gets the stop token (B1.7).

**Prompts.** Several starts may ask at once (two accounts without a saved
password). If the task queue runs inside a modal dialog's loop (JX's
blocking loop runs idle tasks; whether the periodic check is among them
there is to confirm in step 1), a second `CTaskSync` dialog opens on top of
the first. A prompt turn makes it impossible either way: a thread
takes it before queueing its dialog task and gives it back after (no change
on the main thread). Each prompt already names its server; the OAuth2
sign-in its account (to check). The password typed is written into the
shared authenticator inside the task, on the main thread (B1.5);
`mInitialPswd` used up on the main thread before the starts.

**Multi-user setups (R17).** The default account (or the remote
preferences account) starts first and alone; the others after its phase B
(`MultiuserConfigure`).

**Left as is.** The display of 9.3 (greyed rows, "connecting...", a Stop
command: B7): with the new toolkit; the status line says which accounts
start. Going online (`DoOfflineSync`) and the remote preferences
(`BeginRemote`, before any window): synchronous. The splash (B9): apart.

#### Steps

1. The prompt turn, the password written on the main thread (B1.5),
   timing lines per phase (B0).
2. The split of the logon: phase A functions (network only, results kept)
   and phase B (`BeginINET`'s bookkeeping, the protocol's state,
   registration, broadcasts, delimiter, namespace); the synchronous path
   calls both, unchanged in behaviour.
3. `CAccountStarter`: the state "starting", threads, limits, stop, suspend,
   quit, held alerts, `CLogonRetry` through it, R17; `SyncAccounts` uses it;
   `StartProtocol` waits for a running start.
4. The connector waits for a starting account (tabs, open at login,
   previews, windows).
5. The list prepared (A') and answered from storage.
6. Timing lines, `tmp/LIVE-TESTS.md`, notes.

Effort: about 6–9 days with the tests. Then calendars and address books.

#### Implementation, step 1 (2026-12-23)

- **Prompts, checked:** the password, certificate, caution and error
  dialogs asked from threads (`CTaskSync`) already come one after the
  other: inside a modal dialog JX sets the application's idle tasks aside
  (`HandleOneEventForWindow` pushes a new idle task list), so the periodic
  check, which runs the task queue, does not run there; `DoModal`'s loop
  runs only `Continue`. The exception is the OAuth2 sign-in: each
  provider's sign-ins run on that provider's manager thread, and the
  sign-in dialog runs the work posted to the main thread in its loop
  (`COAuth2SignInDialog::Continue`), so a second provider's sign-in would
  open inside the first. Now one sign-in at a time
  (`COAuth2Tokens.cpp`, `SignIn`: a turn waited for with the request's
  stop token; stopped while waiting: a cancelled sign-in; timing line
  `oauth2 sign-in turn` when it waited).
- **Found, for step 3:** that same loop runs every piece of work posted to
  the main thread, among them C1/C8's finished mailbox logons (an opening,
  its commands, its alerts) while the user signs in; the starter's phase B
  would run there too. To be settled with step 3: such completions run
  only when the main thread is free, never inside a dialog.
- **Credentials (B1.5, wider than planned):** every logon writes the
  account's password into its authenticator (cached, saved or typed, even
  unchanged), on the thread of the logon (main, C1's, the mail check's
  reconnects), while other threads read it: a string replaced while read is
  read from freed memory. Now `CAuthenticatorUserPswd` (user, password) and
  `CAuthenticatorKerberos` (user, user recovered by the plugin at a logon)
  keep them under a `std::shared_mutex` (shared to read, exclusive to
  write), and their getters return copies (`GetUID`, `GetPswd`,
  `GetRecoveredUID`, `GetActualUID` for every authenticator); copy
  constructors read the source under its lock; the lock is a leaf, held
  only to copy. SMTP's AUTH PLAIN reads them once (its buffer's length and
  its content from the same copies). The multi-user dialog's password
  (`CAdminLock::SetInitialPswd`, `TakeInitialPswd`): taken once, under a
  lock. The callers were checked by the compiler: built once with getters
  returning a type whose implicit `const char*` conversion is deleted (no
  caller kept a pointer into a copy), and the five explicit `c_str()` uses
  read (each used within its expression).
- **Not covered, safe today:** the OAuth2 authenticator's provider, client
  ID, tenant and client secret are written on the main thread only, with
  the account threads paused (`ApplyOAuth2ClientSecrets` inside
  `StPauseAccountThreads`).
- **Timing lines (B0):** `start` lines per phase: `account logon`, `account
  list`, `account open at login` (mail), `address book logon` / `list`,
  `calendar logon` / `list`, `3-pane mailboxes|address books|calendars
  restored`, `mail accounts started`, and the totals `address books
  started`, `mail started`, `calendars started`.
- Measured (2026-12-23 14:57): address books 1.65 s, mail 4.15 s (logons
  3.2 s, lists 0.4 s, open at login and tabs 5 ms: deferred), calendars
  5.17 s (their list 1.9 s and 2.25 s: `SyncList`'s `REPORT`s), the 3-pane's
  address book 1 s; about 12 s in all.

#### Implementation, step 2 (2026-12-23)

- `CINETProtocol::Logon()` = `LogonConnection()` (the connection logged on:
  `SetNoRecovery(false)`, the client's logon, the password kept in the
  cache and the keyring, `RecacheUserPswd`; any thread) then
  `LogonInstall()` (the authenticator's uniqueness, the registration for
  the idle work, the logged-on state, `eBroadcast_Logon`; main thread).
  Between them the protocol is not logged on.
- `CAdbkProtocol` and `CCalendarProtocol` no longer override `Logon` (it
  was the base's, with their cache client's logon): they override
  `LogonConnection` only.
- `CMboxProtocol::LogonInstall` = the base's, then what follows a new
  logon (was `Logon`'s tail when not logged on before: current mailbox
  reset, `eBroadcast_MailLogon`, the delimiter's `LIST "" ""` while
  unknown, then `AfterLogon`: the namespace when asked, the disconnected
  support); `Logon` on a protocol logged on already does `AfterLogon` only,
  as before. The delimiter's and the namespace's commands stay in the main
  part: step 5 prepares them with the list.
- `CMulberryApp::BeginINET` = `BeginINETBefore` (main: closed if its server
  changed, the descriptor set), `BeginINETConnect` (static, any thread:
  `Open`, `LogonConnection`; its outcome `EINETConnected`: open failed, not
  opened, logged on already, logon not allowed, logon failed, the
  connection logged on), `BeginINETAfter` (main: `InitProtocol` after a
  failed open, the server window's title, `LogonInstall`, the actual user,
  Originator-Info, the multi-user configuration). The synchronous starts
  run through the three parts: the same behaviour. The MacOS and Win32
  copies of `BeginINET` are not built and keep calling `Logon`.

#### Implementation, step 3 (2026-12-23)

- **The main thread's free queue** (`async::PostWhenFree`,
  `MainWhenFree()`, `PollMainWhenFree()`): run only by `CPeriodicCheck` at
  its first level (JX runs no idle task inside a modal dialog, nor this one
  with a busy dialog on screen), never by `PollMain()` in the waits and the
  OAuth2 sign-in's loop; not from inside its own work; finished at Quit.
  Moved there: the connector's completion and its "not opened" notices,
  `ReconnectedAccount` after a reconnect, the starter's install.  Settles
  the point found in step 1.
- **`CServerLogons`** (`Mail/Control`): the logons per server (one at a
  time), shared by the starter and the connector; `Give` then `Wake` (the
  account starts' queue first, then the mailbox logons'), so the connector
  keeps its order (its openings take their connection before the next
  logon).  The connector also no longer starts a job twice whose completion
  is posted (nothing to log on: `finishing`).
- **`async::ThreadStop()`** (`Async/ThreadStop.h`): the stop of the work a
  thread runs, set by the starter and the connector for their logons.  A
  `CTaskSync` asked by such a thread and stopped before the main thread runs
  it is not shown: it answers its Cancel (`StoppedResult`: password and
  certificate prompts, caution and error dialogs).  The OAuth2 token request
  of a logon off the main thread ends at once; `PauseBeforeReconnect` too
  (B1.7).
- **`CAccountStarter`** (`Mail/Control`, no GUI, generic): a start's parts
  (`mBefore` main, `mConnect` own I/O thread, `mAbort` any thread, `mClose`,
  `mInstall`, `mStopped` main); 4 connects at once; installed once, by its
  completion in the free queue or by `Wait` (which begins a queued start
  beyond the limits and waits with `CMailControl::WaitRunningTasks`, set at
  application start); `Stop` aborts, waits, closes (always waited: the
  thread uses the account's own client); `Stop` of several starts none of
  the others meanwhile; `StSuspend` aborts and closes the connects running
  and begins them again after, keeps those connected already.  Tested by
  `account-starter-test` (fake starts: limits, sharing, install once, stop
  in each state, suspension, stop of all).
- **The mail start** (`CMailAccountManager::StartInBackground`): IMAP
  accounts, connected, online, not waiting to reconnect, allowed to open;
  the others as before.  `mBefore` = `BeginINETBefore` and the alerts held;
  `mConnect` = `BeginINETConnect` (which now tells a network failure apart:
  `IsNetworkError`, `LogonFailedWithoutNetwork`); install = `BeginINETAfter`
  then `ListStartedProtocol` (the list and the auto-creates, shared with the
  synchronous `StartProtocol`), then `StartedProtocol` (open at login, the
  tabs the 3-pane's restore skipped while it started: `MissTab` marks an
  account starting too) and a mail check; a network failure: retried
  (`CLogonRetry::StartFailed`, the tries in the background, their outcome
  later, the last one's alert shown); another failure: its held alert,
  unless cancelled.
- **Multi-user (R17):** the default account starts first and here when the
  multi-user preferences are in use (its logon configures every account's
  user, needed by the others' logons and by the calendars and address books
  started after); the others in the background.  `mMUPrefsUsed` atomic.
- **The "starting" state** (`CINETProtocol::IsStarting`, atomic): part of
  `IsLogonIntended` (the Logon button shows "on"; pressed, it logs off,
  which stops the start).  Waiting for it (then installed there):
  `StartProtocol`, the mailbox properties dialog, the hierarchy refresh of a
  single-account window, a draft's save-to mailbox logon.  Stopping it
  (aborted, waited for, closed): `CMboxProtocol::Logoff`, `RemoveProtocol`
  and the destructor, going offline and online, the preferences
  (`StPauseAccountThreads`: suspended).
- **Found and fixed on the way:**
  - a logon on a thread whose command fails could run the owner's recovery
    from that thread: `AwaitReconnect`, or the disconnection's clean-up of
    the letter and message windows (`INETRecoverDisconnect`).  Also true of
    the connector's logons (C1), rarely (a parse error, an unknown failure
    during the logon).  Now, for an owner not logged on and off the main
    thread, nothing is recovered: the logon fails and its starter deals with
    it on the main thread (`CINETClient::INETHandleError`);
  - with alerts held, a wrong password's "login failed" alert was held and
    the prompt came back without it: the authentication loop shows it
    (`DoAuthentication`);
  - the preferences marked dirty after a prompt from a logon thread: now on
    the main thread (`RunOnMain`); `mAppendLimit` atomic (written by
    `CAPABILITY`).
- **Timing lines** (kind `start`): `account logon (background)` (thread,
  its outcome), `account installed` (main, the list inside), `account start
  waited`, `account start stopped`; `mail accounts started` says how many
  were handed to the background; `mail accounts ready` (from
  `SyncAccounts` to the last of them installed or stopped).
- Built clean; `gmake check` 20 suites passed.  `tmp/LIVE-TESTS.md`
  section AD.

#### Implementation, step 4 (2026-12-26)

- **The connector waits for a starting account** (`CMboxConnector`): an
  opening of an account starting in the background is kept, by its
  mailbox's name (its list is loaded at its install: before it, only INBOX
  exists), not counted in any limit (`waiting_account`).  `Defer(mbox)`
  takes it; `DeferByName(proto, name)` for the saved tabs (an account logged
  on: `Defer` of the mailbox listed).
- **`StartEnded(proto)`**, called by the mail start's install and its stop
  (every end: logged on, failed, stopped, a command that waited for it):
  logged on, each waiting opening finds its mailbox again, its opening's
  data built from it (UIDVALIDITY, CONDSTORE, rights), and becomes a usual
  job, in request order; the mailbox open meanwhile elsewhere, or a
  connection kept for it: the usual openings, when the main thread is free
  (`OpenLater`, listed meanwhile so that a logoff tells them instead);
  not listed, or the account not logged on: not opened (`Drop`), and not
  tried again on the main thread (that would log on there and ask again;
  the start shows its error or tries again).
- **Saved tabs in their saved order** (`CMailboxViewCommon`): the restore
  keeps the tabs of an account starting in their place
  (`FindEntryProtocol`: the account by the tab's name), hands them over by
  name; each added once those before it are ready (as C1).  A tab not
  opened because its account's start ended without a logon is marked missed:
  restored by the account's next logon (a retry, or the user's).
- **Fixed from step 3:** a tab of a starting account was marked missed
  through its mailbox, found only when listed (INBOX): the others were lost
  until a later logon.  `MissTab` now finds the account by the tab's name
  (kept for a starting account the connector cannot take: inside its own
  synchronous openings).
- Clicks on a starting account's mailbox (3-pane preview, mailbox window, a
  recycled view) wait in the connector, without a busy dialog; the commands
  that need the account at once still wait in `StartProtocol`.
- Open at login unchanged (per account, at its install): wildcard entries
  need the account's list; across accounts, the order has been set by the
  connector's logons since C1.
- Timing: `mailbox opening deferred ... ready after its account's start`,
  `... its account not started, not opened`, `... the mailbox gone after
  its account's start`.
- Built clean; `gmake check` 20 suites passed.  `tmp/LIVE-TESTS.md`
  section AD updated (steps 2, 3, 11).

#### Implementation, step 5 (2026-12-26)

- **One list plan for the install and its preparation:** `LoadRemoteList`'s
  choice of commands per hierarchy (a root with `*`, with `%` then its
  children, without wildcard, `%` alone, any other name) moved into
  `CMboxProtocol::ListSteps`; `LoadRemoteList` runs its steps (the same
  commands, the children when the hierarchy has a delimiter by then, the
  deep list's name change kept).
- **`ListPlan()`** (main thread, in the start's `mBefore`, a copy for the
  thread): the delimiter's `LIST "" ""` while not known, `NAMESPACE` when
  asked (initial or automatic), then the list's steps (not deep, as
  `LoadList`'s default; skipped as `LoadRemoteList` skips: shown, loaded),
  each with the delimiter expected (its hierarchy's, or the account's); not
  the list after the namespace's dialog (its answer may change the
  hierarchies).
- **`PrepareList()`** (the start's thread, once its connection is logged on,
  the protocol's lock held): the IMAP client builds the texts with the code
  that sends them (`SendListText`, `SendSubsListText`, `SendNamespaceText`,
  split from `_FindAllMbox`, `_FindAllSubsMbox`, `_Namespace` as C8 split
  `SendSelectText`; their processing state stays with the commands), up to
  a child whose delimiter is not known, and sends them ahead
  (`INETPrepareCommands`): answers stored, answered from storage at the
  install, unchanged code.
- **Its outcome:** a refusal: what was stored before it kept, the rest sent
  at the install (its error shown as usual); the connection lost: closed at
  the install, a network failure (tried again later); out of step: closed
  at the install, and the start done there synchronously, its errors shown
  as usual.  What the install did not take is dropped after it
  (`DropPreparedAnswers`, a timing line).
- Timing: `account list prepared (background) ...: N answers stored`; the
  install's list commands `(answered from storage)`.
- Built clean; `gmake check` 20 suites passed.  `tmp/LIVE-TESTS.md`
  section AD, steps 1 and 6.

#### Tabs saved at quit (2026-12-26, found in the tests)

- **Problem:** the 3-pane saved at its close (quit) only the tabs shown
  (`GetSubstituteItems`).  Tabs still to come were lost for good: those of a
  restore running (since C1; longer with steps 3-4: a tab waits for its
  account's start and for the tabs before it) and those missed by an account
  not logged on (no network, a prompt cancelled, logged off while starting;
  kept in memory only, since C1c).
- **Fix:** `CMailboxView::GetSavedSubstituteItems` (used by
  `C3PaneMailbox::DoClose`): the tabs shown, then the restore's entries not
  added yet (not those skipped) and the saved tabs of accounts whose tabs
  are missed (`CMailAccountManager::HasMissedTabs`), each in its saved
  place: after the nearest one before it in the list saved last that is
  kept, or first; tabs the user opened stay where they are.  An account not
  set to log on at start keeps the original behaviour (its tabs not
  restored).  The offline and online switch keeps its own copy, unchanged.
- `tmp/LIVE-TESTS.md` section AD, steps 13-14.

#### Step 6: measured, and where section 9 stands (2026-12-26)

Start of 2026-12-26 22:30 (`tmp/timing-start.log`, four IMAP accounts, the
new "Lou IMAP" among them):

| Part | Main thread | Before (14:57 / 13:46) |
|---|---|---|
| Address books | 1.11 s | 1.65 s / 1.8 s |
| Mail | 0.54 s (window and managers; the four starts handed over in 0 ms) | 4.15 s / 8.7 s |
| Calendars | 4.53 s (lists 1.52 s and 1.92 s) | 5.17 s / 5.1 s |
| In all | about 6.2 s | about 12 s / 16 s |

- The mail logons ran on their threads meanwhile: Lou 0.29 s, GMail 0.47 s,
  Flytrace 1.06 s, Microsoft 4.96 s (its first AUTHENTICATE refused, a new
  token and connection after the pause: once 5 s of frozen window).  Their
  lists prepared there (1 to 3 answers, 41-175 ms); each install 0-4 ms,
  every list command answered from storage, no answer dropped.
- The installs waited for the calendars (the main thread not free) until
  59.95, then the four saved tabs came in order within 1.7 s (each `ready
  after its account's start`).  So the calendars' start now delays the
  mail too: the next work.
- Quit clean (1.4 s).

Section 9's tasks (9.4) for mail:

| Task | Status |
|---|---|
| B0 | done: timing lines per phase (steps 1, 3, 5) |
| B1 | done for mail: B1.1-B1.5, B1.7, B1.8; B1.6 (lists) by preparing them (step 5) instead of fetching them apart (B3) |
| B2 | not needed: the prompts come from threads through `CTaskSync`, one at a time (the OAuth2 sign-in turn), a stopped logon's not shown |
| B3 | replaced by step 5 (prepared answers, the install's code unchanged) |
| B4 | done as the "starting" state (`IsStarting`, waits and stops); no disabled commands: they wait |
| B5 | done: `CAccountStarter` (mail) |
| B6 | done: install, open at login, tabs in their saved order, a mail check per account |
| B7 | with the new toolkit (the Logon button shows a start) |
| B8 | tests: `account-starter-test`, `async-test` (free queue); CODING-NOTES and CHANGELOG not updated yet (no work of this branch is there yet): with the branch's merge |
| B9 | the splash: apart, not done |
| R17 | done: the multi-user default account first, on the main thread |

Left: the calendars and address books (their own analysis, next), then B9.

### 9.8 Calendars and address books (2026-12-26)

#### Where their start's time goes (timing log, 2026-12-26 22:30)

| Part | Main thread | What |
|---|---|---|
| Address books: logons | 1.0 s | OPTIONS/PROPFIND discovery (Flytrace 0.38 s, GMail 0.63 s) |
| Address books: lists | 0.1 s | one PROPFIND each |
| Calendars: logons | 1.1 s | the same discovery (Flytrace 0.51 s, GMail 0.56 s) |
| Calendars: "list" | 3.4 s | a PROPFIND, then `SyncList`: each subscribed calendar activated, read from its cache and synchronised with its server (`REPORT` sync-collection each: Flytrace 9, GMail 6), merged, cached |
| The 3-pane's address book | 1.0 s | its contacts read (`REPORT` 0.76 s), parsed |

The mail installs waited 0.6 s for the calendars.

#### Findings

- `CAccountStarter` is generic, and the address book and calendar logons
  were split in 9.7 step 2 (their `LogonConnection`): reusable as is, with
  the free queue, held alerts, `ThreadStop`, the retries and the "starting"
  rules.
- **Calendar data on the main thread only:** the iCalendar library
  registers each calendar in an unlocked global map (`CICalendar::
  sICalendars`) and parses with a shared timezone calendar.  The sync code
  changes the calendar between its requests (merges, uploads of offline
  edits).  So a calendar's server sync must be split: its network part
  (what changed: sync-collection; the changed components' raw text:
  multiget) on a thread, its apply part (parse, merge, cache, broadcasts) on
  the main thread.
- **Existing race:** the calendar check thread (`CCalendarCheckThread` →
  `CheckAllSubscribedCalendars` → `SyncFromServer`) changes the displayed
  calendars, creates iCalendar objects and broadcasts from its thread.  The
  sync split fixes it (the check uses the network part, hands the apply part
  to the main thread).
- **Found with step 1:** a start's install changes the lists a check thread
  reads (mail: the accounts' hierarchies, which the mail check resolves its
  mailboxes through; calendars: the subscribed calendars list the calendar
  check walks).  Until 9.7 every start ran inside `SyncAccounts`, the checks
  paused.  The calendar check never read its halt flag.

#### Steps

1. Calendar and address book logons in the background (`CAccountStarter`),
   the "starting" rules for their protocols; the install (list, calendars'
   sync) on the main thread, its check paused; the same pause for the mail
   install.  About 2 s.
2. The calendar sync split (network / apply): at start, each calendar shown
   from its cache at once, its server sync in the background; the periodic
   check the same way (the race fixed); a calendar with offline edits still
   synchronised whole on the main thread.  About 3.4 s.
3. The lists (the calendar and address book PROPFINDs) fetched on the
   logon's thread, parsed at the install.  About 0.5 s.
4. The 3-pane's address book: its contacts read in the background (network
   on a thread, vCard parsing on the main thread), as C4's loader.  About
   1 s.
5. A CalDAV calendar without a cache matches the server at its checks
   (existing bug, found 2026-12-27).  Its re-read (`CheckCalendar`: the ctag
   changed, `ReadFullCalendar`) adds every event into the calendar already
   read; `CICalendarComponentDB::AddComponent` replaces an event only when
   its SEQUENCE is higher, and nothing removes an event gone from the server:
   an event edited elsewhere without a higher SEQUENCE (a title, a note), or
   deleted elsewhere, stays as it was until the next start.  Fix: the re-read
   compares the listing (each event's ETag) with the calendar's: events gone
   removed, events whose ETag differs replaced whatever their SEQUENCE, only
   the new and changed ones read (fewer requests too).  A WebDAV calendar
   (one file) is not concerned: its read replaces the whole calendar.
Decided 2026-12-28: a logon asked by hand (the managers' Logon) and the start
of an account just created stay on the main thread: the direct result of
the user's command, a short freeze shows it answers (seen: TEST Contacts,
about 600 ms of logon and list).

6. An address book with a cache (its account may work disconnected) opened
   in the background (planned 2026-12-27): its opening reads its cache, then
   synchronises with the server on the main thread (`OpenAdbk`,
   `SyncFromServer`).  As the calendars of step 2: shown from its cache at
   once, its sync prepared on a thread and applied when the main thread is
   free, an edit made meanwhile kept (`CAddressBook::Edited`).

#### Implementation, step 1 (2026-12-26)

- **`CBackgroundStart`** (`Mail/Control`): the generic part of 9.7's mail
  start (its logon on a thread, alerts held, the install when the main
  thread is free, stop and close, retries through `CLogonRetry::
  StartFailed`, timing lines `<kind> logon (background)`, `<kind>
  installed`, `<kind> start stopped`), with each manager's parts: before,
  prepare (mail: its list), guarded (the install inside a check's pause),
  install, start here (mail's list out of step), ended (mail: the
  connector), started, retry, done.  Mail's `StartInBackground` rewritten on
  it, unchanged in behaviour.
- **Calendars** (`CCalendarStoreManager::StartInBackground`): CalDAV and
  WebDAV accounts, connected and online; local calendars and web calendar
  subscriptions (their redirects may rewrite their account) as before.
  Install: `ListStartedProtocol` (`LoadList`, `SyncList`) with the calendar
  check paused.  `StartProtocol` waits for a start; `RemoveProtocol`, the
  protocol's `Logoff` (before its lock) and destructor stop it; going offline
  and online stop them all.  Timing: `calendar logon (background)`,
  `calendar installed`, `calendar start waited`, `calendars ready`.
- **Address books** (`CAddressBookManager::StartInBackground`): CardDAV
  accounts; local, OS, IMSP and ACAP ones as before.  Install:
  `ListStartedProtocol` (`LoadList`, its `SyncList` opening the address
  book to open at start: the 3-pane's contacts load at that install).  The
  same rules; timing `address book ...`, `address books ready`.
- **The checks paused during an install** (`StPauseCheck`, mail and
  calendars): paused, halted, waited for until their run lock is free (not
  held: a check thread waiting for it would give up after 30 s and check no
  more), as `StPauseAccountThreads`; the calendar check now honours its halt
  flag (tested before each calendar, cleared when a check begins, under its
  run lock before the pause is tested).
- Built clean; `gmake check` 20 suites passed.  `tmp/LIVE-TESTS.md` section
  AE.

#### Measured after step 1 (2026-12-26 23:16)

The main thread before the window: address books 0 ms, mail 36 ms,
calendars 23 ms (6.2 s before).  Then, at the installs: the address books
1.7 s (Flytrace's list 0.53 s, the 3-pane's contacts read 0.67 s, GMail's
address book 0.44 s), the calendars 1.49 s and 1.97 s (their syncs).  Mail
ready at 2.1 s (5.6 s before), address books 2.1 s, calendars 6.2 s.  The
calendar logons only began at 2.1 s: a logon kept its place (four at once,
one per server) until its install, when the main thread was free; the mail
and address book logons, done, held them while the address books were
installed.

#### Design, step 2 (2026-12-26)

**2a. A place given back when a logon ends.**  When a start's thread ends,
its bookkeeping (its place among the four, its server's logon) is done at
once on the main thread (the plain queue), and the next logons begin
there (their part before: light main-thread work, no window, no alert);
its install still waits for the main thread to be free.

**2b. The calendar sync split: prepared answers, the sync code unchanged.**
As 9.7's step 5 for mail lists: the network part sent ahead on a thread,
its answers kept; the unchanged `SyncFromServer` then runs on the main
thread, the CalDAV client answering it from them.  The iCalendar objects
stay on the main thread; the answers' XML is parsed on the thread (no
global state in XMLLib).

1. **Snapshot** (main thread), per subscribed calendar: its sync token and
   ctag, each event's URL and ETag, whether it has recorded edits, its edit
   count.
2. **Network part** (a thread per account, a cloned connection: its own
   HTTP connection, `CloneConnection`; its calendars one after the other):
   fast sync (the sync-collection `REPORT`: changed, removed, new token;
   then the multiget of exactly what the sync will ask: new events, or
   those whose ETag differs from the snapshot, kept raw: URL, ETag,
   iCalendar text; then the ctag); slow sync (ctag, the events' ETags, the
   same multiget); web calendars (the whole `.ics`, raw).
3. **Apply** (main thread, when free): `SyncFromServer` unchanged, the
   client answering from the stored answers (each used once; a request not
   prepared goes to the server as today: a wrong guess costs time, not
   correctness); what is left dropped after.
4. **Checked before applying,** else dropped and synchronised again in the
   background: the calendar still subscribed with the same calendar
   object, its edit count unchanged since the snapshot, still no recorded
   edits, the account still logged on.
5. **Edit count:** per calendar node, raised by every local change through
   the protocol (add, change, remove, full write): an edit made while a sync
   runs is never overwritten by stale data.
6. **The cache write** skipped when the sync changed nothing (the same
   token, no change); today every sync rewrites the calendar's `.ics`.
   Measured first.
7. **Start:** a calendar shown from its cache at once, its server sync in
   the background; without a cache (the first time): empty, then a full sync
   in the background; one with recorded offline edits synchronised whole on
   the main thread, as today (its uploads need it).
8. **The periodic check:** driven from the main thread as background syncs
   of the same kind; the check thread no longer touches the calendars (the
   race fixed); `CCalendarCheckThread` retired (H7).
9. **Stop:** logoff, removal, offline, the preferences, quit, an
   unsubscription: the account's syncs stopped and waited for (as the
   connector).
10. **Tests and timing:** the sync job tested with fake clients; timing
    lines for the cache read, the background sync, the apply (answers used
    or fetched live) and the cache write (written or skipped).

Expected: the calendar installs (1.5 s and 2.0 s) down to their cache reads
(to measure) and a few ms of apply; 3.4 s of network in the background;
calendars shown at once from their cache.  About 3-4 days with tests; 2a
first.

#### Implementation, step 2 (2026-12-26)

- **2a** (`CAccountStarter`): a connect's end handled at once on the main
  thread (the plain queue): its place given back, the next connects begun;
  its install posted for when the main thread is free.  Tested
  (`account-starter-test`: the next connect begins before the install).
- **`CBackgroundQueue`** (`Mail/Control`, generic): jobs per owner (an
  account), one at a time in order on a thread, a few owners at once; a job
  asked again while it runs: again after; its part before (main thread, its
  snapshot), its work (thread), its apply (when the main thread is free); the
  next job of its owner begun when the work ends; stop (waited for, nothing
  applied after), suspension.  Tested (`background-queue-test`, fake jobs).
- **Stored answers** (`CCalendarPrepared`, `Calendar_Store/Clients`): the
  snapshot (`SCalendarSyncData`: kind, name, remote address, sync support,
  token, ctag or ETag, each event's ETag) and the answers (sync support, fast
  sync per token, ctag, the events' ETags, the events read raw under both
  their names, a web calendar's GET and OPTIONS), each taken once, counted
  (used, sent live).
- **The CalDAV client**: the sync's requests by URL, shared by the sync and
  its preparation (`TestSyncCollection`, `SyncReport`, `ComponentInfo`,
  `Multiget`; `GetCalendarComponents` by name); its sync calls answered
  from what was stored (`_TestFastSync`, `_FastSync`, `_CalendarChanged`,
  `_UpdateSyncToken`, `_GetComponentInfo`, `_ReadComponents` (those not
  stored read live), `_ReadComponent`); `PrepareSync` on a thread: the
  support (once), the report (the full one after a refused token) or the
  ctag and the ETags, the events the sync will read (new, or their ETag
  changed), in batches of 50, kept raw (`CCalDAVReportParser` keeps them raw,
  one function parses an event for both).  The WebDAV client: a web
  calendar's read split (`FullRead`, `ApplyFullRead`), prepared the same way.
  A sync connection (`SetSyncConnection`) never writes its owner protocol
  (type, ACL, scheduling: the account's own connection sets them).
- **The protocol** (`CCalendarProtocol`): `CanSyncInBackground` (CalDAV with
  its cache, or a web calendar subscription; logged on, online, no edit
  recorded), `SyncData`, `NewSyncConnection` (a clone; a web calendar's with
  its own private account), `ApplyPrepared` (the unchanged `SyncFromServer`,
  or `SubscribeFullCalendar` for a web calendar, its client answering from
  the stored answers); `OpenCalendar` reads the cache, then hands the sync to
  the background (or does it here: edits recorded offline); every local
  change raises the node's edit count (`CCalendarStoreNode::Edited`); the
  fast sync no longer rewrites the cache when nothing changed (timing
  `calendar cache written`).
- **`CCalendarSyncer`** (`Calendar_Store`): a sync per calendar on the queue
  (owner: its account); its connection per account, opened and logged on on
  its thread at its first use, replaced after a stop or a network failure;
  the apply checks the calendar is the same, active, unedited (else synchronised
  again), the account logged on; no network: nothing applied.  Timing
  `calendar sync (background)`, `calendar sync applied` (answers used,
  requests sent, events left), `calendar sync not applied`, `calendar cache
  read`.
- **The check thread retired** (`CCalendarCheckThread` deleted): the
  periodic check (`SpendTime`, `ForceCalendarCheck`) dispatches the syncs on
  the main thread (`CheckAllSubscribedCalendars`; the calendars that cannot
  sync in the background checked here); its pauses became the syncs'
  suspension (`SyncAccounts`, `StPauseAccountThreads`) or stop (offline,
  online, sleep, logoff, removal, quit); the calendar install's check pause
  (step 1) is gone (no thread touches the calendars).
- **Without a cache** (found in the first test's log, 2026-12-27 00:13:
  nothing went to the background; the installs still read every calendar
  on the main thread, 1.35 s and 1.6 s, and the periodic check, moved off
  the retired thread, would have read them there too).  A CalDAV account
  keeps a cache only when it may work disconnected (`CanDisconnect`): most
  do not.  A third kind, `eRead`: on its thread the ctag, then, when it
  differs from the calendar's, the events listed and all read raw
  (`PrepareRead`; `PrepareSync` split into `PrepareChanges`, `PrepareRead`,
  `PrepareEvents`); on the main thread the unchanged `CheckCalendar` (its
  ctag, `ReadFullCalendar`: `_ReadFullCalendar` answered from the listing
  and the events, `_UpdateSyncToken` from the ctag).  `ApplyPrepared` is
  `CheckCalendar` for every kind.  At its opening, such a calendar shows
  empty until its read is applied.
- **The views redrawn after every applied change** (second test, 00:47: all
  three calendars read and applied, nothing shown): the 3-pane calendar
  views listen to no calendar (the protocol's `eBroadcast_Changed` reaches
  only the calendar list); only `CMailControl::CalendarsChanged`
  (`CCalendarView::ResetAll`) redraws them, which the syncer called for the
  checks only.  Now for an opening's sync too.
- **WebDAV calendars** (one iCalendar file per calendar; decided
  2026-12-27): a fourth kind, `eWhole`.  On its thread its ETag (the
  PROPFIND of `_CalendarChanged`), then, when it differs, at its opening, or
  with none, the file (`FullRead`: GET, OPTIONS); on the main thread the
  unchanged code, `_CalendarChanged` and `_ReadFullCalendar` answered from
  them.  With its cache, `SyncFullFromServer` locks the calendar on the
  server only when local changes are to be written (`cal.NeedsSync()`,
  known before any request): without them it only reads, the file with its
  ETag, and LOCK and UNLOCK protected nothing (two round trips saved, on the
  synchronous path too).  A calendar with local changes to write is
  synchronised on the main thread as before, with its lock
  (`CanSyncInBackground`).
- **The apply does what its caller does** (`CCalendarProtocol::
  SyncWithServer`, used by `ApplyPrepared` and by the syncer's fallback): at
  an opening, `OpenCalendar`'s server part (`SyncFromServer` with a cache,
  `ReadFullCalendar` without); at a check, `CheckCalendar`.  A WebDAV
  server may give no ETag, and its change test finds two empty ETags equal:
  `CheckCalendar` at an opening would never read such a calendar.  The
  snapshot carries it (`SCalendarSyncData::mOpening`): at an opening the
  thread reads whatever the tag.
- **The EDST check** (old US daylight saving rules: an alert, the calendar
  upgraded and written) runs once the opened calendar is read: at once when
  read here, after its opening's sync otherwise (applied, lost, or not
  possible) (`CCalendarStoreManager::CheckEDST`, from `ActivateNode` and
  `CCalendarSyncer`).
- **Fixed from 2b:** the offline playback opens each changed calendar on a
  temporary protocol to synchronise it; `OpenCalendar` handed that sync to
  the background, where the temporary calendar is never found (the playback
  silently skipped).  `OpenCalendar(node, cal, in_background)`: only
  `ActivateNode` asks for the background.
- **Fixed from step 1:** the calendar properties dialog waits for a starting
  account (its server panel reads what the logon writes), as mail's does.
- Built clean; `gmake check` 21 suites passed.  `tmp/LIVE-TESTS.md` section
  AE, steps 8-12 (an edit during a sync, about 0.2 s, cannot be timed by
  hand: its guard, the edit count, reviewed only).

#### Implementation, step 3 (2026-12-27)

- Measured before (2026-12-27 20:21): the list PROPFIND of each account's
  install on the main thread, Flytrace Calendar 55 ms, GMail CalDAV 124 ms,
  Flytrace Contacts 39 ms, GMail CardDAV 67 ms.  (Flytrace Contacts' list
  also takes 500 ms opening its address book marked open at start, then its
  REPORT, 904 ms: step 4.)
- As mail's step 5: before each connect (main thread) the manager notes
  whether the install will ask the server (`ListsFromServer`: `LoadList`'s
  own condition; with a cache not yet read, its list comes from it: nothing
  prepared); on the logon's thread, the account's own connection (not yet
  installed) sends that PROPFIND (`PrepareList`), its 207 answer kept with
  its URL; the install's `_ListCalendars` / `_ListAddressBooks` of the
  account takes it once, for the same URL (timing `HTTP PROPFIND ...
  (answered from storage)`), parsed and listed as before
  (`ListCalendars(root, answer)`, `ListAddressBooks(root, answer)`).
  Another answer, or a failure: nothing kept (the install sends it and shows
  its error); no network: the start tried again later.  Dropped when the
  start is over (`mEnded`: installed or stopped): a later list asks the
  server.
- The two client families (`CWebDAVCalendarClient`, for CalDAV too;
  `CWebDAVVCardClient`, for CardDAV too); empty defaults in
  `CCalendarClient` and `CAdbkClient`; the protocols' `ListsFromServer`,
  `PrepareList`, `DropPreparedList`.  Timing `calendar list prepared
  (background)`, `address book list prepared (background)`.
- Built clean; `gmake check` 21 suites passed (no unit test: the clients
  need a server).  `tmp/LIVE-TESTS.md` section AE, steps 13-14.

#### Implementation, step 4 (2026-12-27)

- Measured before (2026-12-27 20:56): each address book to open at start
  previewed in the 3-pane, read on the main thread (`CAddressBookPreviewTask`
  -> `CAddressBookView::SetAddressBook` -> `CAddressBook::Open` ->
  `_ReadFullAddressBook`: PROPFIND, then one multiget REPORT for all its
  contacts): GMail CardDAV 212 + 503 ms, Flytrace Contacts 162 + 1163 ms;
  the first read thrown away (the 3-pane shows one: the second preview closes
  the first); which one shown depended on the install order (step 1).  The
  same freeze at each click on an address book, and at an address book
  window's opening.  The vCard library has an unlocked static registry
  (`CVCardAddressBook::sVCardAddressBooks`): parsing stays on the main
  thread.  An open address book answers lookups and searches from what it
  holds only: it must not be marked open before its contents arrive.
- **`CAdbkReader`** (`Mail/AddressBook`, on `CBackgroundQueue`): a view asks
  for an address book (`Read(adbk, requester, open)`); its account's own
  connection (a clone, `SetReadConnection`: it never writes the protocol's
  type or ACL flag) sends its opening's requests on a thread
  (`CCardDAVVCardClient::PrepareRead`: the PROPFIND, then the multiget for
  the same hrefs in the same order, kept raw, `CAdbkPrepared`); then, when
  the main thread is free, the requester's `open` runs with the protocol's
  client answering from them (`_ReadFullAddressBook`,
  `ReadAddressBookComponents`; `ListComponents`, `MultigetReport` shared by
  both).  Not used when the address book was changed meanwhile
  (`CAddressBook::Edited`, raised by every write, rename, delete), opened
  elsewhere, or its account logged off: read there, as before; no network:
  the same (its error shown).  Once per request (tickets): a newer request of
  the same view replaces it, `Cancel` (the view's destructor) drops it;
  stopped (logoff, removal, offline, online, sleep, quit): the view told,
  nothing to show.  Suspended with the preferences (`SyncAccounts`,
  `StPauseAccountThreads`).
- **The view** (`CAddressBookView::SetAddressBook`, common code: the 3-pane
  preview and the address book window): an address book not yet open,
  readable in the background (`CAdbkProtocol::CanReadInBackground`: CardDAV,
  no cache, logged on, online): the view emptied, its saved state (place,
  columns) applied at once (`GetStateURL`), the address book left closed
  (its lookups and searches go to the server, as for any closed one), read;
  then shown (`ShowAddressBook`, the former body).
- **At start** (`CActionManager::OpenAddressBook`, `SyncList`'s address books
  to open at start): the 3-pane shows the last account's in the accounts'
  order, as when they started one after the other; one the user chose
  meanwhile is kept.
- The 500 ms of the first address book install (measured 21:22-21:25,
  exactly 500 ms each time, in `address book list synced`): `SyncList`'s
  `CActionManager::OpenAddressBook` raised the 3-pane after its preview;
  `JXWindow::Raise` -> `Place` -> `UndockedPlace` measures the window
  manager's frame at the first placement of a mapped window (`XSync`, then
  `JWait(0.5)`).  The raise removed: the 3-pane is the main window, already
  shown at start (it also pulled Mulberry in front of another application);
  `Open3PaneAddressBook` never raised.  The one-time measurement moves to
  the first placement the user makes (a window opened).
- A replaced request's read (the first preview at start) still runs to its
  end on its account's thread, its answers discarded: no main thread time.
- There is no WebDAV (single file) address book account: CardDAV only.  An
  address book with a cache: as before (step 6).
- Timing: `address book read (background)`, `address book read applied`
  (answers used, requests sent), `address book read not used`; and, to find
  the 500 ms of the first address book install, `address book list
  cleared`, `read`, `synced`, `shown` (`CAdbkProtocol::LoadList`).
- Built clean; `gmake check` 21 suites passed (no unit test: the clients
  need a server).  `tmp/LIVE-TESTS.md` section AE, steps 15-19.

#### Implementation, step 5 (2026-12-28)

- **`CCalendarProtocol::RefreshComponents`**, used by `CheckCalendar` for a
  calendar without a cache when its ctag changed (instead of
  `ReadFullCalendar`): the listing with ETags (`_GetComponentInfo`); each
  event, to-do, journal and free/busy of the calendar compared with it by
  canonical name (`CanonicalEventName`: decoded, then encoded the standard
  way, as a listing names it; a calendar keeps the server's spelling, "@" or
  "%40"): gone from the server, removed (`RemoveComponentByKey`: the local
  object only, never the server's); its ETag different, removed and read
  again; new ones read (batches of 50); a resource's overrides of a recurring
  event removed each, the resource read once; the timezones never compared
  nor removed (shared definitions, named by no resource); then the ctag.  A
  failure midway leaves the ctag as it was: the next check repairs the
  calendar.  The opening still reads the whole calendar.
- **The background preparation of a check** (`eRead`, `PrepareRead`): the
  snapshot carries the events' canonical names and ETags; the thread reads
  only the new and changed ones (before: all of them).
- **`CCalendarViewResetTask` a `CTaskAsync`** (was `CTaskAlwaysQueued`): on
  the main thread the views are reset at once, in the same run as the change
  that preceded it.  The views and the event preview hold raw pointers to
  the events (`CICalendarComponentExpanded::mOwner`); the event buttons draw
  from copied text, but a click, or the preview's Edit, follows the pointer;
  a click handled between a removal and a queued reset reached a deleted
  event (a window open already for web calendars, `ApplyFullRead`'s
  `Clear`, and the slow sync's removals).  The rebuilt tables clear the
  preview (`InitEvents` -> `ClearSelectedEvents`).  Its callers are all on
  the main thread now (the calendar check thread is gone).
- Not changed (old, noted for step 6 or a small step of their own): the slow
  sync (calendars with a cache) compares the calendar's raw names with the
  listing's canonical ones, and its step 3.4 may remove timezones.
- Built clean; `gmake check` 21 suites passed.  `tmp/LIVE-TESTS.md` section
  AE, steps 20-31.
- Tested 2026-12-28 (steps 20-28, Google; SOGo not repeated: the same
  code).  Log: an unchanged check, `1 answers kept` (the ctag); an event
  added or changed, `3 answers kept`, `changed, 4 answers used` (the ctag
  twice: `_CalendarChanged`, `_UpdateSyncToken`); deleted, `2 answers kept`,
  `3 answers used`; always `0 requests sent, 0 events left`; no re-read of
  Google's event names.
- Seen (old, not changed): the web calendar `basic.ics` is read whole and
  `changed` at every check (its GET answers 200, never 304: no ETag from the
  server, or an `If-None-Match` ignored): a GET and an OPTIONS on a thread,
  about 30 ms on the main thread (parsed again, its cache written, the views
  reset).  Possible later: compare the content (a hash of the text) and keep
  the calendar when it is the same.

#### Later work (noted 2026-12-28)

Small items found during 9.8, left for later (none blocks the merge):

- **Step 6**: an address book with a cache opened in the background (see
  the steps above).
- **The slow sync of a calendar with a cache**
  (`SyncComponentsFromServerSlow`): it compares the calendar's raw event
  names with the listing's canonical ones (a server spelling a name
  differently, "@" or "%40", has those events removed and read again at
  each check), and its step 3.4 may remove timezones (named by no server
  resource: one still used by other events missing until the next start).
  Fix as step 5 did: `CanonicalEventName` on both sides, the timezones left
  out of the comparison.
- **A web calendar whose server gives no "not modified"** (`basic.ics`: its
  GET answers 200 at each check): read whole, parsed again, its cache written
  and the views reset at every check (about 30 ms on the main thread).  Fix:
  compare the text read with the last one (a hash kept with the calendar),
  the calendar kept as it is when the same.

## 10. Message lists loaded in the background

*Added 2026-12-13, on branch `async-harmonization`. Not started.*

### 10.1 Problem (measured)

The main window froze with large IMAP mailboxes (developer's test,
2026-12-13). Its main thread was sampled during the freezes with
`tmp/freeze-sample.sh` (gdb, a stack every half second). Three causes:

1. **Fixed (CPU, not network):** switching a 3-pane tab to a mailbox whose
   column layout differs removed columns one by one, and the table's selection
   map (`LTableMultiSelector`, one bit per cell) was shifted once per row for
   each column: quadratic, 10 s and more for 8,000 messages. Rebuilt in one
   pass; the row numbering of `RemoveCols` and the end of the selection in
   `RemoveCols` and `RemoveRows` corrected too.
2. **Fixed (CPU):** while another thread used the connection, each visible row
   not yet fetched asked to be redrawn through the mailbox list's
   `RefreshRow`, which also updated the toolbar, whose Expunge check scans
   every message: rows × messages at every redraw. Only the row is redrawn now.
3. **This section (network on the main thread):** `CMailboxTable::DrawRow`
   fetches the envelopes of a row not yet fetched from the drawing code:
   `CMbox::GetCacheMessage` → `CMbox::CacheMessage` → `FetchItems(...,
   eSummary)`, an IMAP `FETCH` of a batch (the "cache increment", 20 by
   default for remote mailboxes) on the main thread. Each batch is a network
   round trip during a redraw; scrolling a large mailbox stalls once per batch,
   longer on a slow server or when Gmail throttles.

Related main-thread waits of the same kind, measured by C0 below: the
mailbox's opening (its connection's logon, `SELECT`, `LoadMessages`), sorting
by a field the server does not sort (`CMbox::CacheAllMessages`: every
envelope, with the "Sort Warning" question), threading, flag changes and
expunge.

**Measured with C0** (`MULBERRY_TIMING_LOG`, developer's session of
2026-12-14: start, the 8,066-message GMail INBOX, scrolling, sorts, mail
checks, quit). 161 of 165 timed items ran on the main thread. The longest:

| # | What | Main thread | Detail |
|---|---|---|---|
| 1 | Opening the GMail INBOX at start | 10.4 s | about 9 s logging on the mailbox's **own new connection** (two commands then unnamed, 4.9 s and 3.0 s; compression 1.0 s), then `SELECT` 0.3 s and searches 0.4 s; the Microsoft INBOX 1.7 s, the Flytrace one 0.7 s, the same way |
| 2 | Sort by date | 8.0 s | every envelope fetched at once: 7,807 (context "cache all") |
| 3 | Sort by thread | 7.0 s | one `FETCH` of 7 s (probably the References headers local threading needs) |
| 4 | Scrolling | 1.6 s in all | 25 fetches from drawing, 53 to 221 ms each: a stutter, not a freeze |
| 5 | The rest | under 0.4 s each | selecting, searching, mail checks, logging out |

**Second log, with C0b** (2026-12-14, same actions; 240 of 244 items on the
main thread):
- the GMail logon was fast this time: `AUTHENTICATE` 171 and 187 ms; the
  first log's 4.9 s and 3.0 s were the server's slow answers to
  `AUTHENTICATE` and `CAPABILITY` (the order of the commands matches). The
  openings took 0.7, 1.0 and 1.8 s (Microsoft: `AUTHENTICATE` 0.85–0.9 s, a
  token refresh 0.5 s). A mailbox's logon therefore waits from under a second
  to ten seconds, as the server answers;
- the sorts were again the longest: every envelope in one `FETCH`, 7.75 s,
  and threading's `FETCH`, 7.0 s;
- scrolling: 26 fetches from drawing, 31 to 108 ms;
- CalDAV and CardDAV: each request made its own TLS connection (42
  handshakes of about 50 ms at start, 2 s in all, on the main thread); the
  HTTP requests themselves are not timed yet.

So drawing (cause 3 above) is the smallest; the longest is the logon of the
connection a mailbox opens, and then the sorts that need every envelope or
header. C0b names the commands left unnamed and times the connection itself
(DNS, TCP, TLS, greeting) and the wait for an OAuth2 token, to see what the
4.9 s are.

### 10.2 Goal and scope

- A mailbox opens without waiting for its connection's logon: the list shows
  at once, marked as opening.
- Sorting or threading a large mailbox does not freeze the window: the
  envelopes or headers it needs are fetched in the background, with progress
  and Stop.
- The list never waits for the network while drawing: a row not yet fetched
  is drawn as a placeholder, its envelopes are fetched in the background, and
  the rows are redrawn when they arrive.
- Scrolling, selecting and the other windows stay responsive during a fetch.
- **Toolkit-independent:** the fetching, its queue and its results are in
  `Sources_Common`; the GUI layer only draws placeholders, asks for a range and
  redraws rows when told (decision 1, rule R6). No change in JX.
- **In scope, in this order** (by C0's measurement): the opening's logon, the
  fetches of sorting and threading, the envelope fetch of the list
  (`eSummary`); IMAP first.
- **Out of scope:** message bodies (the preview already waits in its own
  path), local and POP mailboxes (no network), search.

### 10.3 Design

**Why the fetch cannot simply move to a thread.** The IMAP client writes what
it parses straight into the selected mailbox: `IMAPParseFetch` sets each
message's envelope, flags, UID and size; `EXISTS`, `EXPUNGE` and `VANISHED`
responses that arrive with the fetch change the mailbox's counts and message
list. Run on an I/O thread, it would change `CMbox` while the main thread
draws and sorts it. So the fetch is split, as section 9 splits an account's
start:

| Phase | Thread | Content |
|---|---|---|
| 1. Request | main | the table asks for a range of sorted rows; the loader turns it into UIDs (not sequence numbers: an expunge may come before the fetch) and queues it; rows already requested are not asked again |
| 2. Fetch | I/O | `UID FETCH` of a batch into a **detached result**: per UID the envelope, flags, size, body structure; untagged `EXISTS`/`EXPUNGE`/`VANISHED` kept in the result, not applied |
| 3. Install | main | the result applied to the mailbox (messages still there, found by UID), the expunges and new counts applied as today's `CMailControl` updates do, the high-tide uncaching of `CacheMessage` done here, the list re-sorted if sorting needs it; one broadcast for the rows changed |

**Opening without waiting for the logon.** `CMbox::Open` (called from the
main thread: a window opened, the 3-pane, the "open at login" mailboxes)
connects and logs on the connection the mailbox will use, then `SELECT`s and
loads it. Until `SELECT` nothing of the mailbox changes: the connection's
DNS lookup, TCP and TLS, greeting, capabilities, OAuth2 token or password,
`AUTHENTICATE`/`LOGIN`, `COMPRESS`, `ID` and `ENABLE` only concern the new
client. So the opening is split:
- phase 1 on an I/O thread: the connection and its logon (pattern 6.3; the
  password dialog and the OAuth2 sign-in go through the main thread as
  section 9's B2 provides, until then the existing `CTaskSync` path);
- phase 2 on the main thread: `SELECT` and the first load, as today (0.3 to
  0.7 s measured; moved later, with the loader);
- meanwhile the mailbox is "opening": its window or 3-pane tab exists,
  shows "Opening…" and can be closed, which stops phase 1 (the connection is
  closed); commands on it are disabled, as section 9's starting accounts.

**The loader.** A new class `CMboxEnvelopeLoader`
(`Sources_Common/Mail/Mailbox/`), one per open mailbox, owned by its open
information (`CMbox::mOpenInfo`):
- a queue of UID batches, newest request first (the rows on screen now matter
  more than those scrolled past), coalesced, at most one fetch running;
- the fetch runs on the protocol's I/O context (pattern 6.3:
  `starts_on(io)`, `Blocking`, `continues_on(Main())`, `then(install)`),
  holding the protocol's lock as any command does;
- its stop source: closing the mailbox, or the protocol logging off, stops the
  queue; the batch in progress ends (it is short) and its result is dropped
  if the mailbox is gone (a weak reference, as `mSelf` in the sign-in dialog);
- its interface: `Request(first_row, last_row)`, `IsPending(row)`,
  `Cancel()`; it broadcasts `eBroadcast_MessagesCached` with the rows installed.

**The client side** (`CIMAPClient`): a "detached fetch" mode, set for the
duration of a loader's command, in which `IMAPParseFetch` and the untagged
mailbox responses write into the loader's result object instead of
`GetCurrentMbox()`. The parsing code is shared; only the target changes (an
interface `IFetchSink` with two implementations: the mailbox, as today, and
the detached result). Other protocols keep the synchronous path until they
need it.

**The table (GUI layer, thin):** `CMailboxTable::DrawRow` no longer calls
`GetCacheMessage`. A message without envelope is drawn as a placeholder
(greyed "Loading…" in the subject column, the number and flags if known), and
the visible range is requested from the loader once per redraw (not per row).
On `eBroadcast_MessagesCached` the rows in view are redrawn. The busy-connection
branch fixed in 10.1 disappears: a fetch waits in the loader's queue instead.

**Main-thread callers of the connection.** While the loader's fetch holds
the protocol's lock, a main-thread command on the same connection (opening a
message, a flag change) waits on the lock in `cdmutex::yield`, which pumps
without input: the freeze would move there. Two rules:
- batches stay short (the cache increment), so such a wait is one round trip
  at most;
- commands that need a fresh envelope (opening a message not yet fetched) ask
  the loader for that UID first and continue when it is installed (C7).

**Shared state** (audited in C2, with B1's list for section 9): the
mailbox's message list and sorted list, its counts and flags, the high and low
tides of the cache, `CMailControl`'s update broadcasts, the mail-check thread
(it uses the same connection between commands; the loader and the check take
the protocol's lock, the check skips a mailbox whose loader is running).

### 10.4 Tasks

Re-ordered on 2026-12-14 after C0's measurement (10.1); the earlier C1–C7
are C3–C9 below, in the new order.

| Task | Content | Done when |
|---|---|---|
| **C0** | Measure: a log line per envelope fetch (batch size, duration, thread, caller), per sort that fetches everything, per mailbox opening. **Done 2026-12-13, log taken 2026-12-14 (10.1):** the debug switch `MULBERRY_TIMING_LOG` ("1" or "stderr", or a file appended to) and `Sources_Common/Utilities/CTimingLog` (no GUI): a line per item with the time, the thread (main or other), the duration, the kind, what, details and the main thread's context. Timed: every server command (`CINETClient`, from `INETStartSend` to its answer processed in `INETFinishSend`; its status label and account, never its arguments; one ended by an error is written when the next starts), envelope fetches (`CMbox::CacheMessage`: mailbox, number fetched, number cached), sorts (`CMbox::ReSort`), mailbox openings (`CMbox::Open`); contexts "draw" (`CMailboxTable::DrawRow`) and "cache all" (`CMbox::CacheAllMessages`). Nothing is computed for the log when the switch is off | a log of scrolling and switching mailboxes shows where the time goes; kept to compare after C1, C5 and C6 |
| **C0b** | Complete the measurement: a command without status label named by its first word (`AUTHENTICATE`, `CAPABILITY`, `LOGIN`…; letters only, never what follows); the connection's steps timed (DNS lookup, connect with TLS from the start, greeting, a STARTTLS handshake); the wait for an OAuth2 token (with where it came from). **Done 2026-12-14, log taken the same day** (10.1: the server's slow `AUTHENTICATE` and `CAPABILITY`) | a log shows what the 9 s of the GMail opening are |
| **C0c** | HTTP timing and connection reuse for CalDAV, CardDAV and web calendars (added 2026-12-14: after C1, the startup log showed the calendar and contacts start holding the main thread about 7 s, 39 TLS handshakes: a connection per request). **Done 2026-12-14:** `CHTTPSession::SendRequest` times each request ("HTTP PROPFIND", account, status, new or reused connection) and each connection ("HTTP connect"); the connection stays open for the next request (HTTP/1.1 keep-alive) instead of being closed after each session (`CWebDAVCalendarClient`, `CWebDAVVCardClient`; closed at logoff). Not reused after `cKeepAliveIdle` (4 s) idle, nor after "Connection: close" or a response ending with the connection; a reused connection the server had closed is opened again and the request sent once more (GET, HEAD, OPTIONS, PROPFIND, REPORT, PUT, DELETE; nothing of the response read; not after the user's abort). The remote preferences client still closes after each session | the startup log shows "reused connection" for most DAV requests and far fewer TLS handshakes; calendars and contacts load as before |
| **C1** | Opening without waiting for the logon (10.3): phase 1 on an I/O thread, the mailbox "opening" (window or tab shown, commands disabled, Close stops it), phase 2 on the main thread. **Done 2026-12-14, simplified (agreed):** `Sources_Common/Mail/Mailbox/CMboxConnector` (no GUI). A new connection is logged on on a thread of its own, then put back in the account's cache, free and logged on; the usual opening then runs on the main thread and takes it at once. No "opening" state: the window or 3-pane tab appears when the connection is ready, the status line shows the logon meanwhile, a second request for the same mailbox replaces the first. Only when the account's own connection is logged on and has no free connection. Logons to one server (the Server field's host, without case) go `CMboxConnector::cMaxLogonsPerServer` at a time, now 1: no burst of AUTHENTICATEs; **to become a preference in the new GUI toolkit's preferences dialog**. Errors are not shown from the thread: a failed logon is followed by the usual opening, which tries again and shows the error (not when the user cancelled a sign-in, `CINETClient::LogonWasCancelled`). The account logging off stops its logons; its deletion joins their threads. Hooked into `CMailboxInfoWindow::OpenWindow` and `CServerTable::DoPreview` (shared code); a 3-pane preview not using tabs is not shown if another mailbox was previewed meanwhile. **Completed the same day for the 3-pane tabs restored at startup** (`CMailboxView::SetSubstituteItems`, missed at first; the log at startup showed no change): their logons run together, each connection is kept for its own mailbox (`CMboxConnector::Hold`, taken by `CMbox::Open` through `TakePrepared`) and the tabs are added in their saved order. The gain at startup is small (about 1.7 s in that log): most of the startup's main-thread time is the accounts' own logons (Gmail's AUTHENTICATE 6.9 s; section 9) and the date sort fetching every envelope (5.6 s; C5). Search, synchronisation and the SMTP queue open as before | opening the GMail INBOX leaves the window usable at once; C0's log shows the logon on another thread ("mailbox logon (background)", thread "other") |
| **C1b** | Found in a live test 2026-12-14: while a new 3-pane tab's list loaded for the first time (the date sort fetching every envelope, seconds), the title above the list already showed the new mailbox but the tab bar still the previous one: `CMailboxInfoView::Substitute` added the tab only after `SetMbox`. **Done 2026-12-14:** the new tab is added and selected before `SetMbox` (removed again, without switching, if the opening fails) | the tab and the title change together; the wait itself goes with C5 |
| **C1c** | Found in a live test 2026-12-14: an account set to log on at start failed with "The connection to the server has been terminated..." (the network not up yet after the boot) and stayed logged off, as did another one. **Done 2026-12-14:** `Sources_Common/Mail/Control/CLogonRetry` (no GUI). A start (mail, calendar, contacts, web calendars) failing for a network reason (TCP failure or timeout, no route, refused, reset, name lookup "try again", an OAuth2 token request without network) shows no alert: the status line says it, the start is tried again after 30 s, 1, 2, then every 5 min, 30 min in all, from `CMailControl::SpendTime`; the last try shows the usual alert. A mail account's retry also does what follows a start (mailboxes opened at login, its 3-pane tabs saved at the last quit). Other failures are shown at once, as before. The retry's logon runs on the main thread, as the first one: section 9 moves it. Debug switch `MULBERRY_LOGON_RETRY_SCALE=n` divides the pauses (tests) | with the network off at start, no alert; the accounts log on by themselves when it comes back |
| **C2** | Audit of the state a fetch changes (10.3), with section 9's B1 (was C1). **Audit done 2026-12-17 (10.7):** races existing today (R1–R17, reachable through the mail-check thread, C1's logons or the preferences dialog), the C2 items, two existing bugs; R1–R3, R8, R11–R16 done, R4 and R10 in part (2026-12-17), the other fixes to do | every item fixed or shown safe |
| **C3** | `IFetchSink` in `CIMAPClient` (was C2): the mailbox sink (today's behaviour, unchanged) and a detached result; `UID FETCH` by UID; untagged responses kept in the result. **Analysis done 2026-12-18 (10.8):** UIDs are unknown before the fetch, and literals are read in the middle of parsing; a third design, capture on the I/O thread and replay through the unchanged parser on the main thread, recommended; the parse share measured the same day (0.5 s of 6.9 s, 0.05 s of 7.8 s). **Design C decided 2026-12-18; detailed design in 10.9; steps 1–4 done the same day** (capture and replay, the debug switch; the live check with the switch to do) | the IMAP tests and a fetch into a detached result from a recorded session give the same messages |
| **C4** | `CMboxEnvelopeLoader` (was C3): queue, coalescing, I/O context, scope and stop, install on the main thread, broadcast. **Detailed design 2026-12-18 (10.10)**, with closing and quitting during long fetches and sorts (loaders stopped and waited for before mailboxes, connections and accounts close; a running batch left to finish so `LOGOUT` stays clean, aborted after 10 s or on Cancel). **Steps 1–5 done 2026-12-18**, with a "Shutting down..." window during the quit; **live check with `MULBERRY_ENVELOPE_LOADER=1` done 2026-12-19** (timings equal or better than the synchronous fetch; the drafts' save on close fixed on the way); **the default since 2026-12-21** (`MULBERRY_ENVELOPE_LOADER=0` turns it off) | tests without network (a fake client): order, coalescing, a mailbox closed during a fetch, an expunge arriving with a fetch |
| **C5** | Sorting and threading in the background (was C6, first part): the fetches of `CacheAllMessages` and of local threading through the loader, with progress and Stop; the list sorted when they end. **Analysis and decisions 2026-12-19 (10.11); steps 1–6 done 2026-12-19 to 2026-12-21; live checks done 2026-12-21 (`tmp/LIVE-TESTS.md` Z); the default since 2026-12-21 with C4 (`MULBERRY_ENVELOPE_LOADER=0` turns it off); everyday use goes on** | sorting or threading the 8,066-message INBOX leaves the window usable |
| **C6** | `CMailboxTable::DrawRow` (was C4): placeholders, one request per redraw, redraw on the broadcast; the synchronous `GetCacheMessage` gone from drawing. **Analysis and decisions 2026-12-22 (10.12); steps 1–5 done 2026-12-22 (step 4 with step 2); live check done 2026-12-22 (`tmp/LIVE-TESTS.md` AB); everyday use goes on** | the checks of 10.5 |
| **C7** | Main-thread users of a message not yet fetched (open, reply, flag) go through the loader (was C5). **Set aside 2026-12-22** (rare since C6: a short busy wait only when acting on a row still "Loading..."): `NICETOHAVE.md`, N3; C8 first | no envelope fetch left on the main thread (C0's log) |
| **C8** | The mailbox's `SELECT` and first load through the loader too (was C6, second part). **Analysis and decisions 2026-12-22 (10.13): a prepared opening; steps 1–4 done 2026-12-22, steps 1–2 checked live the same day; the network failures (step 3) to check live (`tmp/LIVE-TESTS.md` AC)** | no fetch of the opening on the main thread |
| **C9** | Tests (R8); CODING-NOTES.md (was C7) | `gmake check` passes |

Order: C0b, then C1 (it needs neither C3 nor C4, and removes the longest
freeze), then C2–C4, C5, C6–C7, C8. C1's I/O thread and section 9's phase 1
are the same work for an account's main connection and for a mailbox's: the
first done sets the pattern for the other.

### 10.5 Checks

By hand, with C0's timings before and after, on a large IMAP mailbox (the
8,008-message Gmail INBOX) and a slow server:
- opening the large INBOX (at start and later): the window answers at once;
  closing it while it opens; a wrong password or an OAuth2 sign-in during the
  opening;
- scrolling fast through the list: no stall; placeholders, then the rows fill
  in;
- switching mailboxes during a fetch; closing the mailbox during a fetch;
  logging off during a fetch;
- another client expunging messages during a fetch: the right messages shown,
  none mixed up (the risk of sequence numbers, hence UIDs);
- a mail check running during scrolling;
- opening, replying to, flagging a message whose row is still a placeholder;
- sorting by date, subject, from, and threading (C5), with Stop.

### 10.6 Risks

- **Changing `CIMAPClient`'s parsing target** touches the most used code of
  the protocol: the mailbox sink must stay byte for byte today's behaviour;
  C3 compares both on recorded sessions.
- **A main-thread command waiting on the loader's lock** brings a short wait
  back (10.3); batches stay small, and C0's log shows any long one.
- **Sorting and the placeholders:** with a local sort, rows not yet fetched
  have no sort key; until C5 they stay at the place today's code gives them
  (the server's order), as now.
- **Effort:** C1 about one to two weeks (with what section 9 needs anyway);
  C3 and C4 the bulk (about 2–3 weeks together); C5 one to two weeks; C6–C7
  about a week; C8 about a week.

### 10.7 Audit of shared state (C2 with B1, 2026-12-17)

Read-only audit of what an account's start (phases 1–2 of 9.3) and an
envelope fetch (phase 2 of 10.3) read or write, with what else touches it at
the same time. The main claims were checked in the code: the paths marked
"checked" below; the others come from reading the code and are to be
confirmed when fixed. Sizes: S (hours), M (a day or two), L (a week or
more). No code was changed by the audit.

**Main finding.** Two background threads already run code that the plan
assumed main-thread only:
- **The mail-check thread** calls `CMbox::Check` (`CMailAccountManager::RunMailCheck`,
  checked). For an open mailbox it sends a `NOOP` on that mailbox's connection
  (`CIMAPClient::_CheckMbox`), and the untagged answers (`EXISTS`, `EXPUNGE`,
  `FETCH` flags) are applied from that thread by `_PostProcess`: message list
  changes, renumbering, sorting, filters, `LoadMessages` (which can fetch),
  and direct calls to views (`MboxAbouttoUpdate` → `PreserveSelection`,
  `MessageRemoved` → `ClearMessage`), all checked. The main thread draws
  and sorts the same lists without the protocol's lock.
- **C1's connector** (`CMboxConnector`) logs on a clone of the protocol on an
  I/O thread: `Open()` and `Logon()`, with alerts off. It shares the
  account, the authenticator and the static caches with the main thread.

So part of the list below are races that exist today, before B and C: they
are fixed first, as small changes (the R items).

#### R. Races today (fix first)

| # | State | Race | Fix | Size |
|---|---|---|---|---|
| R1 | `CPreferences::sPrefs` and the accounts it owns | `CPreferencesDialog::UpdatePrefs` → `SetAsDefault` deletes the old preferences and their accounts (checked) before `SyncAccounts`; the mail-check thread is not paused, C1's logons not stopped, and both read `GetAccount()` and `sPrefs`: use after free | pause the mail check and stop C1's logons (and later the starts) before `UpdatePrefs`, resume after `SyncAccounts`. **Done 2026-12-17:** `CMailAccountManager::StPauseAccountThreads`, around `UpdatePrefs` up to the accounts synchronised (`CMulberryApp::DoPreferences`, Linux): the mail and calendar checks paused, halted and waited for (their run locks held), C1's logons suspended (`CMboxConnector::StSuspend`: the running ones aborted and joined, queued again with their openings, started when it ends); the halt flags atomic. The account starts of section 9 join it with B5 | M |
| R2 | `CINETProtocol::mFlags` (`SBitFlags`, plain read-modify-write) and `mMPState` | written by the I/O thread during a logon and by `Abort` from a stop callback: `Abort`'s `SetNoRecovery` can be lost, recovery then runs after a stop | atomic storage (`fetch_or`/`fetch_and`), atomic state. **Done 2026-12-17:** `SAtomicBitFlags` (`SBitFlags.h`, same interface) for `CINETProtocol::mFlags`, `std::atomic<EINETState>` for `mMPState` (every protocol class) | S |
| R3 | `CINETProtocol::sUserPswdCache` (an `std::map`) | written by `Logon` on C1's thread, read by `CMailControl::DoUserIDPassword` (no lock, checked) | a mutex. **Done 2026-12-17:** `sUserPswdCacheLock` in `GetCachedPswd`, `SetCachedPswd`, `ClearUserPswdCache` | S |
| R4 | `CLogonRetry::sAttempt` ("main thread only") | `QuietNetworkFailure`/`QuietNetworkError` are called on C1's thread (checked) and write into the main thread's stack object | off the main thread return false; each start carries its own network-failure flag. **First part done 2026-12-17:** both return false off the main thread (a logon there has its alerts off anyway); the per-start flag comes with B5 | S |
| R5 | message lists of an open mailbox (`mMessages`, `mSortedMessages`), counts, search results | changed by the mail-check thread's `NOOP` (`EXPUNGE`, `EXISTS`) while the main thread draws (`CMailboxTable::DrawRow`) | **postponed (decided 2026-12-17):** fixed by the refactoring with one I/O thread per account (section 9's I/O contexts with C3–C4's detached results: the check's answers applied on the main thread). Risk accepted until then: the mailboxes are checked from several clients but never changed from more than one at a time. Effects if it happens: a flag change or delete sent with sequence numbers made stale by an expunge (the neighbouring message hit), a crash while drawing or sorting, selection and display mix-ups, filters run on the check thread. A stopgap was considered and dropped: skip open mailboxes in IDLE, `NOOP` on the main thread for the others | — |
| R6 | `_PostProcess` on the mail-check thread: `MboxAbouttoUpdate`, `MboxNewMessages` (filters), `MboxReset` (renumber, sort, views), `MessageRemoved` (closes windows) | GUI and list code from a non-main thread | with R5 (postponed) | — |
| R7 | `CMessageComparator::sOrder`, `sNumDiff` (statics) | two sorts at once (check thread and main) | with R5 (postponed); members instead of statics then | S |
| R8 | `CMbox::CacheAllMessages` writes the cache tides into the global preferences (`mRLoCache`/`mRHiCache`) for its duration | another mailbox's `CacheMessage` (check thread) reads the inflated values | tides as parameters, preferences never written. **Done 2026-12-17:** `CMboxOpen::mCacheAll`, set by `CacheAllMessages`: while set, that mailbox's `GetLOCache`/`GetHICache` give its size; `SetLOCache`/`SetHICache` removed | S |
| R9 | connection recovery (`MboxServerReconnect` → `CMbox::Recover`, `CleanUpServerDisconnect` calling windows) | runs on the thread whose command failed: the mail-check thread today | with R5 (postponed); for B and C: `SetNoRecovery` during background work, recovery on main from the error | S |
| R10 | `CConnectionManager::mConnected` | written on main, read by C1's logon (`IsOpenAllowed`) | `std::atomic<bool>`; a disconnect stops starts and logons. **First part done 2026-12-17:** `std::atomic<bool>`; stopping on a disconnect comes with B5 | S |
| R11 | `CLog` streams, `sExceptionLog`, `mSessionID++`, `ctime` | written from several threads, no lock (only with logging on) | one mutex for every write; `localtime_r`. **Done 2026-12-17:** every log file writes through a buffer taking one recursive lock for all logs (covers direct `GetLog()` writes and the stream filters kept by the WebDAV clients and SMTP), `CLog`'s entries hold it for a whole entry, the session counter is bumped under it; a stopped log file is closed but kept (never freed under a writer); `ctime_r` (`ctime_s` on Windows). **Fixed the same day:** the lock and the list of log files were function-local statics, destroyed at exit before `CPluginManager::sPluginManager`, whose `~CSSLPlugin` logs a catch: locking the destroyed mutex threw out of a destructor (abort at quit). Both, and R3's password-cache lock, are now created with `new` and never destroyed. Rule for such shared objects: never a static with a destructor when it may be used during exit | S–M |
| R12 | `CTCPSocket::sLocalName` | cleared without `sLockLocalName` in `TCPClose` and `AutoDial`; `TCPGetLocalHostName` returns a reference read outside the lock (SMTP thread, main) | lock both places; return by value. **Done 2026-12-17:** cleared under `sLockLocalName` in `AutoDial` and `TCPClose` (in `TCPClose` after `sLock` is released: `TCPGetLocalHostName` takes them in the other order); `TCPGetLocalHostName` and `TCPGetSocketName` return copies; `sDrvrCtr` atomic | S |
| R13 | `gethostbyname`, `gethostbyaddr`, `inet_ntoa` (`CTCPSocket`) | static result buffers on some systems; already called from the mail-check thread (`CanConnect`); FreeBSD's behaviour to be checked | `getaddrinfo`, `getnameinfo`, `inet_ntop`. **Done 2026-12-17** (BSD sockets; the Windows and classic Mac branches unchanged): `LookupIPv4` (`getaddrinfo`, IPv4, canonical name; its errors mapped to the codes 11001–11004 as before, so C1c's network retry is unchanged; the avoided addresses of task 4.1b kept), `getnameinfo` with `NI_NAMEREQD` then the numeric address, `IPv4Text` (`inet_ntop`) | M |
| R14 | certificate store: lazy `CSSLPlugin::InitSSL`, `CTLSSocket::sDataIndex`, `CCertificateManager::LoadCertificates` on every TLS connection; the accept database read while `AddAcceptData` writes | two first handshakes at once; an accept on main during a background check | initialise once on main before any start; a mutex around the stores and the accept database, never held across a dialog. **Done 2026-12-17:** `CSSLPlugin::InitSSL` under a lock (normally done at start when the plugin loads); `CTLSSocket::sDataIndex` with `std::call_once`; `CCertificateManager::mLock` (recursive) around loading and reloading the stores, the server accept database checks and its additions, released before the accept dialog. Not covered: importing certificates (main thread, Preferences) while a connection loads the stores, rare | S–M |
| R15 | `CStatusWindow::sStatusLock`, `sChangeOnce`; `ErrorPause`'s `mPaused`; `ShowIdleStatus` reading other protocols from an I/O thread | harmless today (flags, a status line) | atomics; `ShowIdleStatus` off main through `PostToMain`. **Done 2026-12-17:** `CStatusWindow::sStatusLock`/`sChangeOnce` and `CMulberryApp::mPaused` atomic; `ShowIdleStatus` called off the main thread posts itself to the main thread | S |
| R16 | SMTP senders (found while fixing R1) | a sender keeps a pointer to its account (`CSMTPSender::mAccount`, checked) and its send thread reads it throughout a send; `SyncSMTPSenders` suspends the threads only after `UpdatePrefs` has deleted the old accounts: a send running then uses a deleted account | include the SMTP send threads in `StPauseAccountThreads`. **Done 2026-12-17:** suspended and waited for (`SuspendAll(false)`: a send stops after its current message, the rest stays queued) before `UpdatePrefs`; at the end, if a send was interrupted, the queues resumed (`Resume()`, when connected), so it goes on with the new accounts (`SyncSMTPSenders` alone never resumed them) | S |
| R17 | accounts' user IDs rewritten at a logon, multi-user setups only (found while fixing R1, checked 2026-12-17) | `BeginINET`, at the first logon of the default mail account (or of the remote preferences account) when multi-user preferences are in use (`mMUPrefsUsed`), calls `CPreferences::MultiuserConfigure`: it writes the real user ID in place (`GetAuthenticatorUserPswd()->SetUID`) into every mail, remote, address book and calendar account. Today on the main thread, but C1's logons of other accounts and the SMTP send threads may read those user IDs at the same moment (a `cdstring` reallocated while read: garbage or a crash). With section 9 it gets worse: all accounts start in parallel, so the others would log on with the user ID from before the rewrite. The preferences themselves are only replaced at start (`DoMultiuser`, the remote and virtual-domain preferences in `CMulberryAppInit.cpp`), before `DoPostPrefsStartup` starts any account or thread: safe by order | **not fixed now (decided 2026-12-17)**. To do when section 9 is built (B5): in a multi-user setup the default account (or the remote preferences account) starts first, alone, and the other starts wait for its phase 3 (`MultiuserConfigure`), with `StPauseAccountThreads` around the rewrite | S–M |

#### B1. Account start, phases 1–2

| # | State | Verdict | Fix | Size |
|---|---|---|---|---|
| B1.1 | periodic registration in `Logon` (`RegisterPeriodic`) | the main thread's `SpendTime` then tickles a starting account (`Logon` does not hold `_mutex`) | register in phase 3; `SpendTime` skips accounts not ready (B4) | S |
| B1.2 | `eBroadcast_Logon`, `eBroadcast_MailLogon` | main only (a clone has no listeners, so not live through C1) | not sent during a start; sent in phase 3 | S |
| B1.3 | namespace: `InitNamespace` → `CNamespaceDialog` directly; `AutoNamespace`, `AddWD`/`RemoveWD` broadcast and mark preferences dirty | main only | phase 1 queries the namespace into the result; the dialog through B2; WD changes in phase 3 | M |
| B1.4 | delimiter found at logon: `account->SetDirDelim`, `mMailAccounts.SetDirty`, `mINBOX->SetDirDelim`, `SetDisconnected(false)` | race with main readers | recorded in the result, applied in phase 3 | S |
| B1.5 | `DoUserIDPassword`: `mInitialPswd` read then cleared, `MUPrefsUsed()`, `auth->SetUID`/`SetPswd` on the shared authenticator, `SetDirty` | races between starts and with main | `mInitialPswd` used up on main before the starts; `MUPrefsUsed` passed in the request; the new user and password returned and applied with `PostToMain` (with `SetDirty`) | S–M |
| B1.6 | lists (IMAP `LIST`/`LSUB` into the live hierarchies, INBOX changed in place, `LoadRemoteList`, `SyncMbox`, SPECIAL-USE; address books `ClearList`, `SyncAddressBook`; calendars `mSubscribedCalendars`, `SubscribeNode`) | main only | detached result, installed in phase 3 (this is B3) | L |
| B1.7 | `PauseBeforeReconnect` (`StMailBusy` off main, not cancellable) | harmless race, no stop | stop token (B4) | S |
| B1.8 | `BeginINET` bookkeeping (Linux `CMulberryApp.cpp`; MacOS and Win32 copies) | main only | decided before the chain: closing when the server changed. Phase 3: `SetDescriptor`, server window title, the actual user ID, `CAdminLock` `SetLoginID`/`SetServerID`/`LockReturnAddress`, `MultiuserConfigure`/`mMUPrefsUsed`, `SetSorted`. Failure handler: `InitProtocol`, clearing the IDs. Phase 4: auto-creates | M |

Shown safe for phases 1–2: the password manager (store lock), the OAuth2
token manager (`sLock`; off main the token call goes straight to it), the
provider files (loaded once at start), `CTaskQueue` (locked; the password,
certificate, caution and error dialogs are `CTaskSync` tasks, B2 adds one
prompt at a time and the account name), `CTimingLog`, `PushAlert`, the wait
cursor (main-thread check), `BumpItemCtr` (per client), the status texts
(posted as tasks). To confirm: string resources fully loaded before any
start.

#### C2. Envelope fetch

| # | State | Verdict | Handling | Size |
|---|---|---|---|---|
| C2.1 | message lists, counts (`mStatusInfo`, `mCheckRecent`, `mMboxRecent`), response codes (UIDVALIDITY, UIDNEXT, HIGHESTMODSEQ…) | main only (R5 today) | `EXISTS`, `EXPUNGE`, `VANISHED` and codes kept in the result in arrival order, applied in phase 3; the parser's own `num <= GetNumberFound()` checks use the result's count (snapshot plus `EXISTS` seen) | M |
| C2.2 | per-message cache (`CMessage::mCache`): envelope, body, size, dates, header | into the result | kept per UID whatever the cache state (today items before `ENVELOPE` are lost for a message not pre-cached); phase 3 fills only what is missing, **never replaces a body** (windows hold `CAttachment*`) and replaces an envelope only if no window shows the message | M |
| C2.3 | `mNumberCached` and empty caches created before the fetch (`FullyCached()` true while envelopes are missing) | main only | no pre-created caches; the loader tracks pending UIDs; phase 3 creates the caches | S |
| C2.4 | flags (`SetFlags` and its side effects: unseen count, recent, `ClearMessage`, `MessageChanged`); label names read from the preferences while parsing | into the result | raw flags per UID, `SetFlags` in phase 3, one broadcast; label names copied into the request | S |
| C2.5 | UID, MODSEQ, EMAILID, THREADID (`SetUID` → `SyncDisconnectedMessage`; `SetHighestModSeq`) | into the result | applied in phase 3, highest modseq kept | S |
| C2.6 | `_PostProcess` flags (`mMboxNew`, `mMboxUpdate`, `mMboxReset`, `mMboxReload`) and its block | main only | flags into the result, the block runs in phase 3; the fetch `LoadMessages` needs goes back through the loader; after an expunge with a server sort, `SortRemove` instead of a new `SORT` | M–L |
| C2.7 | IDLE exit before the loader's command (`ExitIdleIfActive` parses the buffered untagged responses on the sending thread) | into the result | detached mode set before `INETStartSend` | S |
| C2.8 | saved search `$` (`mSearchSaved`) | safe (client copy of server state, under the lock) | stays in phase 2; `CONTEXT` ADDTO/REMOVEFROM into the result; the mailbox's search results main only | S |
| C2.9 | `mCurrent_msg`, sub-messages of `message/rfc822` parts (created with the mailbox as owner) | into the result | standalone messages in the result; owner and mailbox set in phase 3 | M |
| C2.10 | `GetCurrentMbox()` on a shared connection (another mailbox's check can `EXAMINE`) | race | the mailbox name copied in phase 1; checked under the lock that the selected mailbox is the loader's | S |
| C2.11 | the mailbox closed during a fetch (`mOpenInfo` deleted on a forced close) | race | weak reference and "same open instance" check in phase 3 | S |
| C2.12 | sequence numbers: `FETCH`/`STORE`/`COPY` responses and `EXPUNGE` are by number; a main-thread command can apply its own expunges between phases 2 and 3 | ordering hazard | an expunge counter on the mailbox; if it changed, phase 3 drops the number-based events and asks for a `NOOP` or reload; in a `UID FETCH` the record is keyed at the end of the line (the UID can come after `ENVELOPE`) | S |
| C2.13 | the mail-check thread on an open mailbox | race (R5) | after R5, the loader and the check never run on the same mailbox at once | — |

Shown safe for the fetch: `CTimingLog` (`thread_local` context, mutex),
`StParseNesting` (`thread_local`), the charset manager (maps read-only, a new
converter per call), `CRFC822::SetDate` (`strtok_r`, `timegm`), `PushAlert`,
`CMboxConnector` (touches no mailbox state). Objects shared by pointer, so
phase 3 fills them in place: `CMessage*` (message windows and views, reply
dialog, letter windows, the preserved selection, queued tasks, thread links,
owners of sub-messages, the sorted list) and `CAttachment*` (windows' current
part and body).

#### Re-check of the fixes (2026-12-17)

After the crash at quit (R11), every fix of the day was checked again for
object lifetimes, every caller and thread, lock order, and waits. Found and
fixed:

- **Waits that run no tasks.** `cdmutex::acquire` on the main thread pumps
  only redraws (JX's `HandleOneBusyEvent`) and throws after 30 s; a thread
  waiting for a dialog on the main thread (`CTaskSync`, no time limit) then
  waits forever. New `CMailControl::WaitRunningTasks(done)`: on the main
  thread it runs the task queue and the work posted to the main thread,
  redraws, and shows the busy dialog (its Cancel stops the other threads), with
  no time limit.
- **R1, the guard** threw after 30 s if a check did not stop (the
  preferences change lost, a run lock left held, the check thread parked for
  the session), and held the checks' run locks through the other managers'
  syncs (a check unpaused by the mail `SyncAccounts` timed out on the lock
  and stopped checking for the session). Now it pauses and halts the checks
  and waits (`WaitRunningTasks`) until their run locks are free, without
  holding them; both check threads test the pause again under their run
  lock, so one taking it meanwhile skips and keeps its request. The
  constructor restores the pauses if it fails; neither destructor lets an
  exception out.
- **R1, the C1 connector:** `StSuspend` and `Stop(…, destroying)` joined a
  logon thread directly; one waiting for a dialog on the main thread hung
  Mulberry for good. Now each logon sets a flag when its work is over, and
  they wait for it with `WaitRunningTasks` before joining. `RemoveProtocol`
  calls `Stop(proto, true)` before deleting the protocol, so the destructor's
  own call finds nothing (no task queue run inside a destructor). A logon
  whose account logs off during the wait is dropped, not started again.
- **R12:** `TCPClose` and `AutoDial` clear the cached name only if its lock is
  free (`try_cdmutex`): waiting could throw after 30 s, and from
  `~CTCPSocket` that skipped removing the socket from `sSockets`.
- **R14:** the `InitSSL` lock is never destroyed (exit).
- **Existing, met by R16:** `CSMTPAccountManager::SuspendAll` retried
  `cdmutex`'s wait forever; a send waiting for a dialog hung Mulberry (on
  every OK in Preferences, and on going offline). It now waits with
  `WaitRunningTasks`, then takes the run lock with `try_cdmutex` to suspend
  the thread, and waits again if the thread took it first.

Shown sound: R2, R3, R4 (the main thread is attached in the `CMulberryApp`
constructor), R8, R10, R11 (the log lock is a leaf, never destroyed), R13,
R15 (posting after `Shutdown()` is dropped), R16's resume (a lost wake-up
only delays the queue), the logon of the Copy To account on Send. Remaining,
judged harmless: threads writing the same log stream both reset its width
(`ios_base`); `getaddrinfo` may order a server's addresses differently.

#### Existing bugs found

- `CMbox::CacheMessage(const ulvector&, bool uids)`: after a failed fetch the
  recovery calls `GetMessage(*iter)` even when the values are UIDs (checked),
  so it validates the wrong messages. Fix: `GetMessageUID` when `uids`. S.
- `CIMAPClient::IMAPParseEnvelope`'s error path uncaches
  `GetMessageNumber()`; after an `EXPUNGE` earlier in the same command the
  number is stale (renumbering comes later) and can name another message or
  be out of range. Fix: uncache the message object itself. S.

**Both fixed 2026-12-18**, with a third of the same kind found meanwhile:
the number-based `CMbox::CacheMessage(msg_num, count)` (the mailbox list's)
recovered with the numbers taken before the fetch, stale if the failed
command brought an `EXPUNGE`.
- Both `CacheMessage` recoveries now go through `CMbox::ValidateCaches`:
  the messages to fetch are kept by address as numbers (`uintptr_t`, never
  used as pointers: an `EXPUNGE` may delete some), and after a failure only
  those still in the mailbox's list are validated. `ValidateCache` keeps its
  semantics (it drops only incomplete caches, which no window shows; it
  changes no list). With UIDs, the messages found by UID after the failure
  are validated too.
- The envelope parser's error path follows the owners up from the current
  message (an attached message's envelope: its owner, as the number meant)
  and calls `CMbox::UncacheMessageObject`, which finds it in the list by
  object and does what `UncacheMessage(number)` does (its windows closed,
  its cache dropped), or nothing if it is not there.
- Unchanged: a sub-message whose envelope fails to parse is not deleted (an
  existing leak on a rare error). No automatic test: these paths need a
  server error at a given moment (a scripted IMAP server, considered for C3,
  could play them).

#### Order

1. R1–R4 and R10: small, and live through C1 or the preferences dialog.
   **Done 2026-12-17** (R4 and R10: the parts not waiting for B5); R16 the
   same day.
2. R8, R11–R15 and the two bugs, in any order. R8 and R11–R15 **done
   2026-12-17**; the two bugs **done 2026-12-18** (with a third, see above). R17 is not fixed now (decided
   2026-12-17); it is done with B5.
3. Then B2–B4 and C3–C4 as planned; B1.x and C2.x are done inside them.
4. R5 with R6, R7 and R9 (postponed, risk accepted 2026-12-17): when the
   mail check of open mailboxes moves to the account's I/O thread, its
   answers applied on the main thread through C3–C4's detached results.

### 10.8 C3 analysis: the IMAP response path (2026-12-18)

Written before any C3 code, to choose how a fetch's answer is taken off the
main thread. Facts first (checked in the code), then three designs.

#### How an answer is read and applied today

1. **The path.** `INETFinishSend` → `INETSendString(NULL)` flushes and calls
   `INETProcess` (`CINETClient.cpp:2261`): a loop of `INETGetLine` →
   `INETParseResponse` until the tagged line. Untagged lines go to
   `_ParseResponse` → `IMAPParseResponse` (`CIMAPClient.cpp:4519`), which
   dispatches LIST, SEARCH, ESEARCH, STATUS, SORT, VANISHED, ENABLED... and
   otherwise `IMAPParseMessageResponse` (4703): `EXISTS`, `RECENT`,
   `EXPUNGE`, and `FETCH`/`STORE`/`COPY`, which call `SetMessage(num)` and
   `IMAPParseFetch` (5575) with its item parsers. After the tagged line:
   `[ALERT]`s, then `_PostProcess` (490: response codes, then the mailbox
   updates of C2.6), then a NO or BAD becomes an exception.
2. **Parsing reads the socket in the middle of a line.** A literal (`{n}`,
   `~{n}`) is read by `INETParseString` (`mStream->read`, 3186), which then
   calls `INETGetLine` for the rest of the response; message text is copied
   to a stream by `INETParseStringStream` (3233). These two and `INETGetLine`
   (2205) are the only stream reads of parsing; `_CheckIdleResponses`
   (`CIMAPClient.cpp:4463`) reads lines with `INETGetLine` too. So a line
   cannot be kept and parsed later on its own: its literals come after it.
3. **Where the data goes.** `SetMessage(num)` (virtual, `CMboxClient.h:236`)
   takes the current message from the selected mailbox's list by sequence
   number. Most item parsers then write straight into `mCurrent_msg` (flags,
   UID, size, dates, header, MODSEQ, EMAILID, THREADID); envelope and body go
   through the virtual `SetEnvelope`/`SetBody`. Mailbox-level answers write
   straight into `GetCurrentMbox()`: `EXISTS`, `RECENT`, `EXPUNGE`,
   `VANISHED`, the response codes and `PERMANENTFLAGS` of `_PostProcess`.
   The full list of state touched is C2 (10.7).
4. **Messages have no UID until fetched.** `LoadMessages` creates them with
   a number only (`CMbox.cpp:3063`, 3135); the UID comes with the summary
   fetch or with `CacheUIDs`. So 10.3's phase 1, "rows turned into UIDs", is
   not possible for the rows that matter (those not fetched yet) without
   first fetching every UID.
5. **Errors.** A parse exception in `INETProcess` aborts the connection
   (2300). `INETSendString`'s catch then runs `INETHandleError`: the alert
   and the recovery (reconnect, `MboxServerReconnect`, `CMbox::Recover`), on
   the calling thread. `handle_throw = false` skips both.
6. **IDLE.** Every command first ends IDLE (`INETStartSend` →
   `ExitIdleIfActive` → `_EndIdle`: `DONE`, then `INETProcess` with the IDLE
   tag): what the server pushed during IDLE is parsed then, by whoever sends
   the next command. An open mailbox's connection is in IDLE most of the time
   (Gmail, Dovecot), so a background fetch nearly always ends an IDLE first.
7. **Order.** Today each line is applied when it is read, so the mailbox
   follows the server's order by construction, and sequence numbers stay
   right through `EXPUNGE`s. Anything applied later must keep that order
   against every other command and IDLE answer on the same connection.

#### Three designs

**A. `IFetchSink`, as 10.3 says.** The parser writes into an interface with
two implementations: the mailbox (today) and a detached result.
- Every item parser and every mailbox-level answer must go through the sink,
  and so must every unsolicited answer that can arrive with a fetch: besides
  `EXISTS`/`EXPUNGE`/`FETCH`, `VANISHED`, ESEARCH updates (CONTEXT), STATUS
  and LIST pushed by NOTIFY, response codes. Each needs a detached form and
  an "apply" form.
- Risk: it changes the most used parsing code, the one 10.6 warns about.

**B. Detached `CMessage` records.** In detached mode `SetMessage(num)`
returns a standalone `CMessage` (no mailbox) for the line, so the item
parsers stay unchanged; phase 3 moves each record's cache into the real
message.
- Checked: the setters the parser uses are safe without a mailbox
  (`SetFlags` and `SetUID` guard every mailbox access, `CacheMessage` counts
  only with a mailbox); `CAttachment` holds only its parent part and its
  sub-message (`mParent`, `mMessage`), so moving a body needs only the
  sub-messages' owner and mailbox set again.
- But the mailbox-level and unsolicited answers still need A's work.

**C. Capture and replay (new, recommended).** The I/O thread does no
parsing at all: it sends the command and stores the answer as it comes,
split into its lines and literals; the main thread then runs the existing
parser over the stored answer.
- Phase 2 (I/O thread, protocol lock held): end IDLE if active (send
  `DONE`, store until the IDLE tag), send the command with
  `handle_throw = false`, store until its tag. Storing only needs IMAP's
  framing: a line ending in `{n}` or `~{n}` is followed by n bytes and a
  continuation line; a tagged line that is not a continuation ends the
  answer. A socket error ends the storing, keeping what came.
- Phase 3 (main thread): `INETGetLine` and `INETParseString` take their
  lines and literals from the stored answer instead of the socket (a replay
  source on the client), and the stored answer goes through `INETProcess`
  exactly as today, then the same error handling as `INETSendString`'s
  catch. So everything is applied on the main thread, by the unchanged
  parser, in the order received: `_PostProcess`, `EXPUNGE`, NOTIFY, ESEARCH,
  errors and recovery included. Nothing of C2's per-item list needs a
  detached form.
- **Order:** a stored answer not yet replayed is replayed before the main
  thread sends anything on that connection: at the start of `INETStartSend`
  (before it ends IDLE) and in `_Tickle`. Replays nest like stacks (a replay's
  `_PostProcess` may send a command, which replays the next stored answer
  first: that is the server's order). The mail-check thread (R5) must not
  use a connection with a stored answer pending; it skips that mailbox.
- **Sequence numbers are then safe without UIDs** (fact 4): requests carry
  the numbers of the moment, and every answer is applied in the server's
  order, so a `FETCH n` lands on the message the server means. If an
  `EXPUNGE` came between the request and the server's processing, a row may
  get another message's data (the right data for that message) and the
  requested row stays empty and is asked for again.
- **Cost:** the parsing CPU stays on the main thread. Not known yet: how much
  of the 7.75 s "every envelope" fetch (10.1) is parsing. For the scrolling
  batches (20 messages) it is milliseconds. To measure first; if the big
  fetches of C5 parse too long, the replay can be cut into slices between
  events (lines are independent until `_PostProcess`), still before any other
  use of the connection.
- **What C changes:** the replay source (3 functions of `CINETClient`), the
  storing function for phase 2 (framing, the IDLE end, errors kept), the
  replay-before-sending check, and the pending queue (a mutex; the I/O
  thread adds, the main thread takes). The parser and `_PostProcess` are
  unchanged.

#### What follows if C is chosen

- **C3** becomes "capture and replay in `CINETClient`/`CIMAPClient`", with
  tests that need no network: the framing from recorded answers (literals,
  literal8, continuation lines, `BYE`, errors in the middle), and a replay
  equal to the live parse by construction (same bytes, same parser). The
  scripted IMAP server considered for the existing bugs could produce the
  recordings.
- **C4** (the loader) keeps its shape (queue, coalescing, one fetch at a
  time, stop), with phase 1 as today's `CacheMessage` up to building the
  fetch list (empty caches still created, as today: `IMAPParseBody` keeps a
  body only for a cached message), phase 2 = capture, phase 3 = replay and
  the rest of today's `CacheMessage` (sort).
- **C2's items** mostly disappear: answers are applied on the main thread.
  Left: C2.3 (`FullyCached()` is true while the requested messages are still
  empty; until C6, drawing such a row fetches it synchronously and waits for
  the loader's lock), C2.10 (check under the lock that the selected mailbox
  is the loader's), C2.11 (the mailbox closed meanwhile: its stored answers
  are dropped with its connection), C2.13 (with R5).
- **Main-thread network that remains** after C3–C4 (as today, for later
  steps): commands sent by `_PostProcess` (`LoadMessages` caching new
  messages, `SORT` after an expunge), opening, sorting (C5), C7, C8.

#### Open questions before C3 code

1. The parse share of a large fetch (measure with C0: time the replay apart
   from the capture once C3 exists, or a quick probe before). **Measured
   2026-12-18** with a temporary probe in `INETProcess` (time blocked in
   socket reads apart from the rest of the line loop; removed afterwards),
   sorting the 7,280-message Gmail INBOX by thread:

   | Answer | Total | Waiting | Parsing |
   |---|---|---|---|
   | every envelope (`[cache all]`, 7,291 lines) | 6.9 s | 6.39 s | 0.50 s |
   | the References headers (14,559 lines, 1.08 MB of literals) | 7.8 s | 7.76 s | 0.05 s |
   | everything else (logons, select, search, checks) | up to 3.7 s | about all | 0–2 ms |

   "Waiting" also holds the TLS decryption and the decompression (`COMPRESS`)
   done while reading, which move to the I/O thread with C too. So C takes
   93 % and 99 % of the two big freezes off the main thread; 0.5 s of
   parsing stays for 7,300 envelopes (about 70 µs each), and milliseconds for
   the scrolling batches. **B is not needed**; slicing the replay is left for
   C5 if 0.5 s is too long there.
2. Literals in the IDLE end and in pushed answers (NOTIFY's LIST/STATUS with
   a literal mailbox name): handled by the same framing; to cover in the
   tests.
3. Status texts and the item counter (`BumpItemCtr`) now come at replay
   time; the loader shows its own "fetching" status during phase 2.
4. The protocol log: lines are logged at replay (main thread) so the log
   keeps the server's order; phase 2 logs only "answer stored, n bytes".

**Decided 2026-12-18:** design C, in the order C3 → C4 → C6 (the first
visible gain comes with C6), then C5 and C7.

### 10.9 C3 design: capture and replay (2026-12-18)

#### Parts

1. **`CStoredAnswer`** (new, `Sources_Common/Mail/INET_Clients/`, no GUI,
   no socket): an answer as received, a sequence of chunks, each a line
   (without its CRLF) or a literal's bytes (binary-safe, NULs kept), and how
   it ended: its tagged line, a continuation request (`+`), or an error
   (`std::exception_ptr`, rethrown at replay). Also: its tag, whether it is
   the end of an IDLE, and the command's status and error ids (`mErrorID`,
   `mNoBadID`, `mErrContext`) for the error display at replay.
2. **The framer** (same file, no socket): reads an answer through two
   callbacks, "read a line" and "read n bytes", into a `CStoredAnswer`:
   - a line ending in `{n}`, `{n+}`, `~{n}` or `~{n+}` (digits only between
     the braces) is followed by n bytes, then by a continuation line of the
     same response, which is never taken for the tagged line;
   - otherwise a line that starts with the tag and a space ends the answer,
     and so does a line starting with `+ `;
   - `*` lines, a `BYE` included, never end it: after a `BYE` the server
     closes, the read fails, and the answer ends with that error;
   - any read error ends it with the error, keeping what came.
3. **Capture on `CINETClient`**: a capture mode, set by the loader around an
   existing client method on its I/O thread. In that mode the flush that
   today calls `INETProcess` (`INETSendString(NULL)`) frames the answer into
   the target `CStoredAnswer` instead, reading lines with `INETGetLine` (its
   long-line handling kept) and literals with `mStream->read`, without
   logging; `INETFinishSend` leaves its timing and status ends to the replay.
   Errors are caught there and stored, never displayed (`handle_throw` false
   for the whole command). Rule: only a client method that does nothing after
   `INETFinishSend` can be captured (`_FetchItems` qualifies; methods that
   read `mLastResponse` afterwards do not).
4. **The IDLE end**: in capture mode `ExitIdleIfActive` sends `DONE` and
   stores the answer up to the IDLE tag as a first `CStoredAnswer` (marked
   "IDLE end"), and sets the IDLE state off, as `_EndIdle` does; the `DONE`
   line is logged at its replay.
5. **The pending queue on `CINETClient`**: the answers stored by a capture
   (an IDLE end, then the command's), in order, under a `std::mutex` (a
   leaf); the capture adds them at its end, the replay takes them.
6. **Replay on `CINETClient`**: a replay source (the answer and a position).
   While it is set, `INETGetLine` returns its next line, `INETParseString`
   its next literal (the length must match the marker, else a parse error),
   `INETParseStringStream` writes its next literal to the target stream; at
   the end of the chunks the stored error is rethrown. `INETReplayAnswer`
   sets the answer's tag as `mTag` (the IDLE tag for an IDLE end), runs
   `INETProcess` as today, then does what `INETFinishSend` and
   `INETSendString`'s catch do (timing, status end, `INETHandleError`: alert
   and recovery); the exception is not rethrown to the code that triggered the
   replay, the outcome is kept for the loader. Replay sources nest (a
   replay's `_PostProcess` may send a command, which replays the next pending
   answer first, the server's order).

#### Rules (the order of 10.8 fact 7)

- **Replay before sending:** `INETStartSend` replays every pending answer
  first, before it ends IDLE, on the main thread. Main-thread commands hold
  the protocol lock there already (every `CMboxProtocol` method takes
  `_mutex` before calling the client), so the I/O thread is not using the
  client meanwhile.
- **Replay promptly:** the loader posts a completion to the main thread after
  each capture; it replays if it can take the protocol lock without waiting
  (`TryIdleLock`), otherwise the command holding the lock replays them itself
  at its `INETStartSend`. `_Tickle` (idle time, under `TryIdleLock`) also
  replays pending answers.
- **One capture at a time per connection, and the next only after the
  replay** (C4's rule): so the I/O thread never uses the client while the
  main thread replays.
- **Other threads:** only the main thread replays. A non-main thread must not
  send on a connection with answers pending: the mail-check thread skips such
  a mailbox (with R5, C4), and a debug check logs a violation.

#### A switch to check C3 live before C4

`MULBERRY_CAPTURE_REPLAY=1` (debug switch, like `MULBERRY_TIMING_LOG`):
`CMbox::CacheMessage`'s fetch is captured and replayed at once, both on the
main thread. No threads yet: the window behaves as today, but every scroll
and sort fetch goes through the framer and the replay with real servers, and
the protocol log and the mailbox must look the same as without the switch.
Removed or kept as a test switch after C4.

#### Tests (no network)

A new `stored-answer-test` in `gmake check`, on recorded answers:
- the framer: plain lines; a literal in the middle of a line; several
  literals in one response; literal8; `{0}`; a literal containing CRLF and a
  text such as `A0001 OK` (must not end the answer); the tagged line right
  after a continuation line; a very long line; NULs in a literal; `+ `;
  `BYE` then end of data; end of data in the middle of a literal (error,
  partial answer kept);
- the replay source: lines and literals given back in order, a literal of the
  wrong length rejected, the error rethrown at the end.
The integration with `CINETClient` (thin) is checked with the switch above.

#### Steps

1. `CStoredAnswer`, the framer and their test.
2. Capture mode, the IDLE end, the pending queue (`CINETClient`,
   `CIMAPClient`).
3. Replay source, `INETReplayAnswer`, replay before sending and in `_Tickle`.
4. The debug switch in `CMbox::CacheMessage`; live check by the developer.
5. Notes for C4 (the loader on the account's I/O context, its completion and
   rules) and CODING-NOTES.md.

#### Risks

- **A client method with work after `INETFinishSend` captured by mistake:**
  the rule above; the loader captures only `_FetchItems` at first.
- **The 30 s limit of `cdmutex`** on the I/O thread when the main thread holds
  the protocol lock long (a command of seconds): the capture fails before
  sending anything and the loader tries again later.
- **Log order:** a few lines (the command sent, `DONE`) are written at
  capture time, the answers at replay; the answers keep the server's order.
- **Memory:** a stored answer is held until replayed (about 1 MB for the
  largest measured).

#### Implementation, steps 1–4 (2026-12-18)

- `Sources_Common/Mail/INET_Clients/CStoredAnswer.h/.cpp` (framer and replay
  chunks, no Mulberry dependency) and `stored-answer-test` (58 checks) in
  `gmake check`.
- `CINETClient`: `SCapturedAnswer` (the stored answer, or the error that
  stopped the sending, with the command's error strings), `INETCapture`,
  `INETQueueAnswers`, `INETReplayPending`, the capture branch of the flush in
  `INETSendString` and of its catch blocks (the failure stored, not
  handled), `INETFinishSend` leaving timing and status to the replay, the
  replay branches of `INETGetLine`, `INETParseString`,
  `INETParseStringStream`, the replay-before-sending in `INETStartSend`.
  `CIMAPClient`: the IDLE end stored in `_EndIdle`, replay in `_Tickle`.
  `CMboxProtocol::FetchItemsCaptured` and the switch in `CMbox::CacheMessage`.
- Found while writing it, and part of the design now:
  - **Stored answers belong to their session.** `Close()` frees the line
    buffer the replay copies into, and a reconnection starts a new session:
    `Close()`, `Open()` and the recovery's reconnection drop the pending
    answers; a replay without a line buffer fails cleanly.
  - **The replay source covers only `INETProcess`'s line loop.** Its
    `_PostProcess` may send commands (`LoadMessages` → `CacheMessage`), whose
    answers come from the socket: the source is cleared when the loop ends.
  - **Clients are copied implicitly** by the `CloneConnection` functions (not
    called today; the real clones use the `(copy, owner)` constructors): the
    queue and its mutex sit in a holder whose copy is a new, empty queue.
- Left to the live check with `MULBERRY_CAPTURE_REPLAY=1` (step 4), then C4.
  **Checked live by the developer 2026-12-18; committed.**

### 10.10 C4 design: the envelope loader (2026-12-18)

The loader fetches a mailbox's envelopes on its account's I/O thread with
C3's capture, and replays the answers on the main thread. C4 alone changes
nothing visible (drawing still fetches synchronously until C6); it is checked
with a switch.

#### Parts

1. **`CacheMessage` in two halves** (`CMbox`): `PrepareFetch` (today's code
   up to the fetch: the range, the high-tide uncaching, the empty caches, the
   fetch numbers and the messages' addresses) and `FinishFetch` (after it:
   the recovery of 2026-12-18 on failure, `SortDirty`, the sort). The
   synchronous `CacheMessage` calls both around `FetchItems`, unchanged in
   behaviour; the loader calls them around its capture.
2. **`CMboxEnvelopeLoader`** (new, `Sources_Common/Mail/Mailbox/`, no GUI),
   one per open mailbox, owned by its open state (`CMbox::mOpenInfo`):
   - `Request(rows)` (main thread): queued, newest first, coalesced with what
     is already queued or fetching; at most one batch running;
   - a batch: phase 1 `PrepareFetch` (main), phase 2 the capture (I/O
     thread), phase 3 the replay and `FinishFetch` (main), then the next;
   - batch size: the cache increment for rows (20); larger fetches (C5's
     "every envelope") in batches of a few hundred, so that a command on the
     same connection never waits more than one batch;
   - `IsPending(row)`, and a broadcast with the rows filled (for C6).
3. **The account's I/O context**: one `IoContext` per account, created when a
   loader of the account first needs it, shared by the account's loaders
   (`std::shared_ptr`), its thread joined on the main thread when the last
   loader lets it go (the pattern of `CMboxConnector`'s `ReleaseThread`).
4. **Phase 2** (I/O thread): takes the mailbox connection's protocol lock
   (`cdmutex`: no pumping off the main thread; if the main thread holds it
   more than 30 s the batch fails before sending and is asked for again);
   checks that the connection is logged on, that its selected mailbox is the
   loader's (10.7, C2.10) and that no answer is pending; captures
   `_FetchItems` (C3); queues the answers; lets the lock go; posts the
   completion with a weak reference to the loader.
5. **Phase 3** (main thread): if the loader still exists and is not
   stopped, replays the pending answers when the lock is free (`TryIdleLock`);
   if a main-thread command holds it, that command replays them at its
   `INETStartSend`, and the completion is posted again (at idle) to run
   `FinishFetch` once they are replayed. A replay failure is handled as a
   fetch failure (alert, recovery) and `FinishFetch` validates the messages'
   caches (they are asked for again).
6. **The mail check (R5)**: `CMbox::Check` of an open mailbox whose loader
   has a batch running or an answer pending skips it this time.

#### Closing and quitting

A loader's batch holds a connection (its lock, and a socket in the middle of
an answer). Everything that closes a mailbox, a connection or an account
stops the loaders concerned first, and waits for them, before the usual
closing; then the usual closing gives the connections back and logs them out.

- **Stopping a loader** (`Stop`, main thread):
  1. no new batch starts; the queue is emptied;
  2. a running batch is left to finish: its answer then arrives whole and the
     connection stays in step with the server, so the later `LOGOUT` is
     clean. Its answer is not replayed (the mailbox is closing): it stays
     queued on the connection and is dropped with its session by `Close()`
     (C3);
  3. the wait runs the task queue (`CMailControl::WaitRunningTasks`: a
     dialog the I/O thread waits for is shown; after a few seconds the busy
     dialog, whose Cancel stops it at once);
  4. after 10 s, or on Cancel, the batch is aborted (the connection's
     `Abort`, from a stop callback, as `CMboxConnector` does); the
     connection is then out of step, its `LOGOUT` fails and the socket is
     closed: nothing is left open or allocated, only the server sees a plain
     disconnect;
  5. the loader's thread work is over (a flag set at its end, as
     `CMboxConnector`'s jobs): the loader can be destroyed; a completion
     posted later finds it gone (weak reference) and does nothing.
- **Who stops loaders, before what:**

  | Event | Stops | Before |
  |---|---|---|
  | closing a mailbox (window, 3-pane tab, a substitute) | its loader | `CMbox::Close` (which otherwise skips a connection whose lock is held) |
  | logging an account off, going offline | the account's loaders | `StopProtocol` / the logoff |
  | removing an account (preferences) | the account's loaders | `RemoveProtocol` (with `CMboxConnector::Stop`) |
  | replacing the preferences | every loader (suspended, as C1's logons) | `UpdatePrefs` (`StPauseAccountThreads`) |
  | **quitting** | every loader | `CloseAllDocuments` at the start of `CloseDown`, so that windows, mailboxes and connections then close as today |
  | `async::Shutdown()` (end of quit) | anything left (safety net: the application scope stopped and joined) | — |

- **A long sort or "every envelope" fetch (C5)** is a series of batches with
  the sort at the end: stopping ends it after the current batch, without the
  sort; the messages fetched so far stay cached and the rest stay empty, as
  after a fetch that stopped today.
- **Lifetimes:** the loader is destroyed with the mailbox's open state, after
  its `Stop`; the I/O work captures the connection pointer, which therefore
  must outlive the work: `EndConnection` only after `Stop`; the account's
  I/O context outlives its loaders (shared pointer) and is joined on the main
  thread, never from its own thread.

#### A switch to check C4 live before C6

`MULBERRY_ENVELOPE_LOADER=1`: `CMbox::CacheMessage`'s fetch goes through the
loader (`Request`, then a wait with `WaitRunningTasks` until its rows are
filled): the window waits as today, but each fetch runs on the account's I/O
thread and is replayed on the main thread. With it: scrolling, sorting,
closing a mailbox and quitting during a long sort, logging off.

#### Tests

- No network: the loader's queue (order, coalescing, one batch at a time,
  stop with a batch running, a completion after destruction) with a fake
  fetch function, in a `mbox-loader-test` (the loader is GUI-free; the
  mailbox side is reached through a small interface for the test).
- Live with the switch (above).

#### Steps

1. `PrepareFetch` / `FinishFetch` (no change in behaviour).
2. `CMboxEnvelopeLoader`, the account I/O context, phases 2–3, the test.
3. Stopping: `Stop` and the calls of the table above, quitting included.
4. The mail check skipping a busy mailbox.
5. The switch; live check by the developer.

#### Risks

- **A main-thread command waiting for a batch** (same connection): at most
  one batch, small; but `cdmutex` gives up after 30 s (a stalled network):
  the command fails with the usual error.
- **Quitting with a stalled network:** at most 10 s per account's running
  batch, with the busy dialog's Cancel, then an abort.
- **`CMbox::Close` skipping a locked connection** is today's code; with
  every close preceded by its loader's `Stop`, it no longer meets a loader's
  lock.

#### Implementation, steps 1–5 (2026-12-18)

- `CMbox::PrepareFetch` / `FinishFetch`, the synchronous `CacheMessage` around
  them unchanged (but for a closed-mailbox check before the sort).
- `Sources_Common/Mail/Mailbox/CMboxEnvelopeLoader.h/.cpp` (no GUI, no
  `CMbox`: the mailbox through `IBackend`, the wait given), the account's
  I/O context (shared, joined by the last loader), `mbox-loader-test` (30
  checks: phases and threads, queue order, busy replay, nothing sent, a stop
  letting the batch finish, the abort after the delay, the answer replayed
  when the mailbox stays open, a completion after the loader is gone,
  re-entry from phase 3, stopping all or an account, never resuming a loader
  stopped for closing).
- `CMboxLoaderBackend` (in `CMbox.cpp`), owned with the loader by the open
  state (`mLoaderBackend`, `mLoader`, `mConnectionBroken`);
  `CMboxProtocol::FetchItemsCapture` (its lock waited for in short tries
  that a stop ends; once held, a stop aborts the connection),
  `ReplayCaptured`, `DropCaptured`, `HasCapturedAnswers`.
- Stopping: `CMbox::Close` (then the mailbox checked again: the wait runs
  tasks), `CMboxProtocol::Logoff`, `RemoveProtocol`, `StPauseAccountThreads`
  (stopped with the mailboxes open, resumed at its end), `CloseDown` (first
  thing); a broken connection closed instead of cached (`EndConnection(…,
  true)`).
- The mail check (off the main thread) skips an open mailbox whose
  connection is locked or has an answer waiting.
- **Quitting:** `CShutdownWindow` ("Shutting down...", requested by the
  developer), kept open by `CloseAllDocuments`, closed after
  `async::Shutdown()`; redrawn by the busy event handling of the waits.
  Shown before the windows' mailboxes close: File > Quit before
  `AttemptClose` (its questions come over it), closing the main window after
  its panes' `TestClose` (`C3PaneWindow::AttemptCloseSelf(true)`); hidden
  when the quit is cancelled (a question, the held-messages and
  attachments alerts, the locked-quit restart).  First placed after
  `AttemptClose`: the timing log showed the closes (0.4 to 1.3 s) before it.
- **Timing (MULBERRY_TIMING_LOG):** the loader's phases (`loader` lines,
  through `CMboxEnvelopeLoader::SetTrace`), the main thread's waits, the
  window sort's two steps, real mailbox closes, the quit's steps.  Measured
  2026-12-18 against the synchronous fetch: cache-all 5.1 s against 6.7 s,
  the rest equal (a first run 4 times slower on every Gmail command, loader
  or not, was Gmail's).
- Found while writing it: a fetch reached with the connection's lock already
  held by the main thread (an opening loading its messages) would have made
  the capture wait 30 s: such a fetch stays synchronous. A loader stopped for
  closing may be kept alive a moment by a wait's reference after its mailbox
  is gone: it is never resumed.
- C4 alone shows nothing (drawing still waits); the stop paths are exercised
  by the test, and in the app once the window stays usable during fetches
  (C6) and sorts (C5). The switch `MULBERRY_ENVELOPE_LOADER=1` checks the
  phases live.

### 10.11 C5 analysis: sorting and threading in the background (2026-12-19)

#### What freezes today (measured 2026-12-18, Gmail INBOX, 7,277 messages)

- **A local sort needing every envelope**, 5–7 s: `CMailboxView::SetSortBy`
  calls `CMbox::ValidSort`, which is not a pure check. When the messages
  missing are no more than the sort-cache preference (`GetSortCache`), it
  runs `CacheAllMessages` (one `FETCH` of all of them) and returns true;
  otherwise the view asks "Full sort / Current sort / Cancel" (Full:
  `CacheAllMessages`). Then `SortBy` → `ReSort`.
- **Local threading**, 8 s more: `ReSort` for Thread without server
  threading (Gmail has neither `SORT` nor `THREAD`) calls `LoadReferences`:
  one `ReadHeaders(References)` (`FETCH … BODY.PEEK[HEADER.FIELDS
  (References)]`) for every message without them, then copies the header
  into the envelope and drops the header.
- **Where it starts:** a click on a column header, and the opening, where
  `CMailboxInfoView::SetMbox` → `ResetState` restores the saved sort
  (`SetSortBy`, the log's "sort 9, was 12"), then `InitPos` (scroll to the
  first message). The Mailbox menu's Cache All (`OnMailboxCacheAll`) is the
  same fetch.
- **Not in C5:** `ValidSort`'s other callers only choose how to scroll
  (`InitPos`, next unseen, go to message: they could fetch too, but the sort
  was made valid before); `LoadMessages` on new mail (`!ValidSort` →
  `CacheAllMessages`: the new messages only, and maybe on the mail-check
  thread); `CSMTPSender` (a local mailbox); a server `SORT` or `THREAD`
  (Dovecot: one fast command, synchronous as today).

#### Facts that shape the design

1. **The connection's lock.** A batch holds it while the server answers. A
   main-thread command on that connection (opening, flagging, moving a
   message) waits for it in `cdmutex`, which handles only redraws and gives
   up after 30 s with an error. A fetch of all envelopes or References may
   last longer than that on a slow server: the job must go in **batches**,
   the lock free between them.
2. **One capture at a time** (10.9): the next batch is sent after the
   previous one's replay on the main thread. A main-thread command between
   two batches replays the waiting answer first (`INETStartSend`), so the
   server's order is kept.
3. **`ReadHeaders` can be captured** like the envelope fetch (an ordinary
   command; the headers parsed at the replay into the messages).
4. **The pre-created caches** (C2.3): `PrepareFetch` creates empty caches
   for the messages it is about to fetch. Per message, `IsFullyCached()`
   needs a real envelope and body, so drawing never shows such a row as
   fetched. But the mailbox's `FullyCached()` compares counts and turns true
   while the last batch is in flight: "sort ready" must also mean "no job
   running".
5. **Drawing** (`CMailboxTable::DrawRow`): a row not fetched is fetched at
   once, synchronously, unless the connection's lock is taken (then it is
   only redrawn later). With the main thread free during a job, scrolling
   into rows not fetched would wait for a batch, then fetch: the window
   would stall again.
6. **Views** are found by mailbox when needed (`CMailboxView::FindView`,
   `CountViews`, `ViewExists`); several views may show one mailbox (a
   window and a 3-pane tab). A completion must look them up at that moment,
   never keep a view pointer.
7. **The status line** (`CStatusWindow::SetIMAPStatus2`, `SetIMAPProgress`)
   is set from any thread (a task posted to the main thread); its strings
   are in `Sources_Common/Resources/Status.xml`. Progress and a hint need no
   new widget.
8. **The window state saved** (`SaveState`) stores the mailbox's sort: during
   a job it is still the old one.

#### Design

**A background load in the loader** (`CMboxEnvelopeLoader`, core, tested
with the fake backend):
- `StartLoad(steps, notify)`: the steps are "envelopes of every message" and
  optionally "References of every message"; a job is a series of batches,
  each planned when it starts (phase 1 on the main thread, so new messages
  and expunges are seen), captured on the I/O thread, replayed and finished
  on the main thread, as C4's.
- **Batch size adaptive:** first 250 messages, doubled while a batch takes
  under 0.7 s (0.5 s until 2026-12-21, see step 6), halved over 2 s, between 100 and 2,000: the lock is free at
  least every second or two, whatever the server.
- **Waited requests and row requests go first** (the queue's newest-first
  rule): a command or a visible row is served before the next batch.
- **A pass to finish:** a job's batches go through the list once; messages
  missed (expunges shifting numbers) are taken by a second pass, at most
  three passes.
- **Not sent** (another mailbox selected on the connection, lock not
  obtained in time): the batch is tried again after a short pause, up to
  three times, then the job ends as failed.
- `StopLoad()`: no new batch; the running one ends normally (its answer
  applied). `Stop()` (closing, logoff, account removed, preferences, quit)
  ends the job as C4 ends a batch.

**The mailbox** (`CMbox`):
- `IsSortReady(sort)`: pure (number sort, server sort or threading, or every
  envelope here and, for local threading, every References), by exact
  counts (each message's own `IsFullyCached`), so true neither early nor
  while a batch is in flight (changed in step 3: no "no job running"
  condition, the sort shown can be ready while a load runs).
- `PrepareSort(sort)` for the view: ready → sort now; missing within the
  preference → the job started with this target sort → "loading"; else
  "ask" (the dialog; Full starts the job too). Without the loader (switch
  off, a local mailbox, off the main thread) it is today's `ValidSort`,
  unchanged.
- The target sort is kept with the job (`mPendingSort`) and applied at its
  end by `SortBy` (the References already there, so `ReSort` fetches
  nothing more), posted to the main thread after the last batch (not inside
  phase 3).
- A new sort chosen during a job: a sort ready at once is applied and the
  job stopped; one needing the same data changes the target (the fetch goes
  on); the References step added or dropped.
- **Batch end:** the list re-sorted in its current sort (`FinishFetch`, as
  today), then a notification.
- **Notifications** go through a hook set once by the application (no view
  in the mail core, as C4's wait function): "batch done" (counts),
  "sorted", "stopped", "failed".

**The views** (shared code, `CMailboxView`):
- `SetSortBy`: `PrepareSort`; "loading": the status line, no sort yet.
- On "batch done": each view showing the mailbox updates its rows (selection
  kept, as `DrawRow` does after a fetch).
- **The status line** (decided 2026-12-19): the status text "Sorting INBOX
  by Thread…" (the mailbox's name, the target sort's name), no percentage
  (the per-message cost differs between envelopes and References: no
  accurate value). The load's batches send their commands silently (the
  client's silent mode), so their "Fetching…" and "Idle" do not replace it;
  another command may, and the next batch's notification sets it again. At
  the end the usual idle text; stopped or failed: "Sorting stopped" until
  the next command. Several loads at once: the latest one shown. The
  loader's message counts stay for the timing log.
- On "sorted": each view showing the mailbox resets its table: an opening
  (no selection made since) scrolls as `InitPos` does; otherwise the
  selection is kept and shown, as a click's sort does today.
- `ValidSort`'s scroll callers use `IsSortReady` when the loader is in use
  (no fetch from a scroll decision).
- `SaveState` stores the target sort when a job is running.
- Switching back to a 3-pane tab whose mailbox has a job for the same sort
  starts nothing new.
- **Drawing during a job:** a row not fetched is not fetched synchronously;
  a non-waited request for it is queued (served before the next batch), the
  row redrawn when its batch ends. Today's synchronous fetch stays when no
  job runs (C6 changes that).
- **Stop:** no explicit command (decided): choosing another sort, closing
  the mailbox, logging off.

**Switch:** under `MULBERRY_ENVELOPE_LOADER=1` like C4 until C5's live
check, then the default (decision 4).

#### Interactions checked

| During a job | What happens |
|---|---|
| open, flag, move a message | its command waits at most one batch; the waiting answer replayed first |
| scrolling | rows already fetched drawn; others requested first, drawn when their batch ends |
| another sort clicked, direction button | retarget or stop (above); direction applied at once to the current sort and kept for the target |
| search / match changed | the current sort applied to the new set; the job goes on; the last pass takes what is missing |
| new mail | `LoadMessages` as today (a small synchronous fetch, or the check thread's); the job's next batches see the new messages |
| another client expunges | applied in the server's order by the replay; the passes take messages missed |
| 3-pane tab switched | the job goes on for its mailbox (still open); "sorted" resets only the views showing it |
| mailbox closed, logoff, account removed | the loader's `Stop` (C4): the running batch left to finish (≤ about 2 s), dropped |
| preferences OK | `StopAll(false)`: job stopped, the old sort kept, status "sorting stopped" |
| quit | as closing; "Shutting down..." meanwhile |
| a batch fails (server error, connection lost) | error reported once by the replay, the job ends, the old sort kept |

#### Decisions (taken by the developer 2026-12-19)

1. **The column header during the job:** the old sort until the job ends;
   the status line tells what is loading (no JX change).
2. **Stop:** no explicit Stop: another sort, closing the mailbox, logging
   off.
3. **Rows not fetched during the job:** requested first, drawn when their
   batch ends (empty meanwhile; C6 adds placeholders).
4. **The switch:** C4 and C5 become the default after C5's live check (the
   switch then kept to turn the loader off, `MULBERRY_ENVELOPE_LOADER=0`).
   Done 2026-12-21 (`EnvelopeLoaderSwitch()`: on unless the variable is
   "0").

#### Steps

1. The loader's background load (batches, adaptive size, passes, retarget
   hooks, stop), with tests on the fake backend.
2. `CMboxProtocol::ReadHeadersCapture`, the backend's References batches
   (header → envelope, header dropped per message, by address).
3. `CMbox`: `IsSortReady`, `PrepareSort`, the target sort, the notification
   hook, the end of job (posted).
4. The views: `SetSortBy`, notifications, the status text ("Sorting
   <mailbox> by <sort>…", "Sorting stopped": `Status.xml`; the load's
   commands silent), `SaveState`, scroll callers, 3-pane tab switch.
5. Drawing during a job (`DrawRow`).
6. Timing lines (job, batches, passes), `LIVE-TESTS.md`, this section's
   implementation notes; the status with the step's exact counts (decided
   2026-12-21): "Sorting INBOX by Thread… (envelopes 3,000 of 6,200)", then
   "(references …)", updated at each batch event (no percentage, no count
   inside a batch: a batch lasts about a second).

#### Risks

- **More batches, more round trips:** 7,277 messages in batches of up to
  2,000 is about 6–8 batches; the extra latency is measured with the timing
  log against the single fetch (5.1 s and 7.9 s).
- **The list moving while it loads:** with a local current sort, rows move
  as their envelopes arrive (as when scrolling today); with the number sort
  (the opening) they do not.
- **A command waiting on a batch** still waits up to about 2 s on a slow
  server.

#### Implementation, step 1 (2026-12-19)

- `CMboxEnvelopeLoader`: `StartLoad(steps, notify)` (returns the job; a load
  running takes new steps and notification, the same job), `StopLoad()`,
  `IsLoading()`, `GetLoadJob()`; `SPlan::mKind` (`eEnvelopes`,
  `eReferences`); the backend's `PrepareLoad(cursor, count, plan)` and
  `CountMissing(kind)`. The batch's I/O work moved to `RunBatch` (both kinds
  of batch), with the retry pause and the capture time measured there.
- Batches follow the backend's own order with a cursor (the sequence
  numbers: the sorted list moves after each batch); requests go first
  (`StartNext` serves the queue, then the load); a pass fetching something is
  followed by another, at most `sLoadMaxPasses` (3) per step; size adapted
  (`sLoadBatchFirst` 250, doubled under `sLoadGrowBelow` 0.5 s (0.7 s since
  step 6), halved over
  `sLoadShrinkAbove` 2 s, between 100 and 2,000); a batch not sent planned
  again from its cursor after `sLoadRetryPause` (0.5 s, a stop ends it), at
  most `sLoadMaxRetries` (3) in a row, then `eLoadFailed`.
- Notifications always posted to the main thread (never inside the
  loader's calls), with the job's id; none after a stop for closing
  (`mClosed`); `Stop(false)` ends the load with `eLoadStopped`. Each batch
  carries its job: a batch of a stopped job, ending after a new one
  started, does not touch the new job (found in the self-review).
- `CMboxLoaderBackend` (in `CMbox.cpp`): `PrepareLoad`/`CountMissing`
  placeholders (nothing loaded) and References not captured yet: steps 2
  and 3.
- `mbox-loader-test`: 70 checks (ten new tests: batches and their size,
  steps, requests first, stop, a stopped job's batch, retarget both ways,
  retries and failure, passes and their limit, the loader stopped closing or
  staying open, sizes halving); a test taking more than a second is reported
  (a wait reaching its limit instead of its condition).

#### Implementation, step 2 (2026-12-19)

- `CMboxProtocol::CaptureForMbox(mbox, stop, command)`: C4's capture rules
  in one place (the lock waited for in short tries a stop ends, 30 s at
  most; the mailbox still selected, nothing captured before; then a stop
  aborts the connection); `FetchItemsCapture` and the new
  `ReadHeadersCapture(nums, mbox, hdrs, stop)` (`_ReadHeaders`) use it.
- `CMbox::PrepareLoadEnvelopes` / `PrepareLoadReferences(cursor, count,
  plan)`: from the newest message back, the cursor counting the messages
  looked at from the end (new messages and expunges shift it: the next pass
  takes what it missed). Envelopes: in a matched view only the matched
  messages (as `FullyCached()`), their caches created as `PrepareFetch`
  does, never uncaching others. References: as `LoadReferences`, the
  messages with an envelope and none; a header already here (the message
  read) used at once.
- `CountMissingEnvelopes()`, `CountMissingReferences()` (the progress'
  totals).
- `FinishReferences(plan, failed)`: the batch's messages found by address
  (an expunge may have removed some); their header, which holds only
  References, copied into the envelope and dropped as `LoadReferences`
  does; a failed batch only for those its replay reached, the others left
  for the next pass (a partial header never stays, where it would pass for
  the full one); a local thread sort re-sorted.
- `CMboxLoaderBackend`: `PrepareLoad`, `CountMissing`, `Capture` and
  `Finish` by kind.
- No unit test reaches this code (no IMAP client harness; C3's framing test
  covers literals); checked live with steps 3–4.
- **For step 3:** `PrepareFetch` uncaches messages beyond the high tide when
  the list is sorted by number (the opening, before the target sort): a row
  request during a load would uncache what the load fetched. A flag "load
  running: no uncaching" is needed (not `mCacheAll`: its tides make a row
  request fetch everything at once).
- **Accepted:** a message read between a References batch's planning and its
  replay loses its full header (the replay replaces it, the finish drops
  it); `GetHeader()` fetches it again when next needed, and windows copy the
  header text at once (no pointer kept).

#### Implementation, step 3 (2026-12-19)

- `CMbox::IsSortReady(sort)` (no fetch, exact counts), `PrepareSort(sort,
  full)` → `eSortReady` / `eSortLoading` / `eSortAsk`, `IsSortLoading()`,
  `GetPendingSort()`, `StopSortLoad()`, the hook `SetSortLoadNotify` and
  its events (`eSortLoadBatch`, `eSortLoadSorted`, `eSortLoadStopped`,
  `eSortLoadFailed`, `eSortLoadReplaced`).
- Without the loader (switch off, not IMAP, off the main thread, the loader
  stopped or refusing): `PrepareSort` is `ValidSort`, and with `full`
  `CacheAllMessages`, exactly as before.
- With it: a sort ready is applied at once (a load for another sort
  stopped); more missing than the sort-cache preference asks (unless a load
  runs: the user accepted it); otherwise the load starts or is retargeted
  (envelopes, plus References for a thread sort), its target kept.
- `CMbox::SSortLoad` (mailbox, atomic job, target, closed) is created with
  the open state in `CMbox::Open` and never replaced while open (the mail
  check's `LoadMessages` reads the job: replacing the pointer would be a
  data race, found in the self-review); the loader's notifications reach it
  through a weak pointer, so a late one finds nothing whichever path deletes
  the open state (`Close`, the destructor, a failed opening); `Close()`
  marks it closed before stopping the loader.
- The end of the load (posted, outside the loader's calls): for its job
  only, the target sort applied (`SortBy`, or `ReSort` if it is already the
  sort: References loaded for the current thread sort), then
  `eSortLoadSorted`; an exception (reported by the protocol) gives
  `eSortLoadFailed`. `StopSortLoad` forgets the job first (the loader's own
  "stopped" is then ignored) and posts `eSortLoadReplaced`.
- During a load: `PrepareFetch` never uncaches (the high tide, sorted by
  number); `LoadMessages` (new mail) leaves the envelopes to the load.
- Nothing calls `PrepareSort` yet (step 4): the app behaves as before.

#### Implementation, step 4 (2026-12-19), with three changes agreed the same day

- **The selection kept around the final sort:** the mailbox no longer
  applies the target itself; at the load's end it posts `eSortLoadReady`
  (`eSortLoadStopped`, `eSortLoadFailed`: the current sort to apply again)
  and the view layer (`CMailboxView::SortLoadEvent`) records the selection
  of every view showing the mailbox (`StMailboxTableSelection`), calls
  `CMbox::ApplyLoadedSort()`, resets the tables, restores the selections
  (shown); a view without selection scrolls as at its opening (`InitPos`).
  Without the hook the mailbox applies it after the notification.
- **No re-sort during a load:** `FinishFetch` and `FinishReferences` leave
  the list unsorted while a load runs (rows filled where they are, the
  selection with them); `SortBy` of the same sort re-sorts when a load left
  something to apply; `ReSort` clears it.
- **The status text without the silent mode** (which drops the error
  texts): `CINETClient::StINETStatusText`, set by `CaptureForMbox` under the
  connection's lock from the batch's `SPlan::mStatus` (composed by
  `CMbox::GetSortLoadStatus()` on the main thread in `PrepareLoad`); its
  commands show "Sorting INBOX by Thread..." in place of "Fetching...";
  `CStatusWindow::SetIMAPStatusText` (posted, the status lock respected).
  The sort's name from `UI::Titles::Mailbox` (same order as the sort enum),
  the two `%s` replaced by hand (a name never read as a format); new strings
  `Status::Mailbox::SortingBy`, `Status::Mailbox::SortingStopped`, with the
  English text when the installed resources predate them.
- `CMailboxView::SetSortBy`: `PrepareSort`; ask → the question (Full: a
  background load, or `CacheAllMessages` without the loader); loading → the
  status, return (the header keeps the current sort).
- Events: batch → the rows redrawn, the status set again; ready → idle
  status; stopped/failed → "Sorting stopped"; replaced → idle status.
- `CMbox::UsesEnvelopeLoader()` / `CanHaveEnvelopeLoader()` (no loader
  created), `SortReadyForDisplay(sort)` for the six scroll decisions
  (`IsSortReady` with the loader, `ValidSort` without); the window state
  saves `GetPendingSort()`; the hook installed in `CMulberryApp::OpenUp`.
- Found in the self-review: a loader stopped for closing posted nothing, so
  a mailbox kept open after its connection's logoff (a reconnect) kept its
  job forever (no re-sort, no uncaching, new mail never fetched for the
  sort). The loader now posts `eLoadStopped` for every stop (its notify
  guards its target: CMbox's weak pointer); the mailbox ignores it when it
  is itself closing (`Close()` marks it first) and puts the idle status
  back.
- Step 5 (drawing during a load) still to do: until then a row not fetched
  waits for its fetch (the loader's request goes before the next batch).

#### Live check of steps 1–4 (2026-12-21)

- Gmail INBOX, 6,200 messages: envelopes at opening 7.1–9.1 s in 9–11
  batches, References 7.0–9.2 s (two batches of about 2 s on Gmail's side,
  halved then grown again); main's share per batch 10–37 ms; the final sort
  6–73 ms; the selection kept and scrolled into view. A single fetch was
  4.9–6.7 s: about 140 ms per command plus the serial hand-over, the price
  of batches of at most about 1 s (tuning kept).
- Found: the busy cursor stayed after a load, the status "Idle". A captured
  command starts its action on the I/O thread (no busy cursor there) and
  stops it at the replay on main, whose `StopBusyCursor()` took
  `CWaitCursor::sBusy` (unsigned) from 0 around to its maximum: no later
  stop reached 0 again (present since C4). Fixed: `CINETClient` counts the
  busy cursor starts it made (`mBusyCursorStarts`, main thread only); its
  stop, pause and resume act only on those. `StopBusyCursor()` ignores a
  stop without its start and writes it to the error log.
- The timing log (C0) now writes a failed command at its failure, with its
  kind (`(failed: timeout)`, `(failed: NO answer)`, `(failed: socket error
  N)`…, never the server's text), and a command still timed when its
  connection is released as `(ended with the connection)`; before, a failed
  LOGOUT at quit was never written.

#### Implementation, step 5 (2026-12-21)

- Before: `CMailboxTable::DrawRow`, for a row not fetched, fetched it
  synchronously when the connection's lock was free (through
  `RequestAndWait`: drawing waited about one batch), and otherwise called
  `RefreshRow` and returned, which redrew the row at every pass of the event
  loop while the lock was held (a redraw loop, older than the loader).
- `CMbox::RequestCacheMessage(row, sorted)`: while a load runs, the
  message's envelope asked from the loader with `Request` (not waited; an
  identical request moved to the front; neighbours already covered planned
  as nothing to fetch); false without a load (the caller as before).
- `DrawRow` during a load: the request, then only the row's selection drawn
  (decision 3: empty meanwhile); no wait, no `RefreshRow`. The preview of a
  selected message and the opening scroll still wait (they need the
  message); without a load nothing changes (C6).
- The loader's `EndBatch`: a request's batch ending during a load posts
  `eLoadBatch` (the views redraw at once, as after the load's own batches);
  only when fetched (a batch not sent would be asked again by the redraw,
  and fail again, without end).
- Planning a request inside the paint (the loader idle) only creates the
  empty caches of the messages to fetch (uncaching is off during a load):
  no row added or removed, nothing broadcast.
- Test `TestLoadRequestRedraw`: one `eLoadBatch` more for a fetched request,
  none for one not sent (78 checks).
- Live check (2026-12-21, Gmail INBOX, jump to the top during the load): it
  works, but scrolling gave 34 requests of 8–15 messages (the cache
  increment around one row), about 100 ms each, a screen filled in 3–4
  steps, the load paused meanwhile (12.3 s instead of about 8). Possible
  later: the queued requests merged into one batch, a request sized for a
  screen during a load. Left as is for now (decided 2026-12-21: more
  real-life tests first).

#### Implementation, step 6 (2026-12-21)

- **Batch size threshold** (decided 2026-12-21): `sLoadGrowBelow` 0.5 s →
  0.7 s. Measured on Gmail the same day (77 batches): envelopes about 0.9 ms
  per message plus 0.1 s per command, a 500-message batch 0.55 s median
  (0.45–0.74), so the size mostly stayed at 500 (half the design's batch of
  about a second; about 12 batches for 6,000 messages, about 2 s of
  overhead). With 0.7 s, 500 grows to 1,000 (about 1 s) and stays. A
  size aimed at a target time (the next size proportional to the target
  over the time taken) is kept for later: `NICETOHAVE.md`, N2.
- **The step's progress** (decided 2026-12-21): first tried as counts in
  the status text ("Sorting INBOX by Thread... (envelopes 3000 of 6083)"),
  cut after "(envelopes": the status field is 240 px in both the 3-pane
  window's bottom line and the separate status window (a longer text wraps
  onto a hidden second line; a long mailbox name was already cut the same
  way). Chosen instead: the status text unchanged ("Sorting INBOX by
  Thread..."), and the step's percentage in the progress field next to it
  (where Mulberry shows "47%" elsewhere): `CMbox::GetSortLoadProgress()`,
  exact within a step (in messages), restarting at 0 for the References
  step. Counted from the mailbox when asked, not the loader's tally (which
  misses rows fetched by row requests, a preview or new mail): the
  messages concerned (envelopes: the matched ones in a matched view;
  References: all) and those having it. The step: the one of the batch
  planned last (`PrepareLoadEnvelopes` / `PrepareLoadReferences` record
  it); at the start, envelopes if any is missing. Set when the sort is
  clicked and after each batch (about once a second); cleared at every end
  (done, stopped, failed, replaced) and when the mailbox closes during a
  load. Another command's progress (a download) may replace it until the
  next batch.
- Found while doing it: `PrepareSort` recorded the target and the job only
  after `StartLoad`, which may plan the first batch at once; that batch got
  no status text ("Fetching message information..." until its end). The
  target and step are now recorded before `StartLoad` (restored if it is
  refused), and the status reads the target from the load's state.
- **Timing lines** (the loader's trace, `loader ...` in the timing log):
  `load start` (job, steps), `load retarget` (new steps; "past them: done"),
  `load step` (its start, messages missing), `load pass` (a pass after the
  first), `load step end` (its time, fetched of missing, batches, passes),
  `load end` (the job's time, done / stopped / failed, messages, batches,
  row requests served meanwhile). `SLoad` keeps the figures; `mPasses`
  now counts the passes started after the first (same behaviour). Test
  `TestLoadTrace` (83 checks).
- `tmp/LIVE-TESTS.md`, section Z: the C5 checks (those done 2026-12-21
  marked), a sample of the timing lines.
- Found in the live check (Z7): a click on the current sort's column during
  a load reversed its direction instead of choosing it again
  (`CTitleTableView::HandleMouseDown` compares the column with
  `GetSortBy()`, the current sort, which the titles keep during a load:
  decision 1). Fixed: `CTableView::GetSortTarget()` (default `GetSortBy()`),
  overridden by `CMailboxView` with `CMbox::GetPendingSort()`; the left
  click compares with it. Clicking the current sort during a load now asks
  for it again: ready (the load stopped) or a retarget; clicking the sort
  loading reverses the direction (kept for the target). The arrow and the
  right-click menu stay on the current sort.
- Found in the live check, not C5 (2026-12-21): at a start, GMail's
  AUTHENTICATE waited about 6 s; the connection check
  (`CTCPSocket::CheckConnections`, run after 5 s of waiting) aborted GMail's
  and Flytrace's sockets (presumably the laptop's addresses changed:
  wifi/VPN). Two defects followed. (1) The connection check's abort was the
  same error as a user's Cancel (`err_TCPAbort`), so `CLogonRetry` did not
  retry GMail's start: the modal "You must login again" instead, and no tab
  restore. (2) During that modal alert the periodic check started IDLE on
  Flytrace's aborted connection, which then waited to reconnect (logged
  off); the tab restore, run once after the starts, keeps only accounts
  logged on, so Flytrace's tab (and open-at-login mailboxes) were skipped,
  and its reconnect later restored nothing. Fixed: (1) `SetNetworkAbort()`:
  the connection check's abort fails the command with `ENETRESET` (a user's
  Cancel or the program's abort keep `err_TCPAbort`); `CLogonRetry` counts
  it as a network failure; its message, if shown, stays "connection
  terminated" (`INETDisplayError`, `CSMTPSender`). (2) `CMailAccountManager`
  records the accounts whose last start steps were missed while waiting to
  reconnect (open-at-login in `SyncAccounts`, tabs in the tab restore:
  `MarkMissedTabs`) and does them once when logged on again
  (`ReconnectedAccount`, posted by `CMailControl::MboxServerReconnect`; or
  `StartedProtocol`). Side fix: a tab skipped because its account went
  offline during the restore gave back no kept connection (`FindTabMbox`
  is null when logged off): released by name now (`FindEntryMbox`), to the
  account's cache like its other connections. The connection check also
  writes a timing-log line (`net connection check`: the connections
  aborted, their local address, the interface addresses).
- Second live check (network cut while the tabs opened): Microsoft's
  opening failed ("connection reset" after 28 s), the connection was
  recovered at once (the account stayed logged on), but the tab restore
  treated the failed opening as final (`catch (...)`) and dropped the tab.
  Fixed in `AdvanceTabRestore`: an opening failing with a network error
  (`CTCPException`) is tried once more when the account is still logged on;
  when it waits to reconnect, the tab is marked missed (restored when it is
  back); other failures as before. Also: the loop kept a reference to the
  entry across the opening, which runs events that may add tabs to the same
  restore (reallocating its list): a copy now. Not addressed: the main
  thread blocked during such an opening (28 s, then 10 s): the synchronous
  opening, task C8 (first written "C6" by mistake, corrected 2026-12-22).
- Third live check (network cut at the start, before Microsoft's logon):
  its start retry (`CLogonRetry`) waited 30 s, then failed again in 2 ms
  as "no network" without a DNS lookup or connection (not explained by the
  log), next try after 59 s: the tab not back a minute after the network.
  Added: `CLogonRetry::NetworkBack()`, called by every successful logon
  (`CINETClient::LogonOnce`, any thread; posted to the main thread when
  starts wait): the starts waiting are tried at once, each once per pause
  (an unreachable server keeps its schedule). Diagnostics: a start's
  network failure writes `net logon failed (network)` with its kind.

### 10.12 C6 analysis: drawing the message list without waiting (2026-12-22)

#### Scope

C6 is the drawing of the message list: a row whose message has no envelope
yet is drawn as a placeholder, requested in the background and redrawn when
it arrives; drawing never waits. Not C6: previewing, opening, replying to or
flagging such a message (C7: they need it and wait), and the mailbox's
opening, SELECT and first load (C8: the 28 s freeze of the network test of
2026-12-21).

Where it matters since C5 (sorts load everything in the background): rows
without envelope appear when scrolling a large mailbox sorted by arrival or
by the server (SORT, e.g. Flytrace), after the high-tide uncaching (sort by
number only), and with the "current sort" answer to the sort question.

#### Drawing today (after C5)

`CMailboxTable::DrawRow`, per visible row without envelope:
- during a sort's load: a background request, the row drawn empty (C5
  step 5);
- otherwise, the connection free: `GetCacheMessage` → `CacheMessage` →
  the loader's `RequestAndWait`: drawing waits (0.1–0.5 s on Gmail per
  screen), inside `StMailboxTableSelection` (a re-sort keeps the
  selection), then `UpdateItems` and `Refresh`;
- otherwise, the connection busy: `RefreshRow` and return, which redraws the
  row at every pass of the event loop until the connection is free (a
  redraw loop older than the loader).

The table sets the cache increment to its visible rows
(`CMailboxInfoTable::UpdateCacheIncrement`); `PrepareFetch(msg_num, count)`
plans `count` sorted rows from the message's position (cached ones
skipped), or the increment around it.

#### Design (decided 2026-12-22)

1. **Drawing never waits** for a mailbox using the loader (IMAP, loader on):
   a row without envelope is drawn as a placeholder and requested in the
   background; the busy-connection loop goes. Local mailboxes and
   `MULBERRY_ENVELOPE_LOADER=0`: as today.
2. **One request per redraw, for the visible area:** JX redraws only the
   changed part (one row when scrolling by a line), so after a redraw the
   table scans its visible rows (20–40) and requests the span from the first
   missing row to the last (`PrepareFetch` skips those in between already
   here).
3. **One waiting drawing request per table, replaced by the latest:** a
   fast scroll from screen 1 to 20 fetches screen 1 (already started) then
   screen 20, never 2–19; scrolled back to, they are requested again then.
4. **At once when calm, held while it moves:** a drawing request is sent at
   once if none was made in the last 0.2 s (a single Page Down fills as fast
   as today); while redraws keep coming it is held, each redraw replacing it
   and pushing its time back, and sent once the view has been stable for
   0.2 s. In the loader (core, tested), a tuning value (`sDrawDelay`,
   200 ms; tests shorten it); the held request is sent by a main-thread
   tick, the periodic idle call `CMailControl::SpendTime` (about every
   100 ms, as `CLogonRetry::Poll`): 0.2–0.3 s in effect.
5. **A notification when rows arrive, load or not:** the loader notifies
   after every background request batch (today only during a sort's load);
   the views redraw the rows and update their toolbar (`UpdateItems`). The
   loader → mailbox → views hook gets a "rows fetched" event; its names,
   which say "sort load", become neutral.
6. **Re-sort with the selection kept** (decided): with a local sort, rows
   that arrive may change places. A background batch ends outside any
   `StMailboxTableSelection`, so its re-sort moves to the views' handler
   (selection kept, as at the end of a sort's load: `SortLoadEvent`); no
   view: the mailbox re-sorts itself (as `EndSortLoad`'s fallback). Waited
   fetches (C7's callers) keep re-sorting inside, their callers keeping the
   selection.
7. **The placeholder** (decided): "Loading..." in grey in the subject (or
   thread) column, the message number in the `#` column, the other columns
   empty; its selection drawn. A new string, the English text when the
   installed resources predate it.

#### Interactions checked

| Case | What happens |
|---|---|
| Preferences > OK (the loader stopped) | requests made meanwhile ignored; the table redraws after the stop, which requests again |
| mailbox closed, logoff, quit | the loader's `Stop`: the queue, held request included, dropped (C4) |
| a sort's load running | drawing requests go before its batches (as step 5); the held request too |
| new mail | unchanged (`LoadMessages`' small fetch) |
| mail check | unchanged |
| a selected row still a placeholder | its preview waits (C7) |
| high-tide uncaching (sort by number) | rows far from the screen lose their envelope, placeholders again when scrolled back to, requested then |
| two tables on one mailbox | one waiting request each (the requester is the table) |

#### Steps

1. The loader: drawing requests (one per requester, replaced; sent at once
   or held, `sDrawDelay`; the tick), the notification after every background
   request batch; tests on the fake backend.
2. `CMbox`: the request for a span of rows from a table; the "rows fetched"
   event through the hook (names made neutral); a background batch's
   re-sort left to the views (fallback without views).
3. The table: the placeholder; after a redraw, the visible span requested;
   the busy loop and the synchronous fetch gone from drawing (kept without
   the loader).
4. The views: the "rows fetched" handler (re-sort with the selection kept,
   redraw, `UpdateItems`) (done with step 2).
5. Timing lines, `LIVE-TESTS.md`, implementation notes (done).

Effort: about 2–3 days with the tests.

#### Implementation, step 1 (2026-12-22)

- `CMboxEnvelopeLoader::RequestDraw(requester, msg_num, count)`: the
  requester (a table) is only an identity; its request still waiting, held
  or queued and not started, is replaced. Calm (none from it in the last
  `sDrawDelay`, 200 ms): queued at once, newest first; otherwise held
  (`mHeld`, one per requester) with a due time pushed back by each call.
  `TickAll()` (every loader still registered, kept alive during its tick)
  queues the held requests due. `ForgetRequester()` drops a table's held
  and queued requests and its calm time. `Stop()` drops the held ones.
- `SetFetchedNotify()`: posted after every batch of `Request` or
  `RequestDraw` fetched (no waited request in it, not a load's), load or
  not; never for a batch not sent (the redraw would ask again, and fail
  again, without end). It replaces step 5's `eLoadBatch` for a request
  batch during a load (the load's trace still counts it as a row request).
  Until step 2 connects it, rows fetched by a request during a load are
  redrawn at the load's next batch.
- Trace: `draw request ... at once` / `after the view was calm`.
- Tests: `TestDrawRequests` (at once when calm; a burst, only its last
  sent once calm; a queued request replaced; two tables; a table
  forgotten; stopped), `TestFetchedNotify` (a request's batch, not a
  waited one's, not a load's, not one not sent); `TestLoadRequestRedraw`
  updated (99 checks).

#### Implementation, step 2 (with step 4) (2026-12-22)

- `CMbox::RequestCacheRows(requester, first_row, last_row)`: with the
  loader in use, `RequestDraw` from the first row's message for the span
  (false without the loader: the caller fetches as before; true and
  nothing asked for a placeholder of a thread or the loader stopped);
  `ForgetCacheRequester()`.
- The loader's fetched notification set when the loader is created, by
  the open state's load object (a weak pointer: gone with the open state):
  `OnRowsFetched` → the views' hook with `eRowsFetched`, then
  `ApplyDeferredSort()` as the fallback when no view applied it.
- The deferred re-sort: the loader marks a plan nobody waits for
  (`SPlan::mBackground`), the backend passes it (`SFetchPlan::mDeferSort`),
  `FinishFetch` then sets `SSortLoad::mSortDeferred` instead of sorting
  (not during a load: nothing is sorted then); `ApplyDeferredSort()` sorts
  if set (not during a load); `ReSort` clears it.
- The hook's names made neutral: `ELoaderEvent`, `LoaderNotify`,
  `SetLoaderNotify`, the views' `InstallLoaderNotify` / `LoaderEvent` (the
  load's events keep their names).
- The views (step 4, done here: without it the fallback would re-sort
  without keeping the selection): `eRowsFetched` keeps each view's
  selection without scrolling, applies the deferred sort, then resets the
  table if sorted (else redraws it) and updates the toolbar.
- `CMailControl::SpendTime` runs `CMboxEnvelopeLoader::TickAll()` each time
  (it returns at once for a stopped loader or while a batch runs).
- During a sort's load, a request's batch now gives `eRowsFetched` (a redraw;
  the status is set again by the load's own next batch).

#### Implementation, step 3 (2026-12-22)

- `CMailboxTable::DrawRow`: a row without envelope in a mailbox using the
  loader is drawn by `DrawPlaceholder` ("Loading..." in grey in the subject
  or thread column, the number in the `#` column, its selection; the string
  `UI::Mailbox::Loading`, the English text when the installed resources
  predate it) and noted (`mDrawMissing`); it never waits. Without the
  loader: the synchronous fetch and the busy loop as before.
- `Draw`: after its rows, if one was a placeholder, `RequestMissingRows()`
  scans the rows in view (the aperture, not only those redrawn) and asks
  `CMbox::RequestCacheRows(this, first, last)` once.
- The table keeps the loader it asked as a weak pointer (`mDrawLoader`):
  `SetMbox` (another mailbox or none) and the destructor make it forget the
  table's requests. Not through the old mailbox: the view closes it before
  `SetMbox(NULL)`, and a close may delete it.
- `CMbox::RequestCacheMessage` (step 5 of C5) and `ForgetCacheRequester`
  (step 2) removed: no caller left.
- Known: a batch not sent clears its empty caches and notifies nothing (no
  loop): its rows stay placeholders until the next redraw asks again.

#### Step 5 and live check (2026-12-22)

- Timing lines: those of steps 1–3 (`loader draw request ... at once` /
  `... after the view was calm`, then the request's `loader capture`); no
  more needed.
- `tmp/LIVE-TESTS.md`, section AB (11 checks): done by the developer
  2026-12-22, all as expected (fast scroll, Page Down, the selection, a
  server-sorted mailbox, the "current sort" answer, tabs, preferences, a
  sort's load, without the loader, a local mailbox); the timing log was not
  on, so no figures. Everyday use goes on.
- Left for C7: previewing, opening, replying to or flagging a message whose
  row is still a placeholder waits for it (`CMailboxTableCommon.cpp`'s
  preview path, the commands). Left for C8: the mailbox's opening.

### 10.13 C8 analysis: the mailbox's opening off the main thread (2026-12-22)

#### What blocks today

`CMbox::Open` (holding `mbox_lock` for the whole opening) does on the main
thread, waiting for the server at each step:
1. the connection's logon, unless C1's connector prepared one;
2. `SELECT` / `EXAMINE` (with `QRESYNC` or `CONDSTORE`), through
   `CMboxProtocol::OpenMbox` → `SetCurrentMbox` (which sets the current
   mailbox before sending) → `CIMAPClient::_SelectMbox`;
3. `DoInitialSearch`: `SEARCH [RETURN (ALL)] UNSEEN` and `SEARCH DELETED`
   (`_SearchMbox`, results through the member `mCurrentResults`);
4. `DetermineAllowedFlags`: `MYRIGHTS` (servers with ACL, not read-only);
5. `ProcessCheckMbox` (no network).
Normally 0.15–0.5 s for 2–4; on a bad network each can freeze the window
for seconds (28 s in the network test of 2026-12-21, a SEARCH).

#### Why not simply on a thread

- Mailbox state changes only on the main thread (C2): the parser writes
  into the current mailbox, so answers can be read on a thread but must be
  applied on the main thread.
- C3's capture refuses unless the mailbox is already current
  (`CaptureForMbox`, `CMboxProtocol.cpp:2911`); its replay is generic
  (before the next command, or at idle), running only the parser.
- After their command, `_SelectMbox` (READ-ONLY / READ-WRITE and
  `[URLMECH]` from the tagged line, `HandleSelectCreate` on NO with its
  dialog, the search state and IDLE reset), `_SearchMbox` (results through
  `mCurrentResults`) and `_MyRights` (`mTargetMbox`) do work a generic
  replay skips (the rule of 10.9 part 3 excludes them).

#### Design (decided 2026-12-22): a prepared opening

The only sound way found (an asynchronous `CMbox::Open` with an "opening"
state would change every caller and reverse C1's decision; a second parser
for these answers would drift from the first): C1's connector prepares the
opening, the main thread's opening runs unchanged on stored answers.

1. **In the background** (the connector's job, the account's "mailbox
   logon" thread): after the logon (or with a free connection already
   logged on), under the connection's lock, `SELECT`, the two `SEARCH`es
   and `MYRIGHTS` (when the account uses ACLs) are sent, their lines built
   from a snapshot taken on the main thread when the opening is deferred
   (the mailbox's name, `QRESYNC` data: UIDVALIDITY, HIGHESTMODSEQ, known
   UIDs), and their answers stored unread, in order, in a per-connection
   slot of their own (not C3's pending answers: neither `INETStartSend`'s
   replay-first nor the idle tickle touches them). Nothing of the mailbox
   or the connection's current mailbox is changed there.
2. **On the main thread**, `CMbox::Open` runs as today; a command whose line
   equals the next stored one (tag aside) takes its stored answer instead of
   the network ("answered from storage": nothing sent, the stored tag used,
   the answer processed by `INETProcess` as if read from the socket), so
   every step after the command runs unchanged. A line that differs (the
   state changed meanwhile; `MYRIGHTS` not sent when read-only) drops what
   is left: the commands go to the network, as today.
3. **Every main-thread opening is prepared** (decided): `Defer` runs the job
   also when a free connection is logged on (today the opening then runs at
   once), and for the 3-pane preview's opening. Openings off the main
   thread (search threads, SMTP, synchronisation, playback) stay
   synchronous.
4. **Failures in the background** (decided): a refused `SELECT` (missing
   mailbox) stores nothing more: the opening runs live on the main thread,
   with the "create it?" question as today; a network error makes the
   opening fail without a freeze: its message for a window opened by the
   user, the missed-tab mechanism for a tab restore.
5. **Until taken**, a connection holding stored answers is not tickled
   (no `NOOP`, no IDLE), not lent to another opening, and its answers are
   dropped when it is given back or closed.

#### Left as is

- Openings off the main thread (search threads, SMTP, synchronisation).
- After the opening, still synchronous on the main thread, one command each,
  usually short: a server-side sort (`SORT`/`THREAD`, e.g. Flytrace), a
  saved search view, the first new message's fetch (`InitPos`), the "open
  mailbox" filters; `OpeningMbox`'s deselect on the account's main
  connection (only when it had this mailbox selected). A possible follow-up
  once the prepared opening works.
- The recovery's synchronous reconnect inside a failing command (only
  reached by a live command now).

#### Interactions to check

| Case | What happens |
|---|---|
| the mailbox closed or its tab closed before the opening takes the connection | the job's result dropped, the connection's answers dropped, the connection back to the cache |
| new mail between the capture and the opening | its untagged answers wait in the socket, read by the next command after the opening (the mailbox then current) |
| a message read elsewhere meanwhile | the stored SEARCH is a little stale; the next mail check corrects it |
| tab restore holding connections | the answers wait (no tickle meanwhile); a long wait: the same staleness |
| logoff, quit, account removed | the connector's `Stop`: jobs aborted, connections closed (C1) |
| the mail check thread | waits for `mbox_lock` as today (the opening is short now) |

#### Steps

1. The client: the stored-answers slot, the capture of a command list
   without a current mailbox, "answered from storage" in `INETStartSend` /
   `INETFinishSend` (exact line match, else the slot dropped); tests on
   recorded sessions (`stored-answer-test`).
2. The connector: the snapshot at `Defer`, the job's capture after the
   logon, its outcomes (prepared with answers, prepared without, failed),
   `Defer` for every main-thread opening, no tickle for a connection
   holding answers, answers dropped on release.
3. `CMbox::Open` and the callers: the failure path (message, missed tab),
   the preview's opening through `Defer`.
4. Timing lines (prepared, answered from storage, fallbacks),
   `LIVE-TESTS.md`, implementation notes.

Effort: about 4–6 days with the tests.

#### Implementation, step 1 (2026-12-22)

- `CINETClient::INETPrepareCommands(commands, status, stored)` (off the
  main thread, the protocol's lock held): each command line sent through
  C3's capture (`INETCapture`), its answer stored unread in a queue of its
  own (`mPrepared`, under its lock) only if it ended OK
  (`CStoredAnswer::IsTaggedOK`); stops at the first refusal
  (`ePreparedRefused`) or error (`ePreparedFailed`); its time and status
  ended at once ("(prepared)"). `INETHasPreparedAnswers`,
  `INETDropPreparedAnswers` (called with C3's drops: `Open`, `Close`, the
  recovery's reconnect).
- Answered from storage: `INETStartSend` (main thread, not capturing,
  prepared answers waiting) starts collecting the command's text
  (`mCheckPrepared`, `mCheckText`; `SendString` writes through
  `WriteCommandText`); at its end (`INETSendString(NULL)`),
  `INETAnswerPrepared` compares it with the next prepared command (its tag
  aside): the same → the stored answer processed by `INETProcess` under its
  stored tag (as C3's replay), nothing sent, timed "(answered from
  storage)"; another → the text sent, every prepared answer dropped. A
  literal in the command (it needs the server) sends the text collected
  and drops them; a failure before the end drops them too.
- Test: `IsTaggedOK` (`stored-answer-test`, 67 checks). The collecting
  path itself needs a connection: checked live with step 2.

#### Implementation, step 2 (2026-12-22)

- The texts: `_SelectMbox`, `_SearchMbox` and `_MyRights` send their text
  through `SendSelectText` / `SendSearchText` / `SendMyRightsText` (plain
  values: the name, examine, UIDVALIDITY/HIGHESTMODSEQ and the known UIDs;
  the search item; the name), the bytes sent unchanged.
  `CINETClient::INETCollectText(pieces, text)` runs such a function
  collecting its pieces (nothing sent nor logged; a literal: not
  preparable), so the preparation builds the same text by the same code.
- `CIMAPClient::PrepareOpening(data)` (virtual in `CMboxClient`, nothing
  prepared by default): the SELECT; then, as `CMbox::Open` does, the two
  SEARCHes if the stored SELECT answer has messages (`* n EXISTS`,
  `INETPreparedSelectInfo`), and MYRIGHTS if the account uses ACLs and the
  answer was not READ-ONLY. Returns: the SELECT stored (perhaps more),
  nothing stored, or failed.
- `CMboxProtocol::PrepareOpening(data, stop)` (public, with
  `SOpeningData` and `HasPreparedAnswers`): the lock waited for while not
  stopped, as `CaptureForMbox`; a stop then aborts the connection.
- `CMboxConnector`: `Defer` fills the snapshot (name, select, UIDVALIDITY,
  HIGHESTMODSEQ, ACLs) and no longer opens at once when a free connection is
  logged on (its `reserve` parameter removed); the job logs on if needed,
  then prepares (timed: `mailbox opening prepared (background)`); a failed
  preparation is handled as a failed logon until step 3.
- `CINETProtocol::SpendTime` does not tickle a connection holding prepared
  answers; `EndConnection(conn, false)` (a connection freed) drops them.

Live test (2026-12-22): Microsoft's INBOX answered from storage; GMail's and
Flytrace's not. `CMbox::Open` calls `Logon()` on the prepared connection, and
`CMboxProtocol::Logon` sent the delimiter discovery (`LIST "" ""`) at every
call while the account's delimiter is unknown, before the `SELECT`: the
prepared order broken, every answer dropped. Fixes:
- the discovery only at a real logon (a connection logged on already asked
  at its logon);
- `StSuspend`'s job made again keeps the opening's snapshot;
- diagnostics (timing log): `prepared answers dropped` (why, the command
  sent, in full only when its first word is a prepared command's, the one
  expected, how many dropped); `hierarchy delimiter answered` (the server's
  answer to the discovery) and `hierarchy delimiter unknown` (still unknown
  after it: GMail's and Flytrace's delimiter is asked at each logon, why to
  be seen).

Second live test (2026-12-22): GMail's and Microsoft's INBOX answered from
storage. Flytrace's not: `SELECT INBOX (QRESYNC (uidv modseq))` sent,
`SELECT INBOX (CONDSTORE)` prepared: the mail check's STATUS gave the
mailbox its UIDVALIDITY/HIGHESTMODSEQ between the deferral and the opening.
No delimiter answer at all: with LIST-EXTENDED, the discovery was sent with
RETURN options, and these servers then take "" as a mailbox name. Fixes:
- `_SelectMbox`: while this mailbox's prepared SELECT is the next prepared
  command (`UsePreparedOpening`, `INETNextPreparedCommand`), and no message
  is known, the SELECT is sent with the values it was prepared with
  (`mPreparedOpening`): it was really sent with them, and its answer is the
  server's to them (they only resync messages the client holds: none at an
  opening);
- `_FindAllMbox(NULL)` (the discovery): the plain `LIST "" ""`, without
  RETURN options, and leaving `mListStatusDone` alone (it got no statuses).

Third live test (2026-12-22): the three INBOXes answered from storage.

#### Implementation, step 3 (2026-12-22)

Decided the same day: a network failure in the background opens nothing and
is not tried again on the main thread (it would freeze there for the same
timeouts); a tab missed so is tried again later.

- Held alerts: the job's connection holds its error alert instead of
  showing it (`CINETClient::INETHoldAlerts`, `INETShowAlert`,
  `INETTakeHeldAlert`; `CINETProtocol::HoldErrorAlerts`,
  `TakeHeldErrorAlert`), replacing `SetNoErrorAlert` there: the alert shown
  after a network failure is the one the opening on the main thread would
  have shown.  Three alerts built directly (the PRECIS error; the
  "unknown error" of the `ExceptionCode` overload, from the connect and
  the logon) ignored the old switch
  and were shown from the thread, then again by the opening that followed:
  now held as the others.  A connection back in the cache holds nothing
  (`NewConnection`).
- Classification on the job's thread: `CLogonRetry::IsNetworkError` on the
  exception of the logon or of a prepared command, or an OAuth2 token
  request without network (`CINETClient::LogonFailedWithoutNetwork`).  A
  prepared command lost so: `ePreparedLost` / `eOpeningLost` (its alert
  built, held, its answers dropped).
- `CMboxConnector::Defer(mbox, open, network_failed)`: after a network
  failure each opening's `network_failed(show_error)` is called, then
  `open(nullptr)`; without a handler (an opening the user asked for) the
  held alert is shown, once for all the openings.  Other failures: as
  before (the usual opening on the main thread shows the error or asks).
- The tab restore's handler (`DeferTabEntries`): the tab skipped, those
  after it not held up; `CMailAccountManager::TabMissedWithoutNetwork`
  marks it missed and hands a step to `CLogonRetry::StepFailed`: a second
  kind of entry, with the starts' pauses, wording, `NetworkBack` and 30
  minutes; each try re-adds the account's missed tabs (`RestoreTabsOf`);
  over when no connection of the account is being made any more ("restored"),
  or when the account logs off (its next logon restores them); the last
  failure shows the alert.  A skipped tab can be added again while its
  restore runs (`AppendTabEntries`).
- One "latest opening" per view (`CMailboxView::NewOpenRequest`,
  `IsLatestOpenRequest`): the preview (replacing its own counter),
  `RecycleDeferred` (the "next unread mailbox" rollover, a search shown in
  a view, a mailbox dropped on a view), the 3-pane's mailbox at start
  (`SetStaticItems`); `ViewMbox` and `Recycle` take a number too, so a
  direct opening cancels one waiting.
- Left synchronous: the message window's rollover to the next mailbox
  (`CMessageViewCommon`, `CMessageWindowCommon`): it selects the next
  unread message in the mailbox just opened; deferring it means reworking
  that flow.  The preview's logon of an account logged off (section 9).
- Known limit: a tab's try whose restore ended meanwhile (the view closed,
  or its tabs restored anew) is reported "restored" without being so; the
  restore that replaced it handles the tab.

#### Implementation, step 4 (2026-12-22)

- Timing lines: `mailbox logon (background)` names the mailbox;
  `mailbox opening deferred` gives each job's outcome (ready; no network,
  the error shown or left to a tab's retry; not logged on or preparation
  failed, tried again on the main thread; stopped; the mailbox gone; a
  sign-in cancelled) and its number of openings; `mailbox opening dropped`
  when a later opening in the view replaced it; the tabs' tries as
  `logon retry <account>, saved tabs: ...`.
- `tmp/LIVE-TESTS.md` AC: normal openings, rapid previews, recycles, the
  network cut while opening and at start, the missed tabs coming back.

## 11. Risks and open points

- **C++20 switch (H0):** JX 2.5 and ACE are 2005-era code; C++20 changes
  (comparison operators, `char8_t`, removed volatile uses) may need fixes in
  bundled code. To be measured before anything else.
- **stdexec maturity:** it tracks a moving standard and its API changes; a
  report exists of build errors with GCC 14 on Ubuntu 24.04 (stdexec issue
  1389). Mitigation: a pinned commit, the `mx::` header, the H1 test.
- **Compile time:** stdexec is a large header-only library. It is included
  only by the `.cpp` files that use it, never in `Mulberry_Prefix.h`.
- **Differences between stdexec and the final standard:** names and
  locations may differ (`sync_wait`, the scopes, `task`). `MxExecution.h`
  holds all the mapping; code uses C++26 names only.
- **Deadlocks:** `sync_wait` on the main thread (R5), and `WaitPumping`
  re-entering code that waits again (2.4b already refuses a nested call; the
  same rule stays). `MainLoop` asserts it is not waited on from the main thread.
- **Debugging:** sender chains have deep template stacks. Small named
  functions in the chains, and the helpers of section 4, keep them readable.
- **Lifetime:** lambdas capturing raw pointers to windows (`CMailboxView*`) stay
  valid only with the existence checks until views own scopes (6.1).

- **The caching model (noted 2026-12-28, to plan):** how mail, contacts and
  calendars are kept locally (the disconnected caches, a calendar's or an
  address book's cache primary or not, what is read at an opening, what a
  check synchronises) needs a complete review.  A large piece of work, to be
  planned on its own; the later items of 9.8 (step 6, the slow sync's names
  and timezones, the web calendar read at each check) belong to it.

## 12. Why not Async++ or toolkit facilities

- **Async++** (Amanieu/asyncplusplus, `libasync++`, MIT): tasks with `then`
  continuations, `when_all`/`when_any`, `shared_task`, custom schedulers,
  cooperative cancellation only. Its last release is v1.2 (August 2022); fixes
  for data races and memory corruption in `when_any` were merged in
  August–September 2026 but are not released. FreeBSD packages v1.2; Debian
  has no package. Most of the readability gain over today's task classes
  comes from lambdas, which C++26 senders give as well, and its model
  (eager futures) is different from C++26's (lazy senders), so code written
  for it would be rewritten again for the standard.
- **Toolkit facilities** (Qt's `QFuture`/`QtConcurrent`, FLTK's `Fl::awake`):
  they would tie core code to the toolkit (decision 1) and be replaced at each
  toolkit change. Only the adapter of 4.1 uses them.

## 13. Sources

- C++26 execution library: https://en.cppreference.com/w/cpp/execution.html
- P2300 `std::execution`: https://wg21.link/P2300
- NVIDIA stdexec: https://github.com/NVIDIA/stdexec ; stdexec issue on GCC 14:
  https://github.com/NVIDIA/stdexec/issues/1389
- beman.execution: https://github.com/bemanproject/execution ; beman.task:
  https://github.com/bemanproject/task
- GCC 16 changes: https://gcc.gnu.org/gcc-16/changes.html
- Async++: https://github.com/Amanieu/asyncplusplus
