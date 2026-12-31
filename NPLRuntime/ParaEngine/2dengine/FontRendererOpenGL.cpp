//-----------------------------------------------------------------------------
// Class: FontRendererOpenGL
// Authors:	LiXizhi
// Emails:
// Date: 2014.8.28
// Desc: rendering a given font from TTF format. It emulates the d3dxfont class.
//-----------------------------------------------------------------------------
#include "ParaEngine.h"

#include <cmath>
#include <initializer_list>
#include "IO/FileUtils.h"

#ifndef USE_NULL_RENDERER
#include "OpenGLWrapper/GLFontAtlas.h"
#include "OpenGLWrapper/GLFontAtlasCache.h"
#include "GUIBase.h"
#include "GUIRoot.h"
#include "TextureEntity.h"
#include "StringHelper.h"
#include "EffectManager.h"

//#ifdef PARAENGINE_MOBILE
//#include "2d/CCLabelTextFormatter.h"
//#endif

#include "SpriteRendererOpenGL.h"
#include "FontRendererOpenGL.h"

#ifdef PARA_HAS_FONTCONFIG
#include <fontconfig/fontconfig.h>

static std::string FindSystemChineseFont()
{
	FcPattern* query = FcNameParse(reinterpret_cast<const FcChar8*>("sans-serif:lang=zh-cn:charset=4e2d:scalable=true"));
	if (!query)
		return {};
	FcConfigSubstitute(nullptr, query, FcMatchPattern);
	FcDefaultSubstitute(query);
	FcResult result;
	FcPattern* match = FcFontMatch(nullptr, query, &result);
	FcPatternDestroy(query);
	if (!match)
		return {};

	// Fontconfig can return the closest Latin font when no Chinese font is installed.
	FcCharSet* chars = nullptr;
	FcChar8* file = nullptr;
	std::string path;
	if (FcPatternGetCharSet(match, FC_CHARSET, 0, &chars) == FcResultMatch &&
		FcCharSetHasChar(chars, 0x4e2d) &&
		FcPatternGetString(match, FC_FILE, 0, &file) == FcResultMatch)
		path = reinterpret_cast<const char*>(file);
	FcPatternDestroy(match);
	return path;
}
#endif

using namespace ParaEngine;

ParaEngine::CFontRendererOpenGL::CFontRendererOpenGL()
	:m_nFontSize(14), m_nRealFontSize(14), m_fFontScaling(1.f), m_bUseCustomShader(false)
{
}

