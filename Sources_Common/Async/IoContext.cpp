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

#include "IoContext.h"

#include <pthread.h>
#if defined(__FreeBSD__)
#include <pthread_np.h>
#endif

namespace mulberry::async
{

namespace
{

void NameThisThread(const std::string& name)
{
#if defined(__FreeBSD__)
	::pthread_set_name_np(::pthread_self(), name.c_str());
#elif defined(__linux__)
	::pthread_setname_np(::pthread_self(), name.substr(0, 15).c_str());		// 16 bytes with the zero
#else
	(void) name;
#endif
}

} // namespace

IoContext::IoContext(std::string name)
	: mName(std::move(name)), mThread([this]()
	{
		NameThisThread(mName);
		mLoop.run();
	})
{
}

IoContext::~IoContext()
{
	mLoop.finish();
	mThread.join();
}

} // namespace mulberry::async
