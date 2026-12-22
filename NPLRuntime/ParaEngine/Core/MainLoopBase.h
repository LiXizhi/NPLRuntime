#pragma once

#ifndef EMSCRIPTEN_SINGLE_THREAD
#include <boost/asio.hpp>
#include <boost/asio/steady_timer.hpp>
#endif
#include <boost/date_time/posix_time/posix_time_types.hpp>
#include <boost/bind.hpp>

namespace ParaEngine 
{
	class MainLoopBase
	{
	public:
		MainLoopBase();
		virtual ~MainLoopBase();

#ifndef EMSCRIPTEN_SINGLE_THREAD
		template <class classname>
		void NextLoop(int milliseconds, void (classname::*func)(const boost::system::error_code&), classname* classpoint)
		{
#if defined(__linux__) && !defined(ANDROID) && !defined(__EMSCRIPTEN__)
			// The SDL foreground loop already waited at presentation. Avoid
			// arming a timerfd for an expired deadline. post() still yields.
			if (milliseconds == 0)
			{
				boost::asio::post(m_main_io_service, [classpoint, func]() {
					(classpoint->*func)(boost::system::error_code());
				});
				return;
			}
#endif
			m_main_timer.expires_after(std::chrono::milliseconds(milliseconds));
			m_main_timer.async_wait(boost::bind(func, classpoint, boost::asio::placeholders::error));
		}
#endif

		void MainLoopRun();
		void MainLoopStop();

#if defined(_WIN64)
	protected:
		boost::asio::io_context& GetMainLoopContext() { return m_main_io_service; }
#endif

	private:
#ifndef EMSCRIPTEN_SINGLE_THREAD
		/** the main game loop */
		boost::asio::io_context m_main_io_service;
		/** the main timer that ticks 30 times a second*/
		boost::asio::steady_timer m_main_timer;
#endif
	};
}
