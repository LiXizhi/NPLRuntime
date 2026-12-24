#pragma once

#include <cstdint>
#include <string>
#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#if (defined(_M_X64) || defined(_M_IX86)) && !defined(_M_ARM64EC)
#include <intrin.h>
#elif defined(__i386__) || defined(__x86_64__)
#include <cpuid.h>
#endif
#endif

namespace ParaEngine
{
namespace RuntimeCapabilities
{
	enum class Architecture { Unknown, X86, X64, Arm64 };

	inline const char* Name(Architecture value, bool host = false)
	{
		switch (value)
		{
		case Architecture::X86: return "x86";
		case Architecture::X64: return host ? "amd64" : "x64";
		case Architecture::Arm64: return "arm64";
		default: return "unknown";
		}
	}

	struct Features
	{
		Architecture process = Architecture::Unknown;
		Architecture host = Architecture::Unknown;
		bool supportsX64 = false;
		bool sse2 = false;
		bool sse42 = false;
		bool avx = false;
		bool sse3 = false;
		bool ssse3 = false;
		bool popcnt = false;
	};

	inline bool SupportsX64(Architecture process, Architecture host, bool amd64UserEnabled)
	{
		return process == Architecture::X64 || host == Architecture::X64 ||
			(host == Architecture::Arm64 && amd64UserEnabled);
	}

	// XGETBV itself is unsafe until the OS has enabled XSAVE.
	template<typename ReadXcr0>
	void DecodeX86(Features& out, std::uint32_t ecx, std::uint32_t edx, ReadXcr0 readXcr0)
	{
		const std::uint32_t sse = (1u << 19) | (1u << 20);
		const std::uint32_t avx = (1u << 26) | (1u << 27) | (1u << 28);
		out.sse2 = (edx & (1u << 26)) != 0;
		out.sse3 = (ecx & (1u << 0)) != 0;
		out.ssse3 = (ecx & (1u << 9)) != 0;
		out.sse42 = (ecx & sse) == sse;
		out.popcnt = (ecx & (1u << 23)) != 0;
		out.avx = (ecx & avx) == avx && (readXcr0() & 6u) == 6u;
	}

	// Jolt.cmake skips SSE4 for the MSVC "Win32" platform. The GCC and
	// Clang paths explicitly enable -msse4.2 and -mpopcnt on both x86 ABIs.
#if defined(_MSC_VER) && !defined(__clang__)
	constexpr bool Win32JoltUsesSse2 = true;
#else
	constexpr bool Win32JoltUsesSse2 = false;
#endif

	inline bool CanUseJolt(const Features& cpu)
	{
		if (cpu.process == Architecture::X86 && Win32JoltUsesSse2)
			return cpu.sse2;
		// The optimized Jolt build uses MOVSHDUP, PSHUFB and POPCNT in its SSE4
		// math paths. A guest CPU can expose these features independently.
		if (cpu.process == Architecture::X64 || cpu.process == Architecture::X86)
			return cpu.sse3 && cpu.ssse3 && cpu.sse42 && cpu.popcnt;
		return cpu.process == Architecture::Arm64;
	}

	inline bool CanLoadWindowsPlugin(std::string moduleName, const Features& cpu)
	{
		// LoadLibrary adds .dll for a bare module name. Apply the same gate
		// to both spellings, including the debug postfix and Win32 aliases.
		for (char& c : moduleName)
			if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
		const auto end = moduleName.find_last_not_of(" .");
		if (end == std::string::npos) return false;
		moduleName.resize(end + 1);
		if (moduleName.size() >= 4 && moduleName.compare(moduleName.size() - 4, 4, ".dll") == 0)
			moduleName.resize(moduleName.size() - 4);
		if (moduleName.size() >= 2 && moduleName.compare(moduleName.size() - 2, 2, "_d") == 0)
			moduleName.resize(moduleName.size() - 2);
		if (moduleName == "mujoco" || moduleName == "onnxruntime")
			return false;
		return moduleName != "physicsjolt" || CanUseJolt(cpu);
	}

	inline bool CanUseAvxLibrary(const Features& cpu, bool requiresAvx)
	{
		// The native ARM64 dependency is a separate build without x86 SIMD.
		return !requiresAvx || cpu.process == Architecture::Arm64 ||
			(cpu.process == Architecture::X64 && cpu.avx);
	}

#ifdef _WIN32
	inline Architecture Machine(USHORT value)
	{
		switch (value)
		{
		case IMAGE_FILE_MACHINE_I386: return Architecture::X86;
		case IMAGE_FILE_MACHINE_AMD64: return Architecture::X64;
		case IMAGE_FILE_MACHINE_ARM64: return Architecture::Arm64;
		default: return Architecture::Unknown;
		}
	}

