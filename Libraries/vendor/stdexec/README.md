# stdexec, bundled for Mulberry

NVIDIA's reference implementation of C++26 `std::execution`
(https://github.com/NVIDIA/stdexec), Apache License 2.0 with LLVM exceptions
(`LICENSE.txt`). Header-only. Used through `Sources_Common/Async/MxExecution.h`
and the `mx::` namespace only (ASYNC-HARMONIZATION-PLAN.md, task H1).

**Temporary copy** (decided 2026-12-01), until stdexec 0.12 is released: then
this folder is replaced by the release (as a submodule or a fresh copy), and
the fixes below are checked to be part of it.

## What is here

- `include/stdexec` and `include/exec` of release **v0.11.0**
  (commit fc5937a5, 2026-11-11), nothing else of the repository;
- five later upstream fixes applied on top, listed below; their exact
  difference from v0.11.0 is `mulberry-fixes.diff`.

| Upstream commit | Fix | Applied |
|---|---|---|
| 93e4980e (#2474) | `task`: `co_return {};` was turned into "stopped" | cleanly |
| 5b8b9f3c (#2535) | `spawn_future`: use-after-free during reentrant cancellation | cleanly (its test registered by hand) |
| bc21d484 (#2549) | data race when stealing from `exec::bwos::lifo_queue` (the default backend of `parallel_scheduler`) | cleanly |
| 8078677a | compile error in the `unstoppable_token` concept | by hand (the concept only) |
| 867c7db0 | `sync_wait` forwards its error perfectly | cleanly |

## Checked on FreeBSD 15.1, g++14, `-std=gnu++20` (2026-12-01)

- Mulberry's test (`gmake -C Linux check-mx-execution`) passes, without
  warnings.
- stdexec's own tests built from this tree: `test.stdexec` 672 of 673 test
  cases pass; `test.exec` 473 of 473 pass (built without `test_function.cpp`,
  see below), including the new reentrant cancellation tests of
  `spawn_future`.

Known problems, already in unpatched v0.11.0 on FreeBSD (not caused by the
fixes):

- the test "let_error can be used to produce values (error to value)" fails:
  an exception rethrown inside `let_error` is not caught as `std::exception`;
- `include/exec/function.hpp` does not compile: FreeBSD's `<sys/cdefs.h>`
  defines a macro `__noexcept`. Mulberry does not use `exec::function`.

## Upgrading

Copy `include/stdexec`, `include/exec` and `LICENSE.txt` of the new release,
check that each fix above is in it (or apply `mulberry-fixes.diff`), and run
`gmake -C Linux check`.
