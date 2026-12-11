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

// The OAuth2 sign-in dialog (OAUTH2-PLAN.md, task 3.4): "Signing in to
// <provider> as <user> in your browser...", with Copy URL, Open Browser
// Again and Cancel.  The sign-in (COAuth2SignIn) runs on the dialog's own
// I/O thread in the application's scope; its progress and its end come back
// on the main thread (ASYNC-HARMONIZATION-PLAN.md, pattern 6.3).  The
// account signed in is checked (task 3.5): another one is reported, with
// Sign In Again (the provider's account chooser), Cancel and Use Anyway; an
// account that cannot be checked is noted on standard error.  Cancel,
// Escape and the window's close box request a stop: the dialog closes when
// the sign-in has ended, so nothing it started outlives it.
//
// Another Device... (task 6.1, for providers with a device code endpoint)
// stops the browser sign-in and starts the one on another device
// (COAuth2SignIn::RunDevice) on the same thread, so the two never run at the
// same time; the dialog then shows the address, the code, its remaining
// time (a minute less than the provider's, for clocks that differ), Copy
// Code, Copy Address, New Code (another code, e.g. after a sign-in that
// failed on the other device) and Use the Browser to go back.
//
// In the browser mode (task 6.2), for a browser that cannot come back (it
// runs on another computer: a remote X session), the address it ends on can
// be pasted (Use Address): the sign-in's thread takes it from a box of the
// attempt and judges it like the browser's redirect; one that is not the
// answer is said under the field and the wait goes on.
//
// Problems... (browser mode, task 6.4) lists the errors the provider shows
// only on its own page (they never come back), what to do, and the guide's
// section; for Microsoft it copies the admin-consent address.  Each start
// is an attempt with its own stop source: the progress and the end of an
// earlier attempt are ignored.

#ifndef __COAUTH2SIGNINDIALOG__MULBERRY__
#define __COAUTH2SIGNINDIALOG__MULBERRY__

#include "CDialogDirector.h"

#include "COAuth2SignIn.h"

#include <ctime>
#include <memory>
#include <mutex>
#include <optional>
#include <stop_token>
#include <string>

class CTextInputField;
class JXStaticText;
class JXTextButton;

namespace mulberry::async
{
class IoContext;
}

class COAuth2SignInDialog : public CDialogDirector
{
public:
	// On the main thread (a modal dialog): true with the token endpoint's
	// answer, false with error.  stop: the caller's (the application
	// quitting), which cancels the sign-in like the Cancel button.
	static bool PoseDialog(const COAuth2Manager::Request& request, std::stop_token stop,
		oauth2::TokenResponse& response, oauth2::TokenError& error);

	virtual ~COAuth2SignInDialog();

protected:
	COAuth2SignInDialog(JXDirector* supervisor, const COAuth2Manager::Request& request);

	virtual void OnCreate();
	virtual void Receive(JBroadcaster* sender, const Message& message);
	virtual JBoolean OKToDeactivate();
	virtual void Continue();

private:
	enum EMode
	{
		eBrowser,
		eDevice
	};

	struct Outcome
	{
		bool					ok = false;
		oauth2::TokenResponse	response;
		oauth2::TokenError		error;
	};

	// The address pasted for an attempt: put by the main thread, taken by
	// the sign-in's
	struct PasteBox
	{
		std::mutex		lock;
		std::string		text;
	};

	// A stop request passed on to the sign-in's stop source
	struct Forward
	{
		std::stop_source mSource;
		void operator()() noexcept
		{
			mSource.request_stop();
		}
	};

	COAuth2Manager::Request		mRequest;
	std::string					mProviderName;
	std::string					mURL;
	std::stop_source			mStop;				// the dialog's: Cancel, the caller's stop
	std::optional<std::stop_callback<Forward>>	mLink;		// the caller's stop
	std::unique_ptr<mulberry::async::IoContext>	mIo;
	std::shared_ptr<COAuth2SignInDialog*>		mSelf;		// NULL once destroyed: for work posted late
	bool						mDone;
	bool						mCancelling;
	Outcome						mOutcome;

	EMode						mMode;
	int							mAttempt;			// the current attempt; earlier ones are ignored
	std::stop_source			mAttemptStop;		// the current attempt's
	std::string					mCode;				// eDevice: the code shown
	std::string					mAddress;			// eDevice: where to type it (with the code, if given)
	std::time_t					mExpiresAt;			// eDevice: 0 until the code is shown
	long						mShownRemaining;	// the seconds last shown
	std::shared_ptr<PasteBox>	mPaste;				// the current attempt's

	JXStaticText*				mTitle;
	JXStaticText*				mStatus;
	JXStaticText*				mCodeText;
	JXStaticText*				mExpiry;
	JXStaticText*				mPasteLabel;		// eBrowser: the pasted address
	CTextInputField*			mPasteInput;
	JXTextButton*				mPasteBtn;			// Use Address
	JXStaticText*				mPasteNote;			// a refused address: why
	JXTextButton*				mCopyBtn;
	JXTextButton*				mBrowserBtn;		// eDevice: Copy Address
	JXTextButton*				mDeviceBtn;			// Another Device... / Use the Browser
	JXTextButton*				mNewCodeBtn;		// eDevice only
	JXTextButton*				mProblemsBtn;		// eBrowser only: the provider's error pages (task 6.4)
	JXTextButton*				mCancelBtn;

	void Start(std::stop_token stop);
	void Begin(EMode mode, bool select_account);
	void ShowMode();
	bool AccountAccepted(Outcome& outcome);
	void OnProgress(const COAuth2SignIn::Progress& progress);
	void OnFinished(const Outcome& outcome);
	void OnCancel();
	void OnSwitchMode();
	void OnNewCode();
	void OnUsePasted();
	void OnProblems();
	void OnCopyURL();
	void OnOpenBrowser();
	void UpdateExpiry();
};

#endif
