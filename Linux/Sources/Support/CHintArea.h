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

// A transparent widget carrying a hint (tooltip) over another widget that
// is disabled: JX sends no mouse events to a disabled widget, so its own
// hint never shows (OAUTH2-PLAN.md, task 2.6).  It draws nothing; clicks on
// it do nothing.  Place it exactly over the disabled widget, and show or
// hide it with that widget.

#ifndef __CHINTAREA__MULBERRY__
#define __CHINTAREA__MULBERRY__

#include <JXWidget.h>

class CHintArea : public JXWidget
{
public:
	// Over the widget, in the same enclosure, with the text as its hint
	CHintArea(JXWidget* over, const JCharacter* hint);
	virtual ~CHintArea() {}

protected:
	virtual void Draw(JXWindowPainter& p, const JRect& rect) {}
	virtual void DrawBorder(JXWindowPainter& p, const JRect& frame) {}
	virtual void DrawBackground(JXWindowPainter& p, const JRect& frame) {}

private:
	CHintArea(const CHintArea&);
	CHintArea& operator=(const CHintArea&);
};

#endif
