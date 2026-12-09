//
// FSEvents-based implementation for OSX
//
// Apple documentation about FSEvents interface:
// https://developer.apple.com/library/mac/documentation/Darwin/Reference/FSEvents_Ref/
//     Reference/reference.html#//apple_ref/doc/c_ref/kFSEventStreamCreateFlagFileEvents
//
// Copyright (c) 2014 Stanislav Karchebnyy <berkus@atta-metta.net>
//
// Distributed under the Boost Software License, Version 1.0. (See accompanying
// file LICENSE_1_0.txt or copy at http://www.boost.org/LICENSE_1_0.txt)
//
#pragma once

#include <boost/filesystem.hpp>
#include <boost/unordered_set.hpp>
#include <boost/system/error_code.hpp>
#include <boost/system/system_error.hpp>
#include <string>
#include <deque>
#include <boost/thread.hpp>
#include <CoreServices/CoreServices.h>
#include <dispatch/dispatch.h>

namespace boost {
namespace asio {

class dir_monitor_impl
{
public:
    dir_monitor_impl()
        : run_(true)
        , queue_(dispatch_queue_create("org.paracraft.directory-monitor", DISPATCH_QUEUE_SERIAL))
        , fsevents_(nullptr)
    {}

    ~dir_monitor_impl()
    {
        destroy();
        stop_fsevents();
        // Finish callbacks that still reference this monitor before releasing it.
        dispatch_sync_f(queue_, nullptr, [](void*) {});
        dispatch_release(queue_);
    }

    void add_directory(boost::filesystem::path dirname)
    {
        boost::unique_lock<boost::mutex> lock(dirs_mutex_);
        dirs_.insert(dirname.native());//@todo Store path in dictionary
        stop_fsevents();
        start_fsevents();
    }

    void remove_directory(boost::filesystem::path dirname)
    {
        boost::unique_lock<boost::mutex> lock(dirs_mutex_);
        dirs_.erase(dirname.native());
        stop_fsevents();
        start_fsevents();
    }

    void destroy()
    {
        boost::unique_lock<boost::mutex> lock(events_mutex_);
        run_ = false;
        events_cond_.notify_all();
    }

    dir_monitor_event popfront_event(boost::system::error_code &ec)
    {
        boost::unique_lock<boost::mutex> lock(events_mutex_);
        while (run_ && events_.empty()) {
            events_cond_.wait(lock);
        }
        dir_monitor_event ev;
        if (!events_.empty())
        {
            ec = boost::system::error_code();
            ev = events_.front();
            events_.pop_front();
        }
        else {
            ec = boost::asio::error::operation_aborted;
        }
        return ev;
    }

    void pushback_event(dir_monitor_event ev)
    {
        boost::unique_lock<boost::mutex> lock(events_mutex_);
        if (run_)
        {
            events_.push_back(ev);
            events_cond_.notify_all();
        }
    }

private:
    CFArrayRef make_array(const boost::unordered_set<std::string>& in)
    {
        CFMutableArrayRef arr = CFArrayCreateMutable(kCFAllocatorDefault, in.size(), &kCFTypeArrayCallBacks);
        for (const auto& str : in) {
            CFStringRef cfstr = CFStringCreateWithCString(kCFAllocatorDefault, str.c_str(), kCFStringEncodingUTF8);
            if (cfstr) {
                CFArrayAppendValue(arr, cfstr);
                CFRelease(cfstr);
            }
        }
        return arr;
    }

    void start_fsevents()
    {
        if (dirs_.size() == 0) {
            fsevents_ = nullptr;
            return;
        }

        FSEventStreamContext context = {0, this, NULL, NULL, NULL};
        CFArrayRef paths = make_array(dirs_);
        fsevents_ =
            FSEventStreamCreate(
                kCFAllocatorDefault,
                &boost::asio::dir_monitor_impl::fsevents_callback,
                &context,
                paths,
                kFSEventStreamEventIdSinceNow, /* only new modifications */
                (CFTimeInterval)5.0, /* 5 seconds latency interval */
                kFSEventStreamCreateFlagFileEvents);
        CFRelease(paths);

        if (!fsevents_)
        {
            boost::system::system_error e(boost::system::error_code(errno, boost::system::system_category()), "boost::asio::dir_monitor_impl::init_kqueue: kqueue failed");
            boost::throw_exception(e);
        }

        FSEventStreamSetDispatchQueue(fsevents_, queue_);
        FSEventStreamStart(fsevents_);
        FSEventStreamFlushAsync(fsevents_);
    }

    void stop_fsevents()
    {
        if (fsevents_)
        {
            FSEventStreamStop(fsevents_);
            FSEventStreamInvalidate(fsevents_);
            FSEventStreamRelease(fsevents_);
            fsevents_ = nullptr;
        }
    }

    static void fsevents_callback(
            ConstFSEventStreamRef streamRef,
            void *clientCallBackInfo,
            size_t numEvents,
            void *eventPaths,
            const FSEventStreamEventFlags eventFlags[],
            const FSEventStreamEventId eventIds[])
    {
        size_t i;
        char **paths = (char**)eventPaths;
        dir_monitor_impl* impl = (dir_monitor_impl*)clientCallBackInfo;

        for (i = 0; i < numEvents; ++i)
        {
            boost::filesystem::path dir(paths[i]);
            if (eventFlags[i] & kFSEventStreamEventFlagMustScanSubDirs) {
                impl->pushback_event(dir_monitor_event(dir, dir_monitor_event::recursive_rescan));
            }
            if (eventFlags[i] & kFSEventStreamEventFlagItemCreated) {
                impl->pushback_event(dir_monitor_event(dir, dir_monitor_event::added));
            }
            if (eventFlags[i] & kFSEventStreamEventFlagItemRemoved) {
                impl->pushback_event(dir_monitor_event(dir, dir_monitor_event::removed));
            }
            if (eventFlags[i] & kFSEventStreamEventFlagItemModified) {
                impl->pushback_event(dir_monitor_event(dir, dir_monitor_event::modified));
            }
            if (eventFlags[i] & kFSEventStreamEventFlagItemRenamed)
            {
                if (!boost::filesystem::exists(dir))
                {
                    impl->pushback_event(dir_monitor_event(dir, dir_monitor_event::renamed_old_name));
                }
                else
                {
                    impl->pushback_event(dir_monitor_event(dir, dir_monitor_event::renamed_new_name));
                }
            }
       }
    }

    bool run_;
    dispatch_queue_t queue_;
    FSEventStreamRef fsevents_;

    boost::mutex dirs_mutex_;
    boost::unordered_set<std::string> dirs_;

    boost::mutex events_mutex_;
    boost::condition_variable events_cond_;
    std::deque<dir_monitor_event> events_;
};

} // asio namespace
} // boost namespace

