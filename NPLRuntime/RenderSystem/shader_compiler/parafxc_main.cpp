#include "FxCompiler.h"
#include "FxParserV2.h"

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <set>
#include <sstream>
#include <string>
#include <vector>

#include <cstring>
#include <zlib.h>

namespace fs = std::filesystem;
using namespace ParaEngine;

namespace
{
	bool ReadFileToString(const fs::path& filePath, std::string& outText)
	{
		std::ifstream ifs(filePath, std::ios::binary);
		if (!ifs)
			return false;
		std::ostringstream oss;
		oss << ifs.rdbuf();
		outText = oss.str();
		return true;
	}

	bool WriteBytesToFile(const fs::path& filePath, const std::vector<uint8_t>& bytes)
	{
		if (filePath.has_parent_path())
		{
			std::error_code ec;
			fs::create_directories(filePath.parent_path(), ec);
		}
		std::ofstream ofs(filePath, std::ios::binary);
		if (!ofs)
			return false;
		if (!bytes.empty())
		{
			ofs.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
		}
		return ofs.good();
	}

	FxIncludeCallback MakeDiskIncludeResolver(const fs::path& baseDir)
	{
		return [baseDir](const std::string& includeName, const std::string& /*parentSourceName*/, std::string& outContent) -> bool {
			fs::path candidate = baseDir / includeName;
			if (ReadFileToString(candidate, outContent))
				return true;
			return false;
		};
	}

	// Each PFXZ resource holds one complete PFX, prefixed by its uncompressed size.
	bool WriteCompressedEffect(const fs::path& path, const std::vector<uint8_t>& bytes)
	{
		if (bytes.empty() || bytes.size() > UINT32_MAX)
			return false;
		const uint32_t size = static_cast<uint32_t>(bytes.size());
		uLongf length = compressBound(size);
		std::vector<uint8_t> compressed(sizeof(size) + length);
		std::memcpy(compressed.data(), &size, sizeof(size));
		if (compress2(compressed.data() + sizeof(size), &length, bytes.data(), size, Z_BEST_COMPRESSION) != Z_OK)
			return false;
		compressed.resize(sizeof(size) + length);
		return WriteBytesToFile(path, compressed);
	}

#ifdef _WIN32
	// A partially compiled effect is still serializable. Pass indices are part of
	// the contract with the engine and NPL, so validate the extracted layout too.
	bool HasCompleteLayout(const FxParsedDocument& doc, const FxCompiledEffect& effect)
	{
		if (effect.techniques.size() != doc.techniques.size())
			return false;
		for (size_t i = 0; i < doc.techniques.size(); ++i)
		{
			const auto& expected = doc.techniques[i];
			const auto& actual = effect.techniques[i];
			if (actual.name != expected.name || actual.passes.size() != expected.passes.size())
				return false;
			for (size_t j = 0; j < expected.passes.size(); ++j)
				if (actual.passes[j].name != expected.passes[j].name)
					return false;
		}
		return true;
	}

	bool WriteWindowsResources(const fs::path& rcPath, int count, char** inputs)
	{
		const std::vector<EShaderTarget> targets = { EShaderTarget::DXIL_SM60, EShaderTarget::DXBC_SM50,
			EShaderTarget::DXBC_SM40, EShaderTarget::DXBC_SM40_93 };
		std::ostringstream rc;
		rc << "#include <winres.h>\n";
		std::set<std::string> resourceNames;
		bool completeSM6 = count > 0;
		for (int i = 0; i < count; ++i)
		{
			fs::path fx = inputs[i];
			std::string source;
			if (!ReadFileToString(fx, source))
			{
				std::cerr << "[parafxc] Cannot read " << fx << "\n";
				return false;
			}
			const auto filename = fx.filename().string();
			const auto expanded = CFxParserV2::ResolveIncludes(source, filename, MakeDiskIncludeResolver(fx.parent_path()));
			const auto key = CFxCompiler::WindowsEffectResourceName(expanded);
			const auto pfx = rcPath.parent_path() / fx.filename().replace_extension(".pfxz");
			std::vector<uint8_t> bytes;
			std::string error;
			FxParsedDocument doc;
			if (key.empty() || !CFxParserV2::Parse(expanded, filename, doc, error)
				|| !CFxCompiler::CompileMultiTargetPFX(expanded, filename, targets, bytes, error))
			{
				std::cerr << "[parafxc] Failed to pack " << fx << ": " << error << "\n";
				return false;
			}
			FxCompiledEffect sm6, sm5, sm4, fl93;
			if (!CFxCompiler::ExtractTargetFromPFX(bytes.data(), bytes.size(), EShaderTarget::DXBC_SM40_93, fl93) ||
				!HasCompleteLayout(doc, fl93))
			{
				std::cerr << "[parafxc] Incomplete FL 9_3 techniques or passes for " << fx << "\n";
				return false;
			}
			if (!CFxCompiler::ExtractTargetFromPFX(bytes.data(), bytes.size(), EShaderTarget::DXBC_SM50, sm5) ||
				!CFxCompiler::ExtractTargetFromPFX(bytes.data(), bytes.size(), EShaderTarget::DXBC_SM40, sm4) ||
				!HasCompleteLayout(doc, sm5) || !HasCompleteLayout(doc, sm4))
			{
				std::cerr << "[parafxc] Missing D3D11 fallback for " << fx << "\n";
				return false;
			}
			if (!CFxCompiler::ExtractTargetFromPFX(bytes.data(), bytes.size(), EShaderTarget::DXIL_SM60, sm6) ||
				!HasCompleteLayout(doc, sm6))
			{
				completeSM6 = false;
				std::cerr << "[parafxc] Incomplete DXIL for " << fx << ", disabling D3D12 in this build\n";
			}
			if (!WriteCompressedEffect(pfx, bytes))
			{
				std::cerr << "[parafxc] Cannot write " << pfx << "\n";
				return false;
			}
			if (resourceNames.insert(key).second)
				rc << key << " RCDATA \"" << pfx.generic_string() << "\"\n";
		}
		if (completeSM6)
		{
			rc << "PARA_SM6_EFFECTS RCDATA BEGIN\n";
			for (const auto& name : resourceNames)
				rc << "\"" << name << "\"" << (name == *resourceNames.rbegin() ? "\n" : ",\n");
			rc << "END\n";
		}
		std::ofstream output(rcPath, std::ios::binary);
		output << rc.str();
		output.close();
		return output.good();
	}
#endif