CFontRendererOpenGL* ParaEngine::CFontRendererOpenGL::create(const std::string& sFontName, int nFontSize, bool bBold)
{
	CFontRendererOpenGL* pFontRenderer = new CFontRendererOpenGL();
	auto pickExistingFile = [](std::initializer_list<std::string> candidates) -> std::string {
		for (const auto& candidate : candidates)
		{
			if (!candidate.empty() && CFileUtils::FileExist(candidate.c_str()))
				return candidate;
		}
		return std::string();
	};
	auto iequalsFont = [](const std::string& a, const char* b) -> bool {
		if (!b)
			return false;
		size_t i = 0;
		for (; i < a.size() && b[i] != '\0'; ++i)
		{
			unsigned char ca = static_cast<unsigned char>(a[i]);
			unsigned char cb = static_cast<unsigned char>(b[i]);
			if (ca >= 'A' && ca <= 'Z')
				ca = static_cast<unsigned char>(ca - 'A' + 'a');
			if (cb >= 'A' && cb <= 'Z')
				cb = static_cast<unsigned char>(cb - 'A' + 'a');
			if (ca != cb)
				return false;
		}
		return i == a.size() && b[i] == '\0';
	};

	std::string fontFile;
	std::string fallbackFontFile;
#ifdef WIN32
	char szWinPath[MAX_PATH] = { 0 };
	GetWindowsDirectoryA(szWinPath, MAX_PATH);
	std::string winDir = szWinPath;
	fallbackFontFile = bBold
		? pickExistingFile({
			winDir + "/Fonts/msyhbd.ttc",
			winDir + "/Fonts/msyhbd.ttf",
			winDir + "/Fonts/msyh.ttc",
			winDir + "/Fonts/msyh.ttf",
			winDir + "/Fonts/simhei.ttf",
			winDir + "/Fonts/simsun.ttc",
			"fonts/DroidSansFallback.ttf"
		})
		: pickExistingFile({
			winDir + "/Fonts/msyh.ttc",
			winDir + "/Fonts/msyh.ttf",
			winDir + "/Fonts/simhei.ttf",
			winDir + "/Fonts/simsun.ttc",
			"fonts/DroidSansFallback.ttf"
		});
#else
	fallbackFontFile = pickExistingFile({
		"fonts/DroidSansFallback.ttf",
		"/System/Library/Fonts/PingFang.ttc",
		"/System/Library/Fonts/STHeiti Medium.ttc",
		"/System/Library/Fonts/STHeiti Light.ttc",
		"/System/Library/Fonts/Supplemental/Arial Unicode.ttf",
		"/usr/share/fonts/opentype/noto/NotoSansCJK-Regular.ttc",
		"/usr/share/fonts/truetype/droid/DroidSansFallbackFull.ttf",
		"/usr/share/fonts/truetype/wqy/wqy-microhei.ttc"
	});
#ifdef PARA_HAS_FONTCONFIG
	if (fallbackFontFile.empty())
	{
		static const std::string systemChineseFont = FindSystemChineseFont();
		fallbackFontFile = systemChineseFont;
	}
#endif
	auto pickTahomaOrSimilarSans = [&]() -> std::string {
		return bBold
			? pickExistingFile({
				"fonts/tahomabd.ttf",
				"fonts/TahomaBold.ttf",
				"fonts/tahoma.ttf",
				"fonts/Tahoma.ttf",
				"/System/Library/Fonts/Supplemental/Tahoma Bold.ttf",
				"/System/Library/Fonts/Supplemental/Tahoma.ttf",
				"fonts/OpenSans-Semibold.ttf",
				"fonts/OpenSans-Bold.ttf",
				"fonts/OpenSans-Regular.ttf",
				"fonts/verdanab.ttf",
				"fonts/verdana.ttf",
				"fonts/segoeuib.ttf",
				"fonts/segoeui.ttf",
				"/System/Library/Fonts/Supplemental/Verdana Bold.ttf",
				"/System/Library/Fonts/Supplemental/Verdana.ttf",
				"/usr/share/fonts/truetype/dejavu/DejaVuSans-Bold.ttf",
				"/usr/share/fonts/truetype/liberation/LiberationSans-Bold.ttf",
				"/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf",
				"/usr/share/fonts/truetype/liberation/LiberationSans-Regular.ttf"
			})
			: pickExistingFile({
				"fonts/tahoma.ttf",
				"fonts/Tahoma.ttf",
				"/System/Library/Fonts/Supplemental/Tahoma.ttf",
				"fonts/OpenSans-Regular.ttf",
				"fonts/verdana.ttf",
				"fonts/segoeui.ttf",
				"/System/Library/Fonts/Supplemental/Verdana.ttf",
				"/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf",
				"/usr/share/fonts/truetype/liberation/LiberationSans-Regular.ttf"
			});
	};
#endif

	if (iequalsFont(sFontName, "System"))
	{
#ifdef WIN32
		fontFile = !fallbackFontFile.empty()
			? fallbackFontFile
			: pickExistingFile({
				winDir + (bBold ? "/Fonts/segoeuib.ttf" : "/Fonts/segoeui.ttf"),
				winDir + "/Fonts/segoeui.ttf",
				winDir + (bBold ? "/Fonts/arialbd.ttf" : "/Fonts/arial.ttf"),
				winDir + "/Fonts/arial.ttf",
				"fonts/DroidSansFallback.ttf"
			});
#else
		fontFile = pickTahomaOrSimilarSans();
		if (fontFile.empty())
			fontFile = !fallbackFontFile.empty() ? fallbackFontFile : "fonts/DroidSansFallback.ttf";
#endif
	}
	else
	{
		if (CFileUtils::FileExist(sFontName.c_str()))
		{
			fontFile = sFontName;
		}
		else
		{
			fontFile = pickExistingFile({
				"fonts/" + sFontName + ".ttf",
				"fonts/" + sFontName + ".ttc"
			});
		}

#ifdef WIN32
		if (fontFile.empty())
		{
			if (_stricmp(sFontName.c_str(), "Tahoma") == 0)
			{
				fontFile = pickExistingFile({
					winDir + (bBold ? "/Fonts/tahomabd.ttf" : "/Fonts/tahoma.ttf"),
					winDir + "/Fonts/tahoma.ttf"
				});
			}
			else if (_stricmp(sFontName.c_str(), "Arial") == 0)
			{
				fontFile = pickExistingFile({
					winDir + (bBold ? "/Fonts/arialbd.ttf" : "/Fonts/arial.ttf"),
					winDir + "/Fonts/arial.ttf"
				});
			}
			else if (_stricmp(sFontName.c_str(), "Segoe UI") == 0)
			{
				fontFile = pickExistingFile({
					winDir + (bBold ? "/Fonts/segoeuib.ttf" : "/Fonts/segoeui.ttf"),
					winDir + "/Fonts/segoeui.ttf"
				});
			}
			else if (_stricmp(sFontName.c_str(), "Consolas") == 0)
			{
				fontFile = pickExistingFile({
					winDir + (bBold ? "/Fonts/consolab.ttf" : "/Fonts/consola.ttf"),
					winDir + "/Fonts/consola.ttf"
				});
			}
			else if (_stricmp(sFontName.c_str(), "Courier New") == 0)
			{
				fontFile = pickExistingFile({
					winDir + (bBold ? "/Fonts/courbd.ttf" : "/Fonts/cour.ttf"),
					winDir + "/Fonts/cour.ttf"
				});
			}
			else if (_stricmp(sFontName.c_str(), "Verdana") == 0)
			{
				fontFile = pickExistingFile({
					winDir + (bBold ? "/Fonts/verdanab.ttf" : "/Fonts/verdana.ttf"),
					winDir + "/Fonts/verdana.ttf"
				});
			}
			else if (_stricmp(sFontName.c_str(), "Times New Roman") == 0)
			{
				fontFile = pickExistingFile({
					winDir + (bBold ? "/Fonts/timesbd.ttf" : "/Fonts/times.ttf"),
					winDir + "/Fonts/times.ttf"
				});
			}
			else if (_stricmp(sFontName.c_str(), "Microsoft YaHei") == 0 ||
				_stricmp(sFontName.c_str(), "Microsoft YaHei UI") == 0 ||
				sFontName == "\xE5\xBE\xAE\xE8\xBD\xAF\xE9\x9B\x85\xE9\xBB\x91")
			{
				fontFile = pickExistingFile({
					winDir + (bBold ? "/Fonts/msyhbd.ttc" : "/Fonts/msyh.ttc"),
					winDir + (bBold ? "/Fonts/msyhbd.ttf" : "/Fonts/msyh.ttf"),
					winDir + "/Fonts/msyh.ttc",
					winDir + "/Fonts/msyh.ttf"
				});
			}
			else if (_stricmp(sFontName.c_str(), "SimHei") == 0 ||
				sFontName == "\xE9\xBB\x91\xE4\xBD\x93")
			{
				fontFile = pickExistingFile({ winDir + "/Fonts/simhei.ttf" });
			}
			else if (_stricmp(sFontName.c_str(), "SimSun") == 0 ||
				_stricmp(sFontName.c_str(), "NSimSun") == 0 ||
				sFontName == "\xE5\xAE\x8B\xE4\xBD\x93")
			{
				fontFile = pickExistingFile({
					winDir + "/Fonts/simsun.ttc",
					winDir + "/Fonts/simsun.ttf"
				});
			}
		}

		if (fontFile.empty())
		{
			fontFile = pickExistingFile({
				winDir + "/Fonts/" + sFontName + ".ttf",
				winDir + "/Fonts/" + sFontName + ".ttc"
			});
		}

		if (fontFile.empty())
		{
			HKEY hKey = NULL;
			if (RegOpenKeyExA(HKEY_LOCAL_MACHINE, "SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion\\Fonts", 0, KEY_READ, &hKey) == ERROR_SUCCESS)
			{
				std::string boldPrefix = sFontName + " Bold";
				std::string regularMatch;
				std::string boldMatch;
				char szValName[512];
				char szValData[MAX_PATH];
				DWORD dwIndex = 0;
				while (true)
				{
					DWORD dwNameLen = sizeof(szValName);
					DWORD dwDataLen = sizeof(szValData);
					DWORD dwType = 0;
					if (RegEnumValueA(hKey, dwIndex++, szValName, &dwNameLen, NULL, &dwType, (LPBYTE)szValData, &dwDataLen) != ERROR_SUCCESS)
						break;
					if (dwType != REG_SZ || dwDataLen == 0)
						continue;

					if (_strnicmp(szValName, sFontName.c_str(), sFontName.length()) == 0)
					{
						char nextCh = szValName[sFontName.length()];
						if (nextCh == '\0' || nextCh == ' ' || nextCh == '(' || nextCh == '&')
						{
							std::string candidate = (strchr(szValData, ':') != nullptr)
								? std::string(szValData)
								: (winDir + "/Fonts/" + szValData);
							if (CFileUtils::FileExist(candidate.c_str()))
							{
								if (_strnicmp(szValName, boldPrefix.c_str(), boldPrefix.length()) == 0)
								{
									if (boldMatch.empty())
										boldMatch = candidate;
								}
								else if (regularMatch.empty())
								{
									regularMatch = candidate;
								}
							}
						}
					}
				}
				RegCloseKey(hKey);
				fontFile = (bBold && !boldMatch.empty()) ? boldMatch : (!regularMatch.empty() ? regularMatch : boldMatch);
			}
		}
#else
		if (fontFile.empty())
		{
			if (iequalsFont(sFontName, "Tahoma") ||
				iequalsFont(sFontName, "Verdana") ||
				iequalsFont(sFontName, "Segoe UI") ||
				iequalsFont(sFontName, "Arial") ||
				iequalsFont(sFontName, "Helvetica") ||
				iequalsFont(sFontName, "Open Sans"))
			{
				fontFile = pickTahomaOrSimilarSans();
			}
			else if (iequalsFont(sFontName, "Consolas") ||
				iequalsFont(sFontName, "Courier New"))
			{
				fontFile = pickExistingFile({
					bBold ? "fonts/consolab.ttf" : "fonts/consola.ttf",
					"fonts/consola.ttf",
					"/System/Library/Fonts/Menlo.ttc",
					bBold ? "/usr/share/fonts/truetype/dejavu/DejaVuSansMono-Bold.ttf" : "/usr/share/fonts/truetype/dejavu/DejaVuSansMono.ttf",
					"/usr/share/fonts/truetype/dejavu/DejaVuSansMono.ttf"
				});
				if (fontFile.empty())
					fontFile = pickTahomaOrSimilarSans();
			}
			else if (iequalsFont(sFontName, "Times New Roman"))
			{
				fontFile = pickExistingFile({
					bBold ? "fonts/timesbd.ttf" : "fonts/times.ttf",
					"fonts/times.ttf",
					"/System/Library/Fonts/Times.ttc",
					bBold ? "/usr/share/fonts/truetype/dejavu/DejaVuSerif-Bold.ttf" : "/usr/share/fonts/truetype/dejavu/DejaVuSerif.ttf",
					"/usr/share/fonts/truetype/dejavu/DejaVuSerif.ttf"
				});
				if (fontFile.empty())
					fontFile = pickTahomaOrSimilarSans();
			}
			else if (iequalsFont(sFontName, "Microsoft YaHei") ||
				iequalsFont(sFontName, "Microsoft YaHei UI") ||
				sFontName == "\xE5\xBE\xAE\xE8\xBD\xAF\xE9\x9B\x85\xE9\xBB\x91" ||
				iequalsFont(sFontName, "SimHei") ||
				sFontName == "\xE9\xBB\x91\xE4\xBD\x93" ||
				iequalsFont(sFontName, "SimSun") ||
				iequalsFont(sFontName, "NSimSun") ||
				sFontName == "\xE5\xAE\x8B\xE4\xBD\x93")
			{
				fontFile = pickExistingFile({
					bBold ? "fonts/msyhbd.ttc" : "fonts/msyh.ttc",
					"fonts/msyh.ttc",
					fallbackFontFile
				});
			}

			if (fontFile.empty())
			{
				fontFile = pickTahomaOrSimilarSans();
				if (fontFile.empty() && !fallbackFontFile.empty())
					fontFile = fallbackFontFile;
			}
		}
#endif
		if (fontFile.empty())
		{
			fontFile = sFontName;
		}
	}

	// force size to be <= 50. font-rendering crashes on android with big font.
	pFontRenderer->m_nFontSize = nFontSize;
#if !defined(PARAENGINE_MOBILE)
	if (pFontRenderer->m_nFontSize <= 0)
	{
		pFontRenderer->m_nRealFontSize = 12;
	}
	else if (pFontRenderer->m_nFontSize <= 50)
	{
		pFontRenderer->m_nRealFontSize = pFontRenderer->m_nFontSize;
	}
	else
	{
		pFontRenderer->m_nRealFontSize = 50;
	}
#else
	// on mobile platform, we only support 28 and 50 font size, so that smaller fonts are still very clear.
	if (pFontRenderer->m_nFontSize <= 25)
	{
		pFontRenderer->m_nRealFontSize = 28;
	}
	else
	{
		pFontRenderer->m_nRealFontSize = 50;
	}
#endif

	pFontRenderer->m_fFontScaling = float(nFontSize) / pFontRenderer->m_nRealFontSize;

	if (pFontRenderer && CFileUtils::FileExist(fontFile.c_str()))
	{
		TTFConfig ttfConfig(fontFile.c_str(), pFontRenderer->m_nRealFontSize, GlyphCollection::DYNAMIC);
		ttfConfig.bold = bBold;
#ifdef WIN32
		if (!fallbackFontFile.empty() && _stricmp(fallbackFontFile.c_str(), fontFile.c_str()) != 0)
#else
		if (!fallbackFontFile.empty() && fallbackFontFile != fontFile)
#endif
		{
			ttfConfig.fallbackFontFilePath = fallbackFontFile;
		}
		if (pFontRenderer->setTTFConfig(ttfConfig))
		{
			pFontRenderer->setFontScale(pFontRenderer->m_fFontScaling);
			if (pFontRenderer->getFontAtlas())
			{
				pFontRenderer->getFontAtlas()->setAntiAliasTexParameters();
			}
			pFontRenderer->AddToAutoReleasePool();
			return pFontRenderer;
		}
	}
	SAFE_DELETE(pFontRenderer);
	OUTPUT_LOG("error: font file: %s does not exist or invalid\n", fontFile.c_str());
	if (sFontName != "System" && sFontName != "system")
	{
		OUTPUT_LOG("non-exist font %s is replaced with system font\n", sFontName.c_str());
		return CFontRendererOpenGL::create("System", nFontSize, bBold);
	}
	return NULL;
}

