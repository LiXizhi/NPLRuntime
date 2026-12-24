#include "ParaEngine.h"
#ifndef EMSCRIPTEN_SINGLE_THREAD
#include <boost/thread/tss.hpp>
#endif
#include <boost/locale/utf.hpp>
#include "util/StringHelper.h"
#include "2dengine/GUIEdit.h"
#include "ClipboardText.h"
#include "SDL2/SDL.h"

#ifdef __EMSCRIPTEN__
#include "Js.h"
#endif

namespace ParaEngine {
	void CGUIEditBox::CopyToClipboard()
	{
		const auto& text = m_Buffer.GetUtf16Text();
		const int first = Math::Min(m_nCaret, m_nSelStart);
		const int last = Math::Max(m_nCaret, m_nSelStart);
		if (first == last || !IsClipboardBoundary(text, first) || !IsClipboardBoundary(text, last))
			return;

		const auto selection = m_PasswordChar ? std::u16string(last - first, m_PasswordChar)
			: text.substr(first, last - first);
		std::string utf8;
		if (StringHelper::UTF16ToUTF8(selection, utf8))
			StringHelper::CopyTextToClipboard(utf8);
	}

	void CGUIEditBox::PasteFromClipboard()
	{
		const char* utf8 = StringHelper::GetTextFromClipboard();
		if (!utf8 || !*utf8)
			return;

		// Decode before replacing the selection. Never splice UTF-8 at a UTF-16 index.
		std::u16string paste;
		if (!StringHelper::UTF8ToUTF16(utf8, paste))
			return;
		auto text = m_Buffer.GetUtf16Text();
		const int next = ReplaceClipboardSelection(text, m_nCaret, m_nSelStart, paste);
		if (next < 0 || !m_Buffer.SetText(text.c_str()))
			return;

		m_nFirstVisible = Math::Min(m_nFirstVisible, Math::Min(m_nCaret, m_nSelStart));
		PlaceCaret(next);
		m_nSelStart = m_nCaret;
		m_bIsModified = true;
	}

	bool StringHelper::CopyTextToClipboard(const string& text_)
	{
#ifdef __EMSCRIPTEN__
		JS::SetClipboardText(text_);
		return true;
#endif
		return 0 == SDL_SetClipboardText(text_.c_str());
	}

	const char* StringHelper::GetTextFromClipboard()
	{
		static std::string text;
#ifdef __EMSCRIPTEN__
		text = JS::GetClipboardText();
#else
		// On X11 the availability check can request the selection a second time.
		char* str = SDL_GetClipboardText();
		if (!str) return "";
		text = str;
		SDL_free(str);
#endif
		// Reject incomplete or malformed UTF-8 for both ParaMisc and the native editor.
		// The default string converter would silently skip malformed sequences.
		using namespace boost::locale::utf;
		for (auto it = text.cbegin(); it != text.cend();)
		{
			if (!is_valid_codepoint(utf_traits<char>::decode(it, text.cend())))
				return "";
		}
		return text.c_str();
	}
}
