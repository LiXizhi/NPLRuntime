//-----------------------------------------------------------------------------
// Class:	ParaEngineServer Main Entry file
// Authors:	LiXizhi
// Emails:	LiXizhi@yeah.net
// Company: ParaEngine Dev Studio
// Date:	2009.4.19
// The main server entry point. main(). 
// Note for debugging: please see the macro comments
//-----------------------------------------------------------------------------
// ParaEngineServer.cpp : Defines the entry point for the console application.
//
#include "ParaEngine.h"
#include "util/ParaTime.h"
#include "NPLRuntime.h"
#include "AISimulator.h"
#include "ParaEngineServerApp.h"
#include "FrameRateController.h"
#include "ParaEngineService.h"

#include "util/keyboard.h"
#ifdef __linux__
#include <csignal>
#include <unistd.h>
#endif

using namespace ParaEngine;

ParaEngine::IParaEngineApp* CreateParaEngineApp()
{
	return new ParaEngine::CParaEngineServerApp();
}

int main(int argc, char **argv)
{
#ifdef __linux__
	// Accept termination requests before app construction starts the workers.
	// A launcher may have blocked these signals or ignored SIGINT.
	struct sigaction action = {};
	action.sa_handler = CParaEngineService::Signal_Handler;
	sigemptyset(&action.sa_mask);
	action.sa_flags = SA_RESTART;
	sigset_t stopSignals;
	sigemptyset(&stopSignals);
	sigaddset(&stopSignals, SIGTERM);
	sigaddset(&stopSignals, SIGINT);
	if (sigaction(SIGTERM, &action, nullptr) || sigaction(SIGINT, &action, nullptr) ||
		sigprocmask(SIG_UNBLOCK, &stopSignals, nullptr))
		return EXIT_FAILURE;
	std::signal(SIGPIPE, SIG_IGN);
#endif
	int exit_code = 0;

	bool bServiceMode = false;
	bool bInterpreterMode = false;

	std::string sCmdLine;
	
	for(int i=1;i<argc; ++i)
	{
		// for linux, we will check the command line to see if it contains "-d", which will run in service mode. 
		if(strcmp(argv[i], "-d") == 0)
		{
			bServiceMode = true;
		}
		else if(strcmp(argv[i], "-D") == 0)
		{
			bServiceMode = false;
		}
		else if(strcmp(argv[i], "-i") == 0)
		{
			bInterpreterMode = true;
		}
		else if (argv[i])
		{
			std::string arg(argv[i]);
#ifdef __linux__
			// POSIX shells remove quotes. Preserve a script or key=value as
			// one argument in the engine's space-delimited command line.
			if (arg.find('=') == std::string::npos && arg.size() >= 4 &&
				(arg.compare(arg.size() - 4, 4, ".lua") == 0 || arg.compare(arg.size() - 4, 4, ".npl") == 0))
				arg.insert(0, "bootstrapper=");
			const auto eq = arg.find('=');
			if (eq != std::string::npos && arg.find('"') == std::string::npos &&
				(arg.find_first_of(" \t", eq + 1) != std::string::npos ||
				 (arg.compare(0, 13, "bootstrapper=") == 0 && arg.find_first_of(",;") != std::string::npos)))
			{
				arg.insert(eq + 1, 1, '"');
				arg.push_back('"');
			}
#endif
			if (!sCmdLine.empty()) sCmdLine += " ";
			sCmdLine += arg;
		}
	}

	
	if(bServiceMode)
	{
		// enter as system service
		ParaEngine::CParaEngineService::InitDaemon();
	}

	ParaEngine::CLogger::GetSingleton().SetAppendMode(bServiceMode);
	ParaEngine::CParaEngineServerApp myServerApp(sCmdLine.c_str());
	ParaEngine::CParaEngineService service;

#ifdef __linux__
	service.AcceptKeyStroke(!bServiceMode && !bInterpreterMode && isatty(STDIN_FILENO));
#else
	service.AcceptKeyStroke(!bServiceMode && !bInterpreterMode);
#endif

	exit_code = service.Run((argc>0) ? sCmdLine.c_str() : NULL, &myServerApp);

	return exit_code;
}