ParaEngine::CFontRendererOpenGL::~CFontRendererOpenGL()
{
	ReleaseScaledFontAtlases();
}


void ParaEngine::CFontRendererOpenGL::SetUTF16Text(const char16_t* strText)
{
	if (_currentUTF16String != strText)
	{
		_currentUTF16String = strText;
		_contentDirty = true;
	}
}



bool ParaEngine::CFontRendererOpenGL::PrepareTextLayout(const char16_t* strText, RECT& rect, DWORD dwTextFormat, bool& outHandledCalcRect)
{
	outHandledCalcRect = false;
	if (!strText || strText[0] == '\0')
		return false;
	int nWidth = CGUIBase::RectWidth(rect);
	int nHeight = CGUIBase::RectHeight(rect);
	int nMaxHeight = nHeight;
	TextHAlignment hAlignment_ =
		(dwTextFormat & DT_CENTER) ? TextHAlignment::CENTER :
		(dwTextFormat & DT_RIGHT) ? TextHAlignment::RIGHT :
		TextHAlignment::LEFT;

	TextVAlignment vAlignment_ =
		(dwTextFormat & DT_VCENTER) ? TextVAlignment::CENTER :
		(dwTextFormat & DT_BOTTOM) ? TextVAlignment::BOTTOM :
		TextVAlignment::TOP;

	if ((dwTextFormat & DT_NOCLIP) > 0)
	{
		// we will not render out of range text, even if no clip is true. so we just add a very big height here.
		if (vAlignment_ == TextVAlignment::TOP && nHeight < 500)
			nHeight = 500;
	}
	setPosition(rect.left, rect.top);

	int nScaledWidth, nScaledHeight, nMaxScaledHeight;
	if (GetFontScaling() == 1.f)
	{
		nScaledWidth = nWidth;
		nScaledHeight = nHeight;
		nMaxScaledHeight = nMaxHeight;
	}
	else
	{
		nScaledWidth = (int)(nWidth / GetFontScaling() + 0.999f);
		nScaledHeight = (int)(nHeight / GetFontScaling() + 0.999f);
		nMaxScaledHeight = (int)(nMaxHeight / GetFontScaling() + 0.999f);
	}
	if (!(dwTextFormat & DT_CALCRECT) && _commonLineHeight > nScaledHeight && nScaledHeight > 0)
	{
		if (vAlignment_ == TextVAlignment::CENTER)
		{
			const int topOffset = (nScaledHeight - static_cast<int>(_commonLineHeight)) / 2;
			setPosition(rect.left, (GetFontScaling() == 1.f) ? (rect.top + topOffset) : std::floor(rect.top + topOffset * GetFontScaling() + 0.5f));
		}
		else if (vAlignment_ == TextVAlignment::BOTTOM)
		{
			const int topOffset = nScaledHeight - static_cast<int>(_commonLineHeight);
			setPosition(rect.left, (GetFontScaling() == 1.f) ? (rect.top + topOffset) : std::floor(rect.top + topOffset * GetFontScaling() + 0.5f));
		}
		nScaledHeight = _commonLineHeight;
	}

	bool bLayoutReady = false;
	std::u16string_view rawView(strText);
	uint64_t cacheHash = 1469598103934665603ULL;
	const uint64_t atlasRev = _fontAtlas ? _fontAtlas->getLayoutRevision() : 0;
	const bool canUseLayoutCache = (_fontAtlas != nullptr && !_fontAtlas->getTextures().empty());
	if (canUseLayoutCache)
	{
		for (char16_t ch : rawView)
		{
			cacheHash ^= static_cast<uint64_t>(ch);
			cacheHash *= 1099511628211ULL;
		}
		cacheHash ^= static_cast<uint64_t>(static_cast<uint32_t>(nScaledWidth)) * 0x9e3779b97f4a7c15ULL;
		cacheHash ^= static_cast<uint64_t>(static_cast<uint32_t>(nScaledHeight)) * 0xbf58476d1ce4e5b9ULL;
		cacheHash ^= static_cast<uint64_t>(dwTextFormat) * 0x94d049bb133111ebULL;
		cacheHash ^= atlasRev;

		auto range = m_layoutCacheIndex.equal_range(cacheHash);
		for (auto it = range.first; it != range.second; ++it)
		{
			auto listIt = it->second;
			if (listIt->scaledWidth == nScaledWidth &&
				listIt->scaledHeight == nScaledHeight &&
				listIt->format == dwTextFormat &&
				listIt->atlasRevision == atlasRev &&
				listIt->lineBreakWithoutSpaces == _lineBreakWithoutSpaces &&
				listIt->clipEnabled == _clipEnabled &&
				listIt->rawText == rawView)
			{
				if (listIt != m_layoutCache.begin())
					m_layoutCache.splice(m_layoutCache.begin(), m_layoutCache, listIt);
				_labelWidth = static_cast<unsigned int>(nScaledWidth);
				_labelHeight = static_cast<unsigned int>(nScaledHeight);
				_labelDimensions.width = static_cast<float>(nScaledWidth);
				_labelDimensions.height = static_cast<float>(nScaledHeight);
				_maxLineWidth = static_cast<unsigned int>(nScaledWidth);
				_hAlignment = hAlignment_;
				_vAlignment = vAlignment_;
				_currentUTF16String = listIt->formattedText;
				_lettersInfo.assign(listIt->lettersInfo.begin(), listIt->lettersInfo.end());
				_contentSize = listIt->contentSize;
				_currNumLines = listIt->currNumLines;
				_limitShowCount = listIt->limitShowCount;
				m_layoutAtlasRevision = atlasRev;
				m_layoutFormat = dwTextFormat;
				_contentDirty = false;
				bLayoutReady = true;
				break;
			}
		}
	}

	if (!bLayoutReady)
	{
		SetUTF16Text(strText);
		// remove all '\r', since cocos font rendering only support '\n', not "\r\n"
		if (_contentDirty)
			_currentUTF16String.erase(std::remove(_currentUTF16String.begin(), _currentUTF16String.end(), '\r'), _currentUTF16String.end());

		setWidth(nScaledWidth);
		setHeight(nScaledHeight);
		setAlignment(hAlignment_, vAlignment_);

		bLayoutReady = UpdateLetterSprites(dwTextFormat);
		if (bLayoutReady && _fontAtlas != nullptr && !_fontAtlas->getTextures().empty())
		{
			const uint64_t finalRev = _fontAtlas->getLayoutRevision();
			uint64_t storeHash = cacheHash;
			if (!canUseLayoutCache || finalRev != atlasRev)
			{
				storeHash = 1469598103934665603ULL;
				for (char16_t ch : rawView)
				{
					storeHash ^= static_cast<uint64_t>(ch);
					storeHash *= 1099511628211ULL;
				}
				storeHash ^= static_cast<uint64_t>(static_cast<uint32_t>(nScaledWidth)) * 0x9e3779b97f4a7c15ULL;
				storeHash ^= static_cast<uint64_t>(static_cast<uint32_t>(nScaledHeight)) * 0xbf58476d1ce4e5b9ULL;
				storeHash ^= static_cast<uint64_t>(dwTextFormat) * 0x94d049bb133111ebULL;
				storeHash ^= finalRev;
			}
			constexpr size_t kMaxLayoutCacheEntries = 64;
			if (m_layoutCache.size() >= kMaxLayoutCacheEntries)
			{
				auto evictIt = std::prev(m_layoutCache.end());
				auto eqRange = m_layoutCacheIndex.equal_range(evictIt->keyHash);
				for (auto idxIt = eqRange.first; idxIt != eqRange.second; ++idxIt)
				{
					if (idxIt->second == evictIt)
					{
						m_layoutCacheIndex.erase(idxIt);
						break;
					}
				}
				m_layoutCache.pop_back();
			}
			CachedTextLayout entry;
			entry.keyHash = storeHash;
			entry.rawText.assign(rawView.data(), rawView.size());
			entry.formattedText = _currentUTF16String;
			entry.lettersInfo = _lettersInfo;
			entry.contentSize = _contentSize;
			entry.currNumLines = _currNumLines;
			entry.limitShowCount = _limitShowCount;
			entry.scaledWidth = nScaledWidth;
			entry.scaledHeight = nScaledHeight;
			entry.format = dwTextFormat;
			entry.atlasRevision = finalRev;
			entry.lineBreakWithoutSpaces = _lineBreakWithoutSpaces;
			entry.clipEnabled = _clipEnabled;
			m_layoutCache.push_front(std::move(entry));
			m_layoutCacheIndex.emplace(storeHash, m_layoutCache.begin());
		}
	}

	if (!bLayoutReady)
		return false;

	if (dwTextFormat & DT_CALCRECT)
	{
		outHandledCalcRect = true;
		int nContentHeight = (!_clipEnabled && _currNumLines > 0)
			? static_cast<int>(_commonLineHeight * _currNumLines)
			: static_cast<int>(_contentSize.height);
		if (vAlignment_ == TextVAlignment::CENTER && nContentHeight > nMaxScaledHeight)
		{
			rect.top = rect.top - (int)((nContentHeight - nScaledHeight) / 2 * GetFontScaling());
		}
		if (GetFontScaling() == 1.f)
		{
			rect.right = rect.left + _contentSize.width;
			rect.bottom = rect.top + nContentHeight;
		}
		else
		{
			rect.right = rect.left + (int)(_contentSize.width * GetFontScaling() + 0.999f);
			rect.bottom = rect.top + (int)(nContentHeight * GetFontScaling() + 0.999f);
		}
	}
	return true;
}

