//
// Copyright (c) 2008, 2009 Boris Schaeling <boris@highscore.de>
//
// Distributed under the Boost Software License, Version 1.0. (See accompanying
// file LICENSE_1_0.txt or copy at http://www.boost.org/LICENSE_1_0.txt)
//
#pragma once

#include <boost/asio.hpp>
#include <boost/bind.hpp>
#include <boost/bimap.hpp>
#include <boost/bimap/multiset_of.hpp>
#include <boost/filesystem.hpp>
#include <boost/system/error_code.hpp>
#include <boost/system/system_error.hpp>

#include <array>
#include <cstdio>
#include <chrono>
#include "record_reader.hpp"
#include <condition_variable>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <thread>
#include <vector>

#include "linux_watch.hpp"
#include <errno.h>

namespace boost {
namespace asio {

class dir_monitor_impl
{
public:
    dir_monitor_impl()
        : fd_(init_fd()),
        run_(true),
        inotify_work_(new boost::asio::executor_work_guard<boost::asio::io_context::executor_type>(inotify_io_service_.get_executor())),
        stream_descriptor_(new boost::asio::posix::stream_descriptor(inotify_io_service_, fd_)),
        retry_timer_(inotify_io_service_),
        recovery_timer_(inotify_io_service_),
        inotify_work_thread_([this] {
            while (!inotify_io_service_.stopped())
            {
                try { inotify_io_service_.run(); }
                catch (const std::exception& ex) { report(ex.what()); }
            }
        })
    {
    }

    void add_directory(const std::string &dirname)
    {
        const auto path = normalize(dirname);
        std::lock_guard<std::mutex> lock(watch_descriptors_mutex_);
        // The subscription is to a path, while a kernel watch follows an
        // inode. Keep the request even if the directory is temporarily absent.
        const int error = watch_tree(path, true);
        if (error && (error != ENOENT || path.empty()))
            throw boost::system::system_error(boost::system::error_code(error, boost::system::system_category()),
                "boost::asio::dir_monitor_impl::add_directory: inotify_add_watch failed");
        roots_.insert(path);
        if (error) schedule_recovery();
    }

    void remove_directory(const std::string &dirname)
    {
        const auto path = normalize(dirname);
        std::lock_guard<std::mutex> lock(watch_descriptors_mutex_);
        if (roots_.erase(path))
            forget_tree(path, true);
    }

    void destroy()
    {
        inotify_work_.reset();
        inotify_io_service_.stop();
        inotify_work_thread_.join();
        stream_descriptor_.reset();

        std::unique_lock<std::mutex> lock(events_mutex_);
        run_ = false;
        waiters_.clear();
        events_cond_.notify_all();
    }

    dir_monitor_event popfront_event(boost::system::error_code &ec)
    {
        std::unique_lock<std::mutex> lock(events_mutex_);
        events_cond_.wait(lock, [&]() { return !(run_ && events_.empty()); });
        
        dir_monitor_event ev;
        ec = boost::system::error_code();
        if (!run_)
            ec = boost::asio::error::operation_aborted;
        else if (!events_.empty())
        {
            ev = events_.front();
            events_.pop_front();
        }
            
        return ev;
    }

    using waiter = std::function<void(dir_monitor_event)>;

    void async_popfront_event(waiter deliver)
    {
        std::unique_lock<std::mutex> lock(events_mutex_);
        if (!run_) return;
        if (events_.empty())
        {
            waiters_.push_back(std::move(deliver));
            return;
        }
        auto ev = std::move(events_.front());
        events_.pop_front();
        lock.unlock();
        deliver(std::move(ev));
    }

