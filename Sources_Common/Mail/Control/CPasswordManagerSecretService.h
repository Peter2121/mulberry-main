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
// dismisses that prompt.  Chosen at start by task 2.5.

#ifndef __CPASSWORDMANAGERSECRETSERVICE__MULBERRY__
#define __CPASSWORDMANAGERSECRETSERVICE__MULBERRY__

#include "CPasswordManager.h"

#include "CMailControl.h"
#include "CThreadedSecretServiceStore.h"

#include <memory>

class CPasswordManagerSecretService : public CPasswordManager
{
public:
	// Makes it the active manager when the system keyring is available (a
	// session bus, a provider, a default collection), with the session's
	// algorithm (encrypted, or "plain" for a provider without encryption).
	// False, with the reason, otherwise; nothing changed then.
	static bool MakePasswordManagerSecretService(cdstring& reason, cdstring& algorithm);

	virtual ~CPasswordManagerSecretService() {}

protected:
	virtual CSecretStore* GetStore() const
	{
		return mStore.get();
	}

private:
	std::unique_ptr<CThreadedSecretServiceStore>	mStore;
	CBusyContext									mBusy;

	CPasswordManagerSecretService();
};

#endif
