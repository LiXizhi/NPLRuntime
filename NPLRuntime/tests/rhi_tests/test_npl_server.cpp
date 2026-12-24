#include "ParaEngine.h"
#include "Core/ParaEngineAppBase.h"
#include "NPL/NPLNetServer.h"
#include <chrono>
#include <thread>
#include <future>
#include <cstdio>

namespace NPL
{
	struct NetServerTest
	{
		template<class Predicate> static bool WaitFor(Predicate ready)
		{
			const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(3);
			while (!ready())
			{
				if (std::chrono::steady_clock::now() >= deadline) return false;
				std::this_thread::sleep_for(std::chrono::milliseconds(2));
			}
			return true;
		}

		static bool TestBindRetry()
		{
			using tcp = boost::asio::ip::tcp;
			boost::asio::io_context io;
			const auto loopback = boost::asio::ip::address_v4::loopback();
			tcp::acceptor occupied(io);
			occupied.open(tcp::v4());
#ifdef _WIN32
			const int exclusive = 1;
			if (::setsockopt(occupied.native_handle(), SOL_SOCKET, SO_EXCLUSIVEADDRUSE,
				reinterpret_cast<const char*>(&exclusive), sizeof(exclusive)) != 0) return false;
#endif
			occupied.bind(tcp::endpoint(loopback, 0));
			occupied.listen();
			const auto endpoint = occupied.local_endpoint();
			const auto port = std::to_string(endpoint.port());
			CNPLNetServer server;
			server.start("127.0.0.1", port.c_str());
			if (!WaitFor([&] { return !server.m_resolving; }) ||
				server.IsServerStarted() || server.m_acceptor.is_open() ||
				server.GetDispatcher().GetNPLRuntimeAddress("local")) return false;
			occupied.close();
			server.start("127.0.0.1", port.c_str());
			server.start("127.0.0.1", port.c_str());
			if (!WaitFor([&] { return server.IsServerStarted(); })) return false;
			tcp::socket peer(io);
			peer.connect(endpoint);
			if (!WaitFor([&] { return server.GetConnectionManager().get_connection_count() == 1; })) return false;
			server.stop();
			return !server.IsServerStarted();
		}

		static bool Run()
		{
			using tcp = boost::asio::ip::tcp;
			if (!TestBindRetry()) return false;
			boost::asio::io_context io;
			CNPLNetServer server;
			for (int iteration = 0; iteration < 3; ++iteration)
			{
				server.start("0.0.0.0", "0");
				// Upgrade client-only mode to a real ephemeral loopback listener.
				server.start("127.0.0.1", "00");
				if (!WaitFor([&] { return server.IsServerStarted(); })) return false;
				std::promise<tcp::endpoint> bound;
				auto ready = bound.get_future();
				boost::asio::post(server.m_io_service_dispatcher, [&] {
					const auto endpoint = server.m_acceptor.local_endpoint();
					// Detach the pending accept and simulate a recoverable accept failure.
					server.m_acceptor.cancel();
					server.handle_accept(boost::asio::error::connection_aborted);
					if (iteration == 1) server.stop(); // self-stop while retry is pending
					bound.set_value(endpoint);
				});
				const auto endpoint = ready.get();
				if (!endpoint.address().is_loopback()) return false;
				for (const auto* nid : {"local", "localhost", "127.0.0.1"})
				{
					auto address = server.GetDispatcher().GetNPLRuntimeAddress(nid);
					if (!address || address->GetHost() != "127.0.0.1" ||
						address->GetPort() != std::to_string(endpoint.port())) return false;
				}
				tcp::socket peer(io);
				if (iteration != 1)
				{
					// An ordinary FIN or reset belongs to one peer only. The
					// listener must continue accepting without a server restart.
					for (bool reset : {false, true})
					{
						tcp::socket transient(io);
						transient.connect(endpoint);
						if (!WaitFor([&] { return server.GetConnectionManager().get_connection_count() == 1; })) return false;
						if (reset) transient.set_option(boost::asio::socket_base::linger(true, 0));
						transient.close();
						if (!WaitFor([&] { return server.GetConnectionManager().get_connection_count() == 0; })) return false;
					}
					peer.connect(endpoint);
					if (!WaitFor([&] { return server.GetConnectionManager().get_connection_count() == 1; })) return false;
					NPLRuntimeAddress_ptr address(new NPLRuntimeAddress("localhost", std::to_string(endpoint.port()), "fixture"));
					if (!server.GetDispatcher().AddNPLRuntimeAddress(address) ||
						!server.GetDispatcher().CreateGetNPLConnectionByNID("fixture")) return false;
				}
				// Active peer, pending resolution/accept or retry cannot keep the thread alive.
				server.stop();
				server.stop();
				if (server.IsServerStarted() || server.m_acceptor.is_open() || server.m_new_connection ||
					server.GetConnectionManager().get_connection_count() != 0 || server.CreateConnection({}) ||
					server.GetDispatcher().CreateGetNPLConnectionByNID("fixture")) return false;
			}
			return true;
		}
	};
}

int main()
{
	ParaEngine::CParaEngineAppBase application;
	if (!NPL::NetServerTest::Run()) return 1;
	std::puts("PASS bind retry, loopback promotion, FIN/RST reconnect, accept backoff, active stop, self-stop and restart");
}
