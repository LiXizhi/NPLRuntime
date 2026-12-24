//-----------------------------------------------------------------------------
// Class:	ParaEngineService
// Authors:	LiXizhi
// Emails:	LiXizhi@yeah.net
// Company: ParaEngine Corporation
// Date:	2009.7.26
// Desc: Cross platformed. 
//-----------------------------------------------------------------------------
#ifndef EMSCRIPTEN_SINGLE_THREAD
#include "ParaEngine.h"

#include "util/ParaTime.h"
#include <boost/bind.hpp>
#include "util/keyboard.h"
#include "NPLRuntime.h"
#include "INPLAcitvationFile.h"
#include "IParaEngineApp.h"
#include "ParaEngineService.h"
#include "ServiceTiming.h"
#ifndef WIN32
#include <csignal>
#include <atomic>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#if defined(__linux__) && defined(NPLRUNTIME_SERVER)
#include <poll.h>
#include <cerrno>
#endif
#endif

using namespace ParaEngine;

#define MAIN_TIMER_DURATION 100
#ifndef WIN32
namespace
{
	static_assert(ATOMIC_BOOL_LOCK_FREE == 2, "Signal handler requires lock-free atomics");
	std::atomic<bool> stopRequested{false};
#if defined(__linux__) && defined(NPLRUNTIME_SERVER)
	int daemonReady = -1;

	bool EnterPressed()
	{
		// Never consume redirected input or change the terminal's line mode.
		// Background process groups must not read the controlling terminal.
		if (tcgetpgrp(STDIN_FILENO) != getpgrp()) return false;
		pollfd input{STDIN_FILENO, POLLIN, 0};
		if (poll(&input, 1, 0) != 1 || !(input.revents & POLLIN)) return false;
		char key;
		return read(STDIN_FILENO, &key, 1) == 1 && key == '\n';
	}
#endif
}
#endif

CParaEngineService::CParaEngineService()
: m_main_timer(m_main_io_service), m_bQuit(false), m_pParaEngineApp(NULL), m_bAcceptKeyStroke(true)
{
}

CParaEngineService::~CParaEngineService()
{

}

void CParaEngineService::StopService()
{
	APP_LOG("service is stopped");
	m_work_lifetime.reset();
	m_bQuit = true;
}

void CParaEngineService::AcceptKeyStroke(bool bAccept)
{
	m_bAcceptKeyStroke = bAccept;
}

/** main loop handler define a INPLActivationFile handler in C++. 
* a main loop file to make sure the FrameMove is called in the NPL thread instead of main thread
*/
class CNPLFile_ServerMainLoop : public NPL::INPLActivationFile
{
public:

	CNPLFile_ServerMainLoop(IParaEngineApp* pParaEngineApp):m_pParaEngineApp(pParaEngineApp), m_started(ServiceTiming::Clock::now()){};
	
	virtual NPL::NPLReturnCode OnActivate(NPL::INPLRuntimeState* pState){
		if(m_pParaEngineApp)
		{
			if(m_pParaEngineApp->GetAppState() != ParaEngine::PEAppState_Exiting)
			{
				m_pParaEngineApp->FrameMove(ServiceTiming::Elapsed(m_started, ServiceTiming::Clock::now()));
			}
		}
		return NPL::NPL_OK;
	};

protected:

	IParaEngineApp* m_pParaEngineApp;
	const ServiceTiming::Clock::time_point m_started;
};
	
void CParaEngineService::handle_timeout(const boost::system::error_code& err)
{
	if (!err && !m_bQuit && m_pParaEngineApp!=0)
	{
#ifndef WIN32
		if (stopRequested)
		{
			StopService();
			return;
		}
#endif

#ifndef PARAENGINE_MOBILE
		if(m_bAcceptKeyStroke)
		{
#if defined(__linux__) && defined(NPLRUNTIME_SERVER)
			if (EnterPressed())
			{
				StopService();
				return;
			}
#else
			if(_kbhit())
			{
				// key handler only under windows. 
				char ans = getchar();
				if(ans == 'p')
				{
					// pause now?
				}
				else if (ans == 10)
				{
					StopService();
					return;
				}
			}
#endif
		}
#endif
		if (m_pParaEngineApp->GetAppState() == ParaEngine::PEAppState_Exiting)
		{
			StopService();
			return;
		}

		ParaEngine::CGlobals::GetNPLRuntime()->GetMainState()->activate("ParaEngineService.cpp", "");

		// continue with next activation. 
		m_main_timer.expires_after(boost::chrono::milliseconds(MAIN_TIMER_DURATION));
		m_main_timer.async_wait(boost::bind(&CParaEngineService::handle_timeout, this, boost::asio::placeholders::error));
	}
	else
	{
		StopService();
	}
}

void CParaEngineService::Signal_Handler(int sig)
{
#ifndef WIN32
	// Logging and Asio cleanup must run on the service loop, not in a signal.
	if (sig == SIGTERM || sig == SIGINT)
		stopRequested.store(true, std::memory_order_relaxed);
#endif
}

