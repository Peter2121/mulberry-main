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

// The body of an HTTP error answer, for the error shown to the user

#include "CHTTPErrorBody.h"

#include <algorithm>

namespace http
{

error_body_buf::error_body_buf(std::ostream* target, std::string& copy, std::size_t limit) :
	mTarget(target), mCopy(copy), mLimit(limit)
{
}

error_body_buf::int_type error_body_buf::overflow(int_type c)
{
	if (traits_type::eq_int_type(c, traits_type::eof()))
		return traits_type::not_eof(c);
	const char ch = traits_type::to_char_type(c);
	return (xsputn(&ch, 1) == 1) ? c : traits_type::eof();
}

std::streamsize error_body_buf::xsputn(const char* s, std::streamsize n)
{
	if (n <= 0)
		return 0;
	if (mCopy.size() < mLimit)
		mCopy.append(s, std::min<std::size_t>(static_cast<std::size_t>(n), mLimit - mCopy.size()));
	if (mTarget != NULL)
	{
		mTarget->write(s, n);
		if (!*mTarget)
			return 0;
	}
	return n;
}

int error_body_buf::sync()
{
	if (mTarget != NULL)
		mTarget->flush();
	return 0;
}

namespace
{

// A minimal JSON reader: enough to find a few string members of an object
// and skip everything else.  Any syntax error ends the reading (false).
class Reader
{
public:
	explicit Reader(const std::string& s) : mS(s), mI(0) {}

	void Blanks()
	{
		while ((mI < mS.size()) && ((mS[mI] == ' ') || (mS[mI] == '\t') || (mS[mI] == '\r') || (mS[mI] == '\n')))
			++mI;
	}

	bool Peek(char c)
	{
		Blanks();
		return (mI < mS.size()) && (mS[mI] == c);
	}

	bool Take(char c)
	{
		if (!Peek(c))
			return false;
		++mI;
		return true;
	}

	bool String(std::string& out)
	{
		out.clear();
		if (!Take('"'))
			return false;
		while (mI < mS.size())
		{
			const char c = mS[mI++];
			if (c == '"')
				return true;
			if (c != '\\')
			{
				out += c;
				continue;
			}
			if (mI >= mS.size())
				return false;
			const char e = mS[mI++];
			switch (e)
			{
			case 'b': out += '\b'; break;
			case 'f': out += '\f'; break;
			case 'n': out += '\n'; break;
			case 'r': out += '\r'; break;
			case 't': out += '\t'; break;
			case 'u':
			{
				unsigned long cp = 0;
				if (!Hex4(cp))
					return false;
				// A surrogate pair
				if ((cp >= 0xD800) && (cp < 0xDC00) && (mI + 1 < mS.size()) && (mS[mI] == '\\') && (mS[mI + 1] == 'u'))
				{
					const size_t save = mI;
					mI += 2;
					unsigned long low = 0;
					if (Hex4(low) && (low >= 0xDC00) && (low < 0xE000))
						cp = 0x10000 + ((cp - 0xD800) << 10) + (low - 0xDC00);
					else
						mI = save;
				}
				if ((cp >= 0xD800) && (cp < 0xE000))
					cp = 0xFFFD;
				UTF8(cp, out);
				break;
			}
			default:			// \" \\ \/ (and anything else as itself)
				out += e;
				break;
			}
		}
		return false;
	}

	// Skips any value
	bool Skip(int depth = 0)
	{
		if (depth > 64)
			return false;
		Blanks();
		if (mI >= mS.size())
			return false;
		std::string ignored;
		switch (mS[mI])
		{
		case '"':
			return String(ignored);
		case '{':
			++mI;
			if (Take('}'))
				return true;
			do
			{
				if (!String(ignored) || !Take(':') || !Skip(depth + 1))
					return false;
			} while (Take(','));
			return Take('}');
		case '[':
			++mI;
			if (Take(']'))
				return true;
			do
			{
				if (!Skip(depth + 1))
					return false;
			} while (Take(','));
			return Take(']');
		default:
			// Number, true, false, null
			{
				const size_t start = mI;
				while ((mI < mS.size()) && (mS[mI] != ',') && (mS[mI] != '}') && (mS[mI] != ']') &&
						(mS[mI] != ' ') && (mS[mI] != '\t') && (mS[mI] != '\r') && (mS[mI] != '\n'))
					++mI;
				return mI > start;
			}
		}
	}

