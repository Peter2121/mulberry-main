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

// Tests of textinput::SingleLine: values typed or pasted with line breaks
// and blanks.  No GUI.

#include "CTextInput.h"

#include <cstdio>
#include <string>

namespace
{

int sChecks = 0;
int sFailures = 0;

void Check(const std::string& input, const std::string& expected, int line)
{
	++sChecks;
	const std::string got = textinput::SingleLine(input);
	if (got != expected)
	{
		++sFailures;
		std::fprintf(stderr, "FAILED line %d: got \"%s\", expected \"%s\"\n", line, got.c_str(), expected.c_str());
	}
}

#define CHECK(input, expected) Check((input), (expected), __LINE__)

} // namespace

int main()
{
	// Unchanged
	CHECK("outlook.office365.com", "outlook.office365.com");
	CHECK("", "");
	CHECK("a b", "a b");		// blanks inside are kept

	// Blanks and line ends at the ends
	CHECK("  imap.gmail.com\t", "imap.gmail.com");
	CHECK("imap.gmail.com\r\n", "imap.gmail.com");
	CHECK("\n\n user@example.com", "user@example.com");

	// Several lines: the first one not blank (the value found in a
	// preferences file, task 4.1)
	CHECK("\noutlook.office365.com\noutlook.office365.com", "outlook.office365.com");
	CHECK(" \t\r\n  \nsecond\nthird", "second");
	CHECK("first\r\nsecond", "first");

	// Nothing but blanks
	CHECK(" \t\r\n \n", "");

	if (sFailures)
	{
		std::fprintf(stderr, "text-input-test: %d of %d checks failed\n", sFailures, sChecks);
		return 1;
	}
	std::printf("text-input-test: all %d checks passed\n", sChecks);
	return 0;
}
