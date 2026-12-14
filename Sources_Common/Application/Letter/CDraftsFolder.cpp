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

#include "CDraftsFolder.h"

#include "CIdentity.h"
#include "CMailAccount.h"
#include "CMailAccountManager.h"
#include "CMbox.h"
#include "CMboxProtocol.h"
#include "CMessage.h"
#include "CMessageList.h"
#include "CPreferences.h"

CMboxProtocol* CDraftsFolder::IMAPAccount(CMboxProtocol* proto)
{
	if ((proto == NULL) || (proto->GetMailAccount() == NULL) || !proto->GetMailAccount()->IsIMAP())
		return NULL;
	return proto;
}

CMboxProtocol* CDraftsFolder::FindAccount(const cdstring& last_draft, const CMessageList* msgs,
											const cdstring& created_from, const CIdentity* id)
{
	CMailAccountManager* mgr = CMailAccountManager::sMailAccountManager;
	if (mgr == NULL)
		return NULL;

	// 1. The mailbox the draft was opened from or last saved to: its account
	// (named before the separator)
	if (!last_draft.empty())
	{
		CMboxProtocol* proto = IMAPAccount(mgr->GetProtocol(last_draft));
		if (proto != NULL)
			return proto;
	}

	// 2. The original message's account
	if ((msgs != NULL) && !msgs->empty())
	{
		for(CMessageList::const_iterator iter = msgs->begin(); iter != msgs->end(); iter++)
		{
			if ((*iter != NULL) && ((*iter)->GetMbox() != NULL))
			{
				CMboxProtocol* proto = IMAPAccount((*iter)->GetMbox()->GetProtocol());
				if (proto != NULL)
					return proto;
			}
		}
	}

	// 3. The account the letter was created from
	if (!created_from.empty())
	{
		CMboxProtocol* proto = IMAPAccount(mgr->GetProtocol(created_from));
		if (proto != NULL)
			return proto;
	}

	// 4. The account whose tied identity is the letter's
	if (id != NULL)
	{
		for(CMboxProtocolList::iterator iter = mgr->GetProtocolList().begin(); iter != mgr->GetProtocolList().end(); iter++)
		{
			const CMailAccount* acct = (*iter)->GetMailAccount();
			if ((acct != NULL) && acct->GetTieIdentity() && (acct->GetTiedIdentity() == id->GetIdentity()) &&
				(IMAPAccount(*iter) != NULL))
				return *iter;
		}
	}

	return NULL;
}

CMbox* CDraftsFolder::FindFolder(CMboxProtocol* proto)
{
	if ((proto == NULL) || !proto->IsLoggedOn() || (proto->GetMailAccount() == NULL))
		return NULL;

	// The account's setting, when it is one of its mailboxes
	const cdstring& name = proto->GetMailAccount()->GetDraftsMailbox();
	if (!name.empty())
	{
		CMbox* mbox = CMailAccountManager::sMailAccountManager->FindMboxAccount(name);
		if ((mbox != NULL) && (mbox->GetProtocol() == proto))
			return mbox;
	}

	// The server's \Drafts folder, stored
	CMbox* drafts = proto->FindSpecialUse(CMbox::eSpecialDrafts);
	if (drafts != NULL)
		Store(drafts);
	return drafts;
}

void CDraftsFolder::Store(const CMbox* mbox)
{
	if ((mbox == NULL) || (mbox->GetProtocol() == NULL) || (mbox->GetProtocol()->GetMailAccount() == NULL))
		return;
	CMailAccount* acct = mbox->GetProtocol()->GetMailAccount();
	if (acct->GetDraftsMailbox() != mbox->GetAccountName())
	{
		acct->SetDraftsMailbox(mbox->GetAccountName());
		CPreferences::sPrefs->mMailAccounts.SetDirty();
	}
}
