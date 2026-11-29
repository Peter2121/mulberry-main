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

#include "CThreadedSecretServiceStore.h"

#include <chrono>
#include <condition_variable>

namespace
{

const std::chrono::milliseconds cPumpInterval(50);

} // namespace

CThreadedSecretServiceStore::CThreadedSecretServiceStore(std::unique_ptr<CSecretServiceStore> store,
	const PumpFunction& pump)
	: mStore(std::move(store)), mPump(pump), mWaiting(std::thread::id()), mCancel(false),
	  mError(CSecretServiceStore::eNone), mPumps(0)
{
	mStore->SetCancelFlag(&mCancel);
}

CThreadedSecretServiceStore::~CThreadedSecretServiceStore()
{
	// A call still running would be waited for by its caller: none can be
	// running once the owner destroys this object
	mStore->SetCancelFlag(nullptr);
}

bool CThreadedSecretServiceStore::Run(const std::function<bool()>& call) const
{
	// A call from the thread already waiting (made by the pump): refused
	if (mWaiting.load() == std::this_thread::get_id())
	{
		mError = CSecretServiceStore::eFailed;
		mErrorMessage = "busy: the system keyring is already waited for";
		return false;
	}

	// Another thread's call first; the pump keeps running while waiting
	std::unique_lock<std::mutex> lock(mLock, std::defer_lock);
	while (!lock.try_lock())
	{
		if (mPump)
		{
			++mPumps;
			mPump();
		}
		std::this_thread::sleep_for(cPumpInterval);
	}

	mCancel = false;
	mWaiting = std::this_thread::get_id();
	std::mutex done_lock;
	std::condition_variable done_signal;
	bool done = false;
	bool result = false;
	std::thread worker([&]()
	{
		const bool ok = call();
		std::lock_guard<std::mutex> guard(done_lock);
		result = ok;
		done = true;
		done_signal.notify_one();
	});

	{
		std::unique_lock<std::mutex> wait(done_lock);
		while (!done)
		{
			done_signal.wait_for(wait, cPumpInterval);
			if (done || !mPump)
				continue;
			wait.unlock();
			++mPumps;
			if (mPump())
				mCancel = true;		// the store dismisses the prompt and returns
			wait.lock();
		}
	}
	worker.join();
	mWaiting = std::thread::id();

	mError = mStore->GetLastError();
	mErrorMessage = mStore->GetLastErrorMessage();
	mSessionAlgorithm = mStore->GetSessionAlgorithm();
	return result;
}

bool CThreadedSecretServiceStore::IsAvailable()
{
	return Run([this]() { return mStore->IsAvailable(); });
}

bool CThreadedSecretServiceStore::Get(const std::string& key, std::string& value) const
{
	std::string read;
	const bool found = Run([this, &key, &read]() { return mStore->Get(key, read); });
	if (found)
		value = read;
	Wipe(read);
	return found;
}

bool CThreadedSecretServiceStore::Set(const std::string& key, const std::string& value)
{
	return Run([this, &key, &value]() { return mStore->Set(key, value); });
}

bool CThreadedSecretServiceStore::Remove(const std::string& key)
{
	return Run([this, &key]() { return mStore->Remove(key); });
}

bool CThreadedSecretServiceStore::Exists(const std::string& key, bool& found)
{
	bool result_found = false;
	const bool ok = Run([this, &key, &result_found]() { return mStore->Exists(key, result_found); });
	found = ok && result_found;
	return ok;
}

bool CThreadedSecretServiceStore::IsLocked(bool& locked)
{
	bool result_locked = false;
	const bool ok = Run([this, &result_locked]() { return mStore->IsLocked(result_locked); });
	locked = ok && result_locked;
	return ok;
}

bool CThreadedSecretServiceStore::UnlockKeyring()
{
	return Run([this]() { return mStore->UnlockKeyring(); });
}

bool CThreadedSecretServiceStore::ListKeys(std::vector<std::string>& keys)
{
	std::vector<std::string> listed;
	const bool ok = Run([this, &listed]() { return mStore->ListKeys(listed); });
	if (ok)
		keys.swap(listed);
	return ok;
}
