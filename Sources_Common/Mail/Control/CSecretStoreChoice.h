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

// Choosing the secret store at start (OAUTH2-PLAN.md, task 2.5, sequence
// decided 2026-11-29), without Mulberry or GUI dependencies.  The store is
// found from what exists, at every start; no other record is kept:
//
// 1. the application keyring file exists: it is used, and the system
//    keyring is never contacted;
// 2. built without the system keyring: "Use a Mulberry keyring" or
//    "Continue without keyring";
// 3. the system keyring:
//    - not answering (no session bus, no provider, no default collection):
//      Retry, "Use a Mulberry keyring" or "Continue without keyring";
//    - the marker item found, locked or not: used (the provider asks to
//      unlock it when a secret is first read);
//    - unlocked, no marker: the first-start question (system keyring,
//      Mulberry keyring, or continue without);
//    - locked, the marker not visible (a locked KeePassXC database shows
//      nothing): the provider's unlock prompt; unlocked, back to 3;
//      cancelled, not answered in time, or still locked after it: "Use a
//      Mulberry keyring" or "Continue without keyring".
//
// ChooseStore() runs this sequence; the application gives it the facts and
// shows the dialogs.  Also here: the passphrase policy of a new application
// keyring.

#ifndef __CSECRETSTORECHOICE__MULBERRY__
#define __CSECRETSTORECHOICE__MULBERRY__

#include <string>

namespace secretstore
{

// ---------------------------------------------------------------------------
// The choice at start
// ---------------------------------------------------------------------------

// What the system keyring shows, looked at without unlocking anything
enum class SystemState
{
	NotSupported,		// built without the system keyring
	NotAnswering,		// no session bus, no provider, or no default collection
	MarkerFound,		// the marker item is there (the keyring may be locked)
	MarkerNotFound,		// unlocked, and no marker
	Locked				// locked, and the marker not visible
};

class ChoiceFacts
{
public:
	virtual ~ChoiceFacts() {}
	virtual bool KeyringFileExists() = 0;
	// Asked only when the keyring file does not exist; again after Retry
	// or an unlock
	virtual SystemState ProbeSystem() = 0;
};

// The answers of the dialogs
enum class FirstStartAnswer
{
	SystemKeyring,
	AppKeyring,
	NoKeyring			// also when the dialog is closed
};
enum class KeyringAnswer
{
	AppKeyring,
	NoKeyring
};
enum class NotAnsweringAnswer
{
	Retry,
	AppKeyring,
	NoKeyring
};

class ChoiceDialogs
{
public:
	virtual ~ChoiceDialogs() {}
	// The first-start question: the system keyring, a Mulberry keyring, or
	// continue without
	virtual FirstStartAnswer AskFirstStart() = 0;
	// A Mulberry keyring, or continue without
	virtual KeyringAnswer AskAppKeyringOrNone() = 0;
	// "No system keyring is answering. If you keep <app>'s passwords in one
	// (KeePassXC...), start it and choose Retry."
	virtual NotAnsweringAnswer AskSystemNotAnswering() = 0;
	// The provider's own unlock prompt: true when unlocked
	virtual bool UnlockSystem() = 0;
};

enum class Outcome
{
	UseKeyringFile,		// open it: its passphrase is asked
	UseSystem,			// the marker was found: use the system keyring
	ChooseSystem,		// chosen now: write the marker, then use the system keyring
	CreateKeyringFile,	// a new Mulberry keyring (passphrase typed twice, the policy below)
	NoKeyring			// no keyring: secrets in memory for this session
};

Outcome ChooseStore(ChoiceFacts& facts, ChoiceDialogs& dialogs);

// For logs and tests: "use-keyring-file"...
const char* OutcomeName(Outcome outcome);
const char* SystemStateName(SystemState state);

// ---------------------------------------------------------------------------
// The passphrase policy of a new application keyring
// ---------------------------------------------------------------------------

// The rules a passphrase misses, as flags (0: accepted).  Letters and
// digits are counted in ASCII; other characters are allowed (and count in
// the length, one per UTF-8 character).
enum PassphraseRule
{
	ePassphraseLength = 1 << 0,			// at least 8 characters
	ePassphraseLowercase = 1 << 1,		// a lowercase letter (a-z)
	ePassphraseUppercase = 1 << 2,		// an uppercase letter (A-Z)
	ePassphraseDigit = 1 << 3			// a digit (0-9)
};
const unsigned cPassphraseMinLength = 8;

unsigned CheckPassphrase(const std::string& passphrase);

// The missing rules in one sentence, for the dialog:
// "The passphrase needs at least 8 characters and an uppercase letter."
// Empty when none is missing.
std::string PassphraseMessage(unsigned missing);

} // namespace secretstore

#endif
