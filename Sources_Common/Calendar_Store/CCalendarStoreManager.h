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

/* 
	CCalendarStoreManager.h

	Author:			
	Description:	<describe the CCalendarStoreManager class here>
*/

#ifndef CCalendarStoreManager_H
#define CCalendarStoreManager_H

#include "CBroadcaster.h"

#include <atomic>
#include <functional>

#include "CCalendarProtocol.h"

#include "CICalendar.h"

class CIdentity;

namespace calstore {

class CCalendarStoreNode;

class CCalendarStoreManager : public CBroadcaster
{
public:
	// Messages for broadcast
	enum
	{
		eBroadcast_NewCalendarAccount = 'cana',
		eBroadcast_InsertCalendarAccount = 'cani',
		eBroadcast_RemoveCalendarAccount = 'cara',
		eBroadcast_InsertNode = 'cain',
		eBroadcast_RemoveNode = 'carn',
		eBroadcast_DeleteNode = 'cadn',
		eBroadcast_SubscribeNode = 'casn',
		eBroadcast_UnsubscribeNode = 'caun',
		eBroadcast_ChangedNode = 'cach'
	};

	// Stack class to do activate/deactivate
	class StNodeActivate
	{
	public:
		StNodeActivate(CCalendarStoreNode* node)
		{
			mNode = node;
			if (mNode != NULL)
				sCalendarStoreManager->ActivateNode(mNode);
		}
		~StNodeActivate()
		{
			if (mNode != NULL) sCalendarStoreManager->DeactivateNode(mNode);
		}
	private:
		CCalendarStoreNode*	mNode;
	};

	static CCalendarStoreManager* sCalendarStoreManager;

	CCalendarStoreManager();
	virtual ~CCalendarStoreManager();

	void UpdateWindows();
	void SyncAccounts();	// Sync account changes
	void HaltCheck()		// Stop the calendar check in progress soon
		{ mHaltCheck = true; }
	void ClearHalt()		// A check begins (its thread, its run lock held): halts asked before it are over
		{ mHaltCheck = false; }

	void AddProtocol(CCalendarProtocol* proto);				// Add a new calendar remote protocol
	void RemoveProtocol(CCalendarProtocol* proto);			// Remove an calendar remote protocol
	CCalendarProtocol* GetProtocol(const cdstring& name);	// Get protocol by name
	CCalendarProtocolList& GetProtocolList()				// Get protocol list
		{ return mProtos; }
	bool HasMultipleProtocols() const
	{
		return mProtos.size() > 1;
	}
	unsigned long GetProtocolCount() const					// Number of protocols
		{ return mProtoCount; }

	// Start protocol (here, on the main thread); one starting in the
	// background: its start waited for and installed here
	void StartProtocol(CCalendarProtocol* proto, bool silent = true);
	void UpdateProtocol(CCalendarProtocol* proto);						// Update protocol
	void StopProtocol(CCalendarProtocol* proto);						// Stop protocol

	long GetProtocolIndex(const CCalendarProtocol* proto) const;		// Get index of protocol
	bool FindProtocol(const CCalendarProtocol* proto, unsigned long& pos) const;

	void MoveProtocol(long old_index, long new_index);	// Move protocol

	CCalendarStoreNode& GetRoot()
	{
		return mRoot;
	}

	CCalendarStoreNodeList& GetNodes()
	{
		return *mRoot.GetChildren();
	}

	const iCal::CICalendarList& GetActiveCalendars() const
	{
		return mActiveCalendars;
	}

	const iCal::CICalendarList& GetSubscribedCalendars() const
	{
		return mSubscribedCalendars;
	}

	const iCal::CICalendarList& GetReceivableCalendars() const
	{
		return mReceivableCalendars;
	}
	
	const CCalendarStoreNode* GetNode(const iCal::CICalendar* cal) const;
	const CCalendarStoreNode* GetNode(const cdstring& cal) const;
	const CCalendarStoreNode* GetNodeByRemoteURL(const cdstring& url) const;
	int32_t	GetActiveIndex(const iCal::CICalendar* cal) const;
	uint32_t GetCalendarColour(const iCal::CICalendar* cal) const;
	uint32_t GetCalendarColour(const CCalendarStoreNode* node) const;

