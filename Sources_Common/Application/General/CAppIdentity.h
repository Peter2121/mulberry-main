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

// The application identity (OAUTH2-PLAN.md, section 3, "No hard-coded
// product name"): one structure, filled from the build setting
// configure --with-app-id (MULBERRY_APP_ID and MULBERRY_APP_NAME), and the
// application's version (empty until the preferences exist).  Used for the keyring entries' "application"
// attribute, the environment variables' prefix, and by the OAuth2 core.

#ifndef __CAPPIDENTITY__MULBERRY__
#define __CAPPIDENTITY__MULBERRY__

#include "oauth2/Identity.h"

#include <string>

namespace CAppIdentity
{

const oauth2::Identity& Get();

// A variable of the application's environment: "MULBERRY_" + name
std::string EnvironmentVariable(const char* name);

} // namespace CAppIdentity

#endif
