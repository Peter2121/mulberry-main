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

#include "COAuth2SignInDialog.h"

#include "CAppIdentity.h"
#include "CClipboard.h"
#include "CErrorDialog.h"
#include "COAuth2ErrorAdvice.h"
#include "COAuth2Tokens.h"
#include "CTextField.h"

#include "AppScope.h"
#include "Blocking.h"
#include "IoContext.h"
#include "MainLoop.h"

#include <JFontManager.h>
#include <JXColormap.h>
#include <JXStaticText.h>
#include <JXTextButton.h>
#include <JXUpRect.h>
#include <JXWindow.h>
#include <jXGlobals.h>

#include <cassert>
#include <cstdio>
#include <exception>

namespace async = mulberry::async;

namespace
{

// "Open Browser Again": the launch waits a few seconds for a failure, so it
// runs off the main thread; one thread for every dialog, alive until the end
// of the run (its work is in the application's scope, joined at quit)
async::IoContext& BrowserContext()
{
	static async::IoContext sContext("oauth2 browser");
	return sContext;
}

std::string WaitingText(const COAuth2SignIn::Progress& progress, bool device)
{
	std::string text;
	if (!progress.listening)
		text = std::string("Complete the sign-in in your browser, then paste the address it ends on below") +
			" (the browser cannot come back: debug switch).";
	else if (progress.browser_opened)
		text = "Complete the sign-in in your browser.";
	else
		text = "The browser could not be opened (" + progress.browser_message +
			"). Copy the URL and open it in a browser" + (device ? ", or sign in on another device." : ".");
	text += " Waiting at most " + COAuth2SignIn::Duration(progress.timeout) + ".";
	return text;
}

// The code's validity shown this much shorter than the provider's: the
// countdown runs on this computer's clock, the expiry on the provider's
const long cExpiryMargin = 60;

// "14:05"
std::string MinutesSeconds(long seconds)
{
	char text[32];
	std::snprintf(text, sizeof(text), "%ld:%02ld", seconds / 60, seconds % 60);
	return text;
}

} // namespace

COAuth2SignInDialog::COAuth2SignInDialog(JXDirector* supervisor, const COAuth2Manager::Request& request)
	: CDialogDirector(supervisor), mRequest(request),
	  mProviderName(request.provider.name.empty() ? request.provider.id : request.provider.name),
	  mSelf(std::make_shared<COAuth2SignInDialog*>(this)), mDone(false), mCancelling(false),
	  mMode(eBrowser), mAttempt(0), mExpiresAt(0), mShownRemaining(-1),
	  mTitle(NULL), mStatus(NULL), mCodeText(NULL), mExpiry(NULL),
	  mPasteLabel(NULL), mPasteInput(NULL), mPasteBtn(NULL), mPasteNote(NULL),
	  mCopyBtn(NULL), mBrowserBtn(NULL), mDeviceBtn(NULL), mNewCodeBtn(NULL), mProblemsBtn(NULL), mCancelBtn(NULL)
{
}

COAuth2SignInDialog::~COAuth2SignInDialog()
{
	*mSelf = NULL;
	mLink.reset();
	// The sign-in has ended (the dialog closes only then): its thread has
	// nothing left to run
	mIo.reset();
}

