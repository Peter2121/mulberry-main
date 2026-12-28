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

// CPasswordManagerSecretService: secrets in the system keyring (Secret
// Service: gnome-keyring, KeePassXC, KWallet), OAUTH2-PLAN.md task 2.4b.
// Each call runs on a worker thread; on the main thread Mulberry keeps
// handling its window events meanwhile (CMailControl::ProcessBusy), so a
// keyring's unlock prompt does not freeze it, and the user's cancel key
// dismisses that prompt.  Chosen at start by task 2.5: created inactive,
// looked at (Probe), possibly unlocked, then made the active manager.

#ifndef __CPASSWORDMANAGERSECRETSERVICE__MULBERRY__
#define __CPASSWORDMANAGERSECRETSERVICE__MULBERRY__

#include "CPasswordManager.h"

#include "CMailControl.h"
#include "CSecretStoreChoice.h"
#include "CThreadedSecretServiceStore.h"

#include <memory>

class CPasswordManagerSecretService : public CPasswordManager
{
public:
	CPasswordManagerSecretService();
	virtual ~CPasswordManagerSecretService() {}

	// What the system keyring shows, without unlocking anything (task 2.5):
	// NotAnswering (with the reason), MarkerFound, MarkerNotFound or Locked
	secretstore::SystemState Probe(cdstring& reason);
	// The provider's own unlock prompt: true when unlocked
	bool Unlock();
	// Writes the marker item (when the user chooses the system keyring); the
	// provider may ask to unlock first.  False, with the reason, otherwise.
	bool WriteMarker(cdstring& reason);
	// The session's algorithm, once connected (a copy: the threaded store's
	// calls may end on several threads)
	std::string GetSessionAlgorithm() const
	{
		return mStore->GetSessionAlgorithm();
	}

	// Makes it the active manager (none must be active): true, and the
	// manager is then owned by CPasswordManager
	static bool Activate(std::unique_ptr<CPasswordManagerSecretService>& manager);

	virtual cdstring Description() const
	{
		return "system";
	}

protected:
	virtual CSecretStore* GetStore() const
	{
		return mStore.get();
	}

	// CThreadedSecretServiceStore: one call at a time, the user interface
	// kept alive while waiting
	virtual bool StoreSerialisesCalls() const
	{
		return true;
	}

private:
	std::unique_ptr<CThreadedSecretServiceStore>	mStore;
	CBusyContext									mBusy;
};

#endif
