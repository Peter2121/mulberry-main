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

// Tests of CSecretStoreChoice (OAUTH2-PLAN.md, task 2.5): the choice at
// start with simulated facts and dialogs, and the passphrase policy.  No
// bus, no GUI.

#include "CSecretStoreChoice.h"

#include <cstdio>
#include <string>
#include <vector>

using namespace secretstore;

namespace
{

int sChecks = 0;
int sFailures = 0;

void Check(bool ok, const char* what, int line)
{
	++sChecks;
	if (!ok)
	{
		++sFailures;
		std::printf("FAILED (line %d): %s\n", line, what);
	}
}
#define CHECK(x) Check((x), #x, __LINE__)

// Simulated facts: the system keyring's states, one per probe
class Facts : public ChoiceFacts
{
public:
	bool						keyring_file = false;
	std::vector<SystemState>	states;
	size_t						probes = 0;

	virtual bool KeyringFileExists() { return keyring_file; }
	virtual SystemState ProbeSystem()
	{
		if (probes >= states.size())
		{
			++probes;
			std::printf("FAILED: probed more often than expected\n");
			++sFailures;
			return SystemState::NotSupported;
		}
		return states[probes++];
	}
};

// Simulated dialogs: scripted answers, and the dialogs shown, in order
class Dialogs : public ChoiceDialogs
{
public:
	FirstStartAnswer				first = FirstStartAnswer::NoKeyring;
	KeyringAnswer					keyring = KeyringAnswer::NoKeyring;
	std::vector<NotAnsweringAnswer>	not_answering;
	std::vector<bool>				unlocks;
	std::string						shown;		// "first keyring not-answering unlock "

