#define NOMINMAX
#include <windows.h>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>
#include <string>
#include "ParaScriptBindings/ParaScriptingMuJoCo.h"
#include "ParaScriptBindings/ONNXPolicySession.h"
#define NPL_ROBOT_NO_MUJOCO_HEADER
#include "ParaScriptBindings/RobotResourcePath.h"

static void Check(bool ok, const std::string& message)
{
	if (!ok)
	{
		std::fprintf(stderr, "FAIL %s\n", message.c_str());
		std::exit(1);
	}
}

static bool ReadFixture(const std::string& path, std::vector<char>& out)
{
	if (path == "runtime-test.xml")
	{
		const char model[] = "<mujoco><worldbody><body><freejoint/><geom type='sphere' size='0.1'/></body></worldbody></mujoco>";
		out.assign(model, model + sizeof(model) - 1);
		return true;
	}
	if (path == "runtime-test.onnx")
	{
		// ONNX IR 8, opset 13, Identity(x) -> y, both float32 [1, 1].
		const unsigned char model[] = {
			8, 8, 66, 2, 16, 13, 58, 63,
			10, 16, 10, 1, 'x', 18, 1, 'y', 34, 8, 'I','d','e','n','t','i','t','y',
			18, 1, 'g',
			90, 19, 10, 1, 'x', 18, 14, 10, 12, 8, 1, 18, 8, 10, 2, 8, 1, 10, 2, 8, 1,
			98, 19, 10, 1, 'y', 18, 14, 10, 12, 8, 1, 18, 8, 10, 2, 8, 1, 10, 2, 8, 1
		};
		out.assign(model, model + sizeof(model));
		return true;
	}
	return false;
}

static bool MujocoLoaded()
{
	return GetModuleHandleW(L"mujoco.dll") || GetModuleHandleW(L"mujoco_d.dll");
}

static bool OnnxLoaded()
{
	return GetModuleHandleW(L"onnxruntime.dll") || GetModuleHandleW(L"onnxruntime_d.dll");
}

int main(int argc, char** argv)
{
	const bool missing = argc > 1 && std::strcmp(argv[1], "--missing") == 0;
	const bool missingMujoco = missing || (argc > 1 && std::strcmp(argv[1], "--missing-mujoco") == 0);
	const bool missingOnnx = missing || (argc > 1 && std::strcmp(argv[1], "--missing-onnx") == 0);
	ParaScripting::GetRobotResourceFallbackReader() = ReadFixture;
	Check(!MujocoLoaded() && !OnnxLoaded(), "robotics dependency imported at startup");
#ifdef USE_MUJOCO
	{ ParaScripting::MuJoCoSimulation unused; }
	Check(!MujocoLoaded(), "empty simulation loaded MuJoCo");
	for (int i = 0; i < 2; ++i)
	{
		ParaScripting::MuJoCoSimulation sim;
		if (missingMujoco)
		{
			Check(!sim.Load("runtime-test.xml") && !sim.IsValid() && !sim.GetLastError().empty() && !MujocoLoaded(),
				"MuJoCo failure not contained");
			std::printf("MuJoCo unavailable: %s\n", sim.GetLastError().c_str());
			continue;
		}
		Check(!sim.Load("nonexistent-runtime-test.xml") && !sim.IsValid(), "missing scene accepted");
		const bool loaded = sim.Load("runtime-test.xml");
		Check(loaded && sim.IsValid() && MujocoLoaded(), sim.GetLastError());
		sim.Step(1);
		Check(sim.GetTime() > 0.0, "MuJoCo did not advance");
	}
#else
	std::puts("MuJoCo disabled at build time");
#endif
#ifdef USE_ONNXRUNTIME
	{ ParaScripting::ONNXPolicySession unused; }
	Check(!OnnxLoaded(), "empty policy loaded ONNX");
	for (int i = 0; i < 2; ++i)
	{
		ParaScripting::ONNXPolicySession policy;
		if (missingOnnx)
		{
			Check(!policy.Load("runtime-test.onnx", 1, 1) && !policy.IsLoaded() && !policy.GetLastError().empty() && !OnnxLoaded(),
				"ONNX failure not contained");
			std::printf("ONNX unavailable: %s\n", policy.GetLastError().c_str());
			continue;
		}
		Check(!policy.Load("nonexistent-runtime-test.onnx", 1, 1) && !policy.IsLoaded(), "missing policy accepted");
		const bool loaded = policy.Load("runtime-test.onnx", 1, 1);
		Check(loaded && policy.IsLoaded() && OnnxLoaded(), policy.GetLastError());
		std::vector<float> output;
		Check(policy.Infer({ 3.25f }, output) && output.size() == 1 && output[0] == 3.25f, "identity policy inference");
		policy.Unload();
		policy.Unload();
	}
#else
	std::puts("ONNX disabled at build time");
#endif
	std::puts("PASS optional robotics runtime lifecycle");
}
