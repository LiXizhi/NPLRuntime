//-----------------------------------------------------------------------------
// Class:	File System Watcher
// Authors:	LiXizhi
// Emails:	LiXizhi@yeah.net
// Company: ParaEngine
// Date:	2010.3.29
// Desc: modified on https://github.com/berkus/dir_monitor
//-----------------------------------------------------------------------------
#include "ParaEngine.h"
#ifndef __EMSCRIPTEN__

#if !defined(PARAENGINE_MOBILE)


#include "CSingleton.h"
#include "FileSystemWatcher.h"
// define this to enable recursive directory watch by default, default to false under windows.
#define RECUSRIVE_DIRECTORY_MONITOR TRUE
#include "dirmonitor/dir_monitor.hpp"
#include <queue>
#include <vector>
#include <atomic>
#include <chrono>

using namespace ParaEngine;

//////////////////////////////////////////////////////////////////////////
//
// CFileSystemWatcherService
//
//////////////////////////////////////////////////////////////////////////

ParaEngine::CFileSystemWatcherService::CFileSystemWatcherService()
	: m_bIsStarted(false)
{
}

boost::asio::io_context& ParaEngine::CFileSystemWatcherService::GetIOService()
{
	std::lock_guard<std::recursive_mutex> lock(m_lifecycle);
	if (!m_io_service)
	{
		// A stopped context can contain callbacks bound to deleted watchers.
		// A new session must never restart that old callback queue.
		m_io_service.reset(new boost::asio::io_context());
		m_io_service_work.reset(new boost::asio::executor_work_guard<boost::asio::io_context::executor_type>(m_io_service->get_executor()));
	}
	return *m_io_service;
}

ParaEngine::CFileSystemWatcherService::~CFileSystemWatcherService()
{
	Clear();
}

CFileSystemWatcherService* ParaEngine::CFileSystemWatcherService::GetInstance()
{
	return CAppSingleton<CFileSystemWatcherService>::GetInstance();
}

CFileSystemWatcherPtr ParaEngine::CFileSystemWatcherService::GetDirWatcher(const std::string& name)
{
	std::lock_guard<std::recursive_mutex> lock(m_lifecycle);
	if (m_stopping) return CFileSystemWatcherPtr();
	file_watcher_map_t::iterator itCur = m_file_watchers.find(name);
	if (itCur != m_file_watchers.end())
	{
		return itCur->second;
	}
	else
	{
		CFileSystemWatcherPtr pWatcher(new CFileSystemWatcher(name));
		m_file_watchers[name] = pWatcher;
		return pWatcher;
	}
}

int ParaEngine::CFileSystemWatcherService::DispatchEvents()
{
	std::vector<CFileSystemWatcherPtr> scheduled;
	{
		std::lock_guard<std::recursive_mutex> lock(m_lifecycle);
		if (!m_bIsStarted) return 0;
		for (const auto& entry : m_file_watchers)
			if (entry.second->HasPendingEvents())
				scheduled.push_back(entry.second);
	}
	int count = 0;
	for (const auto& watcher : scheduled)
		count += watcher->DispatchEvents();
	return count;
}

void ParaEngine::CFileSystemWatcherService::DeleteDirWatcher(const std::string& name)
{
	std::lock_guard<std::recursive_mutex> lock(m_lifecycle);
	if (m_stopping) return;
	auto it = m_file_watchers.find(name);
	if (it == m_file_watchers.end()) return;
	// A dispatch snapshot or NPL binding can hold a temporary reference.
	// Cancel this registration even if the object itself outlives its name.
	it->second->Destroy();
	m_file_watchers.erase(it);
}

void ParaEngine::CFileSystemWatcherService::Stop()
{
	{
		std::lock_guard<std::recursive_mutex> lock(m_lifecycle);
		m_stopping = true;
		m_bIsStarted = false;
		if (m_io_service) m_io_service->stop();
	}
	// A running handler can still be completing an NPL activation. Join
	// without holding the registry lock, before releasing the destination.
	if (m_work_thread && m_work_thread->joinable())
		m_work_thread->join();
}

