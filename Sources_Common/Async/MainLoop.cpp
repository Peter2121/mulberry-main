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

#include "MainLoop.h"

namespace mulberry::async
{

MainLoop::MainLoop()
	: mHead(nullptr), mTail(nullptr), mFinished(false), mMainThread(std::this_thread::get_id())
{
}

MainLoop::~MainLoop()
{
	// Nothing may be left waiting: its receiver would never complete
	Finish();
}

void MainLoop::SetWakeup(std::function<void()> wakeup)
{
	std::lock_guard<std::mutex> guard(mLock);
	mWakeup = std::move(wakeup);
}

void MainLoop::AttachToThisThread()
{
	mMainThread = std::this_thread::get_id();
}

bool MainLoop::InMainThread() const
{
	return mMainThread.load() == std::this_thread::get_id();
}

void MainLoop::Push(OperationBase* operation)
{
	std::function<void()> wakeup;
	{
		std::lock_guard<std::mutex> guard(mLock);
		if (!mFinished)
		{
			operation->mNext = nullptr;
			if (mTail != nullptr)
				mTail->mNext = operation;
			else
				mHead = operation;
			mTail = operation;
			wakeup = mWakeup;
			operation = nullptr;
		}
	}

	// A finished loop takes nothing more: stopped at once
	if (operation != nullptr)
		operation->Stop();
	else if (wakeup)
		wakeup();
}

std::size_t MainLoop::Poll()
{
	// The operations queued so far; those queued meanwhile wait for the next
	// call, so a poll always ends
	OperationBase* queued;
	{
		std::lock_guard<std::mutex> guard(mLock);
		queued = mHead;
		mHead = mTail = nullptr;
	}

	std::size_t count = 0;
	while (queued != nullptr)
	{
		OperationBase* next = queued->mNext;		// the operation may be destroyed by its completion
		queued->Run();
		queued = next;
		++count;
	}
	return count;
}

void MainLoop::Finish()
{
	OperationBase* queued;
	{
		std::lock_guard<std::mutex> guard(mLock);
		mFinished = true;
		queued = mHead;
		mHead = mTail = nullptr;
	}
	while (queued != nullptr)
	{
		OperationBase* next = queued->mNext;
		queued->Stop();
		queued = next;
	}
}

bool MainLoop::IsFinished() const
{
	std::lock_guard<std::mutex> guard(mLock);
	return mFinished;
}

MainLoop& Main()
{
	static MainLoop sMain;
	return sMain;
}

MainLoop& MainWhenFree()
{
	static MainLoop sMainWhenFree;
	return sMainWhenFree;
}

} // namespace mulberry::async