    void pushback_event(dir_monitor_event ev)
    {
        std::unique_lock<std::mutex> lock(events_mutex_);
        if (!run_) return;
        if (waiters_.empty())
        {
            events_.push_back(std::move(ev));
            events_cond_.notify_one();
            return;
        }
        auto deliver = std::move(waiters_.front());
        waiters_.pop_front();
        lock.unlock();
        deliver(std::move(ev));
    }

private:
    int init_fd()
    {
        int fd = ParaEngine::OpenDirectoryMonitor();
        if (fd == -1)
        {
            boost::system::system_error e(boost::system::error_code(errno, boost::system::system_category()), "boost::asio::dir_monitor_impl::init_fd: init_inotify failed");
            boost::throw_exception(e);
        }
        return fd;
    }

public:
    void begin_read()
    {
        stream_descriptor_->async_read_some(boost::asio::buffer(read_buffer_),
            boost::bind(&dir_monitor_impl::end_read, this,
            boost::asio::placeholders::error, boost::asio::placeholders::bytes_transferred));
    }

private:
    static void report(const char* reason)
    {
        std::fprintf(stderr, "inotify: %s\n", reason);
    }

    void end_read(const boost::system::error_code &ec, std::size_t bytes_transferred)
    {
        if (ec == boost::asio::error::operation_aborted || inotify_io_service_.stopped())
            return;
        if (ec)
        {
            report(ec.message().c_str());
            retry_timer_.expires_after(std::chrono::milliseconds(250));
            retry_timer_.async_wait([this](const boost::system::error_code& error) {
                if (!error && !inotify_io_service_.stopped())
                    begin_read();
            });
            return;
        }
        pending_read_buffer_.append(read_buffer_.data(), bytes_transferred);
        ParaEngine::ReadDirectoryRecords<inotify_event>(pending_read_buffer_,
            [this](const inotify_event& event, const char* name) {
                process_event(event, name);
            }, report);
        begin_read();
    }

    static std::string normalize(std::string path)
    {
        while (path.size() > 1 && path.back() == '/') path.pop_back();
        return path;
    }

    // The following helpers run under watch_descriptors_mutex_. Release
    // watches by their registered paths, never by walking a vanished tree.
    bool covered(const std::string& path) const
    {
        for (const auto& root : roots_)
            if (path == root || (path.size() > root.size() && path.compare(0, root.size(), root) == 0 &&
                (root == "/" || path[root.size()] == '/')))
                return true;
        return false;
    }

    void forget_path(const std::string& path)
    {
        auto it = watch_descriptors_.right.find(path);
        if (it == watch_descriptors_.right.end()) return;
        const int wd = it->second;
        watch_descriptors_.right.erase(it);
        if (!watch_descriptors_.left.count(wd))
            ::inotify_rm_watch(fd_, wd);
    }

    void forget_tree(const std::string& path, bool preserve_roots = false)
    {
        if (!preserve_roots || !covered(path))
            forget_path(path);
        const auto prefix = path == "/" ? path : path + "/";
        auto& paths = watch_descriptors_.right;
        auto it = paths.lower_bound(prefix);
        while (it != paths.end() && it->first.compare(0, prefix.size(), prefix) == 0)
        {
            const auto child = it->first;
            ++it;
            if (!preserve_roots || !covered(child))
                forget_path(child);
        }
    }

    int watch_tree(const std::string& path, bool explicit_root)
    {
        const int wd = ParaEngine::WatchDirectory(fd_, path.c_str(), explicit_root);
        if (wd < 0) return errno;
        auto existing = watch_descriptors_.right.find(path);
        if (existing != watch_descriptors_.right.end())
        {
            if (existing->second == wd) return 0;
            forget_tree(path);
        }
        watch_descriptors_.insert(watch_descriptors_t::value_type(wd, path));

        // A child may disappear between readdir, stat and add_watch. Skip
        // just that child, and do not follow symlinks found by recursion.
        boost::system::error_code ec;
        boost::filesystem::directory_iterator it(path, ec), end;
        while (!ec && it != end)
        {
            boost::system::error_code child_ec;
            if (boost::filesystem::is_directory(it->symlink_status(child_ec)))
                watch_tree(it->path().string(), false);
            it.increment(ec);
        }
        // A missing root can also be restored by a parent's recursive scan
        // or IN_CREATE. Report the gap to each explicit subscriber, including
        // nested roots. A first-time request is inserted only after this scan.
        if (roots_.count(path))
            pushback_event(dir_monitor_event(path + "/", dir_monitor_event::recursive_rescan));
        return 0;
    }