void COAuth2SignInDialog::OnCreate()
{
	const int width = 620;
	const int height = 250;

	JXWindow* window = new JXWindow(this, width, height, "");
	assert(window != NULL);
	SetWindow(window);

	JXUpRect* frame = new JXUpRect(window, JXWidget::kHElastic, JXWidget::kVElastic, 0, 0, width, height);
	assert(frame != NULL);

	mTitle = new JXStaticText("", kTrue, kFalse, NULL, frame,
		JXWidget::kHElastic, JXWidget::kFixedTop, 15, 15, width - 30, 40);
	assert(mTitle != NULL);

	mStatus = new JXStaticText("", kTrue, kFalse, NULL, frame,
		JXWidget::kHElastic, JXWidget::kFixedTop, 15, 60, width - 30, 70);
	assert(mStatus != NULL);

	// The code to type on the other device: large, bold, centred
	const int code_height = 30;
	mCodeText = new JXStaticText("", kFalse, kFalse, NULL, frame,
		JXWidget::kHElastic, JXWidget::kFixedTop, 15, 135, width - 30, code_height);
	assert(mCodeText != NULL);
	mCodeText->SetFontSize(16);
	mCodeText->SetFontStyle(JFontStyle(kTrue, kFalse, 0, kFalse, (GetColormap())->GetBlackColor()));
	mCodeText->SetFontAlign(JTextEditor::kAlignCenter);

	// Its height from the font's: a font size is in points, its pixels depend
	// on the screen's resolution (Xft.dpi), and a code taller than its box
	// was cut off
	const int code_line = static_cast<int>(mCodeText->TEGetFontManager()->GetLineHeight(
		mCodeText->GetDefaultFontName(), mCodeText->GetDefaultFontSize(), mCodeText->GetDefaultFontStyle()));
	const int code_extra = code_line + 6 > code_height ? code_line + 6 - code_height : 0;

	mExpiry = new JXStaticText("", kFalse, kFalse, NULL, frame,
		JXWidget::kHElastic, JXWidget::kFixedTop, 15, 170 + code_extra, width - 30, 20);
	assert(mExpiry != NULL);
	mExpiry->SetFontAlign(JTextEditor::kAlignCenter);

	// In the browser mode, in the same place (task 6.2): the address the
	// browser ends on, pasted, when the browser cannot come back (it runs on
	// another computer: a remote X session)
	mPasteLabel = new JXStaticText("Browser on another computer? Paste the address it ends on after the sign-in:",
		kFalse, kFalse, NULL, frame, JXWidget::kHElastic, JXWidget::kFixedTop, 15, 135, width - 30, 20);
	assert(mPasteLabel != NULL);
	mPasteInput = new CTextInputField(frame, JXWidget::kHElastic, JXWidget::kFixedTop, 15, 158, width - 140, 25);
	assert(mPasteInput != NULL);
	mPasteBtn = new JXTextButton("Use Address", frame, JXWidget::kFixedRight, JXWidget::kFixedTop,
		width - 115, 158, 100, 25);
	assert(mPasteBtn != NULL);
	mPasteBtn->SetShortcuts("^M");
	mPasteNote = new JXStaticText("", kFalse, kFalse, NULL, frame,
		JXWidget::kHElastic, JXWidget::kFixedTop, 15, 188, width - 30, 20);
	assert(mPasteNote != NULL);

	mCopyBtn = new JXTextButton("Copy URL", frame, JXWidget::kFixedLeft, JXWidget::kFixedBottom,
		15, height - 35, 100, 25);
	assert(mCopyBtn != NULL);
	mBrowserBtn = new JXTextButton("Open Browser Again", frame, JXWidget::kFixedLeft, JXWidget::kFixedBottom,
		125, height - 35, 150, 25);
	assert(mBrowserBtn != NULL);
	mDeviceBtn = new JXTextButton("Another Device...", frame, JXWidget::kFixedLeft, JXWidget::kFixedBottom,
		285, height - 35, 135, 25);
	assert(mDeviceBtn != NULL);
	mNewCodeBtn = new JXTextButton("New Code", frame, JXWidget::kFixedLeft, JXWidget::kFixedBottom,
		430, height - 35, 100, 25);
	assert(mNewCodeBtn != NULL);
	// Browser mode, in the same place (task 6.4): the errors the provider
	// shows only on its page
	mProblemsBtn = new JXTextButton("Problems...", frame, JXWidget::kFixedLeft, JXWidget::kFixedBottom,
		430, height - 35, 100, 25);
	assert(mProblemsBtn != NULL);
	mCancelBtn = new JXTextButton("Cancel", frame, JXWidget::kFixedRight, JXWidget::kFixedBottom,
		width - 85, height - 35, 70, 25);
	assert(mCancelBtn != NULL);
	mCancelBtn->SetShortcuts("^[");

	// The room the code needs: the code grows, what is below it moves down
	// (the buttons with the window's bottom)
	if (code_extra > 0)
	{
		window->AdjustSize(0, code_extra);
		mCodeText->AdjustSize(0, code_extra);
	}

	// Only for a provider with a device code endpoint (Microsoft)
	if (!mRequest.provider.SupportsDeviceCode())
		mDeviceBtn->Hide();

	ShowMode();

	ListenTo(mCopyBtn);
	ListenTo(mBrowserBtn);
	ListenTo(mDeviceBtn);
	ListenTo(mNewCodeBtn);
	ListenTo(mProblemsBtn);
	ListenTo(mPasteBtn);
	ListenTo(mCancelBtn);

	window->SetTitle("OAuth2 Sign-In");

	// A modal JX dialog needs an "OK" button: Cancel, whose push is handled
	// in Receive() before JX sees it (it stops the sign-in, it does not close)
	SetButtons(mCancelBtn, NULL);
}

