/*
    Copyright (c) 2007 Cyrus Daboo. All rights reserved.
    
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


// CMulberryCommon.cpp

#include "CMulberryCommon.h"

#include "CMulberryApp.h"
#include "CSoundManager.h"

#include <JPainter.h>
#include <JXWindow.h>
#include <stdio.h>
#include <JPoint.h>
#include <JRect.h>
#include <JXDisplay.h>
#include <jXGlobals.h>

#include "CUnicodeFilter.h"
#include "CSmileySubs.h"
#include "CTypographicSubs.h"
#include "CEmojiTable.h"
#include "CUTF8.h"

cdstring FilterUTF8ForDisplay(const char* txt)
{
	cdstring result;
	result.reserve(::strlen(txt) * 2);

	i18n::CUTF8 utf8;
	const unsigned char* p = reinterpret_cast<const unsigned char*>(txt);
	const unsigned char* q = p + ::strlen(txt);

	while (p < q)
	{
		const unsigned char* start = p;
		wchar_t wc = utf8.c_2_w(p);

		if (IsDirectlyDisplayable(wc))
		{
			// Letters of any script: copy original UTF-8 bytes
			result.append((const char*)start, p - start);
		}
		else if (IsUnicodeLineSeparator(wc))
		{
			result += ' ';
		}
		else if (IsZeroWidthSeparator(wc))
		{
			result += ' ';
		}
		else if (IsInvisibleUnicode(wc))
		{
			// drop
		}
		else if (IsInvalidUnicode(wc))
		{
			result += '?';
		}
		else if (MathLetterToAscii(wc))
		{
			result += MathLetterToAscii(wc);
		}
		else
		{
			// Typographic substitution (transparent)
			const char* sub = NULL;
			size_t lo = 0, hi = cTypographicSubsSize;
			while (lo < hi)
			{
				size_t mid = lo + (hi - lo) / 2;
				if (cTypographicSubs[mid].codepoint < (uint32_t)wc)
					lo = mid + 1;
				else if (cTypographicSubs[mid].codepoint > (uint32_t)wc)
					hi = mid;
				else
				{
					sub = cTypographicSubs[mid].text;
					break;
				}
			}
			if (sub)
			{
				result += sub;
				continue;
			}

			// Smiley substitution
			lo = 0; hi = cSmileySubsSize;
			while (lo < hi)
			{
				size_t mid = lo + (hi - lo) / 2;
				if (cSmileySubs[mid].codepoint < (uint32_t)wc)
					lo = mid + 1;
				else if (cSmileySubs[mid].codepoint > (uint32_t)wc)
					hi = mid;
				else
				{
					sub = cSmileySubs[mid].text;
					break;
				}
			}
			if (sub)
			{
				result += '[';
				result += sub;
				result += ']';
				continue;
			}

			// CLDR lookup (multi-codepoint sequences supported)
			lo = 0; hi = cEmojiTableSize;
			while (lo < hi)
			{
				size_t mid = lo + (hi - lo) / 2;
				if (cEmojiTable[mid].codepoints[0] < (uint32_t)wc)
					lo = mid + 1;
				else if (cEmojiTable[mid].codepoints[0] > (uint32_t)wc)
					hi = mid;
				else
				{
					// Found first codepoint match — scan range
					size_t rstart = mid;
					while (rstart > 0 && cEmojiTable[rstart - 1].codepoints[0] == (uint32_t)wc)
						rstart--;
					size_t rend = mid + 1;
					while (rend < cEmojiTableSize && cEmojiTable[rend].codepoints[0] == (uint32_t)wc)
						rend++;

					// Try multi-codepoint sequences first
					for (size_t ri = rstart; ri < rend; ri++)
					{
						if (cEmojiTable[ri].length <= 1)
							continue;
						const unsigned char* save_p = p;
						bool match = true;
						for (uint8_t j = 1; j < cEmojiTable[ri].length; j++)
						{
							if (save_p >= q)
							{
								match = false;
								break;
							}
							wchar_t next = utf8.c_2_w(save_p);
							if ((uint32_t)next != cEmojiTable[ri].codepoints[j])
							{
								match = false;
								break;
							}
						}
						if (match)
						{
							sub = cEmojiTable[ri].name;
							p = save_p;
							break;
						}
					}

					// Fall back to single-codepoint
					if (!sub)
					{
						for (size_t ri = rstart; ri < rend; ri++)
						{
							if (cEmojiTable[ri].length == 1)
							{
								sub = cEmojiTable[ri].name;
								break;
							}
						}
					}
					break;
				}
			}
			if (sub)
			{
				result += "[:";
				result += sub;
				result += ":]";
				continue;
			}

			// Fallback
			char hex[14];
			::snprintf(hex, sizeof(hex), "[U+%04lX]", (unsigned long)wc);
			result += hex;
		}
	}

	return result;
}

void MessageBeep(int i)
{
	CMulberryApp::sApp->GetCurrentDisplay()->Beep();
}

// Draw clipped string if too long
void DrawClippedStringUTF8(JPainter* pDC, const char* theTxt, const JPoint& start, const JRect& clip,
						EDrawStringAlignment align, EDrawStringClip clip_string)
{
	// Filter non-Latin-1 characters for display
	cdstring filtered = FilterUTF8ForDisplay(theTxt);
	theTxt = filtered.c_str();

	// Adjust width for slop
	const unsigned long cSlop = 4;
	long width = clip.right - start.x - cSlop;
	size_t len = ::strlen(theTxt);

	// Check actual width against allowed width
	int str_width = pDC->GetStringWidth(theTxt);
	if ((str_width < width) || (len < 2))
	{
		JPainter::HAlignment alignment;
		switch(align)
		{
		case eDrawString_Left:
		case eDrawStringJustify:
			alignment = JPainter::kHAlignLeft;
			break;
		case eDrawString_Center:
			alignment = JPainter::kHAlignCenter;
			break;
		case eDrawString_Right:
			alignment = JPainter::kHAlignRight;
			break;
		}

		// String will fit - draw unmodified
		pDC->String(JPoint(start.x, start.y), theTxt, width, alignment);
	}
	else
	{
		// Copy string since it will be modified
		char str[256];
		if (len < 256)
			::strcpy(str, theTxt);
		else
		{
			len = 255;
			::strncpy(str, theTxt, len);
			str[len] = 0;
		}

		switch(clip_string)
		{
		case eClipString_Left:
			// Put 3 '.' at start of string
			if (len)
				str[1] = '.';
			if (len > 1)
				str[2] = '.';
			if (len > 2)
				str[3] = '.';
			break;

		case eClipString_Center:
			// Put 3 '.' at start of string
			if (len)
				str[len/2] = '.';
			if (len > 1)
				str[len/2 - 1] = '.';
			if (len > 2)
				str[len/2 + 1] = '.';
			break;
		
		case eClipString_Right:
			// Put 3 '.' at end of string
			if (len)
				str[len] = '.';
			if (len > 1)
				str[len-1] = '.';
			if (len > 2)
				str[len-2] = '.';
			break;
		}

		// Reduce length of string and recalculate width
		for(; len > 0; len--)
		{
			if ((long) pDC->GetStringWidth(str) < width)
				break;

			switch(clip_string)
			{
			case eClipString_Left:
				// Move string one char to left
				::memmove(&str[0], &str[1], len - 1);

				// Shorten string
				if (len > 2)
					str[2] = '.';
				break;
			
			case eClipString_Center:
			{
				// Move string one char to left at its center
				unsigned long center = len/2;
				::memmove(&str[center], &str[center + 1], len - center);
				if (center)
					str[center - 1] = '.';
				if (center < len - 1)
					str[center + 1] = '.';
				break;
			}

			case eClipString_Right:
				// Add another period
				if (len > 3)
					str[len-3] = '.';

				// Shorten string
				str[len] = 0;
				break;
			}
		}

		// Draw clipped string
		pDC->String(JPoint(start.x, start.y), str, width, JPainter::kHAlignLeft);
	}

}

void MoveWindowBy(JXWindow* pWnd, int dx, int dy, bool redraw)
{
	pWnd->Move(dx,dy);
	if (redraw)
		pWnd->Refresh();
}

void ResizeWindowBy(JXWindow* pWnd, int dx, int dy, bool redraw)
{
	pWnd->AdjustSize(dx, dy);
	if (redraw)
		pWnd->Refresh();
}

// (Was: make sure some portion of title bar is on screen)
// A window restored from the preferences kept on the screen: no larger than
// the desktop, and moved into it (it was not done on X: a window saved with
// an external monitor came back outside the laptop's screen, or larger).
// The desktop is the X root window: with two monitors of different sizes,
// part of it is not on any monitor.
void RectOnScreen(JRect& rect)
{
	if (rect.IsEmpty())
		return;
	const JRect desktop = JXGetApplication()->GetCurrentDisplay()->GetBounds();
	if (desktop.IsEmpty())
		return;

	// Not larger than the desktop
	if (rect.width() > desktop.width())
		rect.right = rect.left + desktop.width();
	if (rect.height() > desktop.height())
		rect.bottom = rect.top + desktop.height();

	// Inside it
	JCoordinate dx = 0;
	if (rect.right > desktop.right)
		dx = desktop.right - rect.right;
	if (rect.left + dx < desktop.left)
		dx = desktop.left - rect.left;
	JCoordinate dy = 0;
	if (rect.bottom > desktop.bottom)
		dy = desktop.bottom - rect.bottom;
	if (rect.top + dy < desktop.top)
		dy = desktop.top - rect.top;
	rect.Shift(dx, dy);
}

cdstring GetNumericFormat(unsigned long number)
{
	cdstring result;
	result.reserve(64);
	if (number >= 10000000UL)
		::snprintf(result.c_str_mod(), 64, "%lu M", (number >> 20) + (number & (1L << 19) ? 1 : 0));
	else if (number >= 10000UL)
		::snprintf(result.c_str_mod(), 64, "%lu K", (number >> 10) + (number & (1L << 9) ? 1 : 0));
	else
		::snprintf(result.c_str_mod(), 64, "%lu", number);
	
	return result;
}

void PlayNamedSound(const char* name)
{
	if (!name || !*name || !CSoundManager::sSoundManager.PlaySound(name))
		::MessageBeep(-1);
}

StNoRedraw::StNoRedraw(JXWidget* inPane)
{
	mPane		= inPane;

	if (inPane != NULL)
	{
		mSaveState = inPane->IsVisible();
		inPane->SetVisibleState(kFalse);
	}
}

StNoRedraw::~StNoRedraw()
{
	if (mPane != NULL)
	{
		mPane->SetVisibleState(mSaveState);
		if (mSaveState == kTrue)
			mPane->Refresh();
	}
}