bool ParaEngine::CFontRendererOpenGL::DrawTextW(CSpriteRenderer* pSprite, const char16_t* strText, RECT& rect, DWORD dwTextFormat, DWORD textColor)
{
	if (!pSprite)
		return false;
	bool handledCalcRect = false;
	if (!PrepareTextLayout(strText, rect, dwTextFormat, handledCalcRect))
		return false;
	if (!handledCalcRect)
		RenderLetterSprites(pSprite, textColor);
	return true;
}

bool ParaEngine::CFontRendererOpenGL::DrawTextShadowedW(CSpriteRenderer* pSprite, const char16_t* strText, RECT& rect, DWORD dwTextFormat, DWORD textColor, int shadowQuality, DWORD shadowColor, uint8_t unscaledShadowAlpha, bool canUseBakedShadow)
{
	if (!pSprite)
		return false;
	bool handledCalcRect = false;
	if (!PrepareTextLayout(strText, rect, dwTextFormat, handledCalcRect))
		return false;
	if (handledCalcRect || !_fontAtlas || _limitShowCount <= 0)
		return true;

	const uint8_t bakedQuality = (shadowQuality == 8) ? 8 : ((shadowQuality == 4) ? 4 : 1);
	bool useSinglePass = canUseBakedShadow && !m_bUseCustomShader
		&& ((shadowColor & 0x00ffffffu) == 0)
		&& (unscaledShadowAlpha > 0)
		&& !_useDistanceField && (_fontConfig.outlineSize == 0)
		&& !_fontConfig.fontFilePath.empty();

	if (useSinglePass && bakedQuality >= 4)
	{
		float prevRight = -1e9f;
		float prevLineY = -1e9f;
		for (int ctr = 0; ctr < _limitShowCount; ++ctr)
		{
			const FontLetterDefinition& def = _lettersInfo[ctr].def;
			if (!def.validDefinition || def.width <= 0.f || def.height <= 0.f)
				continue;
			const float curLeft = _lettersInfo[ctr].position.x;
			const float curY = _lettersInfo[ctr].position.y;
			if (std::fabs(curY - prevLineY) < 2.0f && curLeft < prevRight + 1.0f)
			{
				useSinglePass = false;
				break;
			}
			prevRight = curLeft + def.width;
			prevLineY = curY;
		}
	}

	if (useSinglePass)
	{
		Matrix4 matOld;
		pSprite->GetTransform(matOld);
		int targetRealFontSize = m_nRealFontSize;
		float nativeScale = 0.f;
		if (!pSprite->IsUseObjectSpaceTransform() && !_clipEnabled)
			targetRealFontSize = SelectRenderFontSize(matOld, nativeScale);

		const uint8_t step = static_cast<uint8_t>((std::max)(1, static_cast<int>(std::floor(
			static_cast<float>(targetRealFontSize) / static_cast<float>((std::max)(1, m_nFontSize)) + 0.5f))));
		GLFontAtlas* shadowAtlas = GetShadowFontAtlas(targetRealFontSize, bakedQuality, unscaledShadowAlpha, step, pSprite);
		if (shadowAtlas)
		{
			DoRenderShadowAtlas(pSprite, shadowAtlas, targetRealFontSize, nativeScale, textColor);
			return true;
		}
	}

	// Exact single-layout multi-offset fallback (non-black shadows, premultiplied RT, or tight overlapping 4/8-tap borders)
	static const int kOffsets[8][2] = {
		{ 1, 0 }, { -1, 0 }, { 0, 1 }, { 0, -1 },
		{ 1, -1 }, { 1, 1 }, { -1, -1 }, { -1, 1 }
	};
	const int startIdx = (shadowQuality == 4 || shadowQuality == 8) ? 0 : 5;
	const int endIdx = (shadowQuality == 8) ? 8 : ((shadowQuality == 4) ? 4 : 6);
	const float origX = getPositionX();
	const float origY = getPositionY();
	for (int i = startIdx; i < endIdx; ++i)
	{
		setPosition(origX + static_cast<float>(kOffsets[i][0]), origY + static_cast<float>(kOffsets[i][1]));
		RenderLetterSprites(pSprite, shadowColor);
	}
	setPosition(origX, origY);
	RenderLetterSprites(pSprite, textColor);
	return true;
}