	// The string members of an object, by name (others skipped); object:
	// called for each member whose value is an object, to read it instead
	// of skipping it
	template <typename OnString, typename OnObject>
	bool Object(OnString on_string, OnObject on_object)
	{
		if (!Take('{'))
			return false;
		if (Take('}'))
			return true;
		do
		{
			std::string name;
			if (!String(name) || !Take(':'))
				return false;
			if (Peek('"'))
			{
				std::string value;
				if (!String(value))
					return false;
				on_string(name, value);
			}
			else if (Peek('{') && on_object(name))
			{
				// read by on_object
			}
			else if (!Skip())
				return false;
		} while (Take(','));
		return Take('}');
	}

private:
	const std::string&	mS;
	size_t				mI;

	bool Hex4(unsigned long& cp)
	{
		if (mI + 4 > mS.size())
			return false;
		cp = 0;
		for (int k = 0; k < 4; ++k)
		{
			const char h = mS[mI++];
			cp <<= 4;
			if ((h >= '0') && (h <= '9'))
				cp |= h - '0';
			else if ((h >= 'a') && (h <= 'f'))
				cp |= h - 'a' + 10;
			else if ((h >= 'A') && (h <= 'F'))
				cp |= h - 'A' + 10;
			else
				return false;
		}
		return true;
	}

public:
	static void UTF8(unsigned long cp, std::string& out)
	{
		if (cp < 0x80)
			out += static_cast<char>(cp);
		else if (cp < 0x800)
		{
			out += static_cast<char>(0xC0 | (cp >> 6));
			out += static_cast<char>(0x80 | (cp & 0x3F));
		}
		else if (cp < 0x10000)
		{
			out += static_cast<char>(0xE0 | (cp >> 12));
			out += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
			out += static_cast<char>(0x80 | (cp & 0x3F));
		}
		else
		{
			out += static_cast<char>(0xF0 | (cp >> 18));
			out += static_cast<char>(0x80 | ((cp >> 12) & 0x3F));
			out += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
			out += static_cast<char>(0x80 | (cp & 0x3F));
		}
	}
};

// One line of text, at most max_length bytes, not cut inside a UTF-8 character
std::string Tidy(const std::string& text, std::size_t max_length)
{
	std::string result;
	bool blank = false;
	for (char c : text)
	{
		const bool is_blank = (static_cast<unsigned char>(c) < 0x20) || (c == ' ') || (c == 0x7F);
		if (is_blank)
		{
			blank = !result.empty();
			continue;
		}
		if (blank)
			result += ' ';
		blank = false;
		result += c;
	}

	if (result.size() > max_length)
	{
		std::size_t cut = (max_length > 3) ? max_length - 3 : 0;
		while ((cut > 0) && ((static_cast<unsigned char>(result[cut]) & 0xC0) == 0x80))
			--cut;
		result.erase(cut);
		result += "...";
	}
	return result;
}

std::string JSONMessage(const std::string& body, std::size_t max_length)
{
	std::string message;		// error.message
	std::string error;			// a string "error"
	std::string description;	// error_description

	Reader reader(body);
	reader.Object(
		[&](const std::string& name, const std::string& value)
		{
			if (name == "error")
				error = value;
			else if (name == "error_description")
				description = value;
			else if ((name == "message") && message.empty())
				message = value;		// {"message": "..."} at the top
		},
		[&](const std::string& name)
		{
			if (name != "error")
				return false;
			std::string inner;
			reader.Object(
				[&](const std::string& n, const std::string& v)
				{
					if (n == "message")
						inner = v;
				},
				[](const std::string&) { return false; });
			if (!inner.empty())
				message = inner;
			return true;
		});

	// What was read before a syntax error still counts (a cut body)
	if (!message.empty())
		return Tidy(message, max_length);
	if (!description.empty())
		return Tidy(description, max_length);
	return Tidy(error, max_length);
}

// The XML entities of a text (the five predefined ones and character
// references); anything else is kept as it is
std::string XMLText(const std::string& text)
{
	std::string result;
	for (std::size_t i = 0; i < text.size(); )
	{
		if (text[i] != '&')
		{
			result += text[i++];
			continue;
		}
		const std::size_t semi = text.find(';', i);
		if ((semi == std::string::npos) || (semi - i > 10))
		{
			result += text[i++];
			continue;
		}
		const std::string name = text.substr(i + 1, semi - i - 1);
		std::string decoded;
		if (name == "amp")
			decoded = "&";
		else if (name == "lt")
			decoded = "<";
		else if (name == "gt")
			decoded = ">";
		else if (name == "quot")
			decoded = "\"";
		else if (name == "apos")
			decoded = "'";
		else if ((name.size() > 1) && (name[0] == '#'))
		{
			const bool hex = (name[1] == 'x') || (name[1] == 'X');
			const std::string digits = name.substr(hex ? 2 : 1);
			unsigned long cp = 0;
			bool ok = !digits.empty();
			for (char c : digits)
			{
				int v = -1;
				if ((c >= '0') && (c <= '9'))
					v = c - '0';
				else if (hex && (c >= 'a') && (c <= 'f'))
					v = c - 'a' + 10;
				else if (hex && (c >= 'A') && (c <= 'F'))
					v = c - 'A' + 10;
				if ((v < 0) || (cp > 0x10FFFF))
				{
					ok = false;
					break;
				}
				cp = cp * (hex ? 16 : 10) + v;
			}
			if (ok && (cp > 0) && (cp <= 0x10FFFF) && !((cp >= 0xD800) && (cp < 0xE000)))
				Reader::UTF8(cp, decoded);
		}
		if (decoded.empty())
		{
			result += text[i++];
			continue;
		}
		result += decoded;
		i = semi + 1;
	}
	return result;
}

// Google GData: the text of the first <internalReason> (with or without a
// namespace prefix)
std::string GDataMessage(const std::string& body, std::size_t max_length)
{
	std::size_t pos = 0;
	while ((pos = body.find("internalReason", pos)) != std::string::npos)
	{
		// The start tag: '<' or a prefix ':' before the name, '>' after it
		const std::size_t end_name = pos + 14;
		const bool tag_start = (pos > 0) && ((body[pos - 1] == '<') || (body[pos - 1] == ':')) &&
			!((pos > 1) && (body[pos - 2] == '/'));
		const std::size_t gt = body.find('>', end_name);
		if (!tag_start || (gt == std::string::npos) || (body[gt - 1] == '/') ||
			((gt > end_name) && (body[end_name] != ' ') && (body[end_name] != '\t')))
		{
			pos = end_name;
			continue;
		}
		const std::size_t close = body.find("</", gt + 1);
		if (close == std::string::npos)
			return std::string();
		return Tidy(XMLText(body.substr(gt + 1, close - gt - 1)), max_length);
	}
	return std::string();
}

}

std::string ErrorBodyMessage(const std::string& body, std::size_t max_length)
{
	// The first character, after blanks and a UTF-8 BOM
	std::size_t i = (body.compare(0, 3, "\xEF\xBB\xBF") == 0) ? 3 : 0;
	while ((i < body.size()) && ((body[i] == ' ') || (body[i] == '\t') || (body[i] == '\r') || (body[i] == '\n')))
		++i;
	if (i >= body.size())
		return std::string();
	if (body[i] == '{')
		return JSONMessage(body.substr(i), max_length);
	if (body[i] == '<')
		return GDataMessage(body.substr(i), max_length);
	return std::string();
}

}
