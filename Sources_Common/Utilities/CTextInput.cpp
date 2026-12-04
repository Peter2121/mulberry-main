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

#include "CTextInput.h"

namespace textinput
{

namespace
{

bool IsLineEnd(char c)
{
	return c == '\n' || c == '\r';
}

bool IsBlank(char c)
{
	return c == ' ' || c == '\t' || c == '\v' || c == '\f';
}

} // namespace

std::string SingleLine(const std::string& text)
{
	std::string::size_type start = 0;
	while (start < text.size())
	{
		std::string::size_type end = start;
		while (end < text.size() && !IsLineEnd(text[end]))
			++end;

		// This line without blanks at either end
		std::string::size_type first = start;
		while (first < end && IsBlank(text[first]))
			++first;
		std::string::size_type last = end;
		while (last > first && IsBlank(text[last - 1]))
			--last;
		if (last > first)
			return text.substr(first, last - first);

		start = end + 1;
	}
	return std::string();
}

} // namespace textinput