bool ParaEngine::CFontRendererOpenGL::DrawTextA(CSpriteRenderer* pSprite, const char* strText, RECT& rect, DWORD dwTextFormat, DWORD textColor)
{
	if (!strText || strText[0] == '\0')
		return false;
	std::string utf8Str = strText;
	std::u16string utf16Str;
	if (StringHelper::UTF8ToUTF16(utf8Str, utf16Str))
	{
		return DrawTextW(pSprite, utf16Str.c_str(), rect, dwTextFormat, textColor);
	}
	return false;
}

bool ParaEngine::CFontRendererOpenGL::UpdateLetterSprites(DWORD dwTextFormat)
{
	if (_fontAtlas == nullptr || _currentUTF16String.empty())
	{
		return false;
	}

	if (!_contentDirty && m_layoutFormat == dwTextFormat &&
		m_layoutAtlasRevision == _fontAtlas->getLayoutRevision() && !_fontAtlas->getTextures().empty())
		return true;

	computeStringNumLines();
	if (_fontAtlas)
	{
		computeHorizontalKernings(_currentUTF16String);
	}

	_fontAtlas->prepareLetterDefinitions(_currentUTF16String);

	LabelTextFormatter::createStringSprites(this);
	if ((dwTextFormat & DT_WORDBREAK) && !(dwTextFormat & DT_SINGLELINE) && _maxLineWidth > 0 && _contentSize.width > _maxLineWidth && LabelTextFormatter::multilineText(this))
		LabelTextFormatter::createStringSprites(this);

	if (_labelWidth > 0 || (_currNumLines > 1 && _hAlignment != TextHAlignment::LEFT))
		LabelTextFormatter::alignText(this);

	m_layoutAtlasRevision = _fontAtlas->getLayoutRevision();
	m_layoutFormat = dwTextFormat;
	// Wrapping can insert line breaks into the working string.
	_contentDirty = (dwTextFormat & DT_WORDBREAK) && !(dwTextFormat & DT_SINGLELINE);
	return true;
}

