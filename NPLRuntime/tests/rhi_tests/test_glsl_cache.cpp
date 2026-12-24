// Windows CPU-side GLSL translation. Uses a private disk directory, not the client's cache.
#include "FxCompiler.h"
#include <algorithm>
#include <array>
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <stdexcept>
#include <windows.h>
#include <zlib.h>

namespace
{
	using namespace ParaEngine;
	namespace fs = std::filesystem;
	using Bytes = std::vector<uint8_t>;
	using Clock = std::chrono::steady_clock;
	constexpr auto GL120 = EShaderTarget::GLSL_120;
	constexpr auto GL330 = EShaderTarget::GLSL_330;
	const char* name = "test/cache.fx";
	const char* source = R"(
#include "outer.inc"
float4 VS(float4 p : POSITION) : POSITION { return p; }
float4 PS() : COLOR0 { return Tint(); }
technique Draw {
	pass P0 {
		VertexShader = compile vs_3_0 VS();
		PixelShader = compile ps_3_0 PS();
		ZEnable = false;
	}
}
)";
	std::string tint = "float4 Tint() { return float4(1.0, 0.0, 0.0, 1.0); }";
	bool Resolve(const std::string& path, const std::string& parent, std::string& contents)
	{
		if (path == "outer.inc") contents = "#include \"tint.inc\"";
		else if (path == "tint.inc" && parent == "outer.inc") contents = tint;
		else return false;
		return true;
	}