void COAuth2SignInDialog::Start(std::stop_token stop)
{
	mLink.emplace(stop, Forward{mStop});
	mIo.reset(new async::IoContext("oauth2 sign-in"));
	Begin(eBrowser, false);
}

// A new attempt: the current one (if any) is stopped, and the new one runs
// after it on the same thread
void COAuth2SignInDialog::Begin(EMode mode, bool select_account)
{
	mAttemptStop.request_stop();
	mAttemptStop = std::stop_source();
	const int attempt = ++mAttempt;
	mMode = mode;
	mPaste = std::make_shared<PasteBox>();
	mURL.clear();
	mCode.clear();
	mAddress.clear();
	mExpiresAt = 0;
	mShownRemaining = -1;
	ShowMode();

	const COAuth2Manager::Request request = mRequest;
	COAuth2SignIn::Settings settings = COAuth2Tokens::SignInSettings();
	settings.select_account = select_account;
	// The URL pasted for this attempt, taken by the sign-in's thread
	const std::shared_ptr<PasteBox> paste = mPaste;
	settings.take_pasted = [paste]()
	{
		std::lock_guard<std::mutex> guard(paste->lock);
		std::string text;
		text.swap(paste->text);
		return text;
	};
	const std::shared_ptr<COAuth2SignInDialog*> self = mSelf;
	const std::stop_source cancel = mStop;
	const std::stop_source attempt_stop = mAttemptStop;
	const bool device = mode == eDevice;

	auto signin = mx::starts_on(mIo->GetScheduler(), async::Blocking(
		[request, settings, self, cancel, attempt_stop, attempt, device](std::stop_token scope_stop)
		{
			// The application's stop, the dialog's Cancel (or the caller's
			// stop), or the next attempt
			std::stop_callback quitting(scope_stop, Forward{attempt_stop});
			std::stop_callback cancelling(cancel.get_token(), Forward{attempt_stop});
			const COAuth2SignIn::ProgressFunction progress = [self, attempt](const COAuth2SignIn::Progress& step)
			{
				async::PostToMain([self, attempt, step]()
				{
					if (*self != NULL && (*self)->mAttempt == attempt)
						(*self)->OnProgress(step);
				});
			};
			Outcome outcome;
			if (device)
				outcome.ok = COAuth2SignIn::RunDevice(request, settings, progress, attempt_stop.get_token(),
					outcome.response, outcome.error);
			else
				outcome.ok = COAuth2SignIn::Run(request, settings, progress, attempt_stop.get_token(),
					outcome.response, outcome.error);
			return outcome;
		}))
		| mx::upon_error([](std::exception_ptr error) noexcept
		{
			Outcome outcome;
			outcome.error.kind = oauth2::TokenError::Kind::Protocol;
			outcome.error.message = "internal error";
			try
			{
				std::rethrow_exception(error);
			}
			catch (const std::exception& e)
			{
				outcome.error.message += std::string(": ") + e.what();
			}
			catch (...)
			{
			}
			return outcome;
		})
		| mx::upon_stopped([]() noexcept
		{
			Outcome outcome;
			outcome.error.kind = oauth2::TokenError::Kind::Cancelled;
			outcome.error.message = "cancelled";
			return outcome;
		})
		| mx::continues_on(async::Main().GetScheduler())
		| mx::then([self, attempt](Outcome outcome) noexcept
		{
			// An earlier attempt, stopped by this one: nothing to do
			if (*self != NULL && (*self)->mAttempt == attempt)
				(*self)->OnFinished(outcome);
		});
	mx::spawn(std::move(signin), async::AppScope().get_token());
}

