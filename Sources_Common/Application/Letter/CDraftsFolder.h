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

// The IMAP account a letter's draft belongs to, and that account's Drafts
// folder (no GUI).
//
// The account, first found of:
//  1. a draft opened from a mailbox: that mailbox's account (saved again where
//     it came from);
//  2. a reply, forward, bounce...: the account of the original message;
//  3. the account the letter was created from (New Message from a mailbox or
//     an account);
//  4. the account whose tied identity is the letter's identity.
// None found: the caller asks (a draft is never saved silently to another
// account's folder).
//
// The folder: the account's Drafts setting when that mailbox exists, else the
// server's \Drafts folder (SPECIAL-USE), then stored as the account's setting;
// none: the caller asks, only when saving a draft by the user's command, the
// account logged on.

#ifndef __CDRAFTSFOLDER__MULBERRY__
#define __CDRAFTSFOLDER__MULBERRY__

#include "cdstring.h"

class CIdentity;
class CMbox;
class CMboxProtocol;
class CMessageList;

class CDraftsFolder
{
public:
	// The account of a draft (IMAP only); NULL when none.
	//   last_draft: the mailbox (account name) the draft was opened from or last saved to
	//   msgs: the letter's original messages (reply, forward...), may be NULL
	//   created_from: the account (name) the letter was created from
	//   id: the letter's identity, may be NULL
	static CMboxProtocol* FindAccount(const cdstring& last_draft, const CMessageList* msgs,
										const cdstring& created_from, const CIdentity* id);

	// The account's Drafts folder (the account logged on); NULL when none
	static CMbox* FindFolder(CMboxProtocol* proto);

	// The folder chosen by the user, stored as its account's Drafts setting
	static void Store(const CMbox* mbox);

private:
	static CMboxProtocol* IMAPAccount(CMboxProtocol* proto);
};

#endif
