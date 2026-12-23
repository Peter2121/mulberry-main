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

// Tests of CStoredAnswer (ASYNC-HARMONIZATION-PLAN.md 10.9, task C3): the
// framing of recorded IMAP answers and their replay.  No network, no GUI.

#include "CStoredAnswer.h"

#include <cstdio>
#include <stdexcept>
#include <string>
#include <vector>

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
		std::fprintf(stderr, "FAILED line %d: %s\n", line, what);
	}
}

#define CHECK(x) Check((x), #x, __LINE__)

// A recorded byte stream read as CINETClient reads the socket: lines end at
// LF, CRs are dropped (CTCPStream::qgetline), literals are read raw; the end
// of the data throws, as a closed connection does
struct SRecording
{
	std::string	mData;
	std::size_t	mPos = 0;
	int			mLinesRead = 0;

	explicit SRecording(const std::string& data) : mData(data) {}

	std::string ReadLine()
	{
		if (mPos >= mData.size())
			throw std::runtime_error("connection closed");
		std::string line;
		while ((mPos < mData.size()) && (mData[mPos] != '\n'))
		{
			if (mData[mPos] != '\r')
				line += mData[mPos];
			mPos++;
		}
		if (mPos < mData.size())
			mPos++;		// the LF
		mLinesRead++;
		return line;
	}

	std::string ReadBytes(std::size_t n)
	{
		if (mPos + n > mData.size())
		{
			mPos = mData.size();
			throw std::runtime_error("connection closed in a literal");
		}
		std::string bytes = mData.substr(mPos, n);
		mPos += n;
		return bytes;
	}
};

CStoredAnswer FrameOf(SRecording& rec, const std::string& tag = "A0001")
{
	CStoredAnswer answer(tag);
	answer.Frame([&rec]() { return rec.ReadLine(); },
				 [&rec](std::size_t n) { return rec.ReadBytes(n); });
	return answer;
}

// The chunks, as "L:text" / "B:bytes"
std::vector<std::string> Chunks(CStoredAnswer answer)
{
	std::vector<std::string> out;
	answer.Rewind();
	while (!answer.AtEnd())
	{
		const std::string* text = NULL;
		if (answer.NextLine(text))
			out.push_back("L:" + *text);
		else
		{
			// A literal: its length is its own
			std::size_t length = 0;
			for (std::size_t probe = 0; probe <= 4096; probe++)
			{
				if (answer.NextLiteral(probe, text))
				{
					length = probe;
					break;
				}
			}
			if (text == NULL)
				break;
			out.push_back("B:" + *text);
			(void) length;
		}
	}
	return out;
}

void TestLiteralMarker()
{
	std::size_t n = 0;
	CHECK(CStoredAnswer::LiteralAtEnd("* 1 FETCH (BODY[] {12}", n) && (n == 12));
	CHECK(CStoredAnswer::LiteralAtEnd("x {0}", n) && (n == 0));
	CHECK(CStoredAnswer::LiteralAtEnd("x {7+}", n) && (n == 7));
	CHECK(CStoredAnswer::LiteralAtEnd("x ~{5}", n) && (n == 5));
	CHECK(!CStoredAnswer::LiteralAtEnd("x {}", n));
	CHECK(!CStoredAnswer::LiteralAtEnd("x {+}", n));
	CHECK(!CStoredAnswer::LiteralAtEnd("x {1a}", n));
	CHECK(!CStoredAnswer::LiteralAtEnd("x {12} y", n));
	CHECK(!CStoredAnswer::LiteralAtEnd("x 12}", n));
	CHECK(!CStoredAnswer::LiteralAtEnd("", n));

	CHECK(CStoredAnswer::IsFreeTextStatus("* OK [UIDNEXT 5] see {3}"));
	CHECK(CStoredAnswer::IsFreeTextStatus("* bye going {9}"));
	CHECK(CStoredAnswer::IsFreeTextStatus("* CAPABILITY IMAP4rev1"));
	CHECK(!CStoredAnswer::IsFreeTextStatus("* 3 FETCH (UID 4)"));
	CHECK(!CStoredAnswer::IsFreeTextStatus("* LIST () \"/\" {5}"));
	CHECK(!CStoredAnswer::IsFreeTextStatus("A0001 OK done"));
}

