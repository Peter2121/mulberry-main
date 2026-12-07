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

// OAuth2 over HTTP: the Bearer challenge and the step after a 401

#include "COAuth2BearerChallenge.h"

#include <cctype>

namespace oauth2bearer
{

namespace
{

bool IsTokenChar(char c)
{
	// RFC 7230 tchar, plus '/' seen in token68 values
	return std::isalnum((unsigned char) c) || (c != 0 && std::string("!#$%&'*+-.^_`|~/").find(c) != std::string::npos);
}

bool EqualsNoCase(const std::string& a, const char* b)
{
	size_t i = 0;
	for (; i < a.size() && b[i]; ++i)
		if (std::tolower((unsigned char) a[i]) != std::tolower((unsigned char) b[i]))
			return false;
	return (i == a.size()) && !b[i];
}

void SkipBlanks(const std::string& s, size_t& i)
{
	while ((i < s.size()) && ((s[i] == ' ') || (s[i] == '\t')))
		++i;
}

std::string ReadToken(const std::string& s, size_t& i)
{
	const size_t start = i;
	while ((i < s.size()) && IsTokenChar(s[i]))
		++i;
	return s.substr(start, i - start);
}

// A quoted string (the opening quote at i) or a token; i after it
std::string ReadValue(const std::string& s, size_t& i)
{
	if ((i < s.size()) && (s[i] == '"'))
	{
		std::string value;
		++i;
		while ((i < s.size()) && (s[i] != '"'))
		{
			if ((s[i] == '\\') && (i + 1 < s.size()))
				++i;
			value += s[i++];
		}
		if (i < s.size())
			++i;		// closing quote
		return value;
	}
	return ReadToken(s, i);
}

// Parses one header value; true when it held the Bearer challenge
bool ParseHeader(const std::string& s, Challenge& challenge)
{
	size_t i = 0;
	bool in_bearer = false;
	while (i < s.size())
	{
		SkipBlanks(s, i);
		if ((i < s.size()) && (s[i] == ','))
		{
			++i;
			continue;
		}

		const std::string name = ReadToken(s, i);
		if (name.empty())
		{
			++i;		// unexpected character: skip it
			continue;
		}
		SkipBlanks(s, i);

		// name=value: a parameter of the current challenge
		if ((i < s.size()) && (s[i] == '='))
		{
			++i;
			SkipBlanks(s, i);
			const std::string value = ReadValue(s, i);
			if (in_bearer)
			{
				if (EqualsNoCase(name, "error"))
					challenge.error = value;
				else if (EqualsNoCase(name, "error_description"))
					challenge.description = value;
				else if (EqualsNoCase(name, "scope"))
					challenge.scope = value;
			}
			continue;
		}

		// Otherwise a scheme: a new challenge starts
		if (in_bearer)
			return true;		// the Bearer challenge ended
		in_bearer = EqualsNoCase(name, "Bearer");
		if (in_bearer)
			challenge.present = true;
	}
	return in_bearer;
}

}

Challenge ParseChallenge(const std::vector<std::string>& www_authenticate)
{
	for (const std::string& value : www_authenticate)
	{
		Challenge challenge;
		if (ParseHeader(value, challenge))
			return challenge;
	}
	return Challenge();
}

EStep NextStep(bool had_token, bool fresh, ESource source, const Challenge& challenge)
{
	if (!had_token)
		return EStep::eToken;

	// Worked for a while, then refused: expired (or revoked: the refresh
	// then fails and the manager asks for a sign-in)
	if (!fresh)
		return EStep::eRefresh;

	switch (source)
	{
	case ESource::eMemory:
		return EStep::eRefresh;
	case ESource::eRefreshed:
		// A new sign-in only when the server blames the token (or says
		// nothing); another error is not mended by signing in
		return (challenge.error.empty() || (challenge.error == "invalid_token")) ? EStep::eSignIn : EStep::eGiveUp;
	case ESource::eSignedIn:
	default:
		return EStep::eGiveUp;
	}
}

std::string FailureMessage(const Challenge& challenge)
{
	std::string msg = "The server refused the OAuth2 access token";
	if (!challenge.description.empty())
		msg += ": " + challenge.description;
	else if (!challenge.error.empty())
		msg += " (" + challenge.error + ")";
	msg += ".";
	if (challenge.error == "insufficient_scope")
		msg += " The access granted at the sign-in does not include this service.";
	return msg;
}

}
