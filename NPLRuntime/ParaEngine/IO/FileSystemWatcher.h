#pragma once

#if !defined(PARAENGINE_MOBILE) && !defined(__EMSCRIPTEN__)

#include "dirmonitor/basic_dir_monitor.hpp"
#include <boost/thread.hpp>
#include <memory>
#include <mutex>

namespace ParaEngine
{

	/** monitoring file changes.
	under windows: it uses ReadDirectoryChangesW
	under linux: it uses inotify.
	under macOS: kqueue
	*/
	class CFileSystemWatcher
	{
	public:
		typedef boost::asio::dir_monitor_event::event_type FileActionEnum;
		typedef boost::asio::dir_monitor_event DirMonitorEvent;
		typedef boost::signals2::signal<void(const DirMonitorEvent&)>  FileSystemEvent_t;
		typedef boost::signals2::connection FileSystemEvent_Connection_t;
		
		CFileSystemWatcher(const std::string& filename);
		CFileSystemWatcher();
		~CFileSystemWatcher();

	public:
		/** Cancel pending callbacks and release directory handles. Idempotent. */
		void Destroy();

		/** add a directory to monitor. */
		bool add_directory(const std::string &dirname);

		/** remove a directory to monitor. */
		bool remove_directory(const std::string &dirname);

		/** this allows us to process queued messages in main thread's frame move.
		* this function only works when message are told to be dispatched from the main thread.
		* @return number of events dispatched.
		*/
		int DispatchEvents();
		bool HasPendingEvents() const;

		/** Opt in to main-thread delivery. By default the IO callback queues NPL work directly. */
		void SetDispatchInMainThread(bool bMainThread);

		/** Opt in to main-thread delivery. By default the IO callback queues NPL work directly. */
		bool IsDispatchInMainThread();

		/** add an event call back, please note that the event callback may be called from the main thread or the io thread, depending on the IsDispatchInMainThread(). */
		FileSystemEvent_Connection_t AddEventCallback(FileSystemEvent_t::slot_type callback);

		const std::string& GetName() const;
		void SetName(const std::string& val);
	private:
		struct Subscription;
		std::shared_ptr<Subscription> m_subscription;
		std::string m_name;
	};
	typedef boost::shared_ptr<CFileSystemWatcher> CFileSystemWatcherPtr;

	/** file system watcher service. this is a singleton. */
	class CFileSystemWatcherService : public CRefCounted
	{
	public:
		typedef std::map<std::string, CFileSystemWatcherPtr > file_watcher_map_t;

		CFileSystemWatcherService();
		virtual ~CFileSystemWatcherService();

		static CFileSystemWatcherService* GetInstance();

		/** Lifecycle thread only. Stop callbacks but keep NPL's borrowed watcher pointers valid until Clear(). */
		void Stop();

		/** Lifecycle thread only. Release watchers after NPL workers have stopped. */
		void Clear();

		/** create get a watcher by its name.
		* it is good practice to use the directory name as watcher name, since it will reuse it as much as possible.
		*/
		CFileSystemWatcherPtr GetDirWatcher(const std::string& name);

		/** delete a watcher, it will no longer receive callbacks.
		* References held during dispatch remain valid but inactive after removal.
		*/
		void DeleteDirWatcher(const std::string& name);

		/** Dispatch event for all watchers.
		* this allows us to process queued messages in main thread's frame move.
		* this function only works when message are told to be dispatched from the main thread.
		* @return number of events dispatched.
		*/
		int DispatchEvents();

		/** get io service object. */
		boost::asio::io_context& GetIOService();

		/** whether it is started. */
		bool IsStarted() { std::lock_guard<std::recursive_mutex> lock(m_lifecycle); return m_bIsStarted; }

		/** start the io service in a different thread. this function can be called multiple times, where only the first time takes effect.  */
		bool Start();
	protected:
		int fileWatcherThreadMain();
	private:
		// Watcher construction calls back into GetIOService and Start.
		std::recursive_mutex m_lifecycle;
		bool m_stopping = false;
		file_watcher_map_t m_file_watchers;

		boost::shared_ptr<boost::asio::io_context> m_io_service;
		boost::scoped_ptr<boost::asio::executor_work_guard<boost::asio::io_context::executor_type>> m_io_service_work;
		boost::shared_ptr< boost::thread > m_work_thread;
		bool m_bIsStarted;
	};

}
#else
namespace ParaEngine
{
	// empty implementation
	class CFileSystemWatcher
	{
	public:
	};
}
#endif