	const char* TargetName(EShaderTarget t)
	{
		switch (t)
		{
		case EShaderTarget::DXBC_SM40_93: return "DXBC_SM40_93";
		case EShaderTarget::DXBC_SM40: return "DXBC_SM40";
		case EShaderTarget::DXBC_SM50: return "DXBC_SM50";
		case EShaderTarget::DXIL_SM60: return "DXIL_SM60";
		case EShaderTarget::SPIRV_1_0: return "SPIRV_1_0";
		case EShaderTarget::MSL_2_0: return "MSL_2_0";
		case EShaderTarget::GLSL_120: return "GLSL_120";
		case EShaderTarget::GLSL_330: return "GLSL_330";
		case EShaderTarget::ESSL_100: return "ESSL_100";
		case EShaderTarget::ESSL_300: return "ESSL_300";
		case EShaderTarget::WGSL_1_0: return "WGSL_1_0";
		default: return "UNKNOWN";
		}
	}

	int VerifyDirectory(const fs::path& dirPath)
	{
		if (!fs::exists(dirPath) || !fs::is_directory(dirPath))
		{
			std::cerr << "[parafxc] Directory not found: " << dirPath.string() << "\n";
			return 2;
		}

		std::vector<fs::path> fxFiles;
		for (const auto& entry : fs::directory_iterator(dirPath))
		{
			if (entry.is_regular_file() && entry.path().extension() == ".fx")
			{
				fxFiles.push_back(entry.path());
			}
		}
		std::sort(fxFiles.begin(), fxFiles.end());

		std::cout << "[parafxc] Verifying " << fxFiles.size() << " .fx files in " << dirPath.string() << "...\n";

		std::vector<EShaderTarget> targets;
#ifdef _WIN32
		targets.push_back(EShaderTarget::DXBC_SM40_93);
		targets.push_back(EShaderTarget::DXBC_SM40);
		targets.push_back(EShaderTarget::DXBC_SM50);
		targets.push_back(EShaderTarget::DXIL_SM60);
#endif
		targets.push_back(EShaderTarget::SPIRV_1_0);
		targets.push_back(EShaderTarget::MSL_2_0);
		targets.push_back(EShaderTarget::WGSL_1_0);
		targets.push_back(EShaderTarget::GLSL_120);
		targets.push_back(EShaderTarget::GLSL_330);
		targets.push_back(EShaderTarget::ESSL_100);
		targets.push_back(EShaderTarget::ESSL_300);

		int totalFiles = static_cast<int>(fxFiles.size());
		int passedFiles = 0;
		int failedFiles = 0;
		int fl93CompatibleCount = 0;

		for (const auto& fxPath : fxFiles)
		{
			std::string rawSrc;
			if (!ReadFileToString(fxPath, rawSrc))
			{
				std::cerr << "[FAIL] " << fxPath.filename().string() << ": cannot read file\n";
				++failedFiles;
				continue;
			}

			auto resolver = MakeDiskIncludeResolver(fxPath.parent_path());
			bool fileOk = true;
			std::string failReason;

			FxParsedDocument doc;
			std::string parseErr;
			if (!CFxParserV2::Parse(rawSrc, fxPath.filename().string(), doc, parseErr, resolver))
			{
				std::cerr << "[FAIL] " << fxPath.filename().string() << " (Parse): " << parseErr << "\n";
				++failedFiles;
				continue;
			}

			for (EShaderTarget target : targets)
			{
				FxCompiledEffect compiled;
				std::string compErr;
				if (!CFxCompiler::CompileParsed(doc, target, compiled, compErr))
				{
					fileOk = false;
					failReason += std::string("  [") + TargetName(target) + "] " + compErr + "\n";
				}
#ifdef _WIN32
				else if (target == EShaderTarget::DXBC_SM50)
				{
					std::vector<uint8_t> single;
					FxCompiledEffect wrong;
					if (!compiled.SerializeToPFX(single) ||
						CFxCompiler::ExtractTargetFromPFX(single.data(), single.size(), EShaderTarget::DXIL_SM60, wrong))
					{
						fileOk = false;
						failReason += "  [PFX] Expected a single SM5 effect to be rejected as SM6\n";
					}
				}
#endif
			}

			if (fileOk)
			{
				std::vector<uint8_t> pfxBytes;
				std::string pfxErr;
				if (!CFxCompiler::CompileMultiTargetPFX(rawSrc, fxPath.filename().string(), targets, pfxBytes, pfxErr, resolver))
				{
					fileOk = false;
					failReason += "  [PFX Serialize] " + pfxErr + "\n";
				}
				else
				{
					for (EShaderTarget target : targets)
					{
						FxCompiledEffect roundtrip;
						if (!CFxCompiler::ExtractTargetFromPFX(pfxBytes.data(), pfxBytes.size(), target, roundtrip))
						{
							fileOk = false;
							failReason += std::string("  [PFX Extract ") + TargetName(target) + "] failed\n";
						}
#ifdef _WIN32
						else if (target == EShaderTarget::DXBC_SM40_93)
						{
							if (HasCompleteLayout(doc, roundtrip))
								++fl93CompatibleCount;
							else
							{
								fileOk = false;
								failReason += "  [FL 9_3] Incomplete techniques or passes\n";
							}
						}
#endif
					}
				}
			}

			if (fileOk)
			{
				++passedFiles;
				size_t totalPasses = 0;
				for (const auto& t : doc.techniques)
					totalPasses += t.passes.size();
				std::cout << "[PASS] " << fxPath.filename().string()
					<< " (techs=" << doc.techniques.size()
					<< ", passes=" << totalPasses
					<< ", uniforms=" << doc.params.size()
					<< ", samplers=" << doc.samplers.size() << ")\n";
			}
			else
			{
				++failedFiles;
				std::cerr << "[FAIL] " << fxPath.filename().string() << ":\n" << failReason;
			}
		}

		std::cout << "\n[parafxc] Summary: " << passedFiles << "/" << totalFiles << " passed, "
			<< failedFiles << " failed";
#ifdef _WIN32
		std::cout << " (FL 9_3 compatible: " << fl93CompatibleCount << "/" << totalFiles << ")";
#endif
		std::cout << "\n";

		return (failedFiles == 0 && totalFiles > 0) ? 0 : 1;
	}
}

