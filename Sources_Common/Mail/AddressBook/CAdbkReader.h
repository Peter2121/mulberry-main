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

// Address books read in the background, then opened (ASYNC-HARMONIZATION-
// PLAN.md 9.8, step 4).  No GUI; main thread.
//
// - A view asks for an address book (CAddressBookView::SetAddressBook): its
//   opening's requests sent ahead on a connection of its account's own (a
//   clone, kept while the account is logged on), on a thread, their answers
//   kept (CAdbkClient::PrepareRead); then, when the main thread is free, the
//   view's unchanged opening (CAddressBook::Open), its protocol's client
//   answering from them.  An account's reads one after the other
//   (CBackgroundQueue).
// - Until then the address book stays closed: its lookups and searches go to
//   the server, as for any closed address book (an open one answers from
//   what it holds only).
// - Not used when the address book changed meanwhile (written, renamed:
//   CAddressBook::Edited), or was opened elsewhere: read there, as before.
//   No network: read there too (its error shown, as before).
// - Its account logging off, removed, going offline or online, the computer
//   sleeping: its reads stopped and waited for, its connection deleted, the
//   views told (nothing to show).  The preferences replaced: suspended.

#ifndef __CADBKREADER__MULBERRY__
#define __CADBKREADER__MULBERRY__

#include <functional>
#include <memory>

class CAdbkProtocol;
class CAddressBook;

class CAdbkReader
{
public:
	// This address book can be read in the background (main thread)
	static bool CanRead(const CAddressBook* adbk);

	// Read in the background, then opened (main thread).  open: called once,
	// on the main thread when it is free, with the address book found again
	// (its protocol's client answering its opening from what was read, when
	// still valid), or NULL (its read stopped, or the address book gone).
	// Not called after Cancel(requester), nor after a newer Read of the same
	// requester (which replaces it)
	static void Read(CAddressBook* adbk, const void* requester, std::function<void(CAddressBook*)> open);
	static void Cancel(const void* requester);

	// Its account's reads stopped and waited for, its connection deleted
	// (main thread)
	static void StopAccount(CAdbkProtocol* proto);
	static void StopAll();

	// While it exists, no read's preparation runs (main thread)
	class StSuspend
	{
	public:
		StSuspend();
		~StSuspend();
		StSuspend(const StSuspend&) = delete;
		StSuspend& operator=(const StSuspend&) = delete;
	private:
		struct SImpl;
		std::unique_ptr<SImpl>	mImpl;
	};
};

#endif