	inline Features Probe()
	{
		Features out;
#if defined(_M_ARM64) || defined(_M_ARM64EC) || defined(__aarch64__)
		out.process = Architecture::Arm64;
#elif defined(_M_X64) || defined(__x86_64__)
		out.process = Architecture::X64;
#elif defined(_M_IX86) || defined(__i386__)
		out.process = Architecture::X86;
#endif
		const auto kernel = ::GetModuleHandleW(L"kernel32.dll");
		using QueryMachines = BOOL(WINAPI*)(HANDLE, USHORT*, USHORT*);
		const auto query = reinterpret_cast<QueryMachines>(::GetProcAddress(kernel, "IsWow64Process2"));
		USHORT process = 0, native = 0;
		if (query && query(::GetCurrentProcess(), &process, &native))
			out.host = Machine(native);
		else
		{
			SYSTEM_INFO info = {};
			::GetNativeSystemInfo(&info);
			switch (info.wProcessorArchitecture)
			{
			case PROCESSOR_ARCHITECTURE_INTEL: out.host = Architecture::X86; break;
			case PROCESSOR_ARCHITECTURE_AMD64: out.host = Architecture::X64; break;
			case PROCESSOR_ARCHITECTURE_ARM64: out.host = Architecture::Arm64; break;
			}
		}
		// Resolve newer APIs at runtime to retain the baseline Windows imports.
		bool amd64UserEnabled = false;
		if (out.host == Architecture::Arm64)
		{
			using QueryAttributes = HRESULT(WINAPI*)(USHORT, DWORD*);
			const auto attributes = reinterpret_cast<QueryAttributes>(::GetProcAddress(kernel, "GetMachineTypeAttributes"));
			DWORD flags = 0;
			amd64UserEnabled = attributes && SUCCEEDED(attributes(IMAGE_FILE_MACHINE_AMD64, &flags)) && (flags & 1u);
		}
		out.supportsX64 = SupportsX64(out.process, out.host, amd64UserEnabled);
#if (defined(_M_X64) || defined(_M_IX86)) && !defined(_M_ARM64EC)
		int registers[4] = {};
		__cpuid(registers, 0);
		if (registers[0] >= 1)
		{
			__cpuid(registers, 1);
			DecodeX86(out, static_cast<std::uint32_t>(registers[2]), static_cast<std::uint32_t>(registers[3]), [] { return _xgetbv(0); });
		}
#elif defined(__i386__) || defined(__x86_64__)
		unsigned a, b, c, d;
		if (__get_cpuid(1, &a, &b, &c, &d))
			DecodeX86(out, c, d, [] {
				unsigned low, high;
				__asm__ volatile ("xgetbv" : "=a"(low), "=d"(high) : "c"(0));
				return low;
			});
#endif
		return out;
	}

	inline const Features& Current()
	{
		static const Features features = Probe();
		return features;
	}
#endif

	// Ignore the caller's path through the selection logic. Every creation,
	// including a reverse fallback, goes through the same eligibility check.
	template<typename Physics, typename Create>
	Physics* CreatePhysics(bool preferJolt, bool allowJolt, Create create)
	{
		for (int pass = 0; pass != 2; ++pass)
		{
			const bool jolt = pass == 0 ? preferJolt : !preferJolt;
			if (jolt && !allowJolt)
				continue;
			if (auto* result = create(jolt))
				return result;
		}
		return nullptr;
	}

	inline std::string NormalizePhysics(const char* raw)
	{
		std::string name(raw ? raw : "");
		for (char& c : name)
			if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
		if (name == "jolt" || name == "physicsjolt" || name == "joltphysics")
			return "jolt";
		if (name == "bt" || name == "bullet" || name == "physicsbt")
			return "bt";
		return {};
	}

	inline std::string PreferredPhysics(const char* cli, const char* env, bool defaultJolt)
	{
		auto result = NormalizePhysics(cli);
		if (result.empty()) result = NormalizePhysics(env);
		return result.empty() ? (defaultJolt ? "jolt" : "bt") : result;
	}
}
}