void ParaEngine::CFontRendererOpenGL::RenderLetterSprites(CSpriteRenderer* pSprite, DWORD color)
{
	if (m_bUseCustomShader)
	{
		if (pSprite->BeginCustomShader())
		{
			CEffectFile * pEffectFile = NULL;
			CGlobals::GetEffectManager()->BeginEffect(TECH_GUI_TEXT, &pEffectFile);
			if (pEffectFile)
			{
				pEffectFile->begin();
				pEffectFile->BeginPass(0);
				pEffectFile->CommitChanges();
			}
			DoRender(pSprite, color);

			pSprite->Flush();
			if (pEffectFile)
			{
				pEffectFile->EndPass();
				pEffectFile->end();
			}
			pSprite->EndCustomShader();
		}
	}
	else
	{
		pSprite->SetTextMode(true);
		DoRender(pSprite, color);
		pSprite->SetTextMode(false);
	}
}

float ParaEngine::CFontRendererOpenGL::GetFontScaling() const
{
	return m_fFontScaling;
}

void ParaEngine::CFontRendererOpenGL::RendererRecreated()
{
	m_layoutCacheIndex.clear();
	m_layoutCache.clear();
	ReleaseScaledFontAtlases();
	FontAtlasCache::purgeCachedData();
}

void ParaEngine::CFontRendererOpenGL::ReleaseScaledFontAtlases()
{
	for (const auto& entry : m_scaledFontAtlases)
		FontAtlasCache::releaseFontAtlas(entry.second);
	m_scaledFontAtlases.clear();
	for (const auto& entry : m_shadowFontAtlases)
		FontAtlasCache::releaseFontAtlas(entry.second);
	m_shadowFontAtlases.clear();
}

int ParaEngine::CFontRendererOpenGL::SelectRenderFontSize(const Matrix4& transform, float& nativeScale) const
{
	const float scaleX = std::sqrt(transform._11 * transform._11 + transform._12 * transform._12);
	const float scaleY = std::sqrt(transform._21 * transform._21 + transform._22 * transform._22);
	const float spriteScale = (std::max)(scaleX, scaleY);
	const float screenFontSize = m_nFontSize * spriteScale;
	if (spriteScale <= 0.01f || std::fabs(screenFontSize - m_nRealFontSize) < 0.08f)
		return m_nRealFontSize;
#if !defined(PARAENGINE_MOBILE)
	if (screenFontSize >= 8.0f && screenFontSize <= 50.0f)
	{
		const int nearestSize = static_cast<int>(std::floor(screenFontSize + 0.5f));
		if (std::fabs(screenFontSize - static_cast<float>(nearestSize)) < 0.08f)
			return nearestSize;
		// At fractional desktop DPI, rasterize at the nearest physical size
		// (e.g. 13px at 150% -> 20px). Keep zooms and rotations continuous.
		if (spriteScale > 1.f && std::fabs(transform._12) < 1e-4f && std::fabs(transform._21) < 1e-4f
			&& std::fabs(transform._11 - spriteScale) < 1e-4f && std::fabs(transform._22 - spriteScale) < 1e-4f)
		{
			auto root = CGlobals::GetGUI();
			if (root && std::fabs(root->GetUIScalingX() - spriteScale) < 1e-4f
				&& std::fabs(root->GetUIScalingY() - spriteScale) < 1e-4f)
			{
				nativeScale = spriteScale;
				return nearestSize;
			}
		}
	}
#endif
	if (std::fabs(screenFontSize - 12.0f) < 0.08f)
		return 12;
	if (std::fabs(screenFontSize - 14.0f) < 0.08f)
		return 14;
	if (std::fabs(screenFontSize - 20.0f) < 0.08f)
		return 20;
	if (std::fabs(screenFontSize - 28.0f) < 0.08f)
		return 28;

	// For scaled / fractional screen sizes, select from the shared {12, 14, 20, 28, 50}
	// atlas buckets so screenFontSize / atlasSize stays in [0.51, 0.91]:
	// - Never < 0.5x minification (where 2x2 linear sampling skips 1-texel strokes)
	// - ~1.4x-1.9x supersampled for small scaled fonts so thin CJK/Latin strokes stay crisp
	// - High-resolution atlas when upscaling small base fonts (e.g. HiDPI or zoomed UI)
	if (screenFontSize <= 8.0f)
		return 12;
	if (screenFontSize <= 10.5f)
		return 14;
	if (screenFontSize <= 16.5f)
		return 20;
	if (screenFontSize <= 25.5f)
		return 28;
	return 50;
}

GLFontAtlas* ParaEngine::CFontRendererOpenGL::GetScaledFontAtlas(int nRealFontSize, CSpriteRenderer* pSprite)
{
	if (nRealFontSize == m_nRealFontSize || nRealFontSize <= 0)
		return _fontAtlas;

	for (auto it = m_scaledFontAtlases.begin(); it != m_scaledFontAtlases.end(); ++it)
	{
		if (it->first == nRealFontSize)
		{
			GLFontAtlas* atlas = it->second;
			m_scaledFontAtlases.splice(m_scaledFontAtlases.begin(), m_scaledFontAtlases, it);
			return atlas;
		}
	}

	TTFConfig cfg(_fontConfig.fontFilePath.c_str(), nRealFontSize, GlyphCollection::DYNAMIC, nullptr, _fontConfig.distanceFieldEnabled, _fontConfig.outlineSize);
	cfg.bold = _fontConfig.bold;
	cfg.fallbackFontFilePath = _fontConfig.fallbackFontFilePath;
	GLFontAtlas* atlas = FontAtlasCache::getFontAtlasTTF(cfg);
	if (atlas)
	{
		constexpr size_t MaxScaledFontAtlases = 8;
		if (m_scaledFontAtlases.size() >= MaxScaledFontAtlases)
		{
			// Queued glyph quads borrow atlas textures. Flush before eviction,
			// not on cache hits or when switching between retained sizes.
			pSprite->Flush();
			FontAtlasCache::releaseFontAtlas(m_scaledFontAtlases.back().second);
			m_scaledFontAtlases.pop_back();
		}
		atlas->setAntiAliasTexParameters();
		m_scaledFontAtlases.emplace_front(nRealFontSize, atlas);
		return atlas;
	}
	return _fontAtlas;
}

GLFontAtlas* ParaEngine::CFontRendererOpenGL::GetShadowFontAtlas(int nRealFontSize, uint8_t quality, uint8_t alpha, uint8_t step, CSpriteRenderer* pSprite)
{
	if (nRealFontSize <= 0 || quality == 0 || alpha == 0)
		return nullptr;

	ShadowAtlasKey key{ nRealFontSize, quality, alpha, step };
	for (auto it = m_shadowFontAtlases.begin(); it != m_shadowFontAtlases.end(); ++it)
	{
		if (it->first == key)
		{
			GLFontAtlas* atlas = it->second;
			if (it != m_shadowFontAtlases.begin())
				m_shadowFontAtlases.splice(m_shadowFontAtlases.begin(), m_shadowFontAtlases, it);
			return atlas;
		}
	}

	TTFConfig cfg(_fontConfig.fontFilePath.c_str(), static_cast<float>(nRealFontSize), GlyphCollection::DYNAMIC, nullptr, false, 0);
	cfg.bold = _fontConfig.bold;
	cfg.fallbackFontFilePath = _fontConfig.fallbackFontFilePath;
	cfg.bakedShadowQuality = quality;
	cfg.bakedShadowAlpha = alpha;
	cfg.bakedShadowStep = step;
	GLFontAtlas* atlas = FontAtlasCache::getFontAtlasTTF(cfg);
	if (atlas)
	{
		constexpr size_t MaxShadowFontAtlases = 12;
		if (m_shadowFontAtlases.size() >= MaxShadowFontAtlases)
		{
			pSprite->Flush();
			FontAtlasCache::releaseFontAtlas(m_shadowFontAtlases.back().second);
			m_shadowFontAtlases.pop_back();
		}
		atlas->setAntiAliasTexParameters();
		m_shadowFontAtlases.emplace_front(key, atlas);
		return atlas;
	}
	return nullptr;
}