	virtual FirstStartAnswer AskFirstStart() { shown += "first "; return first; }
	virtual KeyringAnswer AskAppKeyringOrNone() { shown += "keyring "; return keyring; }
	virtual NotAnsweringAnswer AskSystemNotAnswering()
	{
		shown += "not-answering ";
		const size_t n = Count("not-answering ") - 1;
		return n < not_answering.size() ? not_answering[n] : NotAnsweringAnswer::NoKeyring;
	}
	virtual bool UnlockSystem()
	{
		shown += "unlock ";
		const size_t n = Count("unlock ") - 1;
		return n < unlocks.size() && unlocks[n];
	}

private:
	size_t Count(const std::string& what) const
	{
		size_t count = 0;
		for (size_t at = shown.find(what); at != std::string::npos; at = shown.find(what, at + 1))
			++count;
		return count;
	}
};

typedef SystemState S;

void TestChoice()
{
	// 1. The keyring file: used, the system keyring never asked, no dialog
	{
		Facts f;
		f.keyring_file = true;
		Dialogs d;
		CHECK(ChooseStore(f, d) == Outcome::UseKeyringFile && f.probes == 0 && d.shown.empty());
	}
	// 2. Built without the system keyring: a Mulberry keyring or none
	{
		Facts f;
		f.states = { S::NotSupported };
		Dialogs d;
		d.keyring = KeyringAnswer::AppKeyring;
		CHECK(ChooseStore(f, d) == Outcome::CreateKeyringFile && d.shown == "keyring ");
		d = Dialogs();
		f.probes = 0;
		CHECK(ChooseStore(f, d) == Outcome::NoKeyring && d.shown == "keyring ");
	}
	// 3. The marker found (locked or not): used, no dialog
	{
		Facts f;
		f.states = { S::MarkerFound };
		Dialogs d;
		CHECK(ChooseStore(f, d) == Outcome::UseSystem && f.probes == 1 && d.shown.empty());
	}
	// Unlocked, no marker: the first-start question, each answer
	{
		Facts f;
		f.states = { S::MarkerNotFound };
		Dialogs d;
		d.first = FirstStartAnswer::SystemKeyring;
		CHECK(ChooseStore(f, d) == Outcome::ChooseSystem && d.shown == "first ");
		f.probes = 0;
		d.first = FirstStartAnswer::AppKeyring;
		CHECK(ChooseStore(f, d) == Outcome::CreateKeyringFile);
		f.probes = 0;
		d.first = FirstStartAnswer::NoKeyring;
		CHECK(ChooseStore(f, d) == Outcome::NoKeyring);
	}
	// Not answering: Retry until it answers, then the marker
	{
		Facts f;
		f.states = { S::NotAnswering, S::NotAnswering, S::MarkerFound };
		Dialogs d;
		d.not_answering = { NotAnsweringAnswer::Retry, NotAnsweringAnswer::Retry };
		CHECK(ChooseStore(f, d) == Outcome::UseSystem && f.probes == 3);
		CHECK(d.shown == "not-answering not-answering ");
	}
	// Not answering: a Mulberry keyring, or none
	{
		Facts f;
		f.states = { S::NotAnswering };
		Dialogs d;
		d.not_answering = { NotAnsweringAnswer::AppKeyring };
		CHECK(ChooseStore(f, d) == Outcome::CreateKeyringFile);
		f.probes = 0;
		d = Dialogs();
		d.not_answering = { NotAnsweringAnswer::NoKeyring };
		CHECK(ChooseStore(f, d) == Outcome::NoKeyring);
	}
	// Locked, the marker hidden: unlocked, then the marker is seen
	{
		Facts f;
		f.states = { S::Locked, S::MarkerFound };
		Dialogs d;
		d.unlocks = { true };
		CHECK(ChooseStore(f, d) == Outcome::UseSystem && d.shown == "unlock ");
	}
	// Locked, unlocked, no marker: the first-start question
	{
		Facts f;
		f.states = { S::Locked, S::MarkerNotFound };
		Dialogs d;
		d.unlocks = { true };
		d.first = FirstStartAnswer::SystemKeyring;
		CHECK(ChooseStore(f, d) == Outcome::ChooseSystem && d.shown == "unlock first ");
	}
	// Locked, the prompt cancelled: the system keyring is not offered again
	{
		Facts f;
		f.states = { S::Locked };
		Dialogs d;
		d.unlocks = { false };
		d.keyring = KeyringAnswer::AppKeyring;
		CHECK(ChooseStore(f, d) == Outcome::CreateKeyringFile && d.shown == "unlock keyring ");
	}
	// Locked, "unlocked" but still locked: no second prompt, no loop
	{
		Facts f;
		f.states = { S::Locked, S::Locked };
		Dialogs d;
		d.unlocks = { true, true };
		CHECK(ChooseStore(f, d) == Outcome::NoKeyring && d.shown == "unlock keyring " && f.probes == 2);
	}
	// Not answering, Retry, then locked, unlocked, marker
	{
		Facts f;
		f.states = { S::NotAnswering, S::Locked, S::MarkerFound };
		Dialogs d;
		d.not_answering = { NotAnsweringAnswer::Retry };
		d.unlocks = { true };
		CHECK(ChooseStore(f, d) == Outcome::UseSystem && d.shown == "not-answering unlock ");
	}
	CHECK(std::string(OutcomeName(Outcome::CreateKeyringFile)) == "create-keyring-file");
	CHECK(std::string(SystemStateName(SystemState::Locked)) == "locked");
}

void TestPassphrase()
{
	// The plan's examples
	CHECK(CheckPassphrase("password") == (ePassphraseUppercase | ePassphraseDigit));
	CHECK(CheckPassphrase("abcdefgh") == (ePassphraseUppercase | ePassphraseDigit));
	CHECK(CheckPassphrase("ABCD1234") == ePassphraseLowercase);
	CHECK(CheckPassphrase("Abc123") == ePassphraseLength);
	CHECK(CheckPassphrase("sDf5az3r") == 0);

	CHECK(CheckPassphrase("") == (ePassphraseLength | ePassphraseLowercase | ePassphraseUppercase | ePassphraseDigit));
	CHECK(CheckPassphrase("Ab1 ;-+*") == 0);							// other characters allowed
	CHECK(CheckPassphrase("Ab1\xc3\xa9\xc3\xa9\xc3\xa9") == ePassphraseLength);	// 6 characters, 9 bytes
	CHECK(CheckPassphrase("Ab1\xc3\xa9\xc3\xa9\xc3\xa9\xc3\xa9\xc3\xa9") == 0);	// 8 characters
	CHECK(CheckPassphrase("\xc3\xa9\xc3\xa9\xc3\xa9\xc3\xa9\xc3\x89\xc3\x89" "12") == (ePassphraseLowercase |
		ePassphraseUppercase));										// non-ASCII letters do not count

	CHECK(PassphraseMessage(0).empty());
	CHECK(PassphraseMessage(ePassphraseLength) == "The passphrase needs at least 8 characters.");
	CHECK(PassphraseMessage(ePassphraseUppercase | ePassphraseDigit) ==
		"The passphrase needs an uppercase letter and a digit.");
	CHECK(PassphraseMessage(CheckPassphrase("")) ==
		"The passphrase needs at least 8 characters, a lowercase letter, an uppercase letter and a digit.");
}

} // namespace

int main()
{
	TestChoice();
	TestPassphrase();
	if (sFailures)
	{
		std::printf("secret-store-choice-test: %d of %d checks failed\n", sFailures, sChecks);
		return 1;
	}
	std::printf("secret-store-choice-test: all %d checks passed\n", sChecks);
	return 0;
}
