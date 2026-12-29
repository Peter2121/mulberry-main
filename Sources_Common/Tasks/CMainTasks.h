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

// Work for the main thread asked by core and GUI code: the windows and views
// told of changes, closed, previewed, a search's progress shown
// (ASYNC-HARMONIZATION-PLAN.md, task H5:
// the former CTaskAsync and CTaskAlwaysQueued classes of CTaskClasses.h).
// Each function captures what its work needs (references to mailboxes and
// messages taken now, on the calling thread) and posts it:
//
// - "at once": run now on the main thread, else posted (async::RunOnMain,
//   what CTaskAsync did);
// - "posted": always posted, also from the main thread, to run at its next
//   poll (async::PostToMain, what CTaskAlwaysQueued did): a window closed
//   from inside its own handler, a preview after the selection settles.
//
// The work checks that its window or view still exists (it may be closed
// before it runs).  The GUI calls stay in CMainTasks.cpp: core code includes
// only this header.

#ifndef __CMAINTASKS__MULBERRY__
#define __CMAINTASKS__MULBERRY__

#include "CMessageView.h"

class CINETProtocol;
class CLetterWindow;
class CMailboxInfoView;
class CMailboxView;
class CMailboxWindow;
class CMbox;
class CMboxProtocol;
class CMessage;
class CMessageWindow;
class CSearchEngine;
class CServerView;
class CServerWindow;

namespace maintask
{

// ---- Servers and mailbox lists

// A server's connection forced closed, once no other thread uses it (at once)
void ServerForceoff(CINETProtocol* proto);
// A server window closed (posted)
void CloseServerWindow(CServerWindow* window);
// A mailbox refreshed in a server view (at once)
void ServerViewChangedMbox(CServerView* view, const CMbox* mbox);
// A mailbox added to (or removed from) the New Messages cabinet, its icon
// changed in the mailbox views (at once)
void AddMailboxToNewMessages(const CMbox* mbox, bool is_new);

// ---- Mailboxes

// A mailbox shown in a preview (posted)
void MailboxPreview(CMailboxInfoView* view, CMbox* mbox, bool use_dynamic, bool is_search);
// A mailbox window closed, forced off first if asked (posted)
void CloseMailboxWindow(CMailboxWindow* window, bool force = false);
// A mailbox, or all those of an account, closed in a view, forced off first
// if asked (posted)
void CloseMailboxView(CMailboxView* view, CMbox* mbox, bool force = false);
void CloseMailboxView(CMailboxView* view, CMboxProtocol* proto, bool force = false);
// A mailbox view's table reset (at once)
void MailboxResetTable(CMailboxView* view);
// A message refreshed in a mailbox view (at once)
void MailboxViewMessageChanged(CMailboxView* view, const CMessage* msg);
// A mailbox deleted, unless it is open again (posted: after the windows and
// previews closing it)
void DeleteMailbox(const CMbox* mbox);
// A singleton mailbox removed from its account (posted: its removal deletes
// it)
void RemoveSingletonMailbox(CMbox* mbox);

// ---- Messages and letters

// A message shown in a preview, or the preview emptied (NULL) (posted)
void MessagePreview(CMessageView* view, CMessage* msg);
// The same, its former state restored (posted)
void MessagePreviewRestore(CMessageView* view, const CMessageView::SMessageViewState& state, CMessage* msg);
// A message window closed (posted)
void CloseMessageWindow(CMessageWindow* window);
// A message view closed (posted)
void CloseMessageView(CMessageView* view);
// A message view or window refreshed (at once)
void MessageViewMessageChanged(CMessageView* view);
void MessageWindowMessageChanged(CMessageWindow* window);
// A letter window told a message it refers to is removed (at once)
void LetterWindowMessageRemoved(CLetterWindow* window, const CMessage* msg);

// ---- Search (asked by the search engine's threads)

// The search window's list cleared for a new search (at once)
void SearchWindowStartSearch();
// The mailbox at a row of the search window shown as being searched (at once)
void SearchWindowNextSearch(unsigned long row);
// The search window set to its first hit at the search's end (at once)
void SearchWindowEndSearch();
// A searched mailbox's result shown in the search window: its hit state, the
// counters (at once)
void SearchWindowUpdate(bool failed, unsigned long index, bool hit,
						unsigned long done, unsigned long found, unsigned long messages);
// A search target's mailbox opened with its results (at once)
void SearchOpenTarget(CSearchEngine* engine, long target);

}	// namespace maintask

#endif
