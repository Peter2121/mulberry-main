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

// CStoredAnswer: see the header

#include "CStoredAnswer.h"

#include <cctype>
#include <stdexcept>
#include <utility>

CStoredAnswer::CStoredAnswer(const std::string& tag)
	: mTag(tag)
{
}

void CStoredAnswer::Frame(const std::function<std::string()>& read_line,
						  const std::function<std::string(std::size_t)>& read_bytes)
{
	try
	{
		for (;;)
		{
			// A response's first line decides whether the answer ends
			std::string line = read_line();
			Push(false, line);
			if (IsTagged(line))
			{
				mEnd = eTagged;
				return;
			}
			if (IsContinuation(line))
			{
				mEnd = eContinuation;
				return;
			}
			if (!IsUntagged(line))
			{
				// The parser rejects it (a parse error, the connection then
				// aborted): no more is read
				mEnd = eOther;
				return;
			}

			// Its literals and continuation lines (none for free-text status)
			if (IsFreeTextStatus(line))
				continue;
			std::size_t length = 0;
			std::string current = line;
			while (LiteralAtEnd(current, length))
			{
				if (length > cMaxLiteral)
					throw std::length_error("IMAP literal too large to store");
				std::string bytes = read_bytes(length);
				if (bytes.size() != length)
					throw std::runtime_error("IMAP literal shorter than announced");
				Push(true, std::move(bytes));
				current = read_line();
				Push(false, current);
			}
		}
	}
	catch (...)
	{
		mError = std::current_exception();
		mEnd = eError;
	}
}

bool CStoredAnswer::NextLine(const std::string*& line)
{
	if (AtEnd() || mChunks[mPos].mLiteral)
		return false;
	line = &mChunks[mPos++].mData;
	return true;
}

bool CStoredAnswer::NextLiteral(std::size_t length, const std::string*& literal)
{
	if (AtEnd() || !mChunks[mPos].mLiteral || (mChunks[mPos].mData.size() != length))
		return false;
	literal = &mChunks[mPos++].mData;
	return true;
}

void CStoredAnswer::RethrowError() const
{
	if (mError)
		std::rethrow_exception(mError);
	throw std::logic_error("CStoredAnswer: no error stored");
}

// "... {123}", "... {123+}", "... ~{123}": the literal's length
bool CStoredAnswer::LiteralAtEnd(const std::string& line, std::size_t& length)
{
	if (line.empty() || (line.back() != '}'))
		return false;
	const std::string::size_type open = line.rfind('{');
	if (open == std::string::npos)
		return false;

	std::string::size_type end = line.size() - 1;		// the '}'
	if ((end > open + 1) && (line[end - 1] == '+'))
		end--;
	if (end == open + 1)
		return false;									// no digits

	std::size_t value = 0;
	for (std::string::size_type i = open + 1; i < end; i++)
	{
		const unsigned char c = static_cast<unsigned char>(line[i]);
		if (!std::isdigit(c))
			return false;
		const std::size_t digit = c - '0';
		if (value > (static_cast<std::size_t>(-1) - digit) / 10)
			value = static_cast<std::size_t>(-1);		// too large: refused by the caller
		else
			value = value * 10 + digit;
	}
	length = value;
	return true;
}

// "* OK ...", "* NO", "* BAD", "* BYE", "* PREAUTH", "* CAPABILITY" (any case):
// parsed by CINETClient without reading literals
bool CStoredAnswer::IsFreeTextStatus(const std::string& line)
{
	if ((line.size() < 2) || (line[0] != '*') || (line[1] != ' '))
		return false;
	std::string::size_type start = 2;
	while ((start < line.size()) && (line[start] == ' '))
		start++;
	std::string::size_type stop = start;
	while ((stop < line.size()) && (line[stop] != ' '))
		stop++;
	std::string word = line.substr(start, stop - start);
	for (char& c : word)
		c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
	return (word == "OK") || (word == "NO") || (word == "BAD") || (word == "BYE") ||
		   (word == "PREAUTH") || (word == "CAPABILITY");
}

bool CStoredAnswer::IsTaggedOK() const
{
	// The tagged line is the last chunk stored
	if ((mEnd != eTagged) || mChunks.empty() || mChunks.back().mLiteral)
		return false;
	const std::string& line = mChunks.back().mData;
	if (line.size() < mTag.size() + 3)
		return false;
	const char* p = line.c_str() + mTag.size() + 1;
	return ((p[0] == 'O') || (p[0] == 'o')) && ((p[1] == 'K') || (p[1] == 'k')) && ((p[2] == 0) || (p[2] == ' '));
}

void CStoredAnswer::ForEachLine(const std::function<void(const std::string& line)>& fn) const
{
	for (const SChunk& chunk : mChunks)
	{
		if (!chunk.mLiteral)
			fn(chunk.mData);
	}
}

bool CStoredAnswer::IsTagged(const std::string& line) const
{
	return !mTag.empty() && (line.size() > mTag.size()) &&
		   (line.compare(0, mTag.size(), mTag) == 0) && (line[mTag.size()] == ' ');
}

bool CStoredAnswer::IsContinuation(const std::string& line)
{
	return (line == "+") || ((line.size() > 1) && (line[0] == '+') && (line[1] == ' '));
}

bool CStoredAnswer::IsUntagged(const std::string& line)
{
	return (line == "*") || ((line.size() > 1) && (line[0] == '*') && (line[1] == ' '));
}

void CStoredAnswer::Push(bool literal, std::string data)
{
	mBytes += data.size();
	mChunks.push_back(SChunk{literal, std::move(data)});
}
