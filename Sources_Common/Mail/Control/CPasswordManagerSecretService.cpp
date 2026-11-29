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
	// user's cancel key); other threads only wait
	CBusyContext* busy = &mBusy;
	mStore.reset(new CThreadedSecretServiceStore(std::move(store), [busy]()
	{
		return CTaskQueue::sTaskQueue.InMainThread() && CMailControl::ProcessBusy(busy);
	}));
}

bool CPasswordManagerSecretService::MakePasswordManagerSecretService(cdstring& reason, cdstring& algorithm)
{
	if (sPasswordManager != NULL)
	{
		reason = "another password manager is already active";
		return false;
	}
	std::unique_ptr<CPasswordManagerSecretService> manager(new CPasswordManagerSecretService());
	if (!manager->mStore->IsAvailable())
	{
		reason = manager->mStore->GetLastErrorMessage().c_str();
		return false;
	}
	algorithm = manager->mStore->GetSessionAlgorithm().c_str();
	sPasswordManager = manager.release();
	return true;
}
