/*
    Copyright (c) 2007 Cyrus Daboo. All rights reserved.
    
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


// Source for CMailboxView class

#include "CMailboxView.h"

#include "CErrorDialog.h"
#include "CFilterManager.h"
#include "CGetStringDialog.h"
#include "CLog.h"
#include "CTimingLog.h"
#include "CMailAccountManager.h"
#include "CMailboxInfoTable.h"
#include "CMailboxTitleTable.h"
#include "CMailboxWindow.h"
#include "CMailControl.h"
#include "CStatusWindow.h"
#include "CTCPException.h"
#include "CMboxProtocol.h"
#include "CMbox.h"
#include "CMboxConnector.h"
#include "CMessageWindow.h"
#include "CMessage.h"
#include "CMulberryApp.h"
#include "CMulberryCommon.h"
#include "CPreferences.h"
#if __dest_os == __mac_os || __dest_os == __mac_os_x
#include "CResources.h"
#include "CStringResources.h"
#endif
#include "CStringUtils.h"
#include "CXStringResources.h"
#include "CTaskClasses.h"
#if __dest_os == __mac_os || __dest_os == __mac_os_x
#include "CWindowsMenu.h"
#endif
#include "C3PaneWindow.h"

#if __dest_os == __linux_os
#include <JTableSelection.h>
#endif

#include <algorithm>
#include <map>
#include <memory>
#include <numeric>
#include <typeinfo>
#include <vector>

extern const char* cValueBoolTrue;
extern const char* cValueBoolFalse;

// __________________________________________________________________________________________________
// C L A S S __ C M A I L B O X V I E W
// __________________________________________________________________________________________________

// Find the corresponding window using URL
CMailboxView* CMailboxView::FindView(const CMbox* mbox)
{
	if (!mbox)
		return NULL;

	// Does window already exist?
	cdmutexprotect<CMailboxViewList>::lock _lock(sMailboxViews);
	cdstring compare_acct = mbox->GetAccountName();
	for(CMailboxViewList::iterator iter = sMailboxViews->begin(); iter != sMailboxViews->end(); iter++)
	{
		// Compare with the one we want
		if ((*iter)->GetMbox() &&
			((*iter)->GetMbox()->GetAccountName() == compare_acct))
		{
			// Set return items if found
			return *iter;
		}
	}

	return NULL;
}

// Count how many views have the mailbox open
unsigned long CMailboxView::CountViews(const CMbox* mbox)
{
	if (!mbox)
		return 0;

	unsigned long ctr = 0;

	// Does window already exist?
	cdmutexprotect<CMailboxViewList>::lock _lock(sMailboxViews);
	cdstring compare_acct = mbox->GetAccountName();
	for(CMailboxViewList::iterator iter = sMailboxViews->begin(); iter != sMailboxViews->end(); iter++)
	{
		// Look for substitiutes
		if ((*iter)->mUseSubstitute)
		{
			if ((*iter)->IsSubstitute(compare_acct))
				ctr++;
		}
		
		// Compare with the default one
		else if ((*iter)->GetMbox() && ((*iter)->GetMbox()->GetAccountName() == compare_acct))
			ctr++;
	}

	return ctr;
}

// Respond to list changes
void CMailboxView::ListenTo_Message(long msg, void* param)
{
	switch (msg)
	{
	case CMboxProtocol::eBroadcast_MailLogoff:
		DoProtocolLogoff(reinterpret_cast<CMboxProtocol*>(param));
		break;
	case CMboxProtocol::eBroadcast_RemoveList:
		// Handle removal of WD
		if (typeid(*static_cast<CTreeNodeList*>(param)) == typeid(CMboxList))
			DoRemoveWD(reinterpret_cast<CMboxList*>(param));
		break;
	default:
		CTableView::ListenTo_Message(msg, param);
		break;
	}
}

// Check for window
bool CMailboxView::ViewExists(const CMailboxView* wnd)
{
	cdmutexprotect<CMailboxViewList>::lock _lock(sMailboxViews);
	CMailboxViewList::iterator found = std::find(sMailboxViews->begin(), sMailboxViews->end(), wnd);
	return found != sMailboxViews->end();
}

CMailboxWindow* CMailboxView::GetMailboxWindow() const
{
	return !Is3Pane() ? static_cast<CMailboxWindow*>(GetOwningWindow()) : NULL;
}

void CMailboxView::ForceClose(CMbox* mbox)
{
	// Have table do force close if this is the active mailbox
	if (GetMbox() && (GetMbox() == mbox) && GetTable())
		GetTable()->ForceClose();
}

void CMailboxView::ForceClose(CMboxProtocol* proto)
{
	// Have table do force close if this is the active mailbox
	if (GetMbox() && GetMbox()->TestMailer(proto) && GetTable())
		GetTable()->ForceClose();
}

// Is mailbox one of the substitutes
bool CMailboxView::ContainsMailbox(const CMbox* mbox)
{
	if (mUseSubstitute)
		return IsSubstitute(mbox);
	else
		return GetMbox() && (GetMbox() == mbox);
}

// Is proto used by any substitutes
bool CMailboxView::ContainsProtocol(const CMboxProtocol* proto)
{
	if (mUseSubstitute)
		return IsSubstitute(proto);
	else
		return GetMbox() && GetMbox()->TestMailer(proto);
}

// Existing substitution?
bool CMailboxView::IsSubstitute(const CMbox* mbox) const
{
	// Look for existing substitute item
	for(SMailboxSubstituteList::const_iterator iter = mSubsList.begin(); iter != mSubsList.end(); iter++)
	{
		// Look for matching mailbox
		if ((*iter).mMailbox == mbox)
			return true;
	}
	
	return false;
}

// Existing substitution?
bool CMailboxView::IsSubstitute(const CMboxProtocol* proto) const
{
	// Look for existing substitute item
	for(SMailboxSubstituteList::const_iterator iter = mSubsList.begin(); iter != mSubsList.end(); iter++)
	{
		// Look for matching mailbox
		if ((*iter).mMailbox->TestMailer(proto))
			return true;
	}
	
	return false;
}

// Existing substitution?
bool CMailboxView::IsSubstitute(const cdstring& acctname) const
{
	// Look for existing substitute item
	for(SMailboxSubstituteList::const_iterator iter = mSubsList.begin(); iter != mSubsList.end(); iter++)
	{
		// Look for matching mailbox
		if ((*iter).mMailbox->GetAccountName() == acctname)
			return true;
	}
	
	return false;
}

// Get index of item
unsigned long CMailboxView::GetSubstituteIndex(const CMbox* mbox) const
{
	// Look for existing substitute item
	unsigned long index = 0;
	for(SMailboxSubstituteList::const_iterator iter = mSubsList.begin(); iter != mSubsList.end(); iter++, index++)
	{
		// Look for matching mailbox
		if ((*iter).mMailbox == mbox)
			break;
	}
	
	return index;
}

// Get index of item
unsigned long CMailboxView::GetSubstituteIndex(const CMboxProtocol* proto) const
{
	// Look for existing substitute item
	unsigned long index = 0;
	for(SMailboxSubstituteList::const_iterator iter = mSubsList.begin(); iter != mSubsList.end(); iter++, index++)
	{
		// Look for matching mailbox
		if ((*iter).mMailbox->GetMsgProtocol() == proto)
			break;
	}
	
	return index;
}

// Get index of item
unsigned long CMailboxView::GetSubstituteIndex(const CMboxList* wd) const
{
	// Look for existing substitute item
	unsigned long index = 0;
	for(SMailboxSubstituteList::const_iterator iter = mSubsList.begin(); iter != mSubsList.end(); iter++, index++)
	{
		// Look for matching mailbox
		if ((*iter).mMailbox->GetMboxList() == wd)
			break;
	}
	
	return index;
}

// Get index of dynamic item
unsigned long CMailboxView::GetDynamicIndex() const
{
	// Look for existing substitute item
	unsigned long index = 0;
	for(SMailboxSubstituteList::const_iterator iter = mSubsList.begin(); iter != mSubsList.end(); iter++, index++)
	{
		// Look for matching mailbox
		if ((*iter).mDynamic)
			return index;
	}
	
	// Return one past the end of existing items
	return index;
}

// See if dynamic item exists
bool CMailboxView::HasDynamicItem() const
{
	// Look for existing substitute item
	unsigned long index = 0;
	for(SMailboxSubstituteList::const_iterator iter = mSubsList.begin(); iter != mSubsList.end(); iter++, index++)
	{
		// Look for matching mailbox
		if ((*iter).mDynamic)
			return true;
	}
	
	return false;
}

// New or existing mailbox substitution
void CMailboxView::OpenSubstitute(CMbox* mbox, bool select)
{
	// Look for existing substitute item
	SMailboxSubstitute* subs = NULL;
	unsigned long index = 0;
	for(SMailboxSubstituteList::iterator iter = mSubsList.begin(); iter != mSubsList.end(); iter++, index++)
	{
		// Look for matching mailbox
		if ((*iter).mMailbox == mbox)
		{
			subs = &(*iter);
			break;
		}
	}

	// Use existing info if present - otherwise add new info
	if (subs)
	{
		if (select)
		{
			// Check whether it has previously been viewed
			bool viewed_before = subs->mLastAccess;

			// Broadcast change to select new tab item - do this before the rest
			// as this can result in the view being moved if tabs are shown
			Broadcast_Message(eBroadcast_SelectSubstitute, &index);
			mSubstituteIndex = index;
			subs->mLastAccess = mSubstituteAccess++;

			// Do InitPos if this is the first view
			if (viewed_before)
			{
				{
					// Don't allow a selection change notification while we do this
					// as that may cause the preview to be triggered. Instead we do a manual
					// update of the state after this block is done to make sure
					// toolbar stays in sync with any selection
					CMailboxTable::StNoSelectionChanged noSelChange(GetTable());

					// Recover selection
					GetTable()->SetPreservedMessages(subs->mSelected);
					GetTable()->ResetSelection(false);

					// Recover scroll pos
					GetTable()->SetScrollPos(subs->mScrollHpos, subs->mScrollVpos);
					
					// Do preview of the last one shown, restoring its state
					GetTable()->PreviewMessageUID(subs->mPreviewUID, &subs->mMessageView);
				}
				
				// Now broadcast selection change to update toolbar
				GetTable()->UpdateState();
				
				// Now do auto-scroll for new unseen messages
				GetTable()->ScrollForNewMessages();
			}
			else
				// Do initial positioning of selection
				GetTable()->InitPos();
		}
	}
	else
	{
		// Setup new info and add to list
		SMailboxSubstitute subs;
		subs.mMailbox = mbox;
		
		// Set it as dynamic if dynamic in use and no others are dynamic
		// and its not the first item
		if (mUseDynamicTab && !HasDynamicItem() && mSubsList.size())
			subs.mDynamic = true;

		// Last access set to zero until this item has been viewed once
		// This allows us to trigger InitPos on the mailbox the first time it
		// is viewed
		subs.mLastAccess = select ? mSubstituteAccess++ : 0;
		
		mSubsList.push_back(subs);
		
		// Get aliased name of mailbox, else its full name with the account
		// ("GMail IMAP:INBOX"), so that tabs of several accounts differ
		cdstring name = mbox->GetAccountName(true);
		if (!CPreferences::sPrefs->MapMailboxAlias(name))
			name = mbox->GetAccountName(true);

		// Broadcast change to add new tab item
		SBroadcast_AddSubstitute add;
		add.mName = name.c_str();
		add.mUnseenIcon = mbox->AnyNew();
		Broadcast_Message(eBroadcast_AddSubstitute, (void*) &add);

		// Select it if required
		if (select)
		{
			Broadcast_Message(eBroadcast_SelectSubstitute, &index);
			mSubstituteIndex = index;
		}
	}
}

// Add the subs items to the current list
void CMailboxView::SaveSubstitute(CMbox* mbox)
{
	// Look for existing substitute item
	SMailboxSubstitute* subs = NULL;
	for(SMailboxSubstituteList::iterator iter = mSubsList.begin(); iter != mSubsList.end(); iter++)
	{
		// Look for matching mailbox
		if ((*iter).mMailbox == mbox)
		{
			subs = &(*iter);
			break;
		}
	}

	// Must have item
	if (!subs)
		return;

	// Add mailbox info to the substitute list
	GetTable()->GetScrollPos(subs->mScrollHpos, subs->mScrollVpos);
	
	// Preserve current selection , grab the preserved messages, and then unpreserve
	GetTable()->PreserveSelection();
	subs->mSelected = GetTable()->GetPreservedMessages();
	GetTable()->UnpreserveSelection();

	subs->mPreviewUID = GetTable()->GetPreviewMessageUID();
	
	// Save the message preview state
	GetPreview()->GetViewState(subs->mMessageView);
}

// Change substitution item
void CMailboxView::ChangeSubstitute(CMbox* oldmbox, CMbox* newmbox)
{
	// Look for existing substitute item
	SMailboxSubstitute* subs = NULL;
	unsigned long index = 0;
	for(SMailboxSubstituteList::iterator iter = mSubsList.begin(); iter != mSubsList.end(); iter++, index++)
	{
		// Look for matching mailbox
		if ((*iter).mMailbox == oldmbox)
		{
			subs = &(*iter);
			break;
		}
	}

	// Must have item
	if (!subs)
		return;

	// Change the item
	subs->mMailbox = newmbox;
	subs->mScrollHpos = -1;
	subs->mScrollVpos = -1;
	subs->mSelected.clear();
	subs->mPreviewUID = 0;
	subs->mLastAccess = mSubstituteAccess++;

	// Get aliased name of new mailbox, else its full name with the account
	cdstring name = newmbox->GetAccountName(true);
	if (!CPreferences::sPrefs->MapMailboxAlias(name))
		name = newmbox->GetAccountName(true);

	// Broadcast change to change tab item
	SBroadcast_ChangeSubstitute change;
	change.mIndex = index;
	change.mName = name;
	change.mUnseenIcon = newmbox->AnyNew();
	Broadcast_Message(eBroadcast_ChangeSubstitute, &change);
}

// Change substitution item icon
void CMailboxView::ChangeIconSubstitute(CMbox* mbox, bool icon)
{
	// Look for existing substitute item
	SMailboxSubstitute* subs = NULL;
	unsigned long index = 0;
	for(SMailboxSubstituteList::iterator iter = mSubsList.begin(); iter != mSubsList.end(); iter++, index++)
	{
		// Look for matching mailbox
		if ((*iter).mMailbox == mbox)
		{
			subs = &(*iter);
			break;
		}
	}

	// Must have item
	if (!subs)
		return;

	// Broadcast change to change tab item
	SBroadcast_ChangeIconSubstitute change;
	change.mIndex = index;
	change.mUnseenIcon = mbox->AnyNew();
	Broadcast_Message(eBroadcast_ChangeIconSubstitute, &change);
}

// Move substitution item
void CMailboxView::MoveSubstitute(unsigned long oldindex, unsigned long newindex)
{
	// Only if different
	if (oldindex == newindex)
		return;

	// Rotate the vector
	std::rotate(mSubsList.begin() + std::min(oldindex, newindex),
				(oldindex < newindex) ? mSubsList.begin() + (oldindex + 1) : mSubsList.begin() + oldindex,
				mSubsList.begin() + (std::max(oldindex, newindex) + 1));

	// Now change the value if it moved
	if ((mSubstituteIndex >= std::min(oldindex, newindex)) && (mSubstituteIndex <std::max(oldindex, newindex)))
	{
		if (mSubstituteIndex == oldindex)
			mSubstituteIndex = newindex;
		else
			mSubstituteIndex += (newindex > oldindex ? -1 : 1);
	}

	// Broadcast change to move tab item
	SBroadcast_MoveSubstitute move;
	move.mOldIndex = oldindex;
	move.mNewIndex = newindex;
	Broadcast_Message(eBroadcast_MoveSubstitute, &move);
}

// Rename substitution item
void CMailboxView::RenameSubstitute(unsigned long index)
{
	// Get current item
	CMbox* mbox = mSubsList.at(index).mMailbox;
	
	// Get aliased name of mailbox
	cdstring acctname = mbox->GetAccountName(true);
	cdstring name = acctname;
	if (!CPreferences::sPrefs->MapMailboxAlias(name))
		name = acctname;		// Its full name with the account

	// Now prompt user for new name
	if (CGetStringDialog::PoseDialog("Alerts::Mailbox::RenameSubstitute", name))
	{
		// Update prefs
		CPreferences::sPrefs->mMailboxAliases.Value()[acctname] = name;
		CPreferences::sPrefs->mMailboxAliases.SetDirty(true);

		// Broadcast change to rename tab item
		SBroadcast_ChangeSubstitute change;
		change.mIndex = index;
		change.mName = name.c_str();
		change.mUnseenIcon = mbox->AnyNew();
		Broadcast_Message(eBroadcast_ChangeSubstitute, &change);
	}
}

// Rename substitution item
void CMailboxView::RenamedSubstitute(unsigned long index)
{
	// Get current item
	CMbox* mbox = mSubsList.at(index).mMailbox;
	
	// Get aliased name of mailbox
	cdstring acctname = mbox->GetAccountName(true);
	cdstring name = acctname;
	if (!CPreferences::sPrefs->MapMailboxAlias(name))
		name = acctname;		// Its full name with the account

	// Broadcast change to rename tab item
	SBroadcast_ChangeSubstitute change;
	change.mIndex = index;
	change.mName = name.c_str();
	change.mUnseenIcon = mbox->AnyNew();
	Broadcast_Message(eBroadcast_ChangeSubstitute, &change);
}

// Is subsitiute locked
bool CMailboxView::IsSubstituteLocked(unsigned long index) const
{
	return mSubsList.at(index).mLocked;
}

// Lock substitution item
void CMailboxView::LockSubstitute(unsigned long index)
{
	// Toggle state
	mSubsList.at(index).mLocked = !mSubsList.at(index).mLocked;
	
	// Don't allow item to be locked and dynamic
	if (IsSubstituteLocked(index) && IsSubstituteDynamic(index))
	{
		// Just turn this one off but leave the use dynamic flag on
		// so the next item opened becomes the dynamic one
		mSubsList.at(index).mDynamic = false;
	}
}

// Lock substitution item
void CMailboxView::LockAllSubstitutes()
{
	for(SMailboxSubstituteList::iterator iter = mSubsList.begin(); iter != mSubsList.end(); iter++)
	{
		// Toggle state
		(*iter).mLocked = true;
		
		// Don't allow item to be locked and dynamic
		if ((*iter).mDynamic)
		{
			// Just turn this one off but leave the use dynamic flag on
			// so the next item opened becomes the dynamic one
			(*iter).mDynamic = false;
		}
	}
}

// Is subsitiute dynamic
bool CMailboxView::IsSubstituteDynamic(unsigned long index) const
{
	return mSubsList.at(index).mDynamic;
}

// Lock substitution item
void CMailboxView::DynamicSubstitute(unsigned long index)
{
	// Look at all items
	unsigned long ctr_index = 0;
	for(SMailboxSubstituteList::iterator iter = mSubsList.begin(); iter != mSubsList.end(); iter++, ctr_index++)
	{
		// Turn off if not the one being changed, toggle if it is the one
		if (ctr_index == index)
		{
			// Toggle state
			mSubsList.at(ctr_index).mDynamic = !mSubsList.at(ctr_index).mDynamic;
			
			// Set tab use based on whether its on or off
			mUseDynamicTab = mSubsList.at(ctr_index).mDynamic;
		}
		else
			// Turn it off
			mSubsList.at(ctr_index).mDynamic = false;
	}
}

// Save substitution items
void CMailboxView::SaveSubstitutes()
{
	cdstrvect temp;
	GetSubstituteItems(temp);
	CPreferences::sPrefs->m3PaneOpenMailboxes.SetValue(temp);
}

// Restore substitution items
void CMailboxView::RestoreSubstitutes()
{
	SetSubstituteItems(CPreferences::sPrefs->m3PaneOpenMailboxes.GetValue());
}

// Add the subs items to the current list
void CMailboxView::CloseSubstitute(CMbox* mbox)
{
	// Look for existing substitute item
	unsigned long index = 0;
	for(SMailboxSubstituteList::iterator iter = mSubsList.begin(); iter != mSubsList.end(); iter++, index++)
	{
		// Look for matching mailbox
		if ((*iter).mMailbox == mbox)
		{
			mSubsList.erase(iter);
			
			// Broadcast change to remove new tab item
			Broadcast_Message(eBroadcast_RemoveSubstitute, &index);
			
			// If this was the one last selected, switch to the last one viewed
			if (mSubstituteIndex == index)
			{
				// Any left?
				if (mSubsList.size())
				{
					// Find the one from the remainder with the highest access value (i.e. it
					// was the last one selected by the user)
					unsigned long max_index = 0;
					unsigned long max_value = 0;
					index = 0;
					for(SMailboxSubstituteList::iterator iter = mSubsList.begin(); iter != mSubsList.end(); iter++, index++)
					{
						if ((*iter).mLastAccess > max_value)
						{
							max_index = index;
							max_value = (*iter).mLastAccess;
						}
					}
					
					// Now forcibly select this one and broadcast change
					mSubstituteIndex = ULONG_MAX;
					Broadcast_Message(eBroadcast_SelectSubstitute, &max_index);
					SetSubstitute(max_index);
				}
				else
				{
					// Empty the display
					mSubstituteIndex = 0;
					SetMbox(NULL);
				}
			}
			
			// Adjust substitute index for removal
			else if (index < mSubstituteIndex)
				mSubstituteIndex--;
			break;
		}
	}
}

// Set this as the current substitute view
void CMailboxView::SetSubstitute(unsigned long index)
{
	// Only if different
	if ((mSubstituteIndex != index) && (index < mSubsList.size()))
	{
		mSubstituteIndex = index;

		// Now get it and change it
		Substitute(mSubsList.at(index).mMailbox);
	}
}

// Cycle to next tab in the list
void CMailboxView::CycleSubstitute(bool forward)
{
	// Only bother if tabs in use
	if (!GetUseSubstitute())
		return;

	unsigned long index = mSubstituteIndex;
	if (forward)
	{
		index++;
		if (index >= mSubsList.size())
			index = 0;
	}
	else
	{
		if (index != 0)
			index--;
		else
			index = mSubsList.size() - 1;
	}
	
	// Now change it
	SetSubstitute(index);
}

// Get list of current items
void CMailboxView::GetSubstituteItems(cdstrvect& items) const
{
	items.clear();
	
	// First write out current dynamic index
	items.push_back(mUseDynamicTab ? cValueBoolTrue : cValueBoolFalse);

	// Add each mailbox account name to list - include lock state
	for(SMailboxSubstituteList::const_iterator iter = mSubsList.begin(); iter != mSubsList.end(); iter++)
	{
		items.push_back((*iter).mMailbox->GetAccountName());
		items.push_back((*iter).mLocked ? cValueBoolTrue : cValueBoolFalse);
		items.push_back((*iter).mDynamic ? cValueBoolTrue : cValueBoolFalse);
	}
}

// The tabs of SetSubstituteItems, added in their saved order as their
// connections are logged on in the background (task C1): the logons run
// together, each connection is kept for its mailbox (CMboxConnector::Hold)
// until the tabs before it are added
namespace
{

struct STabRestore
{
	enum EState { eWaiting, eReady, eSkipped };
	struct SEntry
	{
		cdstring	mAccountName;		// the mailbox, found again by its account name
		bool		mLocked;
		bool		mDynamic;
		EState		mState;
	};

	CMailboxView*		mView;
	bool				mUseDynamic;
	std::vector<SEntry>	mEntries;
	size_t				mNext = 0;		// the first entry not added
	bool				mEnded = false;
};

// The restore running in each view (a new one ends the previous)
std::map<const CMailboxView*, std::shared_ptr<STabRestore> > sTabRestores;

// The tab's mailbox, logged on or not (its kept connection given back)
CMbox* FindEntryMbox(const STabRestore::SEntry& entry)
{
	return CMailAccountManager::sMailAccountManager->FindMboxAccount(entry.mAccountName);
}

CMbox* FindTabMbox(const STabRestore::SEntry& entry)
{
	CMbox* mbox = FindEntryMbox(entry);
	return (mbox && mbox->GetProtocol()->IsLoggedOn()) ? mbox : NULL;
}

// The tab's account, logged on or not, found by the name before the
// separator (its list may not be loaded yet: an account starting); name: its
// mailbox's name in it
CMboxProtocol* FindEntryProtocol(const STabRestore::SEntry& entry, cdstring* name = NULL)
{
	CMboxProtocol* proto = CMailAccountManager::sMailAccountManager->GetProtocol(entry.mAccountName);
	if (proto == NULL)
		return NULL;
	cdstring prefix = proto->GetAccountName();
	prefix += cMailAccountSeparator;
	if (::strncmp(entry.mAccountName.c_str(), prefix.c_str(), prefix.length()) != 0)
		return NULL;
	if (name != NULL)
		*name = entry.mAccountName.c_str() + prefix.length();
	return proto;
}

// A tab skipped: if its account only waits to reconnect (its connection lost,
// e.g. a network change) or is starting in the background without the
// connector (async plan 9.7, step 3), restored when it is logged on
void MissTab(const STabRestore::SEntry& entry)
{
	CMboxProtocol* proto = FindEntryProtocol(entry);
	if (proto && (proto->NeedsReconnect() || proto->IsStarting()))
		CMailAccountManager::sMailAccountManager->MarkMissedTabs(proto->GetAccountName());
}

// Ended: the connections still kept for its tabs given back
void EndTabRestore(const std::shared_ptr<STabRestore>& restore)
{
	if (restore->mEnded)
		return;
	restore->mEnded = true;
	for(size_t i = restore->mNext; i < restore->mEntries.size(); i++)
	{
		if (restore->mEntries[i].mState == STabRestore::eReady)
			CMboxConnector::Release(FindEntryMbox(restore->mEntries[i]));
	}
	std::map<const CMailboxView*, std::shared_ptr<STabRestore> >::iterator found = sTabRestores.find(restore->mView);
	if ((found != sTabRestores.end()) && (found->second == restore))
		sTabRestores.erase(found);
}

// The tabs ready in order added, up to one still waiting for its connection
void AdvanceTabRestore(const std::shared_ptr<STabRestore>& restore)
{
	if (restore->mEnded)
		return;
	if (!CMailboxView::ViewExists(restore->mView))
	{
		EndTabRestore(restore);
		return;
	}

	CMailboxView* view = restore->mView;
	while ((restore->mNext < restore->mEntries.size()) &&
			(restore->mEntries[restore->mNext].mState != STabRestore::eWaiting))
	{
		// A copy: the opening runs events, which may add tabs to this restore
		// (an account logged on again: RestoreTabsOf), reallocating the list
		const STabRestore::SEntry entry = restore->mEntries[restore->mNext++];
		if (entry.mState != STabRestore::eReady)
			continue;

		// Its account no longer logged on (a connection lost meanwhile): the
		// connection kept for it given back, the tab restored later if the
		// account only waits to reconnect
		CMbox* mbox = FindTabMbox(entry);
		if (!mbox)
		{
			CMboxConnector::Release(FindEntryMbox(entry));
			MissTab(entry);
			continue;
		}
		// An opening that met a lost connection (a network error) is tried once
		// more if its account is still logged on (the connection recovered);
		// if it waits to reconnect, the tab is restored when it is back
		bool may_retry = true;
		while (true)
		{
			try
			{
				// Do subsititution (may already be present so ignore duplicate)
				if (!view->IsSubstitute(mbox))
					view->Substitute(mbox, false);

				// Handle lock state (change it on existing item if different)
				if (entry.mLocked ^ view->IsSubstituteLocked(view->GetSubstituteIndex(mbox)))
					view->LockSubstitute(view->GetSubstituteIndex(mbox));

				// Handle dynamic state (change it on existing item if different)
				if (entry.mDynamic ^ view->IsSubstituteDynamic(view->GetSubstituteIndex(mbox)))
					view->DynamicSubstitute(view->GetSubstituteIndex(mbox));
			}
			catch(CNetworkException& ex)
			{
				CLOG_LOGCATCH(CNetworkException&);

				if (ex.type() == CTCPException::class_ID)
				{
					CMbox* again = FindTabMbox(entry);
					if (may_retry && (again != NULL) && !restore->mEnded && CMailboxView::ViewExists(view))
					{
						may_retry = false;
						mbox = again;
						continue;
					}
					if (again == NULL)
						MissTab(entry);
				}
			}
			catch(...)
			{
				CLOG_LOGCATCH(...);
			}
			break;
		}

		// Its connection not taken (the opening failed): given back
		CMboxConnector::Release(mbox);

		// The view closed by the opening
		if (!CMailboxView::ViewExists(view))
		{
			EndTabRestore(restore);
			return;
		}
	}

	if (restore->mNext == restore->mEntries.size())
	{
		EndTabRestore(restore);
		view->EndSubstituteItems(restore->mUseDynamic);
	}
}

// The saved tabs of items (after the use-dynamic flag) added to the restore,
// those of accounts logged on and not in it already
void AppendTabEntries(const std::shared_ptr<STabRestore>& restore, const cdstrvect& items)
{
	for(cdstrvect::const_iterator iter = items.begin() + 1; iter != items.end(); iter++)
	{
		STabRestore::SEntry entry;
		entry.mAccountName = *iter++;

		// Get lock state
		entry.mLocked = !::strcmpnocase(*iter++, cValueBoolTrue);
		entry.mDynamic = !::strcmpnocase(*iter, cValueBoolTrue);
		entry.mState = STabRestore::eWaiting;

		// Add as substitute if it exists (do not select it)
		// Only do this if the protocol is already logged in (i.e. login at startup is on),
		// or starting in the background (its mailbox found by name once it is
		// installed, the tab keeping its place: async plan 9.7, step 4);
		// one that only waits to reconnect gets its tabs when logged on again
		CMboxProtocol* proto = FindEntryProtocol(entry);
		if (!FindTabMbox(entry) && !(proto && proto->IsStarting()))
		{
			MissTab(entry);
			continue;
		}
		// Not twice, but again after it was skipped (a tab missed, added
		// again while the restore still runs)
		bool duplicate = false;
		for(size_t i = 0; !duplicate && (i < restore->mEntries.size()); i++)
			duplicate = (restore->mEntries[i].mAccountName == entry.mAccountName) &&
						(restore->mEntries[i].mState != STabRestore::eSkipped);
		if (!duplicate)
			restore->mEntries.push_back(entry);
	}
}

// Each tab's connection from first on logged on in the background, kept for
// it until its turn; ready at once when none is needed
void DeferTabEntries(const std::shared_ptr<STabRestore>& restore, size_t first)
{
	for(size_t i = first; i < restore->mEntries.size(); i++)
	{
		const CMboxConnector::OpenFunction open = [restore, i](CMbox* found)
		{
			STabRestore::SEntry& entry = restore->mEntries[i];
			if (entry.mState != STabRestore::eWaiting)
				return;
			entry.mState = found ? STabRestore::eReady : STabRestore::eSkipped;
			if (found && !restore->mEnded)
				CMboxConnector::Hold(found);

			// Not opened because its account's start ended without a logon (no
			// network, refused, cancelled, logged off): restored when it is
			// logged on
			if (!found && !restore->mEnded)
			{
				CMboxProtocol* proto = FindEntryProtocol(entry);
				if (proto && !proto->IsLoggedOn())
					CMailAccountManager::sMailAccountManager->MarkMissedTabs(proto->GetAccountName());
			}
			AdvanceTabRestore(restore);
		};
		const CMboxConnector::NetworkFailedFunction network_failed = [restore, i](const std::function<void()>& show_error)
		{
			// No network for its connection: skipped (those after it are not
			// held up), restored later; not for a restore ended (the view
			// closed, or restoring its tabs anew)
			if (restore->mEnded || (restore->mEntries[i].mState != STabRestore::eWaiting))
				return;
			CMboxProtocol* proto = FindEntryProtocol(restore->mEntries[i]);
			if (proto != NULL)
				CMailAccountManager::sMailAccountManager->TabMissedWithoutNetwork(proto, show_error);
		};

		// Its account starting: by name (its list is loaded at its install)
		cdstring name;
		CMboxProtocol* proto = FindEntryProtocol(restore->mEntries[i], &name);
		const bool deferred = (proto && proto->IsStarting()) ?
								CMboxConnector::DeferByName(proto, name, open, network_failed) :
								CMboxConnector::Defer(FindTabMbox(restore->mEntries[i]), open, network_failed);
		if (!deferred)
			restore->mEntries[i].mState = STabRestore::eReady;
	}

	AdvanceTabRestore(restore);
}

} // namespace

// The tabs to save (the 3-pane closed: quit): those shown, then those still
// to come, so that a quit before they come does not lose them: the entries of
// a restore running not added yet, and the saved tabs of an account whose
// tabs are missed (restored at its next logon: MarkMissedTabs).  Each one in
// its saved place: after the nearest one before it in the list saved last
// that is kept, or first; one not in that list, last
void CMailboxView::GetSavedSubstituteItems(cdstrvect& items) const
{
	GetSubstituteItems(items);

	// The tabs (name, locked, dynamic) shown, and those saved last
	struct STab
	{
		cdstring	mName;
		cdstring	mLocked;
		cdstring	mDynamic;
	};
	const auto read = [](const cdstrvect& list, std::vector<STab>& tabs)
	{
		if (list.empty() || ((list.size() - 1) % 3 != 0))
			return;
		for(cdstrvect::size_type i = 1; i + 2 < list.size(); i += 3)
			tabs.push_back(STab{list[i], list[i + 1], list[i + 2]});
	};
	const auto position = [](const std::vector<STab>& tabs, const cdstring& name)
	{
		for(size_t i = 0; i < tabs.size(); i++)
		{
			if (tabs[i].mName == name)
				return static_cast<long>(i);
		}
		return -1L;
	};
	std::vector<STab> tabs;
	read(items, tabs);
	std::vector<STab> saved;
	read(CPreferences::sPrefs->m3PaneOpenMailboxes.GetValue(), saved);

	// Those still to come, not shown
	std::vector<STab> to_come;
	const auto still_to_come = [&tabs, &to_come, &position](const STab& tab)
	{
		if ((position(tabs, tab.mName) < 0) && (position(to_come, tab.mName) < 0))
			to_come.push_back(tab);
	};
	std::map<const CMailboxView*, std::shared_ptr<STabRestore> >::const_iterator found = sTabRestores.find(this);
	if ((found != sTabRestores.end()) && !found->second->mEnded)
	{
		const STabRestore& restore = *found->second;
		for(size_t i = restore.mNext; i < restore.mEntries.size(); i++)
		{
			const STabRestore::SEntry& entry = restore.mEntries[i];
			if (entry.mState != STabRestore::eSkipped)
				still_to_come(STab{entry.mAccountName, entry.mLocked ? cValueBoolTrue : cValueBoolFalse,
									entry.mDynamic ? cValueBoolTrue : cValueBoolFalse});
		}
	}
	for(std::vector<STab>::const_iterator tab = saved.begin(); tab != saved.end(); tab++)
	{
		STabRestore::SEntry entry;
		entry.mAccountName = (*tab).mName;
		CMboxProtocol* proto = FindEntryProtocol(entry);
		if (proto && CMailAccountManager::sMailAccountManager->HasMissedTabs(proto->GetAccountName()))
			still_to_come(*tab);
	}
	if (to_come.empty())
		return;

	// In the order of the list saved last (those not in it last), each after
	// the nearest one before it there that is kept, or first
	std::stable_sort(to_come.begin(), to_come.end(), [&saved, &position](const STab& a, const STab& b)
	{
		const long pa = position(saved, a.mName);
		const long pb = position(saved, b.mName);
		return (pa >= 0) && ((pb < 0) || (pa < pb));
	});
	for(std::vector<STab>::const_iterator tab = to_come.begin(); tab != to_come.end(); tab++)
	{
		const long in_saved = position(saved, (*tab).mName);
		if (in_saved < 0)
		{
			tabs.push_back(*tab);
			continue;
		}
		size_t at = 0;
		for(long j = in_saved - 1; j >= 0; j--)
		{
			const long kept = position(tabs, saved[j].mName);
			if (kept >= 0)
			{
				at = kept + 1;
				break;
			}
		}
		tabs.insert(tabs.begin() + at, *tab);
	}

	// Written back after the use-dynamic flag
	items.erase(items.begin() + 1, items.end());
	for(std::vector<STab>::const_iterator tab = tabs.begin(); tab != tabs.end(); tab++)
	{
		items.push_back((*tab).mName);
		items.push_back((*tab).mLocked);
		items.push_back((*tab).mDynamic);
	}
}

// Set list of items
void CMailboxView::SetSubstituteItems(const cdstrvect& items)
{
	// Check validity of input, non-zero and one plus multiple of three
	if (!items.size() || ((items.size() - 1) % 3 != 0))
		return;

	// Add each item to list, resolving name
	try
	{
		// Get dynamic index first
		// Don't use dynamic until after the previous set of tabs has been recovered
		mUseDynamicTab = false;

		// A restore still running in this view: ended
		std::map<const CMailboxView*, std::shared_ptr<STabRestore> >::iterator previous = sTabRestores.find(this);
		if (previous != sTabRestores.end())
			EndTabRestore(std::shared_ptr<STabRestore>(previous->second));

		std::shared_ptr<STabRestore> restore(new STabRestore);
		restore->mView = this;
		restore->mUseDynamic = !::strcmpnocase(items.front(), cValueBoolTrue);
		AppendTabEntries(restore, items);
		sTabRestores[this] = restore;

		DeferTabEntries(restore, 0);
	}
	catch(...)
	{
		CLOG_LOGCATCH(...);
		
		// Catch all
	}
}

// Add items to the current list (the tabs of an account logged on later: a
// start tried again).  A restore still running in this view gets them after
// its own, in their order; otherwise they are restored as SetSubstituteItems
// does, the use-dynamic state kept as it is.
void CMailboxView::AddSubstituteItems(const cdstrvect& items)
{
	// Check validity of input, non-zero and one plus multiple of three
	if (!items.size() || ((items.size() - 1) % 3 != 0))
		return;

	try
	{
		std::shared_ptr<STabRestore> restore;
		std::map<const CMailboxView*, std::shared_ptr<STabRestore> >::iterator running = sTabRestores.find(this);
		if ((running != sTabRestores.end()) && !running->second->mEnded)
			restore = running->second;
		else
		{
			// Don't use dynamic until the tabs have been recovered
			restore.reset(new STabRestore);
			restore->mView = this;
			restore->mUseDynamic = mUseDynamicTab;
			mUseDynamicTab = false;
			sTabRestores[this] = restore;
		}

		const size_t first = restore->mEntries.size();
		AppendTabEntries(restore, items);
		DeferTabEntries(restore, first);
	}
	catch(...)
	{
		CLOG_LOGCATCH(...);
		
		// Catch all
	}
}

// The tabs of SetSubstituteItems all added
void CMailboxView::EndSubstituteItems(bool use_dynamic)
{
	// Redo current selection to ensure lock state is up to date
	Broadcast_Message(eBroadcast_SelectSubstitute, &mSubstituteIndex);

	// Now change the dynamic state
	mUseDynamicTab = use_dynamic;
}

// Get list of current (non-tab) items
void CMailboxView::GetStaticItems(cdstrvect& items) const
{
	items.clear();
	
	// Add the mailbox account name to list if it exists
	if (GetMbox())
		items.push_back(GetMbox()->GetAccountName());
}

// Set list of (non-tab) items
void CMailboxView::SetStaticItems(const cdstrvect& items)
{
	if (items.size())
	{
		// Create mailbox ref
		CMbox* mbox = CMailAccountManager::sMailAccountManager->FindMboxAccount(items.front());

		// Add as view if it exists
		// Only do this if the protocol is already logged in (i.e. login at startup is on);
		// its connection logged on and its opening prepared in the background
		// first (tasks C1, C8), shown then unless another was opened here meanwhile
		if (mbox && mbox->GetProtocol()->IsLoggedOn())
		{
			const unsigned long request = NewOpenRequest();
			CMailboxView* view = this;
			if (!CMboxConnector::Defer(mbox, [view, request](CMbox* found)
				{
					if (found && CMailboxView::ViewExists(view) && view->IsLatestOpenRequest(request))
						view->ViewMbox(found);
				}))
				ViewMbox(mbox);
		}
	}
}

// Recycle(), the mailbox's connection logged on and its opening prepared in
// the background first (tasks C1, C8): the view shows its mailbox until
// then, and another opening here meanwhile replaces this one.  At once when
// nothing is deferred (a local mailbox, one open already, its account not
// logged on)
void CMailboxView::RecycleDeferred(CMbox* mbox, bool is_search)
{
	const unsigned long request = NewOpenRequest();
	CMailboxView* view = this;
	if (CMboxConnector::Defer(mbox, [view, request, is_search](CMbox* found)
		{
			if (found && CMailboxView::ViewExists(view) && view->IsLatestOpenRequest(request))
				view->Recycle(found, is_search);
		}))
		return;
	Recycle(mbox, is_search);
}

unsigned long CMailboxView::NewOpenRequest()
{
	// Main thread
	static unsigned long sOpenRequests = 0;
	mOpenRequest = ++sOpenRequests;
	return mOpenRequest;
}

bool CMailboxView::IsLatestOpenRequest(unsigned long request) const
{
	if (request == mOpenRequest)
		return true;
	timinglog::Write("net", "mailbox opening dropped", std::chrono::steady_clock::duration::zero(),
		"another opening asked in its view meanwhile");
	return false;
}

// Get its Mbox
CMbox* CMailboxView::GetMbox() const
{
	// Check that table exists - this method may get called from
	// another thread while a window is being created
	return GetTable() ? GetTable()->GetMbox() : NULL;
}

// Return user action data
const CUserAction& CMailboxView::GetPreviewAction() const
{
	return CPreferences::sPrefs->Get3PaneOptions().GetValue().GetViewOptions(N3Pane::eView_Mailbox).GetUserAction(C3PaneOptions::C3PaneViewOptions::eItemsPreview);
}

// Return user action data
const CUserAction& CMailboxView::GetFullViewAction() const
{
	return CPreferences::sPrefs->Get3PaneOptions().GetValue().GetViewOptions(N3Pane::eView_Mailbox).GetUserAction(C3PaneOptions::C3PaneViewOptions::eItemsFullView);
}

void CMailboxView::SetUsePreview(bool use_view)
{
	// Only if different
	if (mUsePreview == use_view)
		return;

	// Clear preview pane if its being hidden
	if (mUsePreview)
		GetTable()->PreviewMessage(true);

	mUsePreview = use_view;
	
	// Update preview pane if its being shown
	if (mUsePreview)
		GetTable()->SelectionChanged();
}

void CMailboxView::SetUseSubstitute(bool use_substitute)
{
	// Only if different
	if (mUseSubstitute == use_substitute)
		return;

	// Can only do substitute if 3-pane
	mUseSubstitute = Is3Pane() ? use_substitute : false;
}

// Reset the table
void CMailboxView::ResetTable()
{
	GetTable()->ResetTable();
}

// Reset the table
void CMailboxView::ResetTableNew()
{
	GetTable()->ResetTable(true);
}

// Message status changed (this means flags)
void CMailboxView::ChangedMessage(const CMessage* aMsg)
{
	CMbox* mbox = GetMbox();
	if (!mbox)
		return;

	unsigned long msg_index = mbox->GetMessageIndex(aMsg, true);

	// NB May have an index > number of rows during filtering as table
	// has not yet been updated to account for new messages being filtered
	if (msg_index && (msg_index <= GetTable()->GetItemCount()))
	{
		if (GetSortBy() == cSortMessageFlags)
			FRAMEWORK_REFRESH_WINDOW(GetTable())
		else
			GetTable()->RefreshRow(msg_index - TABLE_ROW_ADJUST);
	}
}

// Select msg cell in table
void CMailboxView::SelectMessage(const CMessage* aMsg)
{
	CMbox* mbox = GetMbox();
	if (!mbox)
		return;

	// Do not do selection change notification when programmatically setting the selection
	CMailboxTable::StNoSelectionChanged _defer(GetTable());

	long msg_index = mbox->GetMessageIndex(aMsg, true);

	if (msg_index)
	{
		STableCell theCell(msg_index, 1);
		GetTable()->UnselectAllCells();
		GetTable()->FakeClickSelect(theCell, false);
		GetTable()->ScrollCellIntoFrame(theCell);
		
		// Trigger refresh of UI items
		GetTable()->UpdateItems();
	}
}

// Select next new message
void CMailboxView::SelectNextNew(bool backwards)
{
	// Does nothing here.
}

#ifdef __use_speech
// Speak recent messages in mailbox
void CMailboxView::SpeakRecentMessages()
{
	GetTable()->DoSpeakRecentMessages();
}
#endif

// Init columns and text
void CMailboxView::InitColumns()
{
	// Remove any previous columns
	mColumnInfo.clear();

	// Create initial columns

	// Flags, width = 16
	AppendColumn(eMboxColumnFlags, 16);

	// Number, width = 38
	AppendColumn(eMboxColumnNumber, 38);

	// Smart, width = 104
	AppendColumn(eMboxColumnSmart, 104);

	// Date, width = 104
	AppendColumn(eMboxColumnDateSent, 104);

	// Subject, width = 204
	AppendColumn(eMboxColumnSubject, 204);

}

// Get sort type
int CMailboxView::GetSortBy()
{
	// Get sort method
	CMbox* mbox = GetMbox();
	if (!mbox)
		return cSortMessageNumber;

	return mbox->GetSortBy();
}

// The sort a title click changes (task C5): during a sort's background load
// the one loading (the titles still show the current one), so a click on
// the current one's column asks for it again (the load stopped or
// retargeted) instead of toggling its direction
int CMailboxView::GetSortTarget()
{
	CMbox* mbox = GetMbox();
	if (!mbox)
		return cSortMessageNumber;

	return mbox->GetPendingSort();
}

// Force change of sort
void CMailboxView::SetSortBy(int sort)
{
	bool scroll_to_top = false;
	CMbox* mbox = GetMbox();
	if (!mbox)
		return;

	// Task C0 (MULBERRY_TIMING_LOG): the sort asked from the window, its two
	// steps (what it needs, the sort)
	timinglog::Scope timing("sort", "window sort");
	if (timinglog::Enabled())
		timing.SetDetails("sort " + std::to_string(sort) + ", was " + std::to_string((int) mbox->GetSortBy()));

	// What the sort needs (task C5): ready, a background load started (the
	// sort applied at its end), or the question (more missing than the
	// sort-cache preference).  Without the envelope loader: the fetch here, as
	// before
	CMbox::ESortPrepare prepare = CMbox::eSortReady;
	{
		timinglog::Scope timing_prepare("sort", "prepare sort");
		prepare = mbox->PrepareSort((ESortMessageBy) sort);
		if (timinglog::Enabled())
			timing_prepare.SetDetails((prepare == CMbox::eSortReady) ? "ready" :
										((prepare == CMbox::eSortLoading) ? "loading" : "ask"));
	}

	if (prepare == CMbox::eSortAsk)
	{

		// Put up alert
		CErrorDialog::EDialogResult result = CErrorDialog::PoseDialog(CErrorDialog::eErrDialog_Caution,
																		"ErrorDialog::Btn::FullSort",
																		"ErrorDialog::Btn::CurrentSort",
																		"ErrorDialog::Btn::Cancel",
																		NULL,
																		"ErrorDialog::Text::CachedSort", 3);

		if (result == CErrorDialog::eBtn1)
			// Every message fetched (in the background with the envelope
			// loader), then the sort
			prepare = mbox->PrepareSort((ESortMessageBy) sort, true);
		else if (result == CErrorDialog::eBtn2)
		{
			// Scroll window to top after sort
			scroll_to_top = true;

#if __dest_os == __mac_os || __dest_os == __mac_os_x
			// Must update port here to prevent excess port update causes more caching than required
			if (IsVisible())
				UpdatePort();
#endif
		}
		else if (result == CErrorDialog::eBtn3)
			// Do nothing!
			return;
	}

	// Loading: the sort applied at its end (LoaderEvent); meanwhile the
	// column header keeps the current sort and the status line tells what
	// loads
	if (prepare == CMbox::eSortLoading)
	{
		CStatusWindow::SetIMAPStatusText(mbox->GetSortLoadStatus());
		CStatusWindow::SetIMAPProgress(mbox->GetSortLoadProgress());
		return;
	}

	// Preserve selection
	StMailboxTableSelection preserve_selection(GetTable());

	//StProfileSection profile("\pMulberry Profile", 200, 20);
	// Change sort method by sending message to table

	// Look for change in list size due to sorting (threading may insert holes)
	bool reset = false;
	{
		timinglog::Scope timing_sort("sort", "sort by");
		reset = mbox->SortBy((ESortMessageBy) sort);
		if (timinglog::Enabled())
			timing_sort.SetDetails(std::string(reset ? "table reset" : "table refreshed") + ", now " +
				std::to_string((int) mbox->GetSortBy()));
	}
	if (reset)
		GetTable()->ResetTable();
	else
		FRAMEWORK_REFRESH_WINDOW(GetTable())

	// Awlays refresh title
	FRAMEWORK_REFRESH_WINDOW(GetTitles());

	if (scroll_to_top)
		// Don't force update of existing update region before scroll
		GetTable()->ScrollCellIntoFrame(STableCell(1, 1), false);
		//GetTitles()->Refresh();
}

// Task C5 (ASYNC-HARMONIZATION-PLAN.md 10.11): a sort's background load

void CMailboxView::InstallLoaderNotify()
{
	CMbox::SetLoaderNotify(&CMailboxView::LoaderEvent);
}

// Main thread, outside the loader's calls (CMbox posts them)
void CMailboxView::LoaderEvent(CMbox* mbox, CMbox::ELoaderEvent event)
{
	// The views showing the mailbox (a window, a 3-pane tab while shown)
	std::vector<CMailboxView*> views;
	{
		cdmutexprotect<CMailboxViewList>::lock _lock(sMailboxViews);
		for(CMailboxViewList::const_iterator iter = sMailboxViews->begin(); iter != sMailboxViews->end(); iter++)
		{
			if ((*iter)->GetMbox() == mbox)
				views.push_back(*iter);
		}
	}

	switch (event)
	{
	case CMbox::eSortLoadBatch:
		// Rows fetched: redrawn where they are (the list is not re-sorted
		// until the end); the status set again (another command may have
		// replaced it)
		for(CMailboxView* view : views)
			FRAMEWORK_REFRESH_WINDOW(view->GetTable())
		CStatusWindow::SetIMAPStatusText(mbox->GetSortLoadStatus());
		CStatusWindow::SetIMAPProgress(mbox->GetSortLoadProgress());
		break;

	case CMbox::eSortLoadReady:
	case CMbox::eSortLoadStopped:
	case CMbox::eSortLoadFailed:
	{
		// The sort applied (the target, or the current one again), each view
		// keeping its selection: rows are positions in the sorted list, so
		// the selected messages are recorded before and selected again after
		// (and shown).  A view closed meanwhile: its table forgotten by the
		// selection's keeper (StTableAction), skipped here
		std::vector<std::unique_ptr<StMailboxTableSelection> > keep;
		std::vector<CMailboxView*> unselected;
		for(CMailboxView* view : views)
		{
			if (!view->GetTable()->IsSelectionValid())
				unselected.push_back(view);
			keep.push_back(std::make_unique<StMailboxTableSelection>(view->GetTable()));
		}
		try
		{
			mbox->ApplyLoadedSort();
		}
		catch (...)
		{
			CLOG_LOGCATCH(...);
		}
		for(CMailboxView* view : views)
		{
			if (ViewExists(view) && (view->GetMbox() == mbox))
			{
				view->GetTable()->ResetTable();
				FRAMEWORK_REFRESH_WINDOW(view->GetTitles());
			}
		}
		keep.clear();

		// The load's progress gone, whatever its end
		CStatusWindow::SetIMAPProgress(-1);

		// Sorted: a view without selection scrolls as at its opening
		if (event == CMbox::eSortLoadReady)
		{
			for(CMailboxView* view : unselected)
			{
				if (ViewExists(view) && (view->GetMbox() == mbox))
					view->GetTable()->InitPos();
			}
			CMailControl::ShowIdleStatus();
		}
		else
		{
			// (the resources installed before this string: the English text)
			const cdstring& stopped = rsrc::GetString("Status::Mailbox::SortingStopped");
			CStatusWindow::SetIMAPStatusText(stopped.empty() ? cdstring("Sorting stopped") : stopped);
		}
		break;
	}

	case CMbox::eSortLoadReplaced:
		// Another sort chosen: sorted by the view at once
		CMailControl::ShowIdleStatus();
		CStatusWindow::SetIMAPProgress(-1);
		break;

	case CMbox::eRowsFetched:
	{
		// Rows fetched for a table's drawing (task C6): the re-sort they need
		// (a local sort) applied with each view's selection kept, without
		// scrolling (the user may be scrolling); the rows redrawn, the
		// toolbar updated (a selected row may have been a placeholder)
		std::vector<std::unique_ptr<StMailboxTableSelection> > keep;
		for(CMailboxView* view : views)
			keep.push_back(std::make_unique<StMailboxTableSelection>(view->GetTable(), false));
		bool sorted = false;
		try
		{
			sorted = mbox->ApplyDeferredSort();
		}
		catch (...)
		{
			CLOG_LOGCATCH(...);
		}
		for(CMailboxView* view : views)
		{
			if (!ViewExists(view) || (view->GetMbox() != mbox))
				continue;
			if (sorted)
				view->GetTable()->ResetTable();
			else
				FRAMEWORK_REFRESH_WINDOW(view->GetTable())
			view->GetTable()->UpdateItems();
		}
		keep.clear();
		break;
	}
	}
}

// Get sort direction
int CMailboxView::GetShowBy()
{
	// Get sort method
	CMbox* mbox = GetMbox();
	if (!mbox)
		return cShowMessageAscending;

	return mbox->GetShowBy();
}

// Force change of sort
void CMailboxView::SetShowBy(int show)
{
	CMbox* mbox = GetMbox();
	if (!mbox)
		return;

	// Preserve selection
	StMailboxTableSelection preserve_selection(GetTable());

	// Change sort method by sending message to table
	mbox->ShowBy(static_cast<EShowMessageBy>(show));
	FRAMEWORK_REFRESH_WINDOW(GetTable())
}