// The texts and buttons of the mode, before its progress
void COAuth2SignInDialog::ShowMode()
{
	const bool device = mMode == eDevice;
	const std::string title = "Signing in to " + mProviderName + " as " + mRequest.user +
		(device ? " on another device..." : " in your browser...");
	mTitle->SetText(title.c_str());
	mStatus->SetText("");
	mCodeText->SetText("");
	mExpiry->SetText("");
	mCopyBtn->SetLabel(device ? "Copy Code" : "Copy URL");
	mBrowserBtn->SetLabel(device ? "Copy Address" : "Open Browser Again");
	mDeviceBtn->SetLabel(device ? "Use the Browser" : "Another Device...");
	if (device)
		mNewCodeBtn->Show();
	else
		mNewCodeBtn->Hide();
	// Only for a provider with a guide
	if (device || COAuth2ErrorAdvice::BrowserErrors(mRequest.provider).empty())
		mProblemsBtn->Hide();
	else
		mProblemsBtn->Show();

	// The code (another device), or the pasted address (browser), in the
	// same place; a pasted address belongs to its attempt
	JXWidget* const device_widgets[] = { mCodeText, mExpiry };
	JXWidget* const paste_widgets[] = { mPasteLabel, mPasteInput, mPasteBtn, mPasteNote };
	for (JXWidget* widget : device_widgets)
		device ? widget->Show() : widget->Hide();
	for (JXWidget* widget : paste_widgets)
		device ? widget->Hide() : widget->Show();
	mPasteInput->SetText(cdstring());
	mPasteNote->SetText("");
	mPasteInput->Deactivate();
	mPasteBtn->Deactivate();

	// The URL, or the code, comes with the progress
	mCopyBtn->Deactivate();
	mBrowserBtn->Deactivate();
}

void COAuth2SignInDialog::OnProgress(const COAuth2SignIn::Progress& progress)
{
	if (mDone || mCancelling)
		return;
	switch (progress.step)
	{
	case COAuth2SignIn::eChecking:
		mStatus->SetText(("Checking the client registration with " + mProviderName + "...").c_str());
		break;
	case COAuth2SignIn::eWaiting:
		mURL = progress.url;
		mStatus->SetText(WaitingText(progress, mRequest.provider.SupportsDeviceCode()).c_str());
		mCopyBtn->Activate();
		mBrowserBtn->Activate();
		mPasteInput->Activate();
		mPasteBtn->Activate();
		break;
	case COAuth2SignIn::eExchanging:
		mStatus->SetText(("Getting the tokens from " + mProviderName + "...").c_str());
		mCopyBtn->Deactivate();
		mBrowserBtn->Deactivate();
		mPasteInput->Deactivate();
		mPasteBtn->Deactivate();
		mPasteNote->SetText("");
		break;
	case COAuth2SignIn::ePasteRefused:
		mPasteNote->SetText(("This address does not end the sign-in: " + progress.message + ".").c_str());
		break;
	case COAuth2SignIn::eRequestingCode:
		mStatus->SetText(("Asking " + mProviderName + " for a code...").c_str());
		break;
	case COAuth2SignIn::eDeviceWaiting:
		mCode = progress.user_code;
		mAddress = progress.verification_uri_complete.empty() ? progress.verification_uri :
			progress.verification_uri_complete;
		// Shown a minute shorter (cExpiryMargin); the wait for the sign-in
		// still lasts the provider's whole validity
		mExpiresAt = progress.expires_at - cExpiryMargin;
		mShownRemaining = -1;
		mStatus->SetText(("On a phone or another computer, open " + progress.verification_uri +
			" and enter this code, then sign in as " + mRequest.user + ":").c_str());
		mCodeText->SetText(mCode.c_str());
		UpdateExpiry();
		mCopyBtn->Activate();
		mBrowserBtn->Activate();
		break;
	}
}

// The code's remaining time, when it changed
void COAuth2SignInDialog::UpdateExpiry()
{
	if (mMode != eDevice || mExpiresAt == 0 || mDone || mCancelling)
		return;
	long remaining = static_cast<long>(mExpiresAt - std::time(NULL));
	if (remaining < 0)
		remaining = 0;
	if (remaining == mShownRemaining)
		return;
	mShownRemaining = remaining;
	mExpiry->SetText(remaining > 0 ? ("The code expires in " + MinutesSeconds(remaining) + ".").c_str() :
		"The code has expired: press New Code for another one.");
}

void COAuth2SignInDialog::OnFinished(const Outcome& outcome)
{
	Outcome result = outcome;
	if (mCancelling)
	{
		// Cancel wins over tokens that came meanwhile
		result = Outcome();
		result.error.kind = oauth2::TokenError::Kind::Cancelled;
		result.error.message = "cancelled";
	}
	else if (result.ok && !AccountAccepted(result))
		return;		// signing in again

	mOutcome = result;
	mDone = true;
	EndDialog(kDialogClosed_OK);
}

