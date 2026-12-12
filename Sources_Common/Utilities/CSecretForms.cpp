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

#include "CSecretForms.h"

#include "CCharSpecials.h"
#include "CSecretScan.h"
#include "cdstring.h"

#include <cstring>
#include <string>
#include <vector>

namespace secretforms
{

namespace
{

std::string Percent(const std::string& text, bool upper)
{
	static const char* const cUpper = "0123456789ABCDEF";
	static const char* const cLower = "0123456789abcdef";
	const char* const digits = upper ? cUpper : cLower;
	std::string result;
	for (unsigned char c : text)
	{
		if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') ||
				c == '-' || c == '.' || c == '_' || c == '~')
			result += static_cast<char>(c);
		else
		{
			result += '%';
			result += digits[c >> 4];
			result += digits[c & 0x0F];
		}
	}
	return result;
}

void WipeCd(cdstring& text)
{
	if (text.length())
		::memset(text.c_str_mod(), 0, text.length());
}

std::string Std(const cdstring& text)
{
	return std::string(text.c_str(), text.length());
}

void Add(std::vector<std::string>& forms, std::string form)
{
	for (const std::string& known : forms)
	{
		if (known == form)
		{
			secretscan::Wipe(form);
			return;
		}
	}
	forms.push_back(std::move(form));
}

} // namespace

void Remember(const char* secret)
{
	if (secret == NULL || std::strlen(secret) < secretscan::cMinimumLength)
		return;

	std::vector<std::string> forms;
	forms.push_back(secret);

	// As a quoted field escapes it
	cdstring escaped(secret);
	escaped.FilterInEscapeChars(cCEscapeChar);
	Add(forms, Std(escaped));

	// As written in ISO-8859-15, when it is within it
	cdstring iso(secret);
	if (iso.IsISO_8859_15_Subset())
	{
		iso.FromUTF8ToISO();
		Add(forms, Std(iso));
		cdstring iso_escaped(iso);
		iso_escaped.FilterInEscapeChars(cCEscapeChar);
		Add(forms, Std(iso_escaped));
		WipeCd(iso_escaped);
	}

	// As in a URL
	Add(forms, Percent(forms.front(), true));
	Add(forms, Percent(forms.front(), false));

	secretscan::Registry::Get().Add(forms);

	WipeCd(escaped);
	WipeCd(iso);
	for (std::string& form : forms)
		secretscan::Wipe(form);
}

void Remember(const cdstring& secret)
{
	Remember(secret.c_str());
}

} // namespace secretforms