void ParaEngine::CFontRendererOpenGL::DoRenderShadowAtlas(CSpriteRenderer* pSprite, GLFontAtlas* shadowAtlas, int targetRealFontSize, float nativeScale, DWORD color)
{
	if (!shadowAtlas || !_fontAtlas || _limitShowCount <= 0)
		return;

	shadowAtlas->prepareLetterDefinitions(_currentUTF16String);
	const auto& textures = shadowAtlas->getTextures();
	if (textures.empty())
		return;

	Matrix4 matOld;
	pSprite->GetTransform(matOld);

	const float fRenderScaling = nativeScale > 0.f ? 1.f / nativeScale : static_cast<float>(m_nFontSize) / targetRealFontSize;
	const float fLayoutToRender = (nativeScale > 0.f ? m_nFontSize * nativeScale : targetRealFontSize) / m_nRealFontSize;

	Matrix4 matTransform;
	Vector2 vScaling(fRenderScaling, fRenderScaling);
	Vector2 vTranslation(getPositionX(), getPositionY());
	ParaMatrixTransformation2D(&matTransform, NULL, 0.0, &vScaling, NULL, 0.f, &vTranslation);
	matTransform = matTransform * matOld;
	const bool snapScaled1To1 = !pSprite->IsUseObjectSpaceTransform()
		&& std::fabs(matTransform._12) < 1e-4f && std::fabs(matTransform._21) < 1e-4f
		&& std::fabs(matTransform._11 - 1.0f) < 0.02f && std::fabs(matTransform._22 - 1.0f) < 0.02f;
	if (snapScaled1To1)
	{
		matTransform._41 = std::floor(matTransform._41 + 0.5f);
		matTransform._42 = std::floor(matTransform._42 + 0.5f);
	}
	pSprite->SetTransform(matTransform);

	// Baked shadow glyphs are RGBA8888 (`[L, L, L, A]`), so standard GUI sprite mode (`SetTextMode(false)`)
	// multiplies `vertexColor * normalColor` directly and batches seamlessly with non-text GUI quads!
	pSprite->SetTextMode(false);
	pSprite->SetForceLinearClamp(true);
	bool inColorSpriteMode = true;
	TextureEntityOpenGL atlasTexture;
	GLTexture2D* currentPage = nullptr;

	const int strLen = static_cast<int>(_currentUTF16String.size());
	FontLetterDefinition renderDef;
	for (int ctr = 0; ctr < _limitShowCount && ctr < strLen; ++ctr)
	{
		const FontLetterDefinition& layoutDef = _lettersInfo[ctr].def;
		if (!layoutDef.validDefinition)
			continue;

		size_t consumed = 1;
		const char32_t cpKey = decodeUTF16CodePointWithVS(_currentUTF16String, static_cast<size_t>(ctr), consumed);
		if (!shadowAtlas->getLetterDefinitionForChar(cpKey, renderDef) || !renderDef.validDefinition || renderDef.width <= 0.f || renderDef.height <= 0.f)
		{
			if (consumed == 2) ++ctr;
			continue;
		}

		auto texIt = textures.find(renderDef.textureID);
		if (texIt == textures.end() || !texIt->second)
		{
			if (consumed == 2) ++ctr;
			continue;
		}

		if (renderDef.isColor != inColorSpriteMode)
		{
			pSprite->SetTextMode(!renderDef.isColor);
			inColorSpriteMode = renderDef.isColor;
		}
		if (texIt->second != currentPage)
		{
			atlasTexture.SetInnerTexture(texIt->second);
			currentPage = texIt->second;
		}

		const float penLayoutX = _lettersInfo[ctr].position.x - layoutDef.offsetX;
		const float lineTopLayoutY = (getHeight() - _lettersInfo[ctr].position.y) - layoutDef.offsetY;

		RECT rect;
		rect.left = static_cast<LONG>(renderDef.U);
		rect.top = static_cast<LONG>(renderDef.V);
		rect.right = rect.left + static_cast<LONG>(renderDef.width);
		rect.bottom = rect.top + static_cast<LONG>(renderDef.height);
		const float rx = snapScaled1To1 ? std::floor(penLayoutX * fLayoutToRender + 0.5f) : (penLayoutX * fLayoutToRender);
		const float ry = snapScaled1To1 ? std::floor(lineTopLayoutY * fLayoutToRender + 0.5f) : (lineTopLayoutY * fLayoutToRender);
		Vector3 vPos(rx + renderDef.offsetX, ry + renderDef.offsetY, 0.f);

		const DWORD quadColor = renderDef.isBakedShadow
			? color
			: (renderDef.isColor ? ((color & 0xFF000000u) | 0x00FFFFFFu) : color);
		pSprite->DrawQuad(&atlasTexture, &rect, NULL, &vPos, quadColor);
		if (consumed == 2) ++ctr;
	}

	if (!inColorSpriteMode)
		pSprite->SetTextMode(false);
	pSprite->SetForceLinearClamp(false);
	pSprite->SetTransform(matOld);
}

