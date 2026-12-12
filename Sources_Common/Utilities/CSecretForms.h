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

// A secret the application has seen, remembered by the registry of
// secretscan (OAUTH2-PLAN.md, task 2.9a) in every form the preferences can
// write it in: raw (UTF-8); escaped as cdstring::quote() escapes a quoted
// field; converted as cdstring::ConvertFromOS() converts a value
// (ISO-8859-15 when the text is within it); percent-encoded as in a URL
// (upper and lower case hexadecimal).  Called where secrets enter: the
// keyring, typed and read passwords, client secrets, tokens, passphrases.
// Under secretscan::cMinimumLength characters: nothing is kept.

#ifndef __CSECRETFORMS__MULBERRY__
#define __CSECRETFORMS__MULBERRY__

class cdstring;

namespace secretforms
{

void Remember(const cdstring& secret);
void Remember(const char* secret);

} // namespace secretforms

#endif