void TestPlain()
{
	SRecording rec("* 3 EXISTS\r\n* 1 FETCH (FLAGS (\\Seen) UID 7)\r\nA0001 OK FETCH completed\r\n* 4 EXISTS\r\n");
	CStoredAnswer a = FrameOf(rec);
	CHECK(a.GetEnd() == CStoredAnswer::eTagged);
	std::vector<std::string> c = Chunks(a);
	CHECK(c.size() == 3);
	CHECK((c.size() == 3) && (c[2] == "L:A0001 OK FETCH completed"));
	CHECK(rec.mLinesRead == 3);		// nothing after the tagged line read
}

void TestLiterals()
{
	// A literal in the middle of a line, then a second in the continuation,
	// and one holding CRLF and a text looking like the tagged line
	const std::string body = "A0001 OK\r\nx";
	SRecording rec(
		"* 1 FETCH (ENVELOPE (\"d\" {3}\r\n"
		"abc ((\"n\" NIL \"u\" \"h\")) NIL) BODY[HEADER] {" + std::to_string(body.size()) + "}\r\n" +
		body + ")\r\n"
		"A0001 OK done\r\n");
	CStoredAnswer a = FrameOf(rec);
	CHECK(a.GetEnd() == CStoredAnswer::eTagged);
	std::vector<std::string> c = Chunks(a);
	CHECK(c.size() == 6);
	if (c.size() == 6)
	{
		CHECK(c[0] == "L:* 1 FETCH (ENVELOPE (\"d\" {3}");
		CHECK(c[1] == "B:abc");
		CHECK(c[3] == "B:" + body);
		CHECK(c[4] == "L:)");
		CHECK(c[5] == "L:A0001 OK done");
	}
}

void TestLiteral8AndEmpty()
{
	std::string bin("a\0b", 3);
	SRecording rec("* 2 FETCH (BINARY[1] ~{3}\r\n" + bin + " BODY[2] {0}\r\n)\r\nA0001 OK\r\n");
	CStoredAnswer a = FrameOf(rec);
	CHECK(a.GetEnd() == CStoredAnswer::eTagged);
	a.Rewind();
	const std::string* p = NULL;
	CHECK(a.NextLine(p));
	CHECK(a.NextLiteral(3, p) && (*p == bin));		// the NUL kept
	CHECK(a.NextLine(p) && (*p == " BODY[2] {0}"));
	CHECK(a.NextLiteral(0, p) && p->empty());
	CHECK(a.NextLine(p) && (*p == ")"));
	CHECK(a.NextLine(p) && (*p == "A0001 OK"));
	CHECK(a.AtEnd());
}

void TestFreeTextNotLiteral()
{
	// "{4}" ending a status text is not a literal: the next line is read as
	// a line
	SRecording rec("* OK still here {4}\r\nA0001 OK\r\n");
	CStoredAnswer a = FrameOf(rec);
	CHECK(a.GetEnd() == CStoredAnswer::eTagged);
	CHECK(a.GetChunkCount() == 2);
}

void TestContinuationAndOther()
{
	SRecording rec1("+ go ahead\r\n");
	CStoredAnswer a = FrameOf(rec1);
	CHECK(a.GetEnd() == CStoredAnswer::eContinuation);

	// Another tag: the parser rejects it, nothing more is read
	SRecording rec2("* 1 EXISTS\r\nB0002 OK other\r\nA0001 OK\r\n");
	CStoredAnswer b = FrameOf(rec2);
	CHECK(b.GetEnd() == CStoredAnswer::eOther);
	CHECK(b.GetChunkCount() == 2);
	CHECK(rec2.mLinesRead == 2);

	// A tag that only starts like ours
	SRecording rec3("A00011 OK no\r\nA0001 OK yes\r\n");
	CStoredAnswer c = FrameOf(rec3);
	CHECK(c.GetEnd() == CStoredAnswer::eOther);
}

