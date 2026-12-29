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

#include "CMainTasks.h"

#include "CLetterWindow.h"
#include "CMailAccountManager.h"
#include "CMailControl.h"
#include "CMailboxInfoView.h"
#include "CMailboxWindow.h"
#include "CMbox.h"
#include "CMboxProtocol.h"
#include "CMboxRef.h"
#include "CMessage.h"
#include "CMessageRef.h"
#include "CMessageView.h"
#include "CMessageWindow.h"
#include "CSearchEngine.h"
#include "CSearchWindow.h"
#include "CServerView.h"
#include "CServerWindow.h"
#include "MainThread.h"

namespace async = mulberry::async;

#pragma mark ____________________________Servers and mailbox lists

void maintask::ServerForceoff(CINETProtocol* proto)
{
	async::RunOnMain([proto]()
	{
		// Force connection closed, once no other thread uses it
		CMailControl::ForceoffWhenIdle(proto);
	});
}

void maintask::CloseServerWindow(CServerWindow* window)
{
	async::PostToMain([window]()
	{
		// Check that window still exists and delete it
		if (CServerWindow::WindowExists(window))
			FRAMEWORK_DELETE_WINDOW(window)
	});
}

void maintask::ServerViewChangedMbox(CServerView* view, const CMbox* mbox)
{
	async::RunOnMain([view, ref = CMboxRef(mbox)]()
	{
		// Resolve the ref to a real mailbox
		CMbox* resolved = ref.ResolveMbox();

		// Check that view/mailbox still exist and do update
		if (CServerView::ViewExists(view) && resolved)
			view->ChangedMbox(resolved);
	});
}

void maintask::AddMailboxToNewMessages(const CMbox* mbox, bool is_new)
{
	async::RunOnMain([ref = CMboxRef(mbox), is_new]()
	{
		// Resolve the ref to a real mailbox and pass that to the favourites
		CMbox* resolved = ref.ResolveMbox();

		// Only do if mailbox still exists
		if (resolved)
		{
			// Do cabinet processing
			CMailAccountManager::sMailAccountManager->ChangeFavouriteItem(resolved, CMailAccountManager::eFavouriteNew, is_new);

			// Resolve to open mailbox
			CMbox* open_mbox = resolved->GetProtocol()->FindOpenMbox(resolved->GetName());
			if (open_mbox)
			{
				// Inform each mailbox view of change in state
				cdmutexprotect<CMailboxView::CMailboxViewList>::lock _lock(CMailboxView::sMailboxViews);
				for(CMailboxView::CMailboxViewList::iterator iter = CMailboxView::sMailboxViews->begin(); iter != CMailboxView::sMailboxViews->end(); iter++)
				{
					if ((*iter)->IsOpen() && (*iter)->ContainsMailbox(open_mbox))
						(*iter)->ChangeIconSubstitute(open_mbox, is_new);
				}
			}
		}
	});
}

#pragma mark ____________________________Mailboxes

void maintask::MailboxPreview(CMailboxInfoView* view, CMbox* mbox, bool use_dynamic, bool is_search)
{
	async::PostToMain([view, ref = CMboxRef(mbox), use_dynamic, is_search]()
	{
		// Check that view still exists and give it a message to display
		if (CMailboxView::ViewExists(view))
		{
			// Resolve the ref to a real mailbox and pass that to the favourites
			CMbox* resolved = ref.ResolveMbox();

			// Tell view about it even if NULL as view will empty itself
			view->ViewMbox(resolved, use_dynamic, is_search);

			// Focus on the view if adbk exists
			if (resolved)
				view->Focus();
		}
	});
}

void maintask::CloseMailboxWindow(CMailboxWindow* window, bool force)
{
	async::PostToMain([window, force]()
	{
		// Check that window still exists and delete it
		if (CMailboxWindow::WindowExists(window))
		{
			// Force off if required
			if (force)
				window->GetMailboxView()->ForceClose(window->GetMailboxView()->GetMbox());
			FRAMEWORK_DELETE_WINDOW(window)
		}
	});
}

void maintask::CloseMailboxView(CMailboxView* view, CMbox* mbox, bool force)
{
	async::PostToMain([view, mbox, force]()
	{
		// Check that window still exists and delete it
		if (CMailboxView::ViewExists(view) && (mbox != NULL))
		{
			// Force off if required
			if (force)
				view->ForceClose(mbox);
			static_cast<CMailboxInfoView*>(view)->DoClose(mbox);
		}
	});
}

void maintask::CloseMailboxView(CMailboxView* view, CMboxProtocol* proto, bool force)
{
	async::PostToMain([view, proto, force]()
	{
		// Check that window still exists and delete it
		if (CMailboxView::ViewExists(view) && (proto != NULL))
		{
			// Force off if required
			if (force)
				view->ForceClose(proto);
			static_cast<CMailboxInfoView*>(view)->DoClose(proto);
		}
	});
}

void maintask::MailboxResetTable(CMailboxView* view)
{
	async::RunOnMain([view]()
	{
		// Check that view still exists and update it
		if (CMailboxView::ViewExists(view))
		{
#if __dest_os == __mac_os || __dest_os == __mac_os_x
			CTableDrag::StDeferSelectionChanged _defer(view->GetTable());
#else
			CTable::StDeferSelectionChanged _defer(view->GetTable());
#endif

			view->ResetTableNew();

			// Unpreserve selection
			view->GetTable()->ResetSelection(false);
		}
	});
}

