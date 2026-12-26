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

// The logons run in the background, counted per server (async plan 9.7,
// step 3).  No GUI, main thread only.
//
// The account starts (CAccountStarter) and the mailboxes' logons
// (CMboxConnector) share the limit: two accounts on one server, or an
// account's start and another account's mailbox logons there, are not a
// burst of AUTHENTICATEs.  Once a logon is given back and what follows it is
// done, Wake() tries the waiting ones again: the account starts first (a
// mailbox's logon is for an account started already).

#ifndef __CSERVERLOGONS__MULBERRY__
#define __CSERVERLOGONS__MULBERRY__

#include <functional>
#include <string>

class CServerLogons
{
public:
	// The waiting logons, in the order they are woken
	enum EWaiting
	{
		eAccountStarts = 0,
		eMailboxLogons,
		eWaitingCount
	};

	// "imap.gmail.com": a server field's host, without port, in lower case
	static std::string Key(const std::string& server);

	// One more logon to this server, if under its limit (or anyway: a logon
	// the user waits for)
	static bool Take(const std::string& key, bool anyway = false);

	// A logon over
	static void Give(const std::string& key);

	// The waiting logons of every queue tried again (each queue's next())
	static void Wake();

	// Logons running to this server
	static unsigned int Running(const std::string& key);

	// What tries a queue's waiting logons again
	static void SetWaiting(EWaiting which, std::function<void()> next);

	// The logons to one server at a time (to become a preference with the new
	// GUI toolkit)
	static const unsigned int cMaxPerServer = 1;
};

#endif