void ParaEngine::CFileSystemWatcherService::Clear()
{
	try
	{
		Stop();
		std::lock_guard<std::recursive_mutex> lock(m_lifecycle);
		if (m_io_service)
		{
			m_work_thread.reset();
			for (auto& watcher : m_file_watchers)
			{
				if (watcher.second.use_count() != 1)
				{
					OUTPUT_LOG("error: CFileSystemWatcherService has external references\n", watcher.first.c_str());
				}
				watcher.second->Destroy();
			}
			m_file_watchers.clear();
			m_io_service_work.reset();
			m_io_service.reset();
		}
		m_stopping = false;
	}
	catch (...)
	{
		OUTPUT_LOG("warning: CFileSystemWatcherService service exit\n");
	}
}


int ParaEngine::CFileSystemWatcherService::fileWatcherThreadMain()
{
	try
	{
		if (m_io_service)
			return (int)(m_io_service->run());
	}
	catch (...)
	{
		OUTPUT_LOG("error: directory monitor throwed an exception. May be it is not supported on your platform.\n");
	}
	return 0;
}


bool ParaEngine::CFileSystemWatcherService::Start()
{
	std::lock_guard<std::recursive_mutex> lock(m_lifecycle);
	if (m_stopping) return false;
	if (!m_bIsStarted)
	{
		GetIOService();
		m_work_thread.reset(new boost::thread(boost::bind(&CFileSystemWatcherService::fileWatcherThreadMain, this)));
		m_bIsStarted = true;
	}
	return true;
}

//////////////////////////////////////////////////////////////////////////
//
// CFileSystemWatcher
//
//////////////////////////////////////////////////////////////////////////

// The native monitor can have a completion already posted when its owner
// is removed. No callback should need the lifetime of the registry entry.
struct ParaEngine::CFileSystemWatcher::Subscription : std::enable_shared_from_this<Subscription>
{
	std::mutex mutex;
	std::unique_ptr<boost::asio::dir_monitor> monitor;
	FileSystemEvent_t notify;
	std::queue<DirMonitorEvent> queued;
	std::atomic<bool> dispatchOnMain{false};
	std::atomic<bool> hasQueued{false};

	void Listen()
	{
		std::weak_ptr<Subscription> weak = shared_from_this();
		monitor->async_monitor([weak](const boost::system::error_code& ec, const DirMonitorEvent& ev) {
			if (auto sub = weak.lock())
				sub->Receive(ec, ev);
		});
	}

	void Receive(const boost::system::error_code& ec, const DirMonitorEvent& ev)
	{
		if (ec)
		{
			if (ec != boost::asio::error::operation_aborted)
				OUTPUT_LOG("warning: directory monitor: %s\n", ec.message().c_str());
			return;
		}
		std::unique_lock<std::mutex> lock(mutex);
		if (!monitor) return;
		if (dispatchOnMain || hasQueued)
		{
			queued.push(ev);
			hasQueued = true;
			Listen();
			return;
		}

#ifdef _WIN32
		// Drain a short burst without posting a separate Asio task for each
		// buffered change. Yield for other directories after a slow handler.
		const auto deadline = std::chrono::steady_clock::now() + std::chrono::microseconds(250);
		DirMonitorEvent next;
		const DirMonitorEvent* current = &ev;
		for (unsigned count = 1; ; ++count)
		{
			lock.unlock();
			Deliver(*current);
			lock.lock();
			if (!monitor) return; // the callback may have unsubscribed
			if (count >= 8 || dispatchOnMain || std::chrono::steady_clock::now() >= deadline ||
				!monitor->try_monitor(next))
				break;
			current = &next;
		}
		Listen();
#else
		Listen();
		lock.unlock();
		Deliver(ev);
#endif
	}

	void Deliver(const DirMonitorEvent& ev)
	{
		// User code may unsubscribe or register another watcher.
		try
		{
			notify(ev);
		}
		catch (...)
		{
			// A failing listener must not unwind the shared io_context::run().
			OUTPUT_LOG("warning: file watcher callback failed\n");
		}
	}
};

