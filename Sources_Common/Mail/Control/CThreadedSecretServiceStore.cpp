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

#include "Blocking.h"
#include "WaitPumping.h"

#include <chrono>
#include <exception>

namespace async = mulberry::async;

namespace
{

// The store this thread is waiting for (a call made meanwhile by its pump,
// on the same thread: refused)
thread_local const CThreadedSecretServiceStore* tWaitingFor = nullptr;

// How often the wait for another thread's call looks at its stop
const std::chrono::milliseconds cLockInterval(50);

} // namespace

CThreadedSecretServiceStore::CThreadedSecretServiceStore(std::unique_ptr<CSecretServiceStore> store,
	const PumpFunction& pump)
	: mStore(std::move(store)), mPump(pump), mPumps(0), mError(CSecretServiceStore::eNone)
{
}

CThreadedSecretServiceStore::~CThreadedSecretServiceStore()
{
	// A call still running would be waited for by its caller: none can be
	// running once the owner destroys this object
}

CSecretServiceStore::EError CThreadedSecretServiceStore::GetLastError() const
{
	std::lock_guard<std::mutex> lock(mResultLock);
	return mError;
}

std::string CThreadedSecretServiceStore::GetLastErrorMessage() const
{
	std::lock_guard<std::mutex> lock(mResultLock);
	return mErrorMessage;
}

std::string CThreadedSecretServiceStore::GetSessionAlgorithm() const
{
	std::lock_guard<std::mutex> lock(mResultLock);
	return mSessionAlgorithm;
}

void CThreadedSecretServiceStore::SetResult(CSecretServiceStore::EError error, const std::string& message) const
{
	std::lock_guard<std::mutex> lock(mResultLock);
	mError = error;
	mErrorMessage = message;
}

bool CThreadedSecretServiceStore::Run(const std::function<bool(std::stop_token)>& call) const
{
	// A call from a thread already waiting for this store (made by its pump):
	// refused
	if (tWaitingFor == this)
	{
		SetResult(CSecretServiceStore::eFailed, "busy: the system keyring is already waited for");
		return false;
	}
	struct StWaiting
	{
		const CThreadedSecretServiceStore*	mPrevious;
		explicit StWaiting(const CThreadedSecretServiceStore* store) : mPrevious(tWaitingFor) { tWaitingFor = store; }
		~StWaiting() { tWaitingFor = mPrevious; }
	} waiting(this);

	// On the helper thread: another thread's call first (the pump runs
	// meanwhile), then this one, unless stopped meanwhile; its outcome kept
	// by the function itself (Blocking drops a result when stopped: a call
	// that succeeded, a Set written, stays a success)
	bool ok = false;
	try
	{
		async::WaitPumping(async::Blocking([this, &call, &ok](std::stop_token stop)
		{
			std::unique_lock<std::timed_mutex> lock(mLock, std::defer_lock);
			while (!lock.try_lock_for(cLockInterval))
			{
				if (stop.stop_requested())
					break;
			}
			if (stop.stop_requested())
			{
				SetResult(CSecretServiceStore::eCancelled, "cancelled");
				return;
			}
			ok = call(stop);
			std::lock_guard<std::mutex> result(mResultLock);
			mError = mStore->GetLastError();
			mErrorMessage = mStore->GetLastErrorMessage();
			mSessionAlgorithm = mStore->GetSessionAlgorithm();
		}), [this]()
		{
			++mPumps;
			return mPump ? mPump() : false;
		});
	}
	catch (const std::exception& ex)
	{
		SetResult(CSecretServiceStore::eFailed, std::string("internal error: ") + ex.what());
		return false;
	}
	return ok;
}

bool CThreadedSecretServiceStore::IsAvailable()
{
	return Run([this](std::stop_token) { return mStore->IsAvailable(); });
}

bool CThreadedSecretServiceStore::Get(const std::string& key, std::string& value) const
{
	std::string read;
	const bool found = Run([this, &key, &read](std::stop_token stop) { return mStore->Get(key, read, stop); });
	if (found)
		value = read;
	Wipe(read);
	return found;
}

bool CThreadedSecretServiceStore::Set(const std::string& key, const std::string& value)
{
	return Run([this, &key, &value](std::stop_token stop) { return mStore->Set(key, value, stop); });
}

bool CThreadedSecretServiceStore::Remove(const std::string& key)
{
	return Run([this, &key](std::stop_token stop) { return mStore->Remove(key, stop); });
}

bool CThreadedSecretServiceStore::Exists(const std::string& key, bool& found)
{
	bool result_found = false;
	const bool ok = Run([this, &key, &result_found](std::stop_token) { return mStore->Exists(key, result_found); });
	found = ok && result_found;
	return ok;
}

bool CThreadedSecretServiceStore::IsLocked(bool& locked)
{
	bool result_locked = false;
	const bool ok = Run([this, &result_locked](std::stop_token) { return mStore->IsLocked(result_locked); });
	locked = ok && result_locked;
	return ok;
}

bool CThreadedSecretServiceStore::UnlockKeyring()
{
	return Run([this](std::stop_token stop) { return mStore->UnlockKeyring(stop); });
}

bool CThreadedSecretServiceStore::ListKeys(std::vector<std::string>& keys)
{
	std::vector<std::string> listed;
	const bool ok = Run([this, &listed](std::stop_token stop) { return mStore->ListKeys(listed, stop); });
	if (ok)
		keys.swap(listed);
	return ok;
}
