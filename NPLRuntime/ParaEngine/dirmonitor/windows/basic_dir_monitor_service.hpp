//
// Copyright (c) 2008, 2009 Boris Schaeling <boris@highscore.de>
//
// Distributed under the Boost Software License, Version 1.0. (See accompanying
// file LICENSE_1_0.txt or copy at http://www.boost.org/LICENSE_1_0.txt)
//
#pragma once

#include "dir_monitor_impl.hpp"
#include <boost/asio.hpp>
#include <boost/thread.hpp>
#include <boost/bind.hpp>
#include <boost/filesystem.hpp>
#include <boost/system/error_code.hpp>
#include <boost/system/system_error.hpp>
#include <atomic>
#include <memory>
#include <string>
#include <stdexcept>
#include <windows.h>

// added by LiXizhi: 2016.9.30
#if !defined(RECUSRIVE_DIRECTORY_MONITOR)
#define RECUSRIVE_DIRECTORY_MONITOR TRUE
#endif

namespace boost {
namespace asio {

namespace helper {

        inline void throw_system_error_if(bool condition, const char* msg)
        {
            if (condition)
            {
                DWORD last_error = GetLastError();
                boost::system::system_error e(boost::system::error_code(last_error, boost::system::system_category()), msg);
                boost::throw_exception(e);
            }
        }
}

template <typename DirMonitorImplementation = dir_monitor_impl>
class basic_dir_monitor_service
    : public boost::asio::io_context::service
{
public:
    using directory_handle = typename DirMonitorImplementation::windows_handle;
    struct completion_key
    {
        completion_key(HANDLE h, const std::string &d, std::shared_ptr<DirMonitorImplementation> &i,
                       const std::shared_ptr<directory_handle>& registration, std::atomic<unsigned>& outstanding)
            : handle(h),
            dirname(d),
            impl(i), owner(registration), pending(outstanding)
        {
            ++pending;
            ZeroMemory(&overlapped, sizeof(overlapped));
        }

        ~completion_key() { --pending; }

        HANDLE handle;
        boost::filesystem::path dirname;
        std::weak_ptr<DirMonitorImplementation> impl;
        std::weak_ptr<directory_handle> owner;
        std::atomic<unsigned>& pending;
        alignas(DWORD) char buffer[16 * 1024];
        OVERLAPPED overlapped;
    };

    static boost::asio::io_context::id id;

    explicit basic_dir_monitor_service(boost::asio::io_context &io_context)
        : boost::asio::io_context::service(io_context),
        iocp_(init_iocp()),
        run_(true),
        shutdown_done_(false),
        work_thread_(&boost::asio::basic_dir_monitor_service<DirMonitorImplementation>::work_thread, this)
    {
    }

    ~basic_dir_monitor_service() override
    {
        shutdown_service();
    }

    typedef std::shared_ptr<DirMonitorImplementation> implementation_type;

    void construct(implementation_type &impl)
    {
        impl = std::make_shared<DirMonitorImplementation>();
    }

    void destroy(implementation_type &impl)
    {
        // If an asynchronous call is currently waiting for an event
        // we must interrupt the blocked call to make sure it returns.
        impl->destroy();

        impl.reset();
    }

    void add_directory(implementation_type &impl, const std::string &dirname)
    {
        if (!boost::filesystem::is_directory(dirname))
            throw std::invalid_argument("boost::asio::basic_dir_monitor_service::add_directory: " + dirname + " is not a valid directory entry");

        HANDLE handle = CreateFileA(dirname.c_str(), FILE_LIST_DIRECTORY, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OVERLAPPED, NULL);
        helper::throw_system_error_if(INVALID_HANDLE_VALUE == handle, "boost::asio::basic_dir_monitor_service::add_directory: CreateFile failed");

        // a smart pointer is used to free allocated memory automatically in case of 
        // exceptions while handing over a completion key to the I/O completion port module,
        // the ownership has to be *released* at the end of scope so as not to free the memory
        // the OS kernel is using.
        auto owner = std::make_shared<directory_handle>(handle);
        auto ck_holder = std::make_unique<completion_key>(handle, dirname, impl, owner, pending_);
        helper::throw_system_error_if(NULL == CreateIoCompletionPort(ck_holder->handle, iocp_, reinterpret_cast<ULONG_PTR>(ck_holder.get()), 0),
            "boost::asio::basic_dir_monitor_service::add_directory: CreateIoCompletionPort failed");

        DWORD bytes_transferred; // ignored
		helper::throw_system_error_if(FALSE == ReadDirectoryChangesW(ck_holder->handle, ck_holder->buffer, sizeof(ck_holder->buffer), RECUSRIVE_DIRECTORY_MONITOR, 0x1FF, &bytes_transferred, &ck_holder->overlapped, NULL),
            "boost::asio::basic_dir_monitor_service::add_directory: ReadDirectoryChangesW failed");

        // Only the completion port owns the key from here on. The map
        // owns the handle, so removing a directory cancels the pending read.
        ck_holder.release();
        impl->add_directory(dirname, owner);
    }

    void remove_directory(implementation_type &impl, const std::string &dirname)
    {
        // Removing the directory from the implementation will automatically close the associated file handle.
        // Closing the file handle again will make GetQueuedCompletionStatus() return where the completion key
        // is then deleted.
        impl->remove_directory(dirname);
    }

    dir_monitor_event monitor(implementation_type &impl, boost::system::error_code &ec)
    {
        return impl->popfront_event(ec);
    }

    template <typename Handler>
    void async_monitor(implementation_type &impl, Handler handler)
    {
        auto& io = this->get_io_context();
        std::weak_ptr<DirMonitorImplementation> target = impl;
        impl->async_popfront_event(
            [&io, target, work = boost::asio::make_work_guard(io), handler = std::move(handler)]
            (dir_monitor_event ev) mutable {
                // Always defer, including when an event was already buffered.
                // One completion per turn keeps busy directories from starving others.
                boost::asio::post(io, [target, handler = std::move(handler), ev = std::move(ev)]() mutable {
                    if (target.lock())
                        handler(boost::system::error_code(), ev);
                });
            });
    }

private:
    virtual void shutdown() override
    {
        shutdown_service();
    }

    virtual void shutdown_service()
    {
        if (shutdown_done_.exchange(true))
            return;

        // Drain cancelled reads before closing the completion port. The
        // kernel can still own their OVERLAPPED after CloseHandle returns.
        stop_work_thread();
        if (work_thread_.joinable())
            work_thread_.join();

        if (iocp_ != NULL && iocp_ != INVALID_HANDLE_VALUE)
        {
            CloseHandle(iocp_);
            iocp_ = NULL;
        }
    }

    HANDLE init_iocp()
    {
        HANDLE iocp = CreateIoCompletionPort(INVALID_HANDLE_VALUE, NULL, 0, 0);
        helper::throw_system_error_if(iocp == NULL, "boost::asio::basic_dir_monitor_service::init_iocp: CreateIoCompletionPort failed");

        return iocp;
    }

    void work_thread()
    {
        while (running() || pending_.load() != 0)
        {
            try
            {
                work();
            }
            catch (...)
            {
                // A failure on one directory must not terminate io_context::run()
                // and silence all the other monitors.
                OutputDebugStringA("Directory monitor completion failed.\n");
            }
        }
    }

    void work()
    {
        DWORD bytes_transferred = 0;
        completion_key* ck = nullptr;
        OVERLAPPED *overlapped = nullptr;

        BOOL ok = GetQueuedCompletionStatus(iocp_, &bytes_transferred, reinterpret_cast<PULONG_PTR>(&ck), &overlapped, INFINITE);
        DWORD last_error = ok ? ERROR_SUCCESS : GetLastError();

        // a smart pointer is used to free allocated memory automatically in case of 
        // exceptions while handing over a completion key to the I/O completion port module,
        // the ownership has to be *released* at the end of scope so as not to free the memory
        // the OS kernel is using.
        std::unique_ptr<completion_key> ck_holder(ck);
        if (!ok && last_error != ERROR_NOTIFY_ENUM_DIR)
        {
            if (!running() || last_error == ERROR_OPERATION_ABORTED || last_error == ERROR_INVALID_HANDLE || last_error == ERROR_ABANDONED_WAIT_0)
                return;
            SetLastError(last_error);
            helper::throw_system_error_if(true, "boost::asio::basic_dir_monitor_service::work_thread: GetQueuedCompletionStatus failed");
        }
        if (!ck_holder || !running()) return;

        // Pin this registration across parsing and rearming. A removed
        // handle must never be reused by a later registration's read.
        auto owner = ck_holder->owner.lock();
        auto impl = ck_holder->impl.lock();
        if (!owner || !impl) return;
        if (!bytes_transferred || last_error == ERROR_NOTIFY_ENUM_DIR)
        {
            // Overflow invalidates the changes, not the registration.
            impl->pushback_event(dir_monitor_event(ck_holder->dirname, dir_monitor_event::recursive_rescan));
        }
        else
        {
            DWORD offset = 0;
            PFILE_NOTIFY_INFORMATION fni = nullptr;
            do
            {
                fni = reinterpret_cast<PFILE_NOTIFY_INFORMATION>(ck_holder->buffer + offset);
                dir_monitor_event::event_type type = dir_monitor_event::null;
                switch (fni->Action)
                {
                case FILE_ACTION_ADDED: type = dir_monitor_event::added; break;
                case FILE_ACTION_REMOVED: type = dir_monitor_event::removed; break;
                case FILE_ACTION_MODIFIED: type = dir_monitor_event::modified; break;
                case FILE_ACTION_RENAMED_OLD_NAME: type = dir_monitor_event::renamed_old_name; break;
                case FILE_ACTION_RENAMED_NEW_NAME: type = dir_monitor_event::renamed_new_name; break;
                }
                // FILE_NOTIFY_INFORMATION stores a counted native UTF-16 name,
                // not a terminated string. Keep it native through dispatch.
                const WCHAR* first = fni->FileName;
                dir_monitor_event event;
                event.type = type;
                event.path = ck_holder->dirname;
                event.path.append(first, first + fni->FileNameLength / sizeof(WCHAR));
                impl->pushback_event(std::move(event));
                offset += fni->NextEntryOffset;
            } while (fni->NextEntryOffset);
        }

        ZeroMemory(&ck_holder->overlapped, sizeof(ck_holder->overlapped));
        helper::throw_system_error_if(!ReadDirectoryChangesW(ck_holder->handle, ck_holder->buffer,
            sizeof(ck_holder->buffer), RECUSRIVE_DIRECTORY_MONITOR, 0x1FF, &bytes_transferred, &ck_holder->overlapped, NULL),
            "boost::asio::basic_dir_monitor_service::work_thread: ReadDirectoryChangesW failed");
        ck_holder.release();
    }

    bool running()
    {
        // Access to run_ is sychronized with stop_work_thread().
        boost::mutex::scoped_lock lock(work_thread_mutex_);
        return run_;
    }

    void stop_work_thread()
    {
        // Access to run_ is sychronized with running().
        boost::mutex::scoped_lock lock(work_thread_mutex_);
        run_ = false;

        // Wake a blocked worker, which will drain any outstanding cancellation packets.
        if (iocp_ != NULL && iocp_ != INVALID_HANDLE_VALUE)
        {
            PostQueuedCompletionStatus(iocp_, 0, 0, NULL);
        }
    }

    std::atomic<unsigned> pending_{0};
    HANDLE iocp_;
    boost::mutex work_thread_mutex_;
    bool run_;
    std::atomic<bool> shutdown_done_;
    boost::thread work_thread_;
};

template <typename DirMonitorImplementation>
boost::asio::io_context::id basic_dir_monitor_service<DirMonitorImplementation>::id;

}
}

