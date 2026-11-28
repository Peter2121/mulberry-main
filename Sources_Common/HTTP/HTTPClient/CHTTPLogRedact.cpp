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

#include "CHTTPLogRedact.h"

#include <cctype>

namespace http {

namespace {

bool EqualsNoCase(const std::string& a, const char* b)
{
	size_t i = 0;
	for (; i < a.size() && b[i]; ++i)
		if (std::tolower((unsigned char) a[i]) != std::tolower((unsigned char) b[i]))
			return false;
	return i == a.size() && !b[i];
}

bool IsSecretHeader(const std::string& name)
{
	return EqualsNoCase(name, "Authorization") || EqualsNoCase(name, "Proxy-Authorization");
}

std::string Redacted(size_t length)
{
	return "<redacted " + std::to_string(length) + " bytes>";
}

// The line (without its line end) for the log
std::string RedactLine(const std::string& line)
{
	const size_t colon = line.find(':');
	if (colon == std::string::npos)
		return line;
	std::string name = line.substr(0, colon);
	while (!name.empty() && (name.back() == ' ' || name.back() == '\t'))
		name.pop_back();
	if (!IsSecretHeader(name))
		return line;

	size_t value = colon + 1;
	while (value < line.size() && (line[value] == ' ' || line[value] == '\t'))
		++value;
	const std::string prefix = line.substr(0, value);
	const std::string rest = line.substr(value);
	if (rest.empty())
		return line;

	// "Basic xxx": the scheme is kept, a single token is taken as credentials
	const size_t space = rest.find(' ');
	if (space == std::string::npos)
		return prefix + Redacted(rest.size());
	size_t credentials = space;
	while (credentials < rest.size() && rest[credentials] == ' ')
		++credentials;
	return prefix + rest.substr(0, space) + " " + Redacted(rest.size() - credentials);
}

}	// namespace

std::string RedactHeadersForLog(const std::string& headers)
{
	std::string result;
	result.reserve(headers.size());
	size_t start = 0;
	while (start < headers.size())
	{
		size_t end = headers.find('\n', start);
		const bool last = end == std::string::npos;
		if (last)
			end = headers.size();
		// The line without "\r\n" or "\n", which are copied as they are
		size_t text_end = end;
		if (text_end > start && headers[text_end - 1] == '\r')
			--text_end;
		result += RedactLine(headers.substr(start, text_end - start));
		result.append(headers, text_end, (last ? end : end + 1) - text_end);
		start = last ? end : end + 1;
	}
	return result;
}

}	// namespace http
