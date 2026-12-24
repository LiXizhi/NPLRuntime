#include "ParaEngine.h"
#include "Core/ParaEngineAppBase.h"
#include "Core/PluginManager.h"
#include <cstdio>
#include <cstring>
#include <filesystem>

namespace fs = std::filesystem;

class PluginTestApp : public ParaEngine::CParaEngineAppBase
{
public:
	std::string moduleDir;
	const char* GetModuleDir() override { return moduleDir.c_str(); }
};

static bool CheckMissingBackend(const char* fixture, PluginTestApp& app)
{
	const auto previous = fs::current_path();
	const auto working = previous / ("plugin-test-" + std::to_string(GetCurrentProcessId()));
	if (!fs::create_directory(working))
		return false;
	const auto module = working / "client";
	fs::create_directory(module);
	app.moduleDir = module.string() + "\\";
	fs::copy_file(fixture, working / "PhysicsBT.dll");
	fs::current_path(working);
	// A valid plugin in the working directory must not mask a missing
	// backend in the executable directory.
	bool rejected = true;
	for (const char* name : {"PhysicsBT.dll", "PHYSICSBT"})
	{
		ParaEngine::DLLPlugInEntity plugin(name);
		plugin.Init(name);
		rejected &= !plugin.IsValid() && !GetModuleHandleA("PhysicsBT.dll");
	}
	fs::current_path(previous);
	fs::remove(working / "PhysicsBT.dll");
	fs::remove(module);
	fs::remove(working);
	return rejected;
}

int main(int argc, char** argv)
{
	if (argc != 4)
		return 1;
	PluginTestApp application;
	// A failed load must release its handle and leave subsequent plugins usable.
	for (int i : {3, 2, 1})
	{
		const auto name = fs::path(argv[i]).filename().string();
		ParaEngine::DLLPlugInEntity plugin(argv[i]);
		plugin.Init(argv[i]);
		if (i == 3)
		{
			if (plugin.IsValid() || plugin.Activate(41) == 42 || GetModuleHandleA(name.c_str()))
				return 2;
			continue;
		}
		if (!plugin.IsValid() || !GetModuleHandleA(name.c_str()) || plugin.GetNumberOfClasses() != 0 ||
			std::strcmp(plugin.GetLibDescription(), i == 2 ? "fixture" : "") || plugin.Activate(41) != 42)
			return 3;
		plugin.FreeLibrary();
		if (plugin.IsValid() || GetModuleHandleA(name.c_str()))
			return 4;
	}
	if (!CheckMissingBackend(argv[1], application))
		return 5;
	std::puts("PASS incomplete, legacy and activation-only Windows plugins and backend isolation");
	return 0;
}