    void schedule_recovery()
    {
        if (recovery_scheduled_) return;
        for (const auto& path : roots_)
        {
            if (watch_descriptors_.right.count(path)) continue;
            recovery_scheduled_ = true;
            // Only arm the timer while an explicitly requested root is missing.
            // Use the monitor's thread even when AddDirectory initiated this.
            boost::asio::post(inotify_io_service_, [this] {
                recovery_timer_.expires_after(std::chrono::milliseconds(250));
                recovery_timer_.async_wait([this](const boost::system::error_code& ec) {
                    if (ec || inotify_io_service_.stopped()) return;
                    std::lock_guard<std::mutex> lock(watch_descriptors_mutex_);
                    recovery_scheduled_ = false;
                    for (const auto& root : roots_)
                        if (!watch_descriptors_.right.count(root))
                            watch_tree(root, true);
                    schedule_recovery();
                });
            });
            break;
        }
    }

    void process_event(const inotify_event& event, const char* name)
    {
        std::lock_guard<std::mutex> lock(watch_descriptors_mutex_);
        if (event.mask & IN_Q_OVERFLOW)
        {
            // Even IN_IGNORED may have been lost. Reconcile every requested
            // root and notify consumers about the gap in the event stream.
            while (!watch_descriptors_.right.empty())
                forget_path(watch_descriptors_.right.begin()->first);
            schedule_recovery();
            return;
        }
        auto range = watch_descriptors_.left.equal_range(event.wd);
        // Handling a move or deletion can invalidate the descriptor itself.
        std::vector<std::string> parents;
        for (auto it = range.first; it != range.second; ++it)
            parents.push_back(it->second);
        if (parents.empty()) return;
        if (event.mask & (IN_IGNORED | IN_DELETE_SELF | IN_MOVE_SELF | IN_UNMOUNT))
        {
            for (const auto& path : parents)
                forget_tree(path);
            schedule_recovery();
            return;
        }
        if (!*name) return;
        dir_monitor_event::event_type type;
        switch (event.mask & ~IN_ISDIR)
        {
        case IN_CREATE: type = dir_monitor_event::added; break;
        case IN_DELETE: type = dir_monitor_event::removed; break;
        case IN_MODIFY: type = dir_monitor_event::modified; break;
        case IN_MOVED_FROM: type = dir_monitor_event::renamed_old_name; break;
        case IN_MOVED_TO: type = dir_monitor_event::renamed_new_name; break;
        default: return;
        }
        for (const auto& parent : parents)
        {
            const auto path = boost::filesystem::path(parent) / name;
            if (event.mask & IN_ISDIR)
            {
                if (event.mask & (IN_DELETE | IN_MOVED_FROM))
                {
                    forget_tree(path.string());
                    schedule_recovery();
                }
                if (event.mask & (IN_CREATE | IN_MOVED_TO))
                    watch_tree(path.string(), false);
            }
            pushback_event(dir_monitor_event(path, type));
        }
    }

    int fd_;
    bool run_;
    boost::asio::io_context inotify_io_service_;
    std::unique_ptr<boost::asio::executor_work_guard<boost::asio::io_context::executor_type>> inotify_work_;
    std::unique_ptr<boost::asio::posix::stream_descriptor> stream_descriptor_;
    boost::asio::steady_timer retry_timer_;
    boost::asio::steady_timer recovery_timer_;
    std::thread inotify_work_thread_;
    std::array<char, 4096> read_buffer_;
    std::string pending_read_buffer_;
    std::mutex watch_descriptors_mutex_;
    // Relative, absolute and explicitly symlinked roots can share one inode.
    typedef boost::bimap<boost::bimaps::multiset_of<int>, std::string> watch_descriptors_t;
    watch_descriptors_t watch_descriptors_;
    std::set<std::string> roots_;
    bool recovery_scheduled_ = false;
    std::mutex events_mutex_;
    std::condition_variable events_cond_;
    std::deque<dir_monitor_event> events_;
    std::deque<waiter> waiters_;
};

}
}
