#include "util/RuntimeCapabilities.h"
#include <cstdio>
#include <cstdlib>
#include <cstring>

using namespace ParaEngine::RuntimeCapabilities;

static void Check(bool ok, const char* message)
{
	if (!ok)
	{
		std::fprintf(stderr, "FAIL %s\n", message);
		std::exit(1);
	}
}

static void CheckPhysics(const Features& cpu, bool eligible)
{
	Check(CanUseJolt(cpu) == eligible, "Jolt instruction requirements");
	for (const char* name : { "PhysicsJolt", "PHYSICSJOLT_D", "physicsjolt.dll", "PhysicsJolt_d.DLL", "PhysicsJolt.dll. " })
		Check(CanLoadWindowsPlugin(name, cpu) == eligible, "Jolt plugin CPU gate");
	Check(CanLoadWindowsPlugin("PhysicsBT", cpu) && CanLoadWindowsPlugin("OtherJolt.dll", cpu), "unrelated plugin");

	for (bool wantJolt : { false, true })
	for (bool haveJolt : { false, true })
	for (bool haveBT : { false, true })
	{
		int jolt = 0, bt = 0;
		auto result = CreatePhysics<int>(wantJolt, CanUseJolt(cpu), [&](bool isJolt) -> int* {
			Check(!isJolt || eligible, "incompatible Jolt was invoked");
			if (isJolt) { ++jolt; return haveJolt ? &jolt : nullptr; }
			++bt;
			return haveBT ? &bt : nullptr;
		});
		auto expected = eligible && haveJolt && (wantJolt || !haveBT) ? &jolt : haveBT ? &bt : nullptr;
		Check(result == expected && jolt <= 1 && bt <= 1, "primary, fallback, missing or disallowed backend");
	}
}

int main()
{
	using A = Architecture;
	Check(SupportsX64(A::X86, A::X64, false), "WOW64 process on AMD64");
	Check(!SupportsX64(A::X86, A::X86, false) && !SupportsX64(A::X86, A::Unknown, false), "unknown or 32-bit host");
	Check(!SupportsX64(A::X86, A::Arm64, false) && SupportsX64(A::X86, A::Arm64, true), "ARM64 needs x64 execution support");
	Check(SupportsX64(A::X64, A::Arm64, false), "already running x64");
	Check(!std::strcmp(Name(A::X64), "x64") && !std::strcmp(Name(A::X64, true), "amd64"), "NPL names");
	Features cpu;
	cpu.process = A::X64;
	constexpr unsigned sse = 3u << 19, avx = 7u << 26, sse2 = 1u << 26;
	for (unsigned missing : { 1u << 26, 1u << 27, 1u << 28 })
	{
		DecodeX86(cpu, sse | (avx & ~missing), sse2, [] { Check(false, "XGETBV when unavailable"); return 0; });
		Check(!cpu.avx && cpu.sse42, "AVX requires CPU and OS support");
	}
	for (unsigned state : { 0u, 2u, 4u, 6u, 7u })
	{
		DecodeX86(cpu, avx, sse2, [state] { return state; });
		Check(cpu.avx == ((state & 6u) == 6u), "both XMM and YMM must be enabled");
	}
	// Check every subset of the five CPUID bits, including guests that
	// report both SSE4 features but mask POPCNT, SSE3 or SSSE3.
	constexpr unsigned sse3 = 1u, ssse3 = 1u << 9, popcnt = 1u << 23;
	for (auto arch : { A::X86, A::X64 })
	for (unsigned bits : { 0u, 1u << 19, 1u << 20, sse })
	for (unsigned older : { 0u, sse3, ssse3, sse3 | ssse3 })
	for (unsigned count : { 0u, popcnt })
	{
		cpu.process = arch;
		DecodeX86(cpu, bits | older | count, sse2, [] { return 0; });
		Check(cpu.sse42 == (bits == sse), "SSE4.1 and SSE4.2 reporting");
		Check(cpu.popcnt == (count != 0), "POPCNT reporting");
		CheckPhysics(cpu, (arch == A::X86 && Win32JoltUsesSse2) || (bits == sse && older == (sse3 | ssse3) && count));
	}
	cpu.process = A::X86;
	cpu.host = A::X64;
	DecodeX86(cpu, 0, sse2, [] { return 0; });
	CheckPhysics(cpu, Win32JoltUsesSse2);
	DecodeX86(cpu, sse, 0, [] { return 0; });
	CheckPhysics(cpu, false);
	Check(!CanUseAvxLibrary(cpu, true) && CanUseAvxLibrary(cpu, false), "baseline or AVX dependency");
	cpu.host = A::Arm64;
	cpu.process = A::X64;
	DecodeX86(cpu, sse | sse3 | ssse3 | avx, sse2, [] { return 6; });
	Check(cpu.avx && cpu.sse42, "AVX and SSE4.2 do not imply POPCNT");
	CheckPhysics(cpu, false);
	for (const char* name : { "mujoco", "MuJoCo_d.DLL", "ONNXRUNTIME", "onnxruntime.dll", "onnxruntime_d" })
		Check(!CanLoadWindowsPlugin(name, cpu), "robotics library loaded as plugin");
	cpu = Features{};
	CheckPhysics(cpu, false);
	cpu.process = A::Arm64;
	CheckPhysics(cpu, true);
	Check(CanUseAvxLibrary(cpu, true), "native ARM64 libraries");
	Check(PreferredPhysics("BULLET", "jolt", true) == "bt", "physics command-line precedence");
	Check(PreferredPhysics("invalid", "PhysicsJolt", false) == "jolt", "physics environment");
	Check(PreferredPhysics(nullptr, nullptr, false) == "bt" && PreferredPhysics(nullptr, nullptr, true) == "jolt", "build defaults");
	Check(NormalizePhysics("joltphysics") == "jolt" && NormalizePhysics("PhysicsBT") == "bt", "runtime aliases");
#ifdef _WIN32
	const auto& current = Current();
	std::printf("Runtime process=%s host=%s x64=%d sse42=%d avx=%d sse3=%d ssse3=%d popcnt=%d jolt=%d\n",
		Name(current.process), Name(current.host, true), current.supportsX64, current.sse42, current.avx,
		current.sse3, current.ssse3, current.popcnt, CanUseJolt(current));
	Check(current.process != A::Unknown && current.host != A::Unknown, "Windows host probe");
#endif
	std::puts("PASS architecture, CPU and OS feature gates, physics selection");
}