// The account signed in (task 3.5).  False when the sign-in starts again;
// else outcome is the one to return (a refused account: cancelled)
bool COAuth2SignInDialog::AccountAccepted(Outcome& outcome)
{
	const COAuth2SignIn::AccountCheck check = COAuth2SignIn::CheckAccount(mRequest, outcome.response);
	const std::string app = CAppIdentity::Get().name;
	if (!check.note.empty())
		std::fprintf(stderr, "%s: warning: %s\n", app.c_str(), check.note.c_str());

	switch (check.result)
	{
	case COAuth2SignIn::AccountCheck::eSame:
		return true;
	case COAuth2SignIn::AccountCheck::eUnknown:
		std::fprintf(stderr, "%s: note: %s\n", app.c_str(), check.message.c_str());
		return true;
	case COAuth2SignIn::AccountCheck::eDifferent:
		break;
	}

	const std::string text = check.message + "\n\nSign in again and choose " + mRequest.user +
		" in the browser, cancel, or use the sign-in as " + check.address + " for this account anyway.";
	switch (CErrorDialog::PoseDialogTxt(CErrorDialog::eErrDialog_Caution, "Sign In Again", "Cancel", "Use Anyway",
		NULL, text.c_str(), 2))
	{
	case CErrorDialog::eBtn1:
		// The same dialog and way, the provider's account chooser this time
		// (in the browser; another device chooses its account itself)
		Begin(mMode, true);
		return false;
	case CErrorDialog::eBtn3:
		return true;
	default:
		// Nothing kept: the tokens of another account are dropped
		outcome = Outcome();
		outcome.error.kind = oauth2::TokenError::Kind::Cancelled;
		outcome.error.message = "the sign-in as " + check.address + " was not used";
		return true;
	}
}

void COAuth2SignInDialog::OnCancel()
{
	if (mDone || mCancelling)
		return;
	mCancelling = true;
	mStatus->SetText("Cancelling...");
	mCodeText->SetText("");
	mExpiry->SetText("");
	mCopyBtn->Deactivate();
	mBrowserBtn->Deactivate();
	mDeviceBtn->Deactivate();
	mNewCodeBtn->Deactivate();
	mPasteInput->Deactivate();
	mPasteBtn->Deactivate();
	mPasteNote->SetText("");
	mCancelBtn->Deactivate();
	mStop.request_stop();
}

// Another Device... / Use the Browser
void COAuth2SignInDialog::OnSwitchMode()
{
	if (mDone || mCancelling)
		return;
	Begin(mMode == eDevice ? eBrowser : eDevice, false);
}

// New Code (another device): the current code is dropped (its attempt
// stopped) and another one requested, e.g. after a sign-in that failed on
// the other device, which the provider does not report: its code would be
// waited for until it expires
void COAuth2SignInDialog::OnNewCode()
{
	if (mDone || mCancelling || mMode != eDevice)
		return;
	Begin(eDevice, false);
}

// Use Address (task 6.2): the address pasted, for the sign-in's thread to
// take (it is judged there, against the attempt's state; a refusal comes
// back as progress).  Never logged: it holds the code.
void COAuth2SignInDialog::OnUsePasted()
{
	if (mDone || mCancelling || mMode != eBrowser || !mPasteBtn->IsActive())
		return;
	const std::string text = mPasteInput->GetText().c_str();
	if (text.find_first_not_of(" \t\r\n") == std::string::npos)
	{
		mPasteNote->SetText("Paste the address first.");
		return;
	}
	{
		std::lock_guard<std::mutex> guard(mPaste->lock);
		mPaste->text = text;
	}
	mPasteNote->SetText("Checking the address...");
}

// Problems... (task 6.4): what the provider's error pages in the browser
// mean (they never come back here); Microsoft: the admin-consent address to
// copy for an administrator
void COAuth2SignInDialog::OnProblems()
{
	if (mDone || mCancelling)
		return;
	const std::string text = COAuth2ErrorAdvice::BrowserErrors(mRequest.provider);
	const std::string admin = COAuth2ErrorAdvice::AdminConsentUrl(mRequest.provider);
	if (text.empty())
		return;
	if (admin.empty())
	{
		CErrorDialog::PoseDialogTxt(CErrorDialog::eErrDialog_Note, "OK", NULL, NULL, NULL, text.c_str(), 1, false);
		return;
	}
	if (CErrorDialog::PoseDialogTxt(CErrorDialog::eErrDialog_Note, "OK", "Copy Admin Address", NULL, NULL,
			text.c_str(), 1, false) == CErrorDialog::eBtn2)
	{
		CClipboard::CopyToPrimaryClipboard(GetDisplay(), admin.c_str());
		CClipboard::CopyToSecondaryClipboard(GetDisplay(), admin.c_str());
	}
}

