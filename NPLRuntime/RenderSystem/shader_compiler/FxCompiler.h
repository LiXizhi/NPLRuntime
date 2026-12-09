#pragma once

#include "FxParserV2.h"
#include "FxShaderTypes.h"
#include <string>
#include <vector>

namespace ParaEngine
{
	class CFxCompiler
	{
	public:
#ifdef _WIN32
		// Optional host storage. The offline packer leaves this unset. The callbacks
		// must remain valid for the lifetime of the process.
		struct WindowsEffectCacheIO
		{
			bool (*read)(const std::string& key, std::vector<uint8_t>& bytes);
			void (*write)(const std::string& key, const std::vector<uint8_t>& bytes);
		};
		static void SetWindowsEffectCache(const WindowsEffectCacheIO* cache);

		// Native resource ID shared by the packer and the Windows client. Includes are expanded first.
		static std::string WindowsEffectResourceName(const std::string& expandedSource);
#endif
		static bool Compile(
			const std::string& rawSource,
			const std::string& sourceName,
			EShaderTarget target,
			FxCompiledEffect& outEffect,
			std::string& outError,
			FxIncludeCallback includeResolver = nullptr);

		static bool CompileParsed(
			const FxParsedDocument& doc,
			EShaderTarget target,
			FxCompiledEffect& outEffect,
			std::string& outError);

		static bool CompileMultiTargetPFX(
			const std::string& rawSource,
			const std::string& sourceName,
			const std::vector<EShaderTarget>& targets,
			std::vector<uint8_t>& outPfxBytes,
			std::string& outError,
			FxIncludeCallback includeResolver = nullptr);

		static bool ExtractTargetFromPFX(
			const void* pfxData,
			size_t pfxSize,
			EShaderTarget preferredTarget,
			FxCompiledEffect& outEffect);
	};
}