ParaEngine::CFileSystemWatcher::CFileSystemWatcher(const std::string& filename)
	: m_subscription(std::make_shared<Subscription>()), m_name(filename)
{
	auto* service = CFileSystemWatcherService::GetInstance();
	m_subscription->monitor.reset(new boost::asio::dir_monitor(service->GetIOService()));
	m_subscription->Listen();
	service->Start();
	OUTPUT_LOG("FileSystemWatcher: %s created\n", filename.c_str());
}

ParaEngine::CFileSystemWatcher::CFileSystemWatcher()
	:CFileSystemWatcher("default")
{
}

ParaEngine::CFileSystemWatcher::~CFileSystemWatcher()
{
	Destroy();
	OUTPUT_LOG("FileSystemWatcher removed\n");
}

void ParaEngine::CFileSystemWatcher::SetDispatchInMainThread(bool bMainThread)
{
	m_subscription->dispatchOnMain = bMainThread;
}

bool ParaEngine::CFileSystemWatcher::IsDispatchInMainThread()
{
	return m_subscription->dispatchOnMain;
}

bool ParaEngine::CFileSystemWatcher::HasPendingEvents() const
{
	return m_subscription->hasQueued;
}

int ParaEngine::CFileSystemWatcher::DispatchEvents()
{
	if (!HasPendingEvents()) return 0;
	auto sub = m_subscription;
	std::queue<DirMonitorEvent> pending;
	{
		std::lock_guard<std::mutex> lock(sub->mutex);
		// Keep the queue active while invoking the batch. Changing modes
		// must not let a later IO callback overtake this one.
		pending.swap(sub->queued);
	}
	const int count = static_cast<int>(pending.size());
	while (!pending.empty())
	{
		sub->Deliver(pending.front());
		pending.pop();
	}
	{
		std::lock_guard<std::mutex> lock(sub->mutex);
		sub->hasQueued = !sub->queued.empty();
	}
	return count;
}

CFileSystemWatcher::FileSystemEvent_Connection_t ParaEngine::CFileSystemWatcher::AddEventCallback(FileSystemEvent_t::slot_type callback)
{
	return m_subscription->notify.connect(callback);
}

bool ParaEngine::CFileSystemWatcher::add_directory(const std::string& dirname)
{
	bool bRes = true;
	try
	{
		std::lock_guard<std::mutex> lock(m_subscription->mutex);
		if (!m_subscription->monitor) return false;
		m_subscription->monitor->add_directory(dirname);
		OUTPUT_LOG("FileSystemWatcher %s begins monitoring all files in %s\n", m_name.c_str(), dirname.c_str());
	}
	catch (...)
	{
		OUTPUT_LOG("warning: failed adding dir %s to monitor \n", dirname.c_str());
		bRes = false;
	}
	return bRes;
}

bool ParaEngine::CFileSystemWatcher::remove_directory(const std::string& dirname)
{
	bool bRes = true;
	try
	{
		std::lock_guard<std::mutex> lock(m_subscription->mutex);
		if (!m_subscription->monitor) return false;
		m_subscription->monitor->remove_directory(dirname);
		OUTPUT_LOG("FileSystemWatcher %s stops monitoring in %s\n", m_name.c_str(), dirname.c_str());
	}
	catch (...)
	{
		OUTPUT_LOG("warning: failed removing dir %s to monitor \n", dirname.c_str());
		bRes = false;
	}
	return bRes;
}

const std::string& ParaEngine::CFileSystemWatcher::GetName() const
{
	return m_name;
}

void ParaEngine::CFileSystemWatcher::SetName(const std::string& val)
{
	m_name = val;
}

void ParaEngine::CFileSystemWatcher::Destroy()
{
	{
		std::lock_guard<std::mutex> lock(m_subscription->mutex);
		if (!m_subscription->monitor) return;
		m_subscription->monitor.reset();
		m_subscription->hasQueued = false;
		while (!m_subscription->queued.empty()) m_subscription->queued.pop();
	}
	m_subscription->notify.disconnect_all_slots();
}

#endif
#endif