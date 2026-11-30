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

#include "CHintArea.h"

CHintArea::CHintArea(JXWidget* over, const JCharacter* hint)
	: JXWidget(over->GetEnclosure(), over->GetHSizing(), over->GetVSizing(),
			   over->GetFrame().left, over->GetFrame().top, over->GetFrame().width(), over->GetFrame().height())
{
	SetHint(hint);
}
