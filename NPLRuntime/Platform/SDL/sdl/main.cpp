#include "ParaEngine.h"
#include "resource.h"

#include "ParaEngineService.h"
#include "ParaEngineCore.h"

#include "PluginAPI.h"
#include "IParaEngineCore.h"
#include "IParaEngineApp.h"

#include "CommandLineParams.h"
#include "Framework/FileSystem/ParaFileUtils.h"

#include "RenderWindowDelegate.h"
#include "SDL2Application.h"
#if defined(__linux__) && !defined(ANDROID) && !defined(__EMSCRIPTEN__)
#include <csignal>
#include <cstdio>
#endif

using namespace ParaEngine;
#if defined(WIN32) || defined(_WIN32) || defined(__WIN32__)
#include<WinSock.h>
#pragma comment(lib, "ws2_32.lib")
#pragma comment(lib, "user32.lib")
#pragma comment(lib, "gdi32.lib")
#pragma comment(lib, "winmm.lib")
#pragma comment(lib, "imm32.lib")
#pragma comment(lib, "ole32.lib")
#pragma comment(lib, "oleaut32.lib")
#pragma comment(lib, "version.lib")
#pragma comment(lib, "uuid.lib")
#pragma comment(lib, "advapi32.lib")
#pragma comment(lib, "setupapi.lib")
#pragma comment(lib, "shell32.lib")
#pragma comment(lib, "dinput8.lib")
#pragma comment(lib, "OpenGL32.lib")
#endif 

#ifdef _WIN32
CParaFileUtils* CParaFileUtils::GetInstance()
{
	static CParaFileUtils win32Impl;
	return &win32Impl;
}
#endif

int main(int argc, char* argv[])
{
#if defined(__linux__) && !defined(ANDROID) && !defined(__EMSCRIPTEN__)
	// Pipes used by desktop integrations can close before the writer.
	std::signal(SIGPIPE, SIG_IGN);
	size_t forwardFrom = 0;
#endif
	std::string sCmdLine;
	for (int i = 1; i < argc; ++i)
	{
		if (argv[i] && argv[i][0] != '\0')
		{
			std::string token = argv[i];
#if defined(__linux__) && !defined(ANDROID) && !defined(__EMSCRIPTEN__)
			// The package supplies startup-only defaults (including its demo
			// world) before this boundary. Raw invocations forward all argv.
			if (token == "--forward-args" && !forwardFrom && !sCmdLine.empty() && i + 1 < argc)
			{
				forwardFrom = sCmdLine.size() + 1;
				continue;
			}
			token = LinuxDesktopArgument(token);
#else
			// Preserve spaces across POSIX argv splitting for key=value or standalone paths
			if (token.find(' ') != std::string::npos && token.find('"') == std::string::npos)
			{
				auto eqPos = token.find('=');
				if (eqPos != std::string::npos && token.find("://") == std::string::npos)
					token = token.substr(0, eqPos + 1) + "\"" + token.substr(eqPos + 1) + "\"";
				else
					token = "\"" + token + "\"";
			}
#endif
			if (!sCmdLine.empty())
				sCmdLine += " ";
			sCmdLine += token;
		}
	}

#if defined(__linux__) && !defined(ANDROID) && !defined(__EMSCRIPTEN__)
	// Elect before SDL initialization. A failed send to a busy primary must
	// never fall through to creating a second renderer.
	CCommandLineParams cmdParams(sCmdLine.c_str());
	const char* sSingle = cmdParams.GetAppCommandLineByParam("singleinstance", nullptr);
	const char* sMulti = cmdParams.GetAppCommandLineByParam("multipleinstance", nullptr);
	bool isExplicitMulti = (sMulti && strcmp(sMulti, "true") == 0);
	bool isSingleOrProtocol = (sSingle && strcmp(sSingle, "true") == 0)
		|| sCmdLine.find("paracraft://") != std::string::npos
		|| sCmdLine.find(".p3d") != std::string::npos;
	if (!isExplicitMulti && isSingleOrProtocol)
	{
		if (forwardFrom >= sCmdLine.size()) return 1;
		const auto result = CSDL2Application::StartSingleInstance(sCmdLine.substr(forwardFrom));
		if (result == LinuxInstanceSocket::Result::Forwarded) return 0;
		if (result == LinuxInstanceSocket::Result::Failed)
		{
			std::fprintf(stderr, "Could not claim or forward to the Linux desktop instance.\n");
			return 1;
		}
	}
#endif

	CSDL2Application app;
	if (!app.InitApp(nullptr, sCmdLine.c_str()))
		return 1;
	return app.Run();
}