// Copy URL, or (another device) Copy Code
void COAuth2SignInDialog::OnCopyURL()
{
	const std::string& text = mMode == eDevice ? mCode : mURL;
	if (text.empty())
		return;
	CClipboard::CopyToPrimaryClipboard(GetDisplay(), text.c_str());
	CClipboard::CopyToSecondaryClipboard(GetDisplay(), text.c_str());
}

// Open Browser Again, or (another device) Copy Address
void COAuth2SignInDialog::OnOpenBrowser()
{
	if (mMode == eDevice)
	{
		if (!mAddress.empty())
		{
			CClipboard::CopyToPrimaryClipboard(GetDisplay(), mAddress.c_str());
			CClipboard::CopyToSecondaryClipboard(GetDisplay(), mAddress.c_str());
		}
		return;
	}
	if (mURL.empty())
		return;
	const std::string url = mURL;
	const std::shared_ptr<COAuth2SignInDialog*> self = mSelf;
	auto launch = mx::starts_on(BrowserContext().GetScheduler(), async::Blocking(
		[url](std::stop_token) { return oauth2::OpenBrowser(url); }))
		| mx::upon_error([](std::exception_ptr) noexcept
		{
			oauth2::BrowserLaunch failed;
			failed.message = "internal error";
			return failed;
		})
		| mx::continues_on(async::Main().GetScheduler())
		| mx::then([self](oauth2::BrowserLaunch result) noexcept
		{
			// Only a failure changes the text (in the browser mode still)
			COAuth2SignInDialog* dialog = *self;
			if (dialog == NULL || result.opened || dialog->mDone || dialog->mCancelling ||
				dialog->mMode != eBrowser)
				return;
			dialog->mStatus->SetText(("The browser could not be opened (" + result.message +
				"). Copy the URL and open it in a browser.").c_str());
		});
	mx::spawn(std::move(launch), async::AppScope().get_token());
}

void COAuth2SignInDialog::Receive(JBroadcaster* sender, const Message& message)
{
	if (message.Is(JXButton::kPushed))
	{
		if (sender == mCancelBtn)
		{
			OnCancel();
			return;
		}
		if (sender == mCopyBtn)
		{
			OnCopyURL();
			return;
		}
		if (sender == mBrowserBtn)
		{
			OnOpenBrowser();
			return;
		}
		if (sender == mDeviceBtn)
		{
			OnSwitchMode();
			return;
		}
		if (sender == mNewCodeBtn)
		{
			OnNewCode();
			return;
		}
		if (sender == mPasteBtn)
		{
			OnUsePasted();
			return;
		}
		if (sender == mProblemsBtn)
		{
			OnProblems();
			return;
		}
	}
	CDialogDirector::Receive(sender, message);
}

JBoolean COAuth2SignInDialog::OKToDeactivate()
{
	// The close box while signing in: a cancellation, the dialog stays until
	// the sign-in has ended
	if (!mDone)
	{
		OnCancel();
		return kFalse;
	}
	return CDialogDirector::OKToDeactivate();
}

// Each turn of the modal loop: the work posted to the main thread (the
// sign-in's progress and end) runs here, also when the periodic check does
// not (a busy dialog on screen, task 4.1)
void COAuth2SignInDialog::Continue()
{
	CDialogDirector::Continue();
	async::PollMain();
	UpdateExpiry();
}

bool COAuth2SignInDialog::PoseDialog(const COAuth2Manager::Request& request, std::stop_token stop,
	oauth2::TokenResponse& response, oauth2::TokenError& error)
{
	COAuth2SignInDialog* dlog = new COAuth2SignInDialog(JXGetApplication(), request);
	dlog->OnCreate();
	dlog->Start(stop);

	// The dialog ends only with OK, once the sign-in has ended
	// (OKToDeactivate(), OnFinished()).  A Cancel result means DoModal()
	// has already closed (deleted) it: nothing of it may be used
	if (dlog->DoModal(false) == kDialogClosed_Cancel)
	{
		response = oauth2::TokenResponse();
		error = oauth2::TokenError();
		error.kind = oauth2::TokenError::Kind::Cancelled;
		error.message = "cancelled";
		return false;
	}

	const Outcome outcome = dlog->mOutcome;
	dlog->Close();

	response = outcome.response;
	error = outcome.error;
	return outcome.ok;
}
