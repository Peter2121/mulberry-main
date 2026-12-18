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

// CShutdownWindow: see the header

#include "CShutdownWindow.h"

#include <JXApplication.h>
#include <JXDisplay.h>
#include <JXStaticText.h>
#include <JXUpRect.h>
#include <JXWindow.h>

#include <jXGlobals.h>

#include <cassert>
#include <chrono>
#include <thread>

CShutdownWindow* CShutdownWindow::sWindow = NULL;

CShutdownWindow::CShutdownWindow(JXDirector* supervisor)
	: JXWindowDirector(supervisor)
{
}

void CShutdownWindow::BuildWindow()
{
	JXWindow* window = new JXWindow(this, 260, 70, "Mulberry");
	assert(window != NULL);
	SetWindow(window);

	JXUpRect* frame =
		new JXUpRect(window,
					JXWidget::kHElastic, JXWidget::kVElastic, 0,0, 260,70);
	assert(frame != NULL);

	JXStaticText* text =
		new JXStaticText("Shutting down...", frame,
					JXWidget::kHElastic, JXWidget::kVElastic, 20,25, 220,20);
	assert(text != NULL);

	window->SetTitle("Mulberry");
	window->LockCurrentSize();
	window->PlaceAsDialogWindow();
}

void CShutdownWindow::Show(JXDirector* supervisor)
{
	if (sWindow != NULL)
		return;

	sWindow = new CShutdownWindow(supervisor);
	sWindow->BuildWindow();
	sWindow->Activate();

	// On screen before the quit's work starts: the window manager maps it
	// and asks for its drawing; no idle tasks are run meanwhile (quitting)
	JXApplication* app = JXGetApplication();
	JXWindow* window = sWindow->GetWindow();
	const std::chrono::steady_clock::time_point until = std::chrono::steady_clock::now() + std::chrono::milliseconds(150);
	while (std::chrono::steady_clock::now() < until)
	{
		app->HandleOneEventForWindow(window, kJFalse, kJFalse);
		std::this_thread::sleep_for(std::chrono::milliseconds(10));
	}
	window->GetDisplay()->Flush();
}

void CShutdownWindow::Hide()
{
	if (sWindow == NULL)
		return;
	sWindow->Close();
}

bool CShutdownWindow::Is(const JXDirector* director)
{
	return (director != NULL) && (director == sWindow);
}

// Never refused (the application's own end may close it); CloseAllDocuments
// leaves it open explicitly
JBoolean CShutdownWindow::Close()
{
	if (sWindow == this)
		sWindow = NULL;
	return JXWindowDirector::Close();
}
