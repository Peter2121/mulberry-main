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

// The stop of the work this thread runs (async plan 9.7, step 3), for the
// code deep inside it that waits without being handed a stop token: a
// prompt asked of the main thread (CTaskSync), an OAuth2 token request, the
// pause before a reconnect.  Set for its duration by the code that starts
// the work on the thread (a background logon); elsewhere a token that is
// never stopped.
//
//   async::StThreadStop scope(stop);
//   ... async::ThreadStop().stop_requested() ...

#ifndef __THREADSTOP__MULBERRY__
#define __THREADSTOP__MULBERRY__

#include <stop_token>

namespace mulberry::async
{

namespace detail
{
inline thread_local std::stop_token tThreadStop;
}

// This thread's work's stop (a copy)
inline std::stop_token ThreadStop()
{
	return detail::tThreadStop;
}

// Sets it while it exists (nested: the previous one back after)
class StThreadStop
{
public:
	explicit StThreadStop(std::stop_token stop)
		: mPrevious(detail::tThreadStop)
	{
		detail::tThreadStop = std::move(stop);
	}
	~StThreadStop()
	{
		detail::tThreadStop = std::move(mPrevious);
	}
	StThreadStop(const StThreadStop&) = delete;
	StThreadStop& operator=(const StThreadStop&) = delete;

private:
	std::stop_token	mPrevious;
};

} // namespace mulberry::async

#endif
