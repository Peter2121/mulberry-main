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

// CStoredAnswer: an IMAP server's answer to one command, stored as received
// to be parsed later (ASYNC-HARMONIZATION-PLAN.md, section 10.9, task C3).
//
// A thread that must not parse (it would change the mailbox) reads the
// answer with Frame(): it only follows IMAP's framing, lines and literals,
// and stops at the command's tagged line.  The main thread then gives the
// stored lines and literals back, in order, to the unchanged parser
// (CINETClient's replay source).
//
// Framing rules, as CINETClient's parsing reads an answer:
// - a line ending in {n}, {n+}, ~{n} or ~{n+} is followed by n bytes, then by
//   a continuation line of the same response (itself perhaps ending in a
//   literal), which never ends the answer;
// - free-text status lines (* OK, * NO, * BAD, * BYE, * PREAUTH,
//   * CAPABILITY) are parsed without literals: a {n} ending their text is
//   text;
// - the answer ends at a line starting with the tag and a space, or with "+"
//   (a continuation request), or at a line that is neither untagged ("*")
//   nor one of these (the parser rejects it: stored, then stop);
// - a read error ends it too: the error is kept, with what came before, and
//   is rethrown when the replay reaches it.
//
// No socket, no GUI, no Mulberry dependency.  Not thread-safe: written by
// one thread, then handed over (with its queue's lock) and read by another.

#ifndef __CSTOREDANSWER__MULBERRY__
#define __CSTOREDANSWER__MULBERRY__

#include <cstddef>
#include <exception>
#include <functional>
#include <string>
#include <vector>

class CStoredAnswer
{
public:
	enum EEnd
	{
		eIncomplete,		// not framed yet
		eTagged,			// the tagged line
		eContinuation,		// a continuation request ("+")
		eOther,				// a line the parser rejects (neither "*", the tag nor "+")
		eError				// a read error (kept)
	};

	// The largest literal accepted (a larger one ends the answer with an error)
	static const std::size_t cMaxLiteral = static_cast<std::size_t>(1) << 30;

	explicit CStoredAnswer(const std::string& tag);

	const std::string& GetTag() const
		{ return mTag; }

	// Reads one answer.  read_line gives a line without its CRLF, read_bytes
	// exactly n bytes; both throw on error.  Never throws itself: an error
	// ends the answer (GetEnd() == eError) and is kept for the replay.
	void Frame(const std::function<std::string()>& read_line,
			   const std::function<std::string(std::size_t)>& read_bytes);

	EEnd GetEnd() const
		{ return mEnd; }

	// Ended by its tagged line, an OK (the command succeeded)
	bool IsTaggedOK() const;

	// Each line stored, in order (not the literals), without moving the
	// replay's position (a look at an answer before it is handed over)
	void ForEachLine(const std::function<void(const std::string& line)>& fn) const;
	std::size_t GetBytes() const					// lines and literals stored
		{ return mBytes; }
	std::size_t GetChunkCount() const
		{ return mChunks.size(); }

	// Replay: the chunks in order.  NextLine and NextLiteral return false when
	// the next chunk is not of that kind (or none is left); a literal must also
	// have the length its marker said.  After the last chunk, HasError() tells
	// whether a read error ended the answer, and RethrowError() rethrows it.
	bool AtEnd() const
		{ return mPos >= mChunks.size(); }
	bool NextLine(const std::string*& line);
	bool NextLiteral(std::size_t length, const std::string*& literal);
	bool HasError() const
		{ return static_cast<bool>(mError); }
	[[noreturn]] void RethrowError() const;
	void Rewind()
		{ mPos = 0; }

	// Framing helpers (public for the tests)
	static bool LiteralAtEnd(const std::string& line, std::size_t& length);
	static bool IsFreeTextStatus(const std::string& line);

private:
	struct SChunk
	{
		bool		mLiteral;
		std::string	mData;
	};

	std::string			mTag;
	std::vector<SChunk>	mChunks;
	std::size_t			mPos = 0;
	std::size_t			mBytes = 0;
	EEnd				mEnd = eIncomplete;
	std::exception_ptr	mError;

	bool IsTagged(const std::string& line) const;
	static bool IsContinuation(const std::string& line);
	static bool IsUntagged(const std::string& line);
	void Push(bool literal, std::string data);
};

#endif