void TestErrors()
{
	// BYE, then the server closes: the error is kept, with what came
	SRecording rec1("* BYE logging out\r\n");
	CStoredAnswer a = FrameOf(rec1);
	CHECK(a.GetEnd() == CStoredAnswer::eError);
	CHECK(a.HasError());
	a.Rewind();
	const std::string* p = NULL;
	CHECK(a.NextLine(p) && (*p == "* BYE logging out"));
	CHECK(a.AtEnd());
	bool rethrown = false;
	try
	{
		a.RethrowError();
	}
	catch (const std::runtime_error&)
	{
		rethrown = true;
	}
	CHECK(rethrown);

	// Closed in the middle of a literal
	SRecording rec2("* 1 FETCH (BODY[] {10}\r\nabc");
	CStoredAnswer b = FrameOf(rec2);
	CHECK(b.GetEnd() == CStoredAnswer::eError);
	CHECK(b.GetChunkCount() == 1);

	// A literal larger than accepted
	SRecording rec3("* 1 FETCH (BODY[] {99999999999999}\r\n");
	CStoredAnswer c = FrameOf(rec3);
	CHECK(c.GetEnd() == CStoredAnswer::eError);
}

void TestLongLine()
{
	std::string flags(20000, 'x');
	SRecording rec("* 1 FETCH (X " + flags + ")\r\nA0001 OK\r\n");
	CStoredAnswer a = FrameOf(rec);
	CHECK(a.GetEnd() == CStoredAnswer::eTagged);
	a.Rewind();
	const std::string* p = NULL;
	CHECK(a.NextLine(p) && (p->size() == std::string("* 1 FETCH (X )").size() + flags.size()));
}

void TestReplayMismatch()
{
	SRecording rec("* 1 FETCH (BODY[] {3}\r\nabc)\r\nA0001 OK\r\n");
	CStoredAnswer a = FrameOf(rec);
	a.Rewind();
	const std::string* p = NULL;
	CHECK(!a.NextLiteral(3, p));			// a line comes first
	CHECK(a.NextLine(p));
	CHECK(!a.NextLine(p));					// now a literal
	CHECK(!a.NextLiteral(4, p));			// of length 3, not 4
	CHECK(a.NextLiteral(3, p) && (*p == "abc"));
	CHECK(a.GetBytes() == std::string("* 1 FETCH (BODY[] {3}").size() + 3 + 1 + 8);
}

} // namespace

// The prepared opening (task C8) stores an answer only if it ended OK
bool TaggedOK(const std::string& data)
{
	SRecording rec(data);
	return FrameOf(rec).IsTaggedOK();
}

void TestTaggedOK()
{
	CHECK(TaggedOK("* 3 EXISTS\r\nA0001 OK [READ-WRITE] SELECT completed\r\n"));
	CHECK(TaggedOK("A0001 ok done\r\n"));
	CHECK(TaggedOK("A0001 OK\r\n"));
	CHECK(!TaggedOK("A0001 NO [NONEXISTENT] no such mailbox\r\n"));
	CHECK(!TaggedOK("A0001 BAD syntax\r\n"));
	CHECK(!TaggedOK("A0001 OKAY\r\n"));
	CHECK(!TaggedOK("+ go ahead\r\n"));
	CHECK(!TaggedOK("* 3 EXISTS\r\n"));				// the connection closed before the tagged line
	CHECK(!TaggedOK("A0002 OK another tag\r\nA0001 NO\r\n"));
}

void TestForEachLine()
{
	// The lines only (a literal skipped), the replay's position untouched
	SRecording rec("* 3 EXISTS\r\n* 1 FETCH (BODY[] {5}\r\nhello)\r\nA0001 OK [READ-ONLY] done\r\n");
	CStoredAnswer a = FrameOf(rec);
	std::vector<std::string> lines;
	a.ForEachLine([&lines](const std::string& line) { lines.push_back(line); });
	CHECK(lines.size() == 4);
	CHECK((lines.size() == 4) && (lines[0] == "* 3 EXISTS") && (lines[2] == ")") && (lines[3] == "A0001 OK [READ-ONLY] done"));
	const std::string* first = NULL;
	CHECK(a.NextLine(first) && (first != NULL) && (*first == "* 3 EXISTS"));
}

int main()
{
	TestLiteralMarker();
	TestPlain();
	TestLiterals();
	TestLiteral8AndEmpty();
	TestFreeTextNotLiteral();
	TestContinuationAndOther();
	TestErrors();
	TestLongLine();
	TestReplayMismatch();
	TestTaggedOK();
	TestForEachLine();

	if (sFailures)
	{
		std::fprintf(stderr, "stored-answer-test: %d of %d checks failed\n", sFailures, sChecks);
		return 1;
	}
	std::printf("stored-answer-test: all %d checks passed\n", sChecks);
	return 0;
}
