#pragma once

#include "GLType.h"
#include "GLFont.h"

#include <string>
#include <vector>

#include "ft2build.h"
#include FT_FREETYPE_H
#include FT_STROKER_H
#include FT_IMAGE_H
#include FT_SYNTHESIS_H


namespace ParaEngine
{

	class FontFreeType : public Font
	{
	public:
		static const int DistanceMapSpread;

		static FontFreeType* create(const std::string &fontName, float fontSize, GlyphCollection glyphs,
			const char *customGlyphs, bool distanceFieldEnabled = false, int outline = 0,
			const std::string &fallbackFontName = "", bool bold = false);

		static void shutdownFreeType();
		static void shutdownFreeType_exit();

		bool isDistanceFieldEnabled() const { return _distanceFieldEnabled; }

		float getOutlineSize() const { return _outlineSize; }

		void setBakedShadow(uint8_t quality, uint8_t alpha, uint8_t step = 1)
		{
			_bakedShadowQuality = quality;
			_bakedShadowAlpha = alpha;
			_bakedShadowStep = step > 0 ? step : 1;
		}
		bool hasBakedShadow() const { return _bakedShadowQuality > 0 && _bakedShadowAlpha > 0; }

		void renderCharAt(unsigned char *dest, int posX, int posY, unsigned char* bitmap, long bitmapWidth, long bitmapHeight);

		FT_Encoding getEncoding() const { return _encoding; }

		int* getHorizontalKerningForTextUTF16(const std::u16string& text, int &outNumLetters) const override;

		unsigned char* getGlyphBitmap(char32_t theChar, long &outWidth, long &outHeight, CCRect &outRect, int &xAdvance, bool &outIsColor, bool &outOwnsBuffer, bool *outIsBakedShadow = nullptr);
		unsigned char* getGlyphBitmap(unsigned short theChar, long &outWidth, long &outHeight, CCRect &outRect, int &xAdvance);
		void renderColorCharAt(unsigned char *dest, int posX, int posY, const unsigned char* rgbaBitmap, long bitmapWidth, long bitmapHeight);

		int getFontAscender() const;
		const char* getFontFamily() const;

		virtual GLFontAtlas* createFontAtlas() override;
		virtual int getFontMaxHeight() const override { return _lineHeight; }

		static void releaseFont(const std::string &fontName);

	private:
		static const char* _glyphASCII;
		static const char* _glyphNEHE;
		static FT_Library _FTlibrary;
		static bool _FTInitialized;

		FontFreeType(bool distanceFieldEnabled = false, int outline = 0);
		virtual ~FontFreeType();

		bool createFontObject(const std::string &fontName, float fontSize);
		bool createFallbackFontObject(const std::string &fallbackFontName, float fontSize);
		void ensureSystemFallbackChain();
		bool addExtraFallbackFont(const std::string &fontPath);

		bool initFreeType();
		FT_Library getFTLibrary();

		int getHorizontalKerningForChars(unsigned short firstChar, unsigned short secondChar) const;
		unsigned char* getGlyphBitmapWithOutline(FT_Face face, char32_t code, FT_BBox &bbox);

		void setGlyphCollection(GlyphCollection glyphs, const char* customGlyphs = nullptr);
		const char* getGlyphCollection() const;

		FT_Face _fontRef;
		FT_Face _fallbackFontRef;
		std::vector<FT_Face> _extraFallbackFaces;
		std::vector<std::string> _extraFallbackNames;
		bool _systemFallbacksInited = false;
		float _requestedFontSize = 14.0f;
		FT_Stroker _stroker;
		FT_Encoding _encoding;

		std::string _fontName;
		std::string _fallbackFontName;
		bool _distanceFieldEnabled;
		bool _bold;
		uint8_t _bakedShadowQuality = 0;
		uint8_t _bakedShadowAlpha = 0;
		uint8_t _bakedShadowStep = 1;
		float _outlineSize;
		int _ascender;
		int _lineHeight;
		GLFontAtlas* _fontAtlas;

		GlyphCollection _usedGlyphs;
		std::string _customGlyphs;
	};
}
