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

#include "CPasswordManagerSecretService.h"

#include "CAppIdentity.h"
#include "CTaskQueue.h"

CPasswordManagerSecretService::CPasswordManagerSecretService()
{
	mBusy.Start("System keyring");
	// Encrypted sessions only (the store's default).
	// TODO (after the GUI toolkit change, with the refactored preferences
	// dialog): a preference allowing the plain session as a fallback
	// (CSecretServiceStore::eSessionAuto), off by default.
	std::unique_ptr<CSecretServiceStore> store(new CSecretServiceStore(CAppIdentity::Get().name));

	// While a call waits: the main thread handles its events (and the
	// user's cancel key); other threads only wait.  Without the busy dialog
	// and its time limits (allow_cancel false): this wait has no busy scope
	// (StMailBusy) to remove the dialog afterwards, so it stayed on screen,
	// empty, blocking the periodic check; and its context, started with the
	// manager, made every wait after 5 minutes of running cancel at once.
	// The keyring's own prompt is what the user sees during a long wait.
	CBusyContext* busy = &mBusy;
	mStore.reset(new CThreadedSecretServiceStore(std::move(store), [busy]()
	{
		return CTaskQueue::sTaskQueue.InMainThread() && CMailControl::ProcessBusy(busy, false);
	}));
}

secretstore::SystemState CPasswordManagerSecretService::Probe(cdstring& reason)
{
	// Available: a session bus, a provider, a default collection, an
	// encrypted session
	reason = cdstring::null_str;
	if (!mStore->IsAvailable())
	{
		reason = mStore->GetLastErrorMessage().c_str();
		return secretstore::SystemState::NotAnswering;
	}

	// The marker, locked items included when the provider shows them
	bool found = false;
	if (!mStore->Exists(secretkeys::StoreMarker, found))
	{
		reason = mStore->GetLastErrorMessage().c_str();
		return secretstore::SystemState::NotAnswering;
	}
	if (found)
		return secretstore::SystemState::MarkerFound;

	bool locked = false;
	if (!mStore->IsLocked(locked))
	{
		reason = mStore->GetLastErrorMessage().c_str();
		return secretstore::SystemState::NotAnswering;
	}
	return locked ? secretstore::SystemState::Locked : secretstore::SystemState::MarkerNotFound;
}

bool CPasswordManagerSecretService::Unlock()
{
	return mStore->UnlockKeyring();
}

bool CPasswordManagerSecretService::WriteMarker(cdstring& reason)
{
	// No secret: what the item is for
	const std::string text = CAppIdentity::Get().name + " keeps its passwords and tokens in this keyring";
	if (mStore->Set(secretkeys::StoreMarker, text))
		return true;
	reason = mStore->GetLastErrorMessage().c_str();
	return false;
}

bool CPasswordManagerSecretService::Activate(std::unique_ptr<CPasswordManagerSecretService>& manager)
{
	if (sPasswordManager != NULL || !manager)
		return false;
	sPasswordManager = manager.release();
	return true;
}
