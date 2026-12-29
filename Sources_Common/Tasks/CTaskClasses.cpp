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

#include "CTaskClasses.h"

#include "CAcceptCertDialog.h"
#include "CActionManager.h"
#include "CAddressBook.h"
#include "CAddressBookManager.h"
#include "CAddressBookView.h"
#include "CAddressBookWindow.h"
#include "CAddressView.h"
#include "CCalendarView.h"
#include "CErrorHandler.h"
#include "CMailAccountManager.h"
#include "CMailControl.h"
#include "CMailboxInfoView.h"
#include "CMailboxWindow.h"
#include "CMessageView.h"
#include "CMessageWindow.h"
#include "CMbox.h"
#include "CMboxRef.h"
#include "CUserPswdDialog.h"
#include "CServerView.h"
#include "CServerWindow.h"
#include "CLetterWindow.h"
#include "CSearchEngine.h"
#include "CSearchWindow.h"
#include "CStatusWindow.h"

#pragma mark ____________________________CUserPswdTask

void CUserPswdTask::Work()
{
	mResult = CUserPswdDialog::PoseDialog(mUid, mPswd, mSaveUser, mSavePswd,
								mTitle, mServerIP, mMatch, mSecure, mIcon);
}

#pragma mark ____________________________CAcceptCertTask

void CAcceptCertTask::Work()
{
	mResult = CAcceptCertDialog::PoseDialog(mCert, mErrors);
}

unsigned long CAcceptCertTask::StoppedResult() const
{
	return CAcceptCertDialog::eNoAccept;
}

#pragma mark ____________________________CSearchWindowStartSearchTask

void CSearchWindowStartSearchTask::Work()
{
	if (CSearchWindow::sSearchWindow)
		CSearchWindow::sSearchWindow->StartSearch();
}

#pragma mark ____________________________CSearchWindowNextSearchTask

void CSearchWindowNextSearchTask::Work()
{
	if (CSearchWindow::sSearchWindow)
		CSearchWindow::sSearchWindow->NextSearch(mRow);
}

#pragma mark ____________________________CSearchWindowEndSearchTask

void CSearchWindowEndSearchTask::Work()
{
	if (CSearchWindow::sSearchWindow)
		CSearchWindow::sSearchWindow->EndSearch();
}

#pragma mark ____________________________CSearchWindowUpdateTask

void CSearchWindowUpdateTask::Work()
{
	if (CSearchWindow::sSearchWindow)
	{
		if (mFailed)
			// Clear any icon
			CSearchWindow::sSearchWindow->SetHitState(mIndex, false, true);
		else
		{
			CSearchWindow::sSearchWindow->SetHitState(mIndex, mHit);
			CSearchWindow::sSearchWindow->SetProgress(mDone);
			if (mHit)
			{
				CSearchWindow::sSearchWindow->SetFound(mFound);
				CSearchWindow::sSearchWindow->SetMessages(mMessages);
			}
		}
	}
}

#pragma mark ____________________________CSearchOpenTargetTask

void CSearchOpenTargetTask::Work()
{
	mSearchEngine->OpenTarget(mTarget, mRecycle);
}

#pragma mark ____________________________CAddressBookPreviewTask

CAddressBookPreviewTask::CAddressBookPreviewTask(CAddressBookView* view, CAddressBook* adbk)
{
	mView = view;
	mAdbkRef = adbk->GetAccountName();
}

void CAddressBookPreviewTask::Work()
{
	// Check that view still exists and give it a message to display
	if (CAddressBookView::ViewExists(mView))
	{
		// Resolve to a real message
		CAddressBook* adbk = CAddressBookManager::sAddressBookManager ?
								const_cast<CAddressBook*>(CAddressBookManager::sAddressBookManager->GetNode(mAdbkRef)) :
								NULL;
		
		// Tell view about it even if NULL as view will empty itself
		mView->SetAddressBook(adbk);
		
		// Focus on the view if adbk exists
		if (adbk)
			mView->Focus();
	}
}

#pragma mark ____________________________CAddressBookViewChangedTask

