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

#include "CSecretStoreChoice.h"

#include <vector>

namespace secretstore
{

namespace
{

Outcome FromKeyringAnswer(KeyringAnswer answer)
{
	return answer == KeyringAnswer::AppKeyring ? Outcome::CreateKeyringFile : Outcome::NoKeyring;
}

} // namespace

Outcome ChooseStore(ChoiceFacts& facts, ChoiceDialogs& dialogs)
{
	// 1. The keyring file wins, without asking the system keyring anything
	if (facts.KeyringFileExists())
		return Outcome::UseKeyringFile;

	bool unlocked = false;		// the provider's prompt was answered once
	for (;;)
	{
		switch (facts.ProbeSystem())
		{
		case SystemState::NotSupported:
			return FromKeyringAnswer(dialogs.AskAppKeyringOrNone());

		case SystemState::NotAnswering:
			switch (dialogs.AskSystemNotAnswering())
			{
			case NotAnsweringAnswer::Retry:
				continue;
			case NotAnsweringAnswer::AppKeyring:
				return Outcome::CreateKeyringFile;
			case NotAnsweringAnswer::NoKeyring:
				return Outcome::NoKeyring;
			}
			return Outcome::NoKeyring;

		case SystemState::MarkerFound:
			return Outcome::UseSystem;

		case SystemState::MarkerNotFound:
			switch (dialogs.AskFirstStart())
			{
			case FirstStartAnswer::SystemKeyring:
				return Outcome::ChooseSystem;
			case FirstStartAnswer::AppKeyring:
				return Outcome::CreateKeyringFile;
			case FirstStartAnswer::NoKeyring:
				return Outcome::NoKeyring;
			}
			return Outcome::NoKeyring;

		case SystemState::Locked:
			// The provider's prompt, once: cancelled, not answered, or still
			// locked after it (no loop): the system keyring is not offered
			if (unlocked || !dialogs.UnlockSystem())
				return FromKeyringAnswer(dialogs.AskAppKeyringOrNone());
			unlocked = true;
			continue;
		}
		return Outcome::NoKeyring;
	}
}

const char* OutcomeName(Outcome outcome)
{
	switch (outcome)
	{
	case Outcome::UseKeyringFile:		return "use-keyring-file";
	case Outcome::UseSystem:			return "use-system";
	case Outcome::ChooseSystem:			return "choose-system";
	case Outcome::CreateKeyringFile:	return "create-keyring-file";
	case Outcome::NoKeyring:			return "no-keyring";
	}
	return "unknown";
}

const char* SystemStateName(SystemState state)
{
	switch (state)
	{
	case SystemState::NotSupported:		return "not-supported";
	case SystemState::NotAnswering:		return "not-answering";
	case SystemState::MarkerFound:		return "marker-found";
	case SystemState::MarkerNotFound:	return "marker-not-found";
	case SystemState::Locked:			return "locked";
	}
	return "unknown";
}

unsigned CheckPassphrase(const std::string& passphrase)
{
	unsigned characters = 0;
	bool lower = false;
	bool upper = false;
	bool digit = false;
	for (const char c : passphrase)
	{
		const unsigned char byte = c;
		if ((byte & 0xC0) != 0x80)		// not a UTF-8 continuation byte
			++characters;
		lower = lower || (byte >= 'a' && byte <= 'z');
		upper = upper || (byte >= 'A' && byte <= 'Z');
		digit = digit || (byte >= '0' && byte <= '9');
	}
	unsigned missing = 0;
	if (characters < cPassphraseMinLength)
		missing |= ePassphraseLength;
	if (!lower)
		missing |= ePassphraseLowercase;
	if (!upper)
		missing |= ePassphraseUppercase;
	if (!digit)
		missing |= ePassphraseDigit;
	return missing;
}

std::string PassphraseMessage(unsigned missing)
{
	std::vector<std::string> parts;
	if (missing & ePassphraseLength)
		parts.push_back("at least " + std::to_string(cPassphraseMinLength) + " characters");
	if (missing & ePassphraseLowercase)
		parts.push_back("a lowercase letter");
	if (missing & ePassphraseUppercase)
		parts.push_back("an uppercase letter");
	if (missing & ePassphraseDigit)
		parts.push_back("a digit");
	if (parts.empty())
		return std::string();
	std::string text = "The passphrase needs ";
	for (size_t i = 0; i < parts.size(); ++i)
	{
		if (i > 0)
			text += i + 1 == parts.size() ? " and " : ", ";
		text += parts[i];
	}
	return text + ".";
}

} // namespace secretstore