#define REQUIRE(expr) do { if (!(expr)) throw std::runtime_error(#expr); } while (false)
	fs::path cacheDir, lastFile;
	int reads = 0, writes = 0;
	bool noIO = false;

	bool Read(const std::string& key, Bytes& bytes)
	{
		++reads;
		REQUIRE(key.find("GLSL1_") == 0 && fs::path(key).filename() == fs::path(key));
		lastFile = cacheDir / key;
		if (noIO) return false;
		std::ifstream input(lastFile, std::ios::binary);
		if (!input) return false;
		bytes.assign(std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>());
		return !input.bad();
	}

	void Save(const Bytes& bytes)
	{
		std::ofstream output(lastFile, std::ios::binary | std::ios::trunc);
		output.write(reinterpret_cast<const char*>(bytes.data()), bytes.size());
		output.close();
		REQUIRE(output.good());
	}

	void Write(const std::string& key, const Bytes& bytes)
	{
		++writes;
		REQUIRE(lastFile == cacheDir / key);
		if (!noIO) Save(bytes);
	}

	struct TemporaryCache
	{
		TemporaryCache()
		{
			cacheDir = fs::temp_directory_path() / ("ParaGLSL_" + std::to_string(GetCurrentProcessId()) +
				"_" + std::to_string(Clock::now().time_since_epoch().count()));
			REQUIRE(fs::create_directory(cacheDir));
			static const CFxCompiler::WindowsEffectCacheIO callbacks{ Read, Write };
			CFxCompiler::SetWindowsEffectCache(&callbacks);
		}
		~TemporaryCache()
		{
			CFxCompiler::SetWindowsEffectCache(nullptr);
			std::error_code ec;
			fs::remove_all(cacheDir, ec);
		}
	};

	enum class Result { Bypass, Miss, Hit, Failure };
	Bytes Compile(Result expected, EShaderTarget target = GL120, const char* filename = name,
		const std::string& raw = source, long long* elapsed = nullptr)
	{
		const int readsBefore = reads, writesBefore = writes;
		FxCompiledEffect fx;
		std::string error;
		auto start = Clock::now();
		bool ok = CFxCompiler::Compile(raw, filename, target, fx, error, Resolve);
		if (elapsed) *elapsed = std::chrono::duration_cast<std::chrono::microseconds>(Clock::now() - start).count();
		if (!ok && expected != Result::Failure) throw std::runtime_error(error);
		REQUIRE(ok == (expected != Result::Failure));
		REQUIRE(reads - readsBefore == (expected == Result::Bypass ? 0 : 1));
		REQUIRE(writes - writesBefore == (expected == Result::Miss ? 1 : 0));
		if (!ok) return {};
		REQUIRE(error.empty() && fx.sourceName == filename && fx.target == target);
		REQUIRE(fx.techniques.size() == 1 && fx.techniques.front().passes.size() == 1);
		const auto& pass = fx.techniques.front().passes.front();
		REQUIRE(pass.vs.valid && pass.ps.valid && pass.vs.profile == "glsl_vs" && pass.ps.profile == "glsl_ps");
		Bytes bytes;
		REQUIRE(fx.SerializeToPFX(bytes));
		return bytes;
	}

	// Preserve the correct fingerprint and CRC while injecting an incompatible stage.
	void SaveInvalidStage(const Bytes& valid)
	{
		FxCompiledEffect effect;
		REQUIRE(effect.DeserializeFromPFX(valid.data(), valid.size()));
		effect.techniques.front().passes.front().vs.profile = "vs_4_0";
		Bytes bytes;
		REQUIRE(effect.SerializeToPFX(bytes));
		const auto hash = CFxCompiler::WindowsEffectResourceName(CFxParserV2::ResolveIncludes(source, name, Resolve));
		bytes.insert(bytes.end(), hash.begin(), hash.end());
		const uint32_t crc = crc32(0, bytes.data(), static_cast<uInt>(bytes.size()));
		const auto* ptr = reinterpret_cast<const uint8_t*>(&crc);
		bytes.insert(bytes.end(), ptr, ptr + sizeof(crc));
		Save(bytes);
	}

	void Test()
	{
		TemporaryCache cache;
		SetEnvironmentVariableA("PE_GL_SHADER_CACHE", nullptr);
		const auto baseline = Compile(Result::Bypass);
		REQUIRE(SetEnvironmentVariableA("PE_GL_SHADER_CACHE", "1"));
		std::array<long long, 9> cold{}, hot{};
		for (size_t i = 0; i < cold.size(); ++i)
		{
			if (i) REQUIRE(fs::remove(lastFile));
			REQUIRE(Compile(Result::Miss, GL120, name, source, &cold[i]) == baseline);
			REQUIRE(Compile(Result::Hit, GL120, name, source, &hot[i]) == baseline);
		}
		std::sort(cold.begin(), cold.end());
		std::sort(hot.begin(), hot.end());
		std::printf("GLSL_120 translation + file IO, %zu pairs, median cold=%lldus hot=%lldus, bytes=%llu\n",
			cold.size(), cold[cold.size()/2], hot[hot.size()/2], static_cast<unsigned long long>(fs::file_size(lastFile)));

		const auto path120 = lastFile;
		auto gl330 = Compile(Result::Miss, GL330);
		REQUIRE(lastFile != path120 && Compile(Result::Hit, GL330) == gl330);
		fs::copy_file(lastFile, path120, fs::copy_options::overwrite_existing);
		REQUIRE(Compile(Result::Miss) == baseline); // valid CRC but wrong target
		SaveInvalidStage(baseline);
		REQUIRE(Compile(Result::Miss) == baseline);
		fs::resize_file(lastFile, 7);
		REQUIRE(Compile(Result::Miss) == baseline);
		std::fstream(lastFile, std::ios::in | std::ios::out | std::ios::binary).put('!');
		REQUIRE(Compile(Result::Miss) == baseline);

		Compile(Result::Failure, GL120, name, "no valid technique");
		REQUIRE(Compile(Result::Hit) == baseline); // failed edit never replaces a valid entry
		tint = "float4 Tint() { return float4(0.0, 1.0, 0.0, 1.0); }";
		const auto green = Compile(Result::Miss);
		REQUIRE(green != baseline && Compile(Result::Hit) == green);
		REQUIRE(Compile(Result::Miss, GL120, name, std::string("#define TEST_VARIANT 1\n") + source) == green);
		noIO = true;
		REQUIRE(Compile(Result::Miss) == green);
		noIO = false;
		Compile(Result::Bypass, GL120, "");
		REQUIRE(SetEnvironmentVariableA("PE_GL_SHADER_CACHE", "0"));
		REQUIRE(Compile(Result::Bypass) == green);
	}
}

int main()
{
	try { Test(); }
	catch (const std::exception& e)
	{
		std::fprintf(stderr, "GLSL disk cache test failed: %s\n", e.what());
		return 1;
	}
	std::puts("GLSL disk cache validation passed");
	return 0;
}
