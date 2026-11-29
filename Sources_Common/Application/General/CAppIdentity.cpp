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

#include "CAppIdentity.h"

#include "CPreferences.h"

#include "oauth2/Paths.h"

#ifndef MULBERRY_APP_ID
#error MULBERRY_APP_ID must be defined by the build (configure --with-app-id)
#endif
#ifndef MULBERRY_APP_NAME
#error MULBERRY_APP_NAME must be defined by the build (configure --with-app-id)
#endif

namespace CAppIdentity
{

const oauth2::Identity& Get()
{
	static oauth2::Identity sIdentity;
	if (sIdentity.id.empty())
	{
		sIdentity.id = MULBERRY_APP_ID;
		sIdentity.name = MULBERRY_APP_NAME;
	}
	// The version is the preferences' (known once they exist)
	if (sIdentity.version.empty() && CPreferences::sPrefs != NULL)
		sIdentity.version = CPreferences::sPrefs->GetVersionText().c_str();
	return sIdentity;
}

std::string EnvironmentVariable(const char* name)
{
	return oauth2::EnvironmentPrefix(Get()) + "_" + name;
}

} // namespace CAppIdentity
