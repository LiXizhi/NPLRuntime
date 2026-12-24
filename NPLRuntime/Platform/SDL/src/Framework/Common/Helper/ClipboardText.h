#pragma once

#include <algorithm>
#include <climits>
#include <string>

namespace ParaEngine
{
	// Native edit boxes store both ends of the selection in UTF-16 code units.
	inline bool IsClipboardBoundary(const std::u16string& text, int offset)
	{
		if (offset < 0 || static_cast<std::size_t>(offset) > text.size())
			return false;
		return offset == 0 || static_cast<std::size_t>(offset) == text.size() ||
			!(text[offset - 1] >= 0xd800 && text[offset - 1] <= 0xdbff &&
			  text[offset] >= 0xdc00 && text[offset] <= 0xdfff);
	}

	// Return the new caret, or -1 without changing the text on an invalid paste.
	inline int ReplaceClipboardSelection(std::u16string& text, int caret, int anchor, const std::u16string& paste)
	{
		if (paste.empty() || !IsClipboardBoundary(text, caret) || !IsClipboardBoundary(text, anchor))
			return -1;
		const int first = (std::min)(caret, anchor);
		const int count = (std::max)(caret, anchor) - first;
		if (paste.size() > INT_MAX || text.size() - count > INT_MAX - paste.size())
			return -1;
		text.replace(first, count, paste);
		return first + static_cast<int>(paste.size());
	}
}