void maintask::MailboxViewMessageChanged(CMailboxView* view, const CMessage* msg)
{
	async::RunOnMain([view, ref = CMessageRef(msg)]()
	{
		// Check that view still exists and update it
		if (CMailboxView::ViewExists(view))
		{
			// Resolve to a real message
			CMessage* resolved = ref.ResolveMessage();

			// Tell view about it if it still exists
			if (resolved)
				view->ChangedMessage(resolved);
		}
	});
}

void maintask::DeleteMailbox(const CMbox* mbox)
{
	async::PostToMain([ref = CMboxRef(mbox)]()
	{
		// Resolve the ref to a real mailbox
		CMbox* resolved = ref.ResolveMbox();

		// Mailbox must exist
		if (resolved)
		{
			// See if it is still open
			CMbox* open_mbox = resolved->GetProtocol()->FindOpenMbox(resolved->GetName());

			// Cannot do delete if its still open at this point
			if (open_mbox)
				return;

			// Delete the mailbox (will delete mbox object)
			resolved->Delete();
		}
	});
}

void maintask::RemoveSingletonMailbox(CMbox* mbox)
{
	async::PostToMain([mbox]()
	{
		// Mailbox must exist
		if (mbox)
			mbox->GetProtocol()->RemoveSingleton(mbox);
	});
}

#pragma mark ____________________________Messages and letters

void maintask::MessagePreview(CMessageView* view, CMessage* msg)
{
	async::PostToMain([view, ref = CMessageRef(msg)]()
	{
		// Check that view still exists and give it a message to display
		if (CMessageView::ViewExists(view))
		{
			// Resolve to a real message
			CMessage* resolved = ref.ResolveMessage();

			// Tell view about it even if NULL as view will empty itself
			view->SetMessage(resolved);
		}
	});
}

void maintask::MessagePreviewRestore(CMessageView* view, const CMessageView::SMessageViewState& state, CMessage* msg)
{
	async::PostToMain([view, state, ref = CMessageRef(msg)]()
	{
		// Check that view still exists and give it a message to display
		if (CMessageView::ViewExists(view))
		{
			// Resolve to a real message
			CMessage* resolved = ref.ResolveMessage();

			// Tell view about it even if NULL as view will empty itself
			view->RestoreMessage(resolved, state);
		}
	});
}

void maintask::CloseMessageWindow(CMessageWindow* window)
{
	async::PostToMain([window]()
	{
		// Check that window still exists and delete it
		if (CMessageWindow::WindowExists(window))
			FRAMEWORK_DELETE_WINDOW(window)
	});
}

void maintask::CloseMessageView(CMessageView* view)
{
	async::PostToMain([view]()
	{
		// Check that window still exists and delete it
		if (CMessageView::ViewExists(view))
			view->DoClose();
	});
}

void maintask::MessageViewMessageChanged(CMessageView* view)
{
	async::RunOnMain([view]()
	{
		// Check that view still exists and update it
		if (CMessageView::ViewExists(view))
			view->MessageChanged();
	});
}

void maintask::MessageWindowMessageChanged(CMessageWindow* window)
{
	async::RunOnMain([window]()
	{
		// Check that view still exists and update it
		if (CMessageWindow::WindowExists(window))
			window->MessageChanged();
	});
}

void maintask::LetterWindowMessageRemoved(CLetterWindow* window, const CMessage* msg)
{
	async::RunOnMain([window, ref = CMessageRef(msg)]()
	{
		// Check that window still exists and update it
		if (CLetterWindow::WindowExists(window))
		{
			// Resolve to a real message
			CMessage* resolved = ref.ResolveMessage();

			// Tell view about it if it still exists
			if (resolved)
				window->MessageRemoved(resolved);
		}
	});
}

#pragma mark ____________________________Search

void maintask::SearchWindowStartSearch()
{
	async::RunOnMain([]()
	{
		if (CSearchWindow::sSearchWindow)
			CSearchWindow::sSearchWindow->StartSearch();
	});
}

void maintask::SearchWindowNextSearch(unsigned long row)
{
	async::RunOnMain([row]()
	{
		if (CSearchWindow::sSearchWindow)
			CSearchWindow::sSearchWindow->NextSearch(row);
	});
}

void maintask::SearchWindowEndSearch()
{
	async::RunOnMain([]()
	{
		if (CSearchWindow::sSearchWindow)
			CSearchWindow::sSearchWindow->EndSearch();
	});
}

void maintask::SearchWindowUpdate(bool failed, unsigned long index, bool hit,
									unsigned long done, unsigned long found, unsigned long messages)
{
	async::RunOnMain([failed, index, hit, done, found, messages]()
	{
		if (CSearchWindow::sSearchWindow)
		{
			if (failed)
				// Clear any icon
				CSearchWindow::sSearchWindow->SetHitState(index, false, true);
			else
			{
				CSearchWindow::sSearchWindow->SetHitState(index, hit);
				CSearchWindow::sSearchWindow->SetProgress(done);
				if (hit)
				{
					CSearchWindow::sSearchWindow->SetFound(found);
					CSearchWindow::sSearchWindow->SetMessages(messages);
				}
			}
		}
	});
}

void maintask::SearchOpenTarget(CSearchEngine* engine, long target)
{
	async::RunOnMain([engine, target]()
	{
		engine->OpenTarget(target);
	});
}