	const CIdentity* GetTiedIdentity(const iCal::CICalendar* cal) const;

	// Managing the store
	CCalendarStoreNode* NewCalendar(CCalendarProtocol* proto, const cdstring& name, bool directory, const cdstring& remote_url = cdstring::null_str);
	void RenameCalendar(CCalendarStoreNode* node, const cdstring& new_name);
	void DeleteCalendar(CCalendarStoreNode* node);
	void SaveAllCalendars();		
	
    // Checking
	void	SpendTime();							// Called during idle
	void	Reset();								// Reset check timer
	bool	CheckTimer();							// Check timer timeout
	void	Pause(bool pauseIt)
        {
            mCheckPaused = pauseIt;
            if (!mCheckPaused) Reset();
        }		// Set check paused state
	bool	IsPaused() const { return mCheckPaused; }		// Return check paused state
	void	ForceCalendarCheck();								// Force check of new mail
    void CheckAllSubscribedCalendars();

	// Web Calendars
	CCalendarProtocol* GetWebCalendarProtocol() const
	{
		return mWebProto;
	}
	void NewWebCalendar(const cdstring& url);
	void CreateWebAccount();

	// Managing nodes
	void SubscribeNode(CCalendarStoreNode* node, bool subs, bool no_prefs_update = false);
	void ChangeNodeColour(CCalendarStoreNode* node, uint32_t colour);
	void ActivateNode(CCalendarStoreNode* node);
	void DeactivateNode(CCalendarStoreNode* node);

	// User prompts
	iCal::CICalendar* PickCalendar(const iCal::CICalendarComponent* comp) const;

	// O F F L I N E
	void	GoOffline(bool force, bool sync, bool fast);
	void	DoOfflineSync(bool fast);
	void	GoOnline(bool sync);

	// Sleep controls
	void	Suspend();
	void	Resume();

protected:	
	// The calendar check paused, halted and waited for while it exists (as
	// StPauseAccountThreads, its run lock not held): a start's install changes
	// the subscribed calendars the check reads on its thread.  Main thread
	class StPauseCheck
	{
	public:
		explicit StPauseCheck(CCalendarStoreManager& manager);
		~StPauseCheck();
		StPauseCheck(const StPauseCheck&) = delete;
		StPauseCheck& operator=(const StPauseCheck&) = delete;
	private:
		bool					mWasPaused;
	};

	// A calendar account started in the background (async plan 9.8, step 1):
	// a CalDAV or WebDAV one, connected and online; its open and logon on a
	// thread of its own (CBackgroundStart), then installed on the main thread
	// when it is free, the calendar check paused (its list and its subscribed
	// calendars synchronised: ListStartedProtocol); a failure for a network
	// reason tried again later, in the background.  False: not handed over (a
	// local or web calendar, offline, disconnected), to be started here.
	// ended: called once when it is installed or stopped.  Main thread
	bool StartInBackground(CCalendarProtocol* proto, std::function<void()> ended = std::function<void()>());

	// A start's last part, here or in the background: its list, its
	// subscribed calendars synchronised
	void ListStartedProtocol(CCalendarProtocol* proto);

	CCalendarProtocol*			mLocalProto;
	CCalendarProtocol*			mWebProto;
	CCalendarProtocolList		mProtos;
	unsigned long				mProtoCount;
	CCalendarStoreNode			mRoot;
	iCal::CICalendarList		mActiveCalendars;
	iCal::CICalendarList		mReceivableCalendars;
	iCal::CICalendarList		mSubscribedCalendars;

    bool						mCheckPaused;		// Paused state
	std::atomic<bool>			mHaltCheck;			// Forcibly stop (read by the check's thread) 
    time_t                      mLastCheck;

	uint32_t GetColourFromIndex(uint32_t index) const;
	
};

}	// namespace calstore

#endif	// CCalendarStoreManager_H
