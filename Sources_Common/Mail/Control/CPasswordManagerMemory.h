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

// CPasswordManagerMemory: secrets kept for the session only, never written
// to disk (OAUTH2-PLAN.md, task 2.3), for when the user declines both
// keyrings.  Chosen at start by task 2.5.

#ifndef __CPASSWORDMANAGERMEMORY__MULBERRY__
#define __CPASSWORDMANAGERMEMORY__MULBERRY__

#include "CPasswordManager.h"

#include "CSecretStore.h"

class CPasswordManagerMemory : public CPasswordManager
{
public:
	// Makes it the active manager, if none is yet
	static void MakePasswordManagerMemory();

	virtual cdstring Description() const
	{
		return "none (this session only)";
	}
	virtual bool IsSessionOnly() const
	{
		return true;
	}

protected:
	virtual CSecretStore* GetStore() const
	{
		return const_cast<CMemorySecretStore*>(&mStore);
	}

private:
	CMemorySecretStore	mStore;

	CPasswordManagerMemory() {}
	virtual ~CPasswordManagerMemory() {}
};

#endif
