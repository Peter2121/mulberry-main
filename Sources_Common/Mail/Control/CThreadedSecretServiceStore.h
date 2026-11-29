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

// The system keyring off the calling thread (OAUTH2-PLAN.md, task 2.4b),
// without Mulberry dependencies.  A Secret Service call may wait for the
// user at the provider's prompt (KeePassXC's unlock window, up to the prompt
// time limit): each call runs on a worker thread, and the calling thread
// meanwhile runs a pump function about every 50 ms, which keeps its user
// interface alive.  When the pump returns true, the wait is cancelled: the
// prompt is dismissed and the call ends as eCancelled.
//
// Calls are serialised.  A call made from the thread that is already
// waiting (an event handled by the pump) is refused at once (eFailed,
// "busy"), instead of waiting for itself.

#ifndef __CTHREADEDSECRETSERVICESTORE__MULBERRY__
#define __CTHREADEDSECRETSERVICESTORE__MULBERRY__

#include "CSecretServiceStore.h"

#include <atomic>
#include <functional>
#include <memory>
#include <mutex>
#include <thread>

class CThreadedSecretServiceStore : public CSecretStore
{
public:
	// Returns true to cancel the call being waited for
	typedef std::function<bool()> PumpFunction;

	CThreadedSecretServiceStore(std::unique_ptr<CSecretServiceStore> store, const PumpFunction& pump);
	virtual ~CThreadedSecretServiceStore();

	bool IsAvailable();
	virtual bool Get(const std::string& key, std::string& value) const;
	virtual bool Set(const std::string& key, const std::string& value);
	virtual bool Remove(const std::string& key);
	bool ListKeys(std::vector<std::string>& keys);
	bool Exists(const std::string& key, bool& found);
	bool IsLocked(bool& locked);
	bool UnlockKeyring();

	// Of the last call made through this object
	CSecretServiceStore::EError GetLastError() const
	{
		return mError;
	}
	const std::string& GetLastErrorMessage() const
	{
		return mErrorMessage;
	}
	// The session's algorithm after the last call (encrypted or "plain")
	const std::string& GetSessionAlgorithm() const
	{
		return mSessionAlgorithm;
	}

	// Calls made so far by the pump while waiting (tests)
	unsigned long GetPumpCount() const
	{
		return mPumps;
	}

private:
	std::unique_ptr<CSecretServiceStore>	mStore;
	PumpFunction							mPump;
	mutable std::mutex						mLock;			// one call at a time
	mutable std::atomic<std::thread::id>	mWaiting;		// the thread waiting for a call
	mutable std::atomic<bool>				mCancel;
	mutable CSecretServiceStore::EError		mError;
	mutable std::string						mErrorMessage;
	mutable std::string						mSessionAlgorithm;
	mutable unsigned long					mPumps;

	// Runs the call on a worker thread, pumping until it is done
	bool Run(const std::function<bool()>& call) const;
};

#endif
