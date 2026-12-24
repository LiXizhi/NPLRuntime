#pragma once
#include "LinuxDesktop.h"
#include <cerrno>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>

namespace ParaEngine
{
	// No SDL dependencies. The desktop host and LinuxDesktopTest use the same
	// nonblocking AF_UNIX listener, including uid checks and per-frame limits.
	class LinuxInstanceSocket
	{
	public:
		LinuxInstanceSocket() = default;
		LinuxInstanceSocket(const LinuxInstanceSocket&) = delete;
		LinuxInstanceSocket& operator=(const LinuxInstanceSocket&) = delete;
		~LinuxInstanceSocket() { Close(); }

		enum class Result { Primary, Forwarded, Failed };

		// Serialize the bind/listen interval. Until listen() a new socket can
		// return ECONNREFUSED just like a stale socket. An abstract address
		// is released by the kernel even on SIGKILL, without a lock file.
		Result Start(const std::string& path, const std::string& command)
		{
			if (m_listener >= 0) return path == m_path ? Result::Primary : Result::Failed;
			sockaddr_un address = {};
			if (!Address(path, address) || command.size() > LinuxCommandReader::MaxBytes ||
				command.find('\0') != std::string::npos)
				return Result::Failed;
			sockaddr_un guard = {};
			guard.sun_family = AF_UNIX;
			std::memcpy(guard.sun_path + 1, path.data(), path.size());
			const int lock = ::socket(AF_UNIX, SOCK_DGRAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
			if (lock < 0) return Result::Failed;
			Result result = Result::Failed;
			for (int i = 0; i < 50; ++i)
			{
				if (::bind(lock, reinterpret_cast<sockaddr*>(&guard), sizeof(guard)) == 0)
				{
					result = BindOrForward(path, address, command);
					break;
				}
				if (errno != EADDRINUSE) break;
				::usleep(2000); // startup only, never called from Poll
			}
			::close(lock);
			return result;
		}

		bool Listen(const std::string& path)
		{
			return Start(path, {}) == Result::Primary;
		}

		static bool Send(int fd, const std::string& command)
		{
			// A fresh Linux AF_UNIX stream can send at most SO_SNDBUF/2 - 64
			// bytes in one chunk. Fail before sending a prefix on small queues:
			// legacy peers interpret the subsequent EOF as a complete command.
			int capacity = 0;
			socklen_t len = sizeof(capacity);
			if (::getsockopt(fd, SOL_SOCKET, SO_SNDBUF, &capacity, &len) != 0 ||
				command.size() + 64 > static_cast<size_t>(capacity / 2))
				return false;
			return ::send(fd, command.data(), command.size(), MSG_NOSIGNAL | MSG_DONTWAIT) ==
				static_cast<ssize_t>(command.size());
		}

	private:
		Result BindOrForward(const std::string& path, sockaddr_un& address, const std::string& command)
		{
			auto* addr = reinterpret_cast<sockaddr*>(&address);
			int fd = Open();
			if (fd < 0) return Result::Failed;
			if (::bind(fd, addr, sizeof(address)) != 0)
			{
				// A full backlog can return EAGAIN. Reclaim only a refused socket
				// that still has the same owner and inode after the probe.
				struct stat before = {};
				if (errno != EADDRINUSE || !Owned(path, before))
				{
					::close(fd);
					return Result::Failed;
				}
				if (::connect(fd, addr, sizeof(address)) == 0)
				{
					const bool sent = !command.empty() && SameUser(fd) && Send(fd, command);
					::close(fd);
					return sent ? Result::Forwarded : Result::Failed;
				}
				const bool stale = errno == ECONNREFUSED && RemoveIfUnchanged(path, before);
				::close(fd);
				if (!stale) return Result::Failed;
				fd = Open();
				if (fd < 0) return Result::Failed;
				if (::bind(fd, addr, sizeof(address)) != 0)
				{
					::close(fd);
					return Result::Failed;
				}
			}
			if (!Owned(path, m_identity))
			{
				::close(fd);
				return Result::Failed;
			}
			m_listener = fd;
			m_path = path;
			if (::listen(fd, static_cast<int>(m_clients.size())) == 0) return Result::Primary;
			Close();
			return Result::Failed;
		}

	public:
		template<class Deliver>
		void Poll(std::int64_t nowMs, Deliver deliver)
		{
			if (m_listener < 0) return;
			bool accepting = true;
			for (auto& client : m_clients)
			{
				if (client.fd < 0)
				{
					if (!accepting) continue;
					const int fd = ::accept4(m_listener, nullptr, nullptr, SOCK_NONBLOCK | SOCK_CLOEXEC);
					if (fd < 0)
					{
						accepting = false;
						continue;
					}
					if (!SameUser(fd))
					{
						::close(fd);
						continue;
					}
					client.fd = fd;
					client.acceptedMs = nowMs;
				}
				const auto status = client.Poll(nowMs, [&client](char* buffer, size_t size) -> ssize_t {
					const auto count = ::recv(client.fd, buffer, size, MSG_DONTWAIT);
					if (count < 0 && errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR)
						return -2;
					return count;
				});
				if (status == LinuxCommandReader::Status::Pending) continue;
				::close(client.fd);
				client.fd = -1;
				std::string command;
				command.swap(client.command);
				if (status == LinuxCommandReader::Status::Complete)
				{
					deliver(command);
					if (m_listener < 0) return;
				}
			}
		}

		void Close()
		{
			for (auto& client : m_clients)
			{
				if (client.fd >= 0) ::close(client.fd);
				client = {};
			}
			if (m_listener < 0) return;
			// If the original name was removed and rebound by a new primary,
			// closing this instance must not unlink the replacement.
			RemoveIfUnchanged(m_path, m_identity);
			::close(m_listener);
			m_listener = -1;
			m_path.clear();
		}

	private:
		static int Open() { return ::socket(AF_UNIX, SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0); }

		static bool Address(const std::string& path, sockaddr_un& address)
		{
			if (path.empty() || path.size() >= sizeof(address.sun_path) || path.find('\0') != std::string::npos)
				return false;
			address.sun_family = AF_UNIX;
			std::memcpy(address.sun_path, path.c_str(), path.size() + 1);
			return true;
		}

		static bool SameUser(int fd)
		{
			struct ucred peer = {};
			socklen_t size = sizeof(peer);
			return ::getsockopt(fd, SOL_SOCKET, SO_PEERCRED, &peer, &size) == 0 &&
				size == sizeof(peer) && peer.uid == ::geteuid();
		}

		static bool Owned(const std::string& path, struct stat& info)
		{
			return ::lstat(path.c_str(), &info) == 0 && S_ISSOCK(info.st_mode) && info.st_uid == ::geteuid();
		}

		static bool RemoveIfUnchanged(const std::string& path, const struct stat& before)
		{
			struct stat after = {};
			return Owned(path, after) && before.st_dev == after.st_dev && before.st_ino == after.st_ino &&
				::unlink(path.c_str()) == 0;
		}

		int m_listener = -1;
		std::string m_path;
		struct stat m_identity = {};
		std::array<LinuxCommandReader, 4> m_clients;
	};
}
