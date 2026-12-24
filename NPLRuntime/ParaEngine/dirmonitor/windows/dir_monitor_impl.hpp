//
// Copyright (c) 2008, 2009 Boris Schaeling <boris@highscore.de>
//
// Distributed under the Boost Software License, Version 1.0. (See accompanying
// file LICENSE_1_0.txt or copy at http://www.boost.org/LICENSE_1_0.txt)
//
#pragma once

#include <boost/core/noncopyable.hpp>
#include <functional>
#include <memory>
#include <unordered_map>
#include <boost/thread.hpp>
#include <string>
#include <deque>
#include <windows.h>

namespace boost {
namespace asio {

class dir_monitor_impl
{
public:
    class windows_handle
        : public boost::noncopyable
    {
    public:
        windows_handle(HANDLE handle)
            : handle_(handle)
        {
        }

        ~windows_handle()
        {
            CloseHandle(handle_);
        }

    private:
        HANDLE handle_;
    };

    dir_monitor_impl()
        : run_(true)
    {
    }

    void add_directory(const std::string& dirname, const std::shared_ptr<windows_handle>& handle)
    {
        dirs_.emplace(dirname, handle);
    }

    void remove_directory(const std::string &dirname)
    {
        dirs_.erase(dirname);
    }

    void destroy()
    {
        boost::unique_lock<boost::mutex> lock(events_mutex_);
        run_ = false;
        pending_.clear();
        dirs_.clear();
        events_cond_.notify_all();
    }

    dir_monitor_event popfront_event(boost::system::error_code &ec)
    {
        boost::unique_lock<boost::mutex> lock(events_mutex_);
        events_cond_.wait(lock, [&] { return !(run_ && events_.empty()); });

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

    // Waiters belong to this monitor only. Posting a completion never
    // waits for an event or for the user's handler to run.
    using waiter = std::function<void(dir_monitor_event)>;

    void async_popfront_event(waiter deliver)
    {
        boost::unique_lock<boost::mutex> lock(events_mutex_);
        if (!run_) return;
        if (events_.empty())
        {
            pending_.push_back(std::move(deliver));
            return;
        }
        auto ev = std::move(events_.front());
        events_.pop_front();
        lock.unlock();
        deliver(std::move(ev));
    }

    bool try_popfront_event(dir_monitor_event& ev)
    {
        boost::unique_lock<boost::mutex> lock(events_mutex_);
        if (!run_ || events_.empty()) return false;
        ev = std::move(events_.front());
        events_.pop_front();
        return true;
    }

    void pushback_event(dir_monitor_event ev)
    {
        boost::unique_lock<boost::mutex> lock(events_mutex_);
        if (!run_) return;
        if (pending_.empty())
        {
            events_.push_back(std::move(ev));
            events_cond_.notify_one();
            return;
        }
        auto deliver = std::move(pending_.front());
        pending_.pop_front();
        lock.unlock();
        deliver(std::move(ev));
    }

private:
    std::unordered_map<std::string, std::shared_ptr<windows_handle>> dirs_;
    std::deque<waiter> pending_;
    boost::mutex events_mutex_;
    boost::condition_variable events_cond_;
    bool run_;
    std::deque<dir_monitor_event> events_;
};

}
}

