//
// Copyright (c) 2008, 2009 Boris Schaeling <boris@highscore.de>
//
// Distributed under the Boost Software License, Version 1.0. (See accompanying
// file LICENSE_1_0.txt or copy at http://www.boost.org/LICENSE_1_0.txt)
//
#pragma once

#include "dir_monitor_impl.hpp"
#include <boost/asio.hpp>
#include <boost/bind.hpp>
#include <boost/filesystem.hpp>
#include <boost/system/error_code.hpp>

#include <memory>
#include <string>
#include <utility>

namespace boost {
namespace asio {

template <typename DirMonitorImplementation = dir_monitor_impl>
class basic_dir_monitor_service
    : public boost::asio::io_context::service
{
public:
    static boost::asio::io_context::id id;

    explicit basic_dir_monitor_service(boost::asio::io_context &io_service)
        : boost::asio::io_context::service(io_service)
    {
    }

    typedef std::shared_ptr<DirMonitorImplementation> implementation_type;

    void construct(implementation_type &impl)
    {
        impl.reset(new DirMonitorImplementation());
        impl->begin_read();
    }

    void destroy(implementation_type &impl)
    {
        impl->destroy();

        impl.reset();
    }

    void add_directory(implementation_type &impl, const std::string &dirname)
    {
        impl->add_directory(dirname);
    }

    void remove_directory(implementation_type &impl, const std::string &dirname)
    {
        impl->remove_directory(dirname);
    }

    dir_monitor_event monitor(implementation_type &impl, boost::system::error_code &ec)
    {
        return impl->popfront_event(ec);
    }

    template <typename Handler>
    void async_monitor(implementation_type &impl, Handler handler)
    {
        // Each monitor owns its waiters. Never block a shared worker on an
        // idle directory or on the completion of another monitor's handler.
        auto& io = this->get_io_context();
        std::weak_ptr<DirMonitorImplementation> target = impl;
        impl->async_popfront_event(
            [&io, target, work = boost::asio::make_work_guard(io), handler = std::move(handler)]
            (dir_monitor_event ev) mutable {
                boost::asio::post(io, [target, handler = std::move(handler), ev = std::move(ev)]() mutable {
                    if (target.lock())
                        handler(boost::system::error_code(), ev);
                });
            });
    }

private:
    void shutdown() override {}
};

template <typename DirMonitorImplementation>
boost::asio::io_context::id basic_dir_monitor_service<DirMonitorImplementation>::id;

}
}
