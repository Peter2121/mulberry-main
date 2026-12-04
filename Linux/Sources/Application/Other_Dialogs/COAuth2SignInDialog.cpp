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
#include "COAuth2Tokens.h"

#include "AppScope.h"
#include "Blocking.h"
#include "IoContext.h"
#include "MainLoop.h"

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

std::string WaitingText(const COAuth2SignIn::Progress& progress)
{
	std::string text;
	if (progress.browser_opened)
		text = "Complete the sign-in in your browser.";
	else
		text = "The browser could not be opened (" + progress.browser_message +
			"). Copy the URL and open it in a browser.";
	text += " Waiting at most " + COAuth2SignIn::Duration(progress.timeout) + ".";
	return text;
}

} // namespace

COAuth2SignInDialog::COAuth2SignInDialog(JXDirector* supervisor, const COAuth2Manager::Request& request)
	: CDialogDirector(supervisor), mRequest(request),
	  mProviderName(request.provider.name.empty() ? request.provider.id : request.provider.name),
	  mSelf(std::make_shared<COAuth2SignInDialog*>(this)), mDone(false), mCancelling(false),
	  mStatus(NULL), mCopyBtn(NULL), mBrowserBtn(NULL), mCancelBtn(NULL)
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
	const int width = 480;
	const int height = 190;

	JXWindow* window = new JXWindow(this, width, height, "");
	assert(window != NULL);
	SetWindow(window);

	JXUpRect* frame = new JXUpRect(window, JXWidget::kHElastic, JXWidget::kVElastic, 0, 0, width, height);
	assert(frame != NULL);

	const std::string title = "Signing in to " + mProviderName + " as " + mRequest.user + " in your browser...";
	JXStaticText* message = new JXStaticText(title.c_str(), kTrue, kFalse, NULL, frame,
		JXWidget::kHElastic, JXWidget::kFixedTop, 15, 15, width - 30, 40);
	assert(message != NULL);

	mStatus = new JXStaticText("", kTrue, kFalse, NULL, frame,
		JXWidget::kHElastic, JXWidget::kFixedTop, 15, 60, width - 30, 80);
	assert(mStatus != NULL);

	mCopyBtn = new JXTextButton("Copy URL", frame, JXWidget::kFixedLeft, JXWidget::kFixedBottom,
		15, height - 35, 100, 25);
	assert(mCopyBtn != NULL);
	mBrowserBtn = new JXTextButton("Open Browser Again", frame, JXWidget::kFixedLeft, JXWidget::kFixedBottom,
		125, height - 35, 160, 25);
	assert(mBrowserBtn != NULL);
	mCancelBtn = new JXTextButton("Cancel", frame, JXWidget::kFixedRight, JXWidget::kFixedBottom,
		width - 85, height - 35, 70, 25);
	assert(mCancelBtn != NULL);
	mCancelBtn->SetShortcuts("^[");

	// The URL comes with the browser
	mCopyBtn->Deactivate();
	mBrowserBtn->Deactivate();

	ListenTo(mCopyBtn);
	ListenTo(mBrowserBtn);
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
	Begin(false);
}

void COAuth2SignInDialog::Begin(bool select_account)
{
	const COAuth2Manager::Request request = mRequest;
	COAuth2SignIn::Settings settings = COAuth2Tokens::SignInSettings();
	settings.select_account = select_account;
	const std::shared_ptr<COAuth2SignInDialog*> self = mSelf;
	const std::stop_source cancel = mStop;

	auto signin = mx::starts_on(mIo->GetScheduler(), async::Blocking(
		[request, settings, self, cancel](std::stop_token scope_stop)
		{
			// The dialog's Cancel, the caller's stop, or the application's
			std::stop_callback quitting(scope_stop, Forward{cancel});
			const COAuth2SignIn::ProgressFunction progress = [self](const COAuth2SignIn::Progress& step)
			{
				async::PostToMain([self, step]()
				{
					if (*self != NULL)
						(*self)->OnProgress(step);
				});
			};
			Outcome outcome;
			outcome.ok = COAuth2SignIn::Run(request, settings, progress, cancel.get_token(), outcome.response,
				outcome.error);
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
		| mx::then([self](Outcome outcome) noexcept
		{
			if (*self != NULL)
				(*self)->OnFinished(outcome);
		});
	mx::spawn(std::move(signin), async::AppScope().get_token());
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
		mStatus->SetText(WaitingText(progress).c_str());
		mCopyBtn->Activate();
		mBrowserBtn->Activate();
		break;
	case COAuth2SignIn::eExchanging:
		mStatus->SetText(("Getting the tokens from " + mProviderName + "...").c_str());
		mCopyBtn->Deactivate();
		mBrowserBtn->Deactivate();
		break;
	}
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
		// The same dialog, the provider's account chooser this time
		mURL.clear();
		mCopyBtn->Deactivate();
		mBrowserBtn->Deactivate();
		mStatus->SetText("");
		Begin(true);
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
	mCopyBtn->Deactivate();
	mBrowserBtn->Deactivate();
	mCancelBtn->Deactivate();
	mStop.request_stop();
}

void COAuth2SignInDialog::OnCopyURL()
{
	if (mURL.empty())
		return;
	CClipboard::CopyToPrimaryClipboard(GetDisplay(), mURL.c_str());
	CClipboard::CopyToSecondaryClipboard(GetDisplay(), mURL.c_str());
}

void COAuth2SignInDialog::OnOpenBrowser()
{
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
			// Only a failure changes the text
			COAuth2SignInDialog* dialog = *self;
			if (dialog == NULL || result.opened || dialog->mDone || dialog->mCancelling)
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
}

bool COAuth2SignInDialog::PoseDialog(const COAuth2Manager::Request& request, std::stop_token stop,
	oauth2::TokenResponse& response, oauth2::TokenError& error)
{
	COAuth2SignInDialog* dlog = new COAuth2SignInDialog(JXGetApplication(), request);
	dlog->OnCreate();
	dlog->Start(stop);
	dlog->DoModal(false);

	const Outcome outcome = dlog->mOutcome;
	dlog->Close();

	response = outcome.response;
	error = outcome.error;
	return outcome.ok;
}
