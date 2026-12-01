# Coding notes

Rules for code written in Mulberry, and what to know when writing it. The
reasons are in the plans named in each section.

## Asynchronous code

*Since 2026-12-01 (ASYNC-HARMONIZATION-PLAN.md, section 2 for the rules and
their reasons, section 6 for worked patterns).* Every new piece of code
follows these rules; older code is converted by tasks H4–H10 of that plan.

### The model: C++26 `std::execution`, through `mx::`

- Asynchronous work is written as **senders**, started on a named
  **scheduler**, with **stop tokens** for cancellation and **async scopes**
  owning what is started. The implementation today is stdexec
  (`Libraries/vendor/stdexec`), later the standard library: code never names
  it.
- Include `Sources_Common/Async/MxExecution.h` and write `mx::` with the
  **C++26 name**: `mx::then`, `mx::when_all`, `mx::starts_on`,
  `mx::continues_on`, `mx::counting_scope`, `mx::spawn`,
  `mx::this_thread::sync_wait`... Never `stdexec::` or `exec::` (extensions,
  not in the standard).
- **Not in C++26, so not used:** `split` (removed by P3682),
  `ensure_started`, `start_detached`. Use `affine`, not the old name
  `affine_on`.
- No new `CTask...` class, no `new ...Task(...)->Go()`, no raw `std::thread`,
  `ACE_Thread::spawn` or `cdthread`, no `std::atomic<bool>*` cancel flag.
- New locks and threads are standard C++ (`std::mutex`,
  `std::condition_variable(_any)`, `std::jthread`, `std::atomic`), not ACE,
  `cdmutex` or `cdcond`.

### Where work runs (`Sources_Common/Async`, namespace `mulberry::async`)

| Need | Use |
|---|---|
| run something on the main thread (the user interface) | `PostToMain(fn)` (always queued) or `RunOnMain(fn)` (at once when already there), from the light header `MainThread.h`; or `mx::continues_on(Main().GetScheduler())` in a sender chain (`MainLoop.h`) |
| blocking work (sockets, D-Bus, files) | an `IoContext` (`IoContext.h`): `mx::starts_on(io.GetScheduler(), ...)` |
| a blocking library function in a sender chain | `Blocking([](std::stop_token stop) { ... })` (`Blocking.h`) |
| short CPU work (parsing, layout) | `mx::get_parallel_scheduler()`; never blocking work there |
| work that outlives the current call | `mx::spawn(work, scope.get_token())` in a scope: `AppScope()` (`AppScope.h`) for the application, later a window's or dialog's own |
| old synchronous code on the main thread that must wait | `WaitPumping(sender, pump)` (`WaitPumping.h`), transitional only |

Files that only post work include `MainThread.h`, which does not pull in
`std::execution` (it keeps big files fast to compile).

### Rules that the compiler or the runtime enforce

- **The main thread never blocks waiting for async work:** no `sync_wait`
  there (it would wait for itself). Start the work and continue in
  `continues_on(main)`; only a protocol or I/O thread may `sync_wait`. The
  one exception is `Shutdown()`, after the main loop is finished.
- **Spawned work must not fail** (C++26): `mx::spawn` refuses at compile time
  a sender that can complete with an error. Handle errors before spawning
  (`upon_error`, or a `noexcept` lambda that catches); a lambda that is not
  `noexcept` counts as one that may throw.
- **`sync_wait` needs a sender that can produce a value:** one that can only
  stop or fail is refused at compile time. It returns an optional, empty when
  the sender stopped, and rethrows an error.
- **Cancellation is cooperative.** Blocking functions take a
  `std::stop_token` and look at it (or register a `std::stop_callback` that
  closes the socket); senders read their receiver's token with
  `mx::read_env(mx::get_stop_token)`. A scope's `request_stop()` reaches all
  its work; a closed scope refuses new work (`spawn_future` completes as
  stopped).
- **Core code does not call the GUI:** no event pumping, dialogs, toolkit
  timers or toolkit "post to main thread" outside the GUI layer. Core code
  takes callbacks and stop tokens from the GUI layer (rule R6); the GUI
  adapter (`CPeriodicCheck` with JX) is the only place that polls the main
  loop.
- **A signal handler only sets an atomic flag;** a thread turns it into
  `request_stop()` (`std::stop_source` is not async-signal-safe). Example:
  `Libraries/OAuth2/tools/oauth2-tool.cpp`.

### Tests

Every helper of `mulberry::async` has a test without a GUI, run by
`gmake -C Linux check` (`mx-execution-test`, `async-test`). New asynchronous
code comes with such a test where it can be separated from the GUI.