void CAddressBookViewChangedTask::Work()
{
	// Check that view still exists and give it a message to display
	if (CAddressBookView::ViewExists(mView))
	{
		// Refresh or reset it
		if (mReset)
			mView->ResetTable();
		else
			FRAMEWORK_REFRESH_WINDOW(mView)
	}
}

#pragma mark ____________________________CAddressBookViewClosedTask

void CAddressBookViewClosedTask::Work()
{
	// Check that view still exists and give it an address/group to display
	if (CAddressBookView::ViewExists(mView))
	{
		// Close it
		mView->DoClose();
	}
}

#pragma mark ____________________________CCloseAddressBookWindowTask

void CCloseAddressBookWindowTask::Work()
{
	// Check that window still exists and delete it
	if (CAddressBookWindow::WindowExists(mWindow))
		FRAMEWORK_DELETE_WINDOW(mWindow)
}

#pragma mark ____________________________CAddressViewChangedTask

void CAddressViewChangedTask::Work()
{
	// Check that view still exists and give it an address/group to display
	if (CAddressView::ViewExists(mView))
	{
		// Reset the address or group in its view
		if (mDoAddress)
			mView->SetAddress(mAdbk, mAddress, true);
		else
			mView->SetGroup(mAdbk, mGroup, true);
	}
}

#pragma mark ____________________________CAddressPreviewTask

void CAddressPreviewTask::Work()
{
	// Check that view still exists and give it a message to display
	if (CAddressView::ViewExists(mView))
	{
		// Tell view about it even if NULL as view will empty itself
		mView->SetAddress(mAdbk, mAddress);
	}
}

#pragma mark ____________________________CGroupPreviewTask

void CGroupPreviewTask::Work()
{
	// Check that view still exists and give it a message to display
	if (CAddressView::ViewExists(mView))
	{
		// Tell view about it even if NULL as view will empty itself
		mView->SetGroup(mAdbk, mGroup);
	}
}

#pragma mark ____________________________CCalendarViewResetTask

void CCalendarViewResetTask::Work()
{
    // Reset all views
    CCalendarView::ResetAll();
}

#pragma mark ____________________________CStopAlertTxtTask

void CStopAlertTxtTask::Work()
{
	if (mStrId && !mTxt.empty())
#if __dest_os == __mac_os || __dest_os == __mac_os_x
		CErrorHandler::PutStopAlertTxt(mStrId, mIndex, mTxt.c_str());
#else
		CErrorHandler::PutStopAlertTxt(mStrId, mTxt.c_str());
#endif
	else if (mStrId && mTxt.empty())
#if __dest_os == __mac_os || __dest_os == __mac_os_x
		CErrorHandler::PutStopAlert(mStrId, mIndex);
#else
		CErrorHandler::PutStopAlert(mStrId);
#endif
	else
		CErrorHandler::PutStopAlert(mTxt.c_str());
}

#pragma mark ____________________________CStopAlertRsrcTxtTask

void CStopAlertRsrcTxtTask::Work()
{
	if (mTxt.empty())
		CErrorHandler::PutStopAlertRsrc(mRsrcID);
	else
		CErrorHandler::PutStopAlertRsrcTxt(mRsrcID, mTxt.c_str());
}

#pragma mark ____________________________COSErrAlertTxtTask

void COSErrAlertTxtTask::Work()
{
	if (!mTxt.empty())
#if __dest_os == __mac_os || __dest_os == __mac_os_x
		CErrorHandler::PutOSErrAlertTxt(mStrId, mIndex, mError, mTxt.c_str());
#else
		CErrorHandler::PutOSErrAlertTxt(mStrId, mError, mTxt.c_str());
#endif
	else
#if __dest_os == __mac_os || __dest_os == __mac_os_x
		CErrorHandler::PutOSErrAlert(mStrId, mIndex, mError);
#else
		CErrorHandler::PutOSErrAlert(mStrId, mError);
#endif
}

#pragma mark ____________________________COSErrAlertRsrcTxtTask

void COSErrAlertRsrcTxtTask::Work()
{
	if (mTxt.empty())
		CErrorHandler::PutOSErrAlertRsrc(mRsrcId, mError);
	else
		CErrorHandler::PutOSErrAlertRsrcTxt(mRsrcId, mError, mTxt.c_str());
}

