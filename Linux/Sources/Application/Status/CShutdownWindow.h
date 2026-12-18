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

// CShutdownWindow: a small "Shutting down..." window shown while Mulberry
// quits (ASYNC-HARMONIZATION-PLAN.md 10.10, task C4): the envelope loaders'
// batches finishing, the mailboxes closing, the connections logging out, the
// preferences saved.  No controls: it only says that the quit is under way.
// Redrawn by the busy event handling of the waits meanwhile.  Kept open by
// CMulberryApp::CloseAllDocuments (which closes every other window), closed
// by Hide() at the end of the quit.

#ifndef __CSHUTDOWNWINDOW__MULBERRY__
#define __CSHUTDOWNWINDOW__MULBERRY__

#include <JXWindowDirector.h>

class CShutdownWindow : public JXWindowDirector
{
public:
	static void	Show(JXDirector* supervisor);
	static void	Hide();
	static bool	Is(const JXDirector* director);

	virtual JBoolean Close();

private:
	static CShutdownWindow*	sWindow;

	explicit CShutdownWindow(JXDirector* supervisor);
	void	BuildWindow();
};

#endif
