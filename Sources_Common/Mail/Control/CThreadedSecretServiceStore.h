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

// The system keyring off the calling thread (OAUTH2-PLAN.md, task 2.4b;
// ASYNC-HARMONIZATION-PLAN.md, task H4), without Mulberry dependencies.  A
// Secret Service call may wait for the user at the provider's prompt
// (KeePassXC's unlock window, up to the prompt time limit): each call runs
// on a helper thread (async::WaitPumping of async::Blocking), and the calling
// thread meanwhile runs a pump function about every 50 ms, which keeps its
// user interface alive.  When the pump returns true, stop is requested: the
// store dismisses the prompt and the call ends as eCancelled.
//
// Calls are serialised (one D-Bus connection), the wait for another thread's
// call pumped as well (a cancel there ends it at once: the call not made,
// eCancelled).  A
// call made from a thread already waiting for this store (an event handled by
// its pump) is refused at once (eFailed, "busy"), instead of waiting for
// itself.

#ifndef __CTHREADEDSECRETSERVICESTORE__MULBERRY__
#define __CTHREADEDSECRETSERVICESTORE__MULBERRY__

#include "CSecretServiceStore.h"

#include <atomic>
#include <functional>
#include <memory>
#include <mutex>
#include <stop_token>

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

	// Of the last call made through this object (copies: calls may end on
	// several threads)
	CSecretServiceStore::EError GetLastError() const;
	std::string GetLastErrorMessage() const;
	// The session's algorithm after the last call (encrypted or "plain")
	std::string GetSessionAlgorithm() const;

	// Calls made so far by the pump while waiting (tests)
	unsigned long GetPumpCount() const
	{
		return mPumps;
	}

private:
	std::unique_ptr<CSecretServiceStore>	mStore;
	PumpFunction							mPump;
	mutable std::timed_mutex				mLock;			// one call at a time (its helper thread holds it)
	mutable std::atomic<unsigned long>		mPumps;

	// The last call's outcome, under its own lock (never held across a wait:
	// a call refused by a waiting thread's pump writes it too)
	mutable std::mutex						mResultLock;
	mutable CSecretServiceStore::EError		mError;
	mutable std::string						mErrorMessage;
	mutable std::string						mSessionAlgorithm;

	// Runs the call on a helper thread, pumping until it is done; the call
	// takes the stop token the pump's cancel requests
	bool Run(const std::function<bool(std::stop_token)>& call) const;
	void SetResult(CSecretServiceStore::EError error, const std::string& message) const;
};

#endif