#pragma mark ____________________________CCautionAlertTxtTask

void CCautionAlertTxtTask::Work()
{
	if (mStrId != 0)
#if __dest_os == __mac_os || __dest_os == __mac_os_x
		mResult = CErrorHandler::PutCautionAlert(mYesNo, mStrId, mIndex);
#else
		mResult = CErrorHandler::PutCautionAlert(mYesNo, mStrId);
#endif
	else
		mResult = CErrorHandler::PutCautionAlertRsrc(mYesNo, mRsrcID);
}

unsigned long CCautionAlertTxtTask::StoppedResult() const
{
	return CErrorHandler::Cancel;
}

#pragma mark ____________________________CErrorDialogTask

void CErrorDialogTask::Work()
{
	mResult = CErrorDialog::PoseDialog(mType, mBtn1, mBtn2, mBtn3, mBtn4, mStrId, mCancelID, mExtra1.length() ? mExtra1.c_str() : NULL);
}

// What the dialog returns when closed by its cancel button or Escape
unsigned long CErrorDialogTask::StoppedResult() const
{
	return CErrorDialog::eBtn2;
}

#pragma mark ____________________________CIMAPStatusTask

void CIMAPStatusTask::Work()
{
	CStatusWindow::SetIMAPStatusStr(mStr);
}

#pragma mark ____________________________CSMTPStatusTask

void CSMTPStatusTask::Work()
{
	CStatusWindow::SetSMTPStatusStr(mStr);
}

#pragma mark ____________________________CIMAPProgressTask

void CIMAPProgressTask::Work()
{
	CStatusWindow::SetIMAPProgressStr(mStr);
}

#pragma mark ____________________________CSMTPProgressTask

void CSMTPProgressTask::Work()
{
	CStatusWindow::SetSMTPProgressStr(mStr);
}

#pragma mark ____________________________CCreateReplyTask

CCreateReplyTask::CCreateReplyTask(const CMessageList& msgs, bool quote, NMessage::EReplyType reply,
									const cdstring& text, const cdstring& identity, bool tied)
{
	mMsgs.SetOwnership(false);
	mMsgs = msgs;
	mQuote = quote;
	mReply = reply;
	mText = text;
	mIdentity = identity;
	mTied = tied;
}

void CCreateReplyTask::Work()
{
	CActionManager::CreateReplyMessages(mMsgs, mQuote, mReply, mText, mIdentity, mTied);
}

#pragma mark ____________________________CCreateForwardTask

CCreateForwardTask::CCreateForwardTask(CMessageList& msgs, bool quote, bool attach, NMessage::SAddressing addresses,
										const cdstring& text, const cdstring& identity, bool tied)
{
	mMsgs.SetOwnership(false);
	mMsgs = msgs;
	mQuote = quote;
	mAttach = attach;
	mAddresses = addresses;
	mText = text;
	mIdentity = identity;
	mTied = tied;
}

void CCreateForwardTask::Work()
{
	CActionManager::CreateForwardMessages(mMsgs, mQuote, mAttach, mAddresses, mText, mIdentity, mTied);
}

#pragma mark ____________________________CCreateBounceTask

CCreateBounceTask::CCreateBounceTask(CMessageList& msgs, NMessage::SAddressing addresses, const cdstring& identity, bool tied)
{
	mMsgs.SetOwnership(false);
	mMsgs = msgs;
	mAddresses = addresses;
	mIdentity = identity;
	mTied = tied;
}

void CCreateBounceTask::Work()
{
	CActionManager::CreateBounceMessages(mMsgs, mAddresses, mIdentity, mTied);
}

#pragma mark ____________________________CCreateRejectTask

CCreateRejectTask::CCreateRejectTask(CMessageList& msgs, bool return_msg, const cdstring& identity, bool tied)
{
	mMsgs.SetOwnership(false);
	mMsgs = msgs;
	mReturnMsg = return_msg;
	mIdentity = identity;
	mTied = tied;
}

void CCreateRejectTask::Work()
{
	CActionManager::CreateRejectMessages(mMsgs, mReturnMsg, mIdentity, mTied);
}