void ParaEngine::CFontRendererOpenGL::DoRender(CSpriteRenderer* pSprite, DWORD color)
{
	if (!_fontAtlas || _limitShowCount <= 0)
		return;

	Matrix4 matOld;
	pSprite->GetTransform(matOld);

	int targetRealFontSize = m_nRealFontSize;
	float nativeScale = 0.f;
	if (!pSprite->IsUseObjectSpaceTransform() && !_useDistanceField && !_clipEnabled && _fontConfig.outlineSize == 0 && !_fontConfig.fontFilePath.empty())
		targetRealFontSize = SelectRenderFontSize(matOld, nativeScale);

	GLFontAtlas* renderAtlas = GetScaledFontAtlas(targetRealFontSize, pSprite);
	if (!renderAtlas)
		renderAtlas = _fontAtlas;

	TextureEntityOpenGL atlasTexture;
	GLTexture2D* currentPage = nullptr;
	bool inColorSpriteMode = false;
	auto drawGlyph = [&](GLTexture2D* page, const RECT& rect, const Vector3& position, bool isColorGlyph) {
		if (!m_bUseCustomShader && isColorGlyph != inColorSpriteMode)
		{
			pSprite->SetTextMode(!isColorGlyph);
			inColorSpriteMode = isColorGlyph;
		}
		if (page != currentPage)
		{
			atlasTexture.SetInnerTexture(page);
			currentPage = page;
		}
		const DWORD quadColor = isColorGlyph ? ((color & 0xFF000000u) | 0x00FFFFFFu) : color;
		pSprite->DrawQuad(&atlasTexture, &rect, NULL, &position, quadColor);
	};

	if (renderAtlas != _fontAtlas)
	{
		renderAtlas->prepareLetterDefinitions(_currentUTF16String);
		const auto& textures = renderAtlas->getTextures();
		// Snap each original pen position separately. Rounding the advance of
		// every glyph would change line length and move the text away from the caret.
		const float fRenderScaling = nativeScale > 0.f ? 1.f / nativeScale : static_cast<float>(m_nFontSize) / targetRealFontSize;
		const float fLayoutToRender = (nativeScale > 0.f ? m_nFontSize * nativeScale : targetRealFontSize) / m_nRealFontSize;

		Matrix4 matTransform;
		Vector2 vScaling(fRenderScaling, fRenderScaling);
		Vector2 vTranslation(getPositionX(), getPositionY());
		ParaMatrixTransformation2D(&matTransform, NULL, 0.0, &vScaling, NULL, 0.f, &vTranslation);
		matTransform = matTransform * matOld;
		const bool snapScaled1To1 = !pSprite->IsUseObjectSpaceTransform()
			&& std::fabs(matTransform._12) < 1e-4f && std::fabs(matTransform._21) < 1e-4f
			&& std::fabs(matTransform._11 - 1.0f) < 0.02f && std::fabs(matTransform._22 - 1.0f) < 0.02f;
		if (snapScaled1To1)
		{
			matTransform._41 = std::floor(matTransform._41 + 0.5f);
			matTransform._42 = std::floor(matTransform._42 + 0.5f);
		}
		pSprite->SetTransform(matTransform);

		const int strLen = static_cast<int>(_currentUTF16String.size());
		FontLetterDefinition renderDef;
		for (int ctr = 0; ctr < _limitShowCount && ctr < strLen; ++ctr)
		{
			const FontLetterDefinition& layoutDef = _lettersInfo[ctr].def;
			if (!layoutDef.validDefinition)
				continue;

			size_t consumed = 1;
			const char32_t cpKey = decodeUTF16CodePointWithVS(_currentUTF16String, static_cast<size_t>(ctr), consumed);
			if (!renderAtlas->getLetterDefinitionForChar(cpKey, renderDef) || !renderDef.validDefinition || renderDef.width <= 0.f || renderDef.height <= 0.f)
			{
				if (consumed == 2) ++ctr;
				continue;
			}

			auto texIt = textures.find(renderDef.textureID);
			if (texIt == textures.end() || !texIt->second)
			{
				if (consumed == 2) ++ctr;
				continue;
			}

			const float penLayoutX = _lettersInfo[ctr].position.x - layoutDef.offsetX;
			const float lineTopLayoutY = (getHeight() - _lettersInfo[ctr].position.y) - layoutDef.offsetY;

			RECT rect;
			rect.left = static_cast<LONG>(renderDef.U);
			rect.top = static_cast<LONG>(renderDef.V);
			rect.right = rect.left + static_cast<LONG>(renderDef.width);
			rect.bottom = rect.top + static_cast<LONG>(renderDef.height);
			const float rx = snapScaled1To1 ? std::floor(penLayoutX * fLayoutToRender + 0.5f) : (penLayoutX * fLayoutToRender);
			const float ry = snapScaled1To1 ? std::floor(lineTopLayoutY * fLayoutToRender + 0.5f) : (lineTopLayoutY * fLayoutToRender);
			Vector3 vPos(rx + renderDef.offsetX, ry + renderDef.offsetY, 0.f);
			drawGlyph(texIt->second, rect, vPos, renderDef.isColor);
			if (consumed == 2) ++ctr;
		}

		if (inColorSpriteMode && !m_bUseCustomShader)
			pSprite->SetTextMode(true);
		pSprite->SetTransform(matOld);
		return;
	}

	const auto& textures = _fontAtlas->getTextures();
	if (GetFontScaling() == 1.f)
	{
		const bool isPixelAligned1To1 = !pSprite->IsUseObjectSpaceTransform()
			&& std::fabs(matOld._12) < 1e-4f && std::fabs(matOld._21) < 1e-4f
			&& std::fabs(matOld._11 - 1.0f) < 1e-3f && std::fabs(matOld._22 - 1.0f) < 1e-3f;
		float baseX = getPositionX();
		float baseY = getPositionY();
		if (isPixelAligned1To1)
		{
			baseX = std::floor(baseX + matOld._41 + 0.5f) - matOld._41;
			baseY = std::floor(baseY + matOld._42 + 0.5f) - matOld._42;
		}

		for (int ctr = 0; ctr < _limitShowCount; ++ctr)
		{
			const FontLetterDefinition &letterDef = _lettersInfo[ctr].def;

			if (letterDef.validDefinition && letterDef.width > 0.f && letterDef.height > 0.f)
			{
				auto texIt = textures.find(letterDef.textureID);
				if (texIt == textures.end() || !texIt->second)
					continue;
				RECT rect;
				rect.left = letterDef.U;
				rect.top = letterDef.V;
				rect.right = rect.left + letterDef.width;
				rect.bottom = rect.top + letterDef.height;
				// directX and opengGL screen space y differs by 1-y, so we need to set to getHeight() - y.
				const float localX = isPixelAligned1To1 ? std::floor(_lettersInfo[ctr].position.x + 0.5f) : _lettersInfo[ctr].position.x;
				const float localY = isPixelAligned1To1 ? std::floor((getHeight() - _lettersInfo[ctr].position.y) + 0.5f) : (getHeight() - _lettersInfo[ctr].position.y);
				Vector3 vPos(localX + baseX, localY + baseY, 0);
				drawGlyph(texIt->second, rect, vPos, letterDef.isColor);
			}
		}
	}
	else
	{
		Matrix4 matTransform;
		Vector2 vScaling(GetFontScaling(), GetFontScaling());
		Vector2 vTranslation(getPositionX(), getPositionY());
		ParaMatrixTransformation2D(&matTransform, NULL, 0.0, &vScaling, NULL, 0.f, &vTranslation);
		matTransform = matTransform * matOld;
		pSprite->SetTransform(matTransform);

		for (int ctr = 0; ctr < _limitShowCount; ++ctr)
		{
			const FontLetterDefinition &letterDef = _lettersInfo[ctr].def;

			if (letterDef.validDefinition && letterDef.width > 0.f && letterDef.height > 0.f)
			{
				auto texIt = textures.find(letterDef.textureID);
				if (texIt == textures.end() || !texIt->second)
					continue;
				RECT rect;
				rect.left = letterDef.U;
				rect.top = letterDef.V;
				rect.right = rect.left + letterDef.width;
				rect.bottom = rect.top + letterDef.height;
				// directX and opengGL screen space y differs by 1-y, so we need to set to getHeight() - y.
				Vector3 vPos(_lettersInfo[ctr].position.x, (getHeight() - _lettersInfo[ctr].position.y), 0);
				drawGlyph(texIt->second, rect, vPos, letterDef.isColor);
			}
		}
		pSprite->SetTransform(matOld);
	}
	if (inColorSpriteMode && !m_bUseCustomShader)
		pSprite->SetTextMode(true);
}

#endif
