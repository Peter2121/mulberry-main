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

// Cleaning text typed or pasted into input fields, without GUI.  Today's
// JX input fields are multi-line editors: Return, or a paste with line ends,
// puts line breaks into values that must be one line (a server name, an
// e-mail address).  Used where such values are set; with the GUI toolkit
// migration every input field of every form is cleaned this way
// (GUI-TOOLKIT-ANALYSIS.md, section 10).

#ifndef __CTEXTINPUT__MULBERRY__
#define __CTEXTINPUT__MULBERRY__

#include <string>

namespace textinput
{

// The first line that is not blank, without white space (spaces, tabs, line
// ends) at either end; empty when every line is blank.  "\n host \n host"
// gives "host".
std::string SingleLine(const std::string& text);

} // namespace textinput

#endif