void CParaEngineService::InitDaemon(void)
{
#ifndef WIN32
#if defined(__linux__) && defined(NPLRUNTIME_SERVER)
	// The launcher reports success only once the child has entered Run().
	// EOF before the ready byte means setup or app initialization failed.
	int startup[2];
	if (pipe2(startup, O_CLOEXEC) != 0) _exit(EXIT_FAILURE);
#endif
	const pid_t pid = fork();
	if (pid < 0) _exit(EXIT_FAILURE);
#if defined(__linux__) && defined(NPLRUNTIME_SERVER)
	if (pid > 0)
	{
		close(startup[1]);
		// A service manager may stop the launcher before it knows the
		// detached PID. Bound the wait between checking the signal flag
		// and entering poll, even if the signal arrived just before poll.
		pollfd child{startup[0], POLLIN, 0};
		char ready = 0;
		while (!stopRequested)
		{
			const int rc = poll(&child, 1, 100);
			if (!rc || (rc < 0 && errno == EINTR)) continue;
			if (rc < 0) break;
			if (read(startup[0], &ready, 1) < 0 && errno == EINTR) continue;
			break;
		}
		close(startup[0]);
		if (stopRequested)
		{
			kill(pid, SIGTERM);
			_exit(EXIT_FAILURE);
		}
		_exit(ready == 1 ? EXIT_SUCCESS : EXIT_FAILURE);
	}
	close(startup[0]);
	daemonReady = startup[1];
	if (daemonReady <= STDERR_FILENO)
	{
		daemonReady = fcntl(startup[1], F_DUPFD_CLOEXEC, STDERR_FILENO + 1);
		if (daemonReady < 0) _exit(EXIT_FAILURE);
		close(startup[1]);
	}
#else
	if (pid > 0) _exit(EXIT_SUCCESS);
#endif

	// Preserve stricter restrictions inherited from the service manager.
	const mode_t inherited = umask(0077);
	umask(inherited | 0027);
	if (setsid() < 0) _exit(EXIT_FAILURE);

	// Keep descriptors 0..2 occupied so later log files and sockets cannot
	// accidentally become stdin/stdout/stderr.
	const int nullFile = open("/dev/null", O_RDWR);
	if (nullFile < 0) _exit(EXIT_FAILURE);
	for (int fd = 0; fd <= STDERR_FILENO; ++fd)
		if (dup2(nullFile, fd) < 0) _exit(EXIT_FAILURE);
	if (nullFile > STDERR_FILENO) close(nullFile);
#endif
}

int CParaEngineService::Run(const char* pCommandLine, IParaEngineApp* pApp)
{
	if (pApp && !pCommandLine){
		pCommandLine = pApp->GetAppCommandLine();
	}


	assert(pApp);
	m_pParaEngineApp = pApp;
	bool bInteractiveMode = strcmp("true", m_pParaEngineApp->GetAppCommandLineByParam("i", "false")) == 0;
	if (bInteractiveMode)
	{
		// run in interpreter and interactive mode. io.read() can be used to read input from standard io. 
		AcceptKeyStroke(false);
	}
	else
	{
		// printf("            ---ParaEngine Server V%d.%d---         \n", 2, 0);
		printf("            ---ParaEngine Service---               \n");
		printf("---------------------------------------------------\n");
		printf("Service is now running ... do not exit             \n");
		printf("cmd line: %s \n", pCommandLine ? pCommandLine : "");
		printf("---------------------------------------------------\n");
		if (IsAcceptKeyStroke())
		{
			printf("            Press ENTER Key to exit the program    \n");
		}
	}

	//m_pParaEngineApp->Init();

	// this makes the server more responsive to NPL messages. However, JGSL is still lagged. 
	ParaEngine::CGlobals::GetNPLRuntime()->SetHostMainStatesInFrameMove(false);

	// a main loop file to make sure the FrameMove is called in the NPL thread instead of main thread
	auto main_loop_file = new CNPLFile_ServerMainLoop(m_pParaEngineApp);
	ParaEngine::CGlobals::GetNPLRuntime()->GetMainState()->RegisterFile("ParaEngineService.cpp", main_loop_file);

	m_work_lifetime.reset(new boost::asio::executor_work_guard<boost::asio::io_context::executor_type>(m_main_io_service.get_executor()));
	m_main_timer.expires_after(boost::chrono::milliseconds(50));
	m_main_timer.async_wait(boost::bind(&CParaEngineService::handle_timeout, this, boost::asio::placeholders::error));

#if defined(__linux__) && defined(NPLRUNTIME_SERVER)
	// The executable installed handlers before creating the app. Do not
	// clear a request received during startup.
	if (daemonReady >= 0)
	{
		const char ready = stopRequested ? 0 : 1;
		ssize_t n;
		do { n = write(daemonReady, &ready, 1); } while (n < 0 && errno == EINTR);
		close(daemonReady);
		daemonReady = -1;
		if (n != 1) stopRequested = true;
	}
#elif !defined(WIN32)
	stopRequested = 0;
	struct sigaction action = {}, previousTerm = {}, previousInt = {};
	action.sa_handler = Signal_Handler;
	sigemptyset(&action.sa_mask);
	const bool termInstalled = sigaction(SIGTERM, &action, &previousTerm) == 0;
	const bool intInstalled = sigaction(SIGINT, &action, &previousInt) == 0;
#endif
	m_main_io_service.run();
	m_pParaEngineApp->FinalCleanup();
#if !defined(WIN32) && !(defined(__linux__) && defined(NPLRUNTIME_SERVER))
	if (termInstalled) sigaction(SIGTERM, &previousTerm, nullptr);
	if (intInstalled) sigaction(SIGINT, &previousInt, nullptr);
#endif

	if (!bInteractiveMode)
		printf("Service is stopped             \n");
	int return_code = m_pParaEngineApp->GetReturnCode();

	return return_code;
}
#endif
