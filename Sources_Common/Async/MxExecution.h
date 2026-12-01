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

// C++26 std::execution for Mulberry (ASYNC-HARMONIZATION-PLAN.md, task H1).
//
// The only place that names the implementation: today NVIDIA's stdexec
// (Libraries/vendor/stdexec), later the standard library's <execution>.
// Mulberry code includes this header and writes mx::<C++26 name> only:
// mx::run_loop, mx::when_all, mx::counting_scope, mx::spawn,
// mx::this_thread::sync_wait...  Names of stdexec's extensions (exec::) are
// not used.  When GCC provides <execution>, only this header changes.
//
// Not in C++26, so not to be used: split (removed by P3682), ensure_started,
// start_detached.

#ifndef __MXEXECUTION__MULBERRY__
#define __MXEXECUTION__MULBERRY__

// parallel_scheduler's backend compiled with the headers (stdexec needs
// either this or its library; without, get_parallel_scheduler() crashes)
#ifndef STDEXEC_PARALLEL_SCHEDULER_HEADER_ONLY
#define STDEXEC_PARALLEL_SCHEDULER_HEADER_ONLY 1
#endif

#include <stdexec/execution.hpp>

namespace mx
{
	using namespace ::stdexec;			// later: using namespace std::execution;

	// In C++26, sync_wait is std::this_thread::sync_wait
	namespace this_thread
	{
		using ::stdexec::sync_wait;
		using ::stdexec::sync_wait_with_variant;
	}
}

#endif