int main(int argc, char** argv)
{
	if (argc < 2)
	{
		std::cout << "Usage:\n"
#ifdef _WIN32
			<< "  parafxc --windows-resources <output.rc> <input.fx>...\n"
#endif
			<< "  parafxc --verify-dir <shaders/fx>\n"
			<< "  parafxc --target <glsl120|glsl330|essl100|essl300|msl|wgsl> <input.fx> -o <output.pfx|output.pfxz>\n"
			<< "  parafxc <input.fx> -o <output.pfx>\n";
		return 1;
	}

	std::string arg1 = argv[1];
#ifdef _WIN32
	if (arg1 == "--windows-resources" && argc >= 4)
		return WriteWindowsResources(fs::path(argv[2]), argc - 3, argv + 3) ? 0 : 1;
#endif
	if (arg1 == "--verify-dir" && argc >= 3)
	{
		return VerifyDirectory(fs::path(argv[2]));
	}
	if (arg1 == "--target" && (argc != 6 || std::string(argv[4]) != "-o"))
	{
		std::cerr << "[parafxc] Expected --target <target> <input.fx> -o <output.pfx>\n";
		return 1;
	}
	if ((arg1 == "--dump-target" || arg1 == "--target") && argc >= 4)
	{
		std::string tname = argv[2];
		EShaderTarget tgt = EShaderTarget::MSL_2_0;
		if (tname == "wgsl" || tname == "WGSL_1_0") tgt = EShaderTarget::WGSL_1_0;
		else if (tname == "msl" || tname == "MSL_2_0") tgt = EShaderTarget::MSL_2_0;
		else if (tname == "glsl330" || tname == "GLSL_330") tgt = EShaderTarget::GLSL_330;
		else if (tname == "glsl120" || tname == "GLSL_120") tgt = EShaderTarget::GLSL_120;
		else if (tname == "essl300" || tname == "ESSL_300") tgt = EShaderTarget::ESSL_300;
		else if (tname == "essl100" || tname == "ESSL_100") tgt = EShaderTarget::ESSL_100;
		else
		{
			std::cerr << "[parafxc] Unknown target: " << tname << "\n";
			return 1;
		}

		fs::path inFx(argv[3]);
		std::string rawSrc;
		if (!ReadFileToString(inFx, rawSrc))
		{
			std::cerr << "[parafxc] Failed to read " << inFx.string() << "\n";
			return 1;
		}
		FxCompiledEffect eff;
		std::string err;
		if (!CFxCompiler::Compile(rawSrc, inFx.filename().string(), tgt, eff, err, MakeDiskIncludeResolver(inFx.parent_path())))
		{
			std::cerr << "[parafxc] Compile failed: " << err << "\n";
			return 1;
		}
		if (arg1 == "--target")
		{
			std::vector<uint8_t> bytes;
			const fs::path output(argv[5]);
			const auto write = output.extension() == ".pfxz" ? WriteCompressedEffect : WriteBytesToFile;
			if (!eff.SerializeToPFX(bytes) || !write(output, bytes))
			{
				std::cerr << "[parafxc] Failed to write " << argv[5] << "\n";
				return 1;
			}
			return 0;
		}
		for (const auto& tech : eff.techniques)
		{
			for (const auto& pass : tech.passes)
			{
				std::cout << "// === Technique: " << tech.name << " | Pass: " << pass.name << " ===\n";
				if (!pass.vs.bytecode.empty())
				{
					std::cout << "// --- VS (" << pass.vs.entryPoint << ", cbuffer=" << pass.vs.cbufferSize << "B) ---\n";
					std::cout.write(reinterpret_cast<const char*>(pass.vs.bytecode.data()), static_cast<std::streamsize>(pass.vs.bytecode.size()));
					std::cout << "\n";
				}
				if (!pass.ps.bytecode.empty())
				{
					std::cout << "// --- PS (" << pass.ps.entryPoint << ", cbuffer=" << pass.ps.cbufferSize << "B) ---\n";
					std::cout.write(reinterpret_cast<const char*>(pass.ps.bytecode.data()), static_cast<std::streamsize>(pass.ps.bytecode.size()));
					std::cout << "\n";
				}
			}
		}
		return 0;
	}

	fs::path inputPath;
	fs::path outputPath;
	for (int i = 1; i < argc; ++i)
	{
		std::string a = argv[i];
		if (a == "-o" && i + 1 < argc)
		{
			outputPath = argv[++i];
		}
		else if (!a.empty() && a[0] != '-')
		{
			inputPath = a;
		}
	}

	if (inputPath.empty())
	{
		std::cerr << "[parafxc] Missing input .fx file.\n";
		return 1;
	}
	if (outputPath.empty())
	{
		outputPath = inputPath;
		outputPath.replace_extension(".pfx");
	}

	std::string rawSrc;
	if (!ReadFileToString(inputPath, rawSrc))
	{
		std::cerr << "[parafxc] Failed to read: " << inputPath.string() << "\n";
		return 1;
	}

	std::vector<EShaderTarget> targets;
#ifdef _WIN32
	targets.push_back(EShaderTarget::DXBC_SM40);
	targets.push_back(EShaderTarget::DXBC_SM50);
	targets.push_back(EShaderTarget::DXIL_SM60);
#endif
	targets.push_back(EShaderTarget::SPIRV_1_0);
	targets.push_back(EShaderTarget::MSL_2_0);
	targets.push_back(EShaderTarget::WGSL_1_0);
	targets.push_back(EShaderTarget::GLSL_120);
	targets.push_back(EShaderTarget::GLSL_330);
	targets.push_back(EShaderTarget::ESSL_100);
	targets.push_back(EShaderTarget::ESSL_300);

	std::vector<uint8_t> pfxBytes;
	std::string err;
	if (!CFxCompiler::CompileMultiTargetPFX(rawSrc, inputPath.filename().string(), targets, pfxBytes, err, MakeDiskIncludeResolver(inputPath.parent_path())))
	{
		std::cerr << "[parafxc] Compile failed for " << inputPath.string() << ":\n" << err << "\n";
		return 1;
	}

	if (!WriteBytesToFile(outputPath, pfxBytes))
	{
		std::cerr << "[parafxc] Failed to write: " << outputPath.string() << "\n";
		return 1;
	}

	std::cout << "[parafxc] Wrote " << outputPath.string() << " (" << pfxBytes.size() << " bytes)\n";
	return 0;
}
