//-----------------------------------------------------------------------------
// Class:	NPLNetServer
// Authors:	LiXizhi
// Emails:	LiXizhi@yeah.net
// Company: ParaEngine
// Date:	2009.5.22
// Desc:  
//-----------------------------------------------------------------------------
#include "ParaEngine.h"

#ifndef __EMSCRIPTEN__
#include <boost/bind.hpp>
#include "NPLNetServer.h"

/// @def default NPL server IP or domain name
#define NPL_DEFAULT_SERVER		"127.0.0.1"

/// @def default NPL server port
#define NPL_DEFAULT_PORT		"60001"

/// @def default NPL server version
#define NPL_SERVER_VERSION		"0.1"

/** max pending connections for acceptors. default setting under linux is 128. we will usually make it larger for slow end-user connections. */
#define		DEFAULT_MAX_PENDING_CONNECTIONS		1000

/** how many milliseconds to assume connection time out, default to 2 mins. */
#define		DEFAULT_IDLE_TIMEOUT_MS		120000

/** @def the number of milliseconds that checks all connections in the system about timeout. */
#define IDLE_TIMEOUT_TIMER_INTERVAL 2000

NPL::CNPLNetServer::CNPLNetServer()
	: m_io_service_dispatcher(),
	m_acceptor(m_io_service_dispatcher),
	m_resolver(m_io_service_dispatcher),
	m_idle_timer(m_io_service_dispatcher),
	m_acceptRetry(m_io_service_dispatcher),
	m_connection_manager(),
	m_msg_dispatcher(this), // TODO: this gives a warning. find a better way to pass this pointer.
	m_strServer(NPL_DEFAULT_SERVER),
	m_strPort(NPL_DEFAULT_PORT),
	m_nMaxPendingConnections(DEFAULT_MAX_PENDING_CONNECTIONS), m_bIsServerStarted(false),
	m_bTCPKeepAlive(false), m_bKeepAlive(false), m_bEnableIdleTimeout(true), m_nIdleTimeoutMS(DEFAULT_IDLE_TIMEOUT_MS), m_bNoDelay(false)
{
}

NPL::CNPLNetServer::~CNPLNetServer()
{
	stop();
}

void NPL::CNPLNetServer::SetTCPKeepAlive(bool bEnable)
{
	m_bTCPKeepAlive = bEnable;
	if (m_acceptor.is_open())
	{
		// Implements the SOL_SOCKET/SO_KEEPALIVE socket option. 
		boost::asio::socket_base::keep_alive option(bEnable);
		m_acceptor.set_option(option);
	}
}

bool NPL::CNPLNetServer::IsTCPKeepAliveEnabled()
{
	return m_bTCPKeepAlive;
}


void NPL::CNPLNetServer::SetTCPNoDelay(bool bEnable)
{
	m_bNoDelay = bEnable;
	if (m_acceptor.is_open())
	{
		boost::asio::ip::tcp::no_delay  option(bEnable);
		m_acceptor.set_option(option);
	}
}

bool NPL::CNPLNetServer::IsTcpNoDelay()
{
	return m_bNoDelay;
}

void NPL::CNPLNetServer::SetKeepAlive(bool bEnable)
{
	m_bKeepAlive = bEnable;

	if (m_bKeepAlive)
	{
		EnableIdleTimeout(true);
	}
}

bool NPL::CNPLNetServer::IsKeepAliveEnabled()
{
	return m_bKeepAlive;
}

void NPL::CNPLNetServer::EnableIdleTimeout(bool bEnable)
{
	m_bEnableIdleTimeout = bEnable;
}

bool NPL::CNPLNetServer::IsIdleTimeoutEnabled()
{
	return m_bEnableIdleTimeout;
}

void NPL::CNPLNetServer::SetIdleTimeoutPeriod(int nMilliseconds)
{
	m_nIdleTimeoutMS = nMilliseconds;
	if (m_nIdleTimeoutMS <= 0) {
		OUTPUT_LOG("warning: IdleTimeoutPeriod is 0, we will disable idle time out, otherwise connection will be closed immediately.\n");
		m_bEnableIdleTimeout = false;
	}
}

int NPL::CNPLNetServer::GetIdleTimeoutPeriod()
{
	return m_nIdleTimeoutMS;
}

void NPL::CNPLNetServer::ArmIdleTimer(int milliseconds)
{
	m_idle_timer.expires_after(boost::chrono::milliseconds(milliseconds));
	m_idle_timer.async_wait([this, run = m_runId](const boost::system::error_code& error) {
		if (run == m_runId) handle_idle_timeout(error);
	});
}

void NPL::CNPLNetServer::handle_idle_timeout(const boost::system::error_code& err)
{
	if (!err && !m_stopping)
	{
		if (IsIdleTimeoutEnabled())
		{
			m_connection_manager.CheckIdleTimeout();
		}

		// continue with next activation. 
		ArmIdleTimer(IDLE_TIMEOUT_TIMER_INTERVAL);
	}
}

int NPL::CNPLNetServer::Ping(const char* host, const char* port, unsigned int waitTime/* = 1000*/)
{
	if (!host || !port)
		return -1;

	auto time = GetTickCount();
	boost::asio::io_context io_context;
	boost::asio::ip::tcp::resolver resolver(io_context);

	try
	{
		boost::asio::ip::tcp::resolver::results_type endpoints = resolver.resolve(host, port);
		boost::asio::ip::tcp::socket socket(io_context);
		boost::asio::connect(socket, endpoints);
		//OUTPUT_LOG("connectd\n");
	}
	catch (std::exception& /*e*/)
	{
		//OUTPUT_LOG("connect error : %s\n", e.what());
		return -1;
	}

	auto ret = GetTickCount() - time;

	OUTPUT_LOG("time : %d\n", ret);

	return ret;

}

void NPL::CNPLNetServer::BeginResolve()
{
	// Collapse repeated starts until the current bind has finished.
	// start() serializes submitters. The dispatcher publishes completion.
	if (m_resolving || IsServerStarted()) return;
	m_resolving = true;
	m_resolver.async_resolve(m_strServer, m_strPort,
		[this, run = m_runId](const boost::system::error_code& error, boost::asio::ip::tcp::resolver::results_type results) {
			if (run != m_runId) return;
			handle_resolve_local(error, results);
			m_resolving = false;
		});
}

void NPL::CNPLNetServer::start(const char* server/*=NULL*/, const char* port/*=NULL*/)
{
	const bool onDispatcher = m_io_service_dispatcher.get_executor().running_in_this_thread();
	std::unique_lock<std::mutex> lifetime(m_lifecycleMutex, std::defer_lock);
	if (onDispatcher)
	{
		if (!lifetime.try_lock() || IsStopping()) return;
	}
	else
	{
		lifetime.lock();
		if (m_dispatcherThread && IsStopping()) JoinStoppedThread();
	}
	if (m_dispatcherThread.get() != 0)
	{
		std::lock_guard<std::mutex> admission(m_admissionMutex);
		if (IsStopping() || IsServerStarted() || !port || !strcmp(port, "0")) return;
		if (m_strPort == "0")
		{
			// A client-only dispatcher can be promoted to a listener. In
			// particular, do not retain a wildcard host for a loopback request.
			if (server) m_strServer = server;
			m_strPort = port;
		}
		// A failed bind or resolution leaves the client dispatcher running.
		// Permit an explicit retry for that endpoint without stopping clients.
		if (m_strPort == port && (!server || m_strServer == server))
			BeginResolve();
		return;
	}

	++m_runId;
	m_stopping = false;
	m_acceptBackoff.Reset();
	if (server != 0)
		m_strServer = server;
	if (port != 0)
		m_strPort = port;

	// if the port is "0", we will not listen for incoming connections. 
	if (m_strPort != "0")
	{
		BeginResolve();
	}

	OUTPUT_LOG("TCPKeepAlive: %s\n", IsTCPKeepAliveEnabled() ? "true" : "false");
	OUTPUT_LOG("AppKeepAlive: %s\n", IsKeepAliveEnabled() ? "true" : "false");
	OUTPUT_LOG("IdleTimeout: %s\n", IsIdleTimeoutEnabled() ? "true" : "false");
	OUTPUT_LOG("TCPNoDelay: %s\n", IsTcpNoDelay() ? "true" : "false");
	OUTPUT_LOG("IdleTimeoutPeriod: %d\n", GetIdleTimeoutPeriod());

	OUTPUT_LOG("UseCompression(incoming): %s\n", GetDispatcher().IsUseCompressionIncomingConnection() ? "true" : "false");
	OUTPUT_LOG("CompressionLevel: %d\n", GetDispatcher().GetCompressionLevel());
	OUTPUT_LOG("CompressionThreshold: %d\n", GetDispatcher().GetCompressionThreshold());

	ArmIdleTimer(GetIdleTimeoutPeriod());

	m_work_lifetime.reset(new boost::asio::executor_work_guard<boost::asio::io_context::executor_type>(m_io_service_dispatcher.get_executor()));

	m_dispatcherThread.reset(new boost::thread(boost::bind(&boost::asio::io_context::run, &m_io_service_dispatcher)));
}

void NPL::CNPLNetServer::RequestStop()
{
	std::lock_guard<std::mutex> admission(m_admissionMutex);
	if (m_stopping.exchange(true)) return;
	boost::asio::post(m_io_service_dispatcher, [this] { handle_stop(); });
}

void NPL::CNPLNetServer::JoinStoppedThread()
{
	m_dispatcherThread->join();
	m_dispatcherThread.reset();
	m_resolving = false;
	Cleanup();
	m_io_service_dispatcher.restart();
	m_new_connection.reset();
}

void NPL::CNPLNetServer::stop()
{
	if (m_io_service_dispatcher.get_executor().running_in_this_thread())
	{
		// An owning thread reaps this thread on the next stop/start or destruction.
		RequestStop();
		return;
	}
	std::lock_guard<std::mutex> lifetime(m_lifecycleMutex);
	if (!m_dispatcherThread) return;
	RequestStop();
	JoinStoppedThread();
}


void NPL::CNPLNetServer::handle_resolve_local(const boost::system::error_code& err, boost::asio::ip::tcp::resolver::results_type results)
{
	if (m_stopping || err == boost::asio::error::operation_aborted) return;
	if (!err)
	{
		try
		{
			// Attempt a connection to the first endpoint in the list. Each endpoint
			// will be tried until we successfully establish a connection.
			boost::asio::ip::tcp::endpoint endpoint = *results.begin();
			m_acceptor.open(endpoint.protocol());
			m_acceptor.set_option(boost::asio::ip::tcp::acceptor::reuse_address(true));

			// Implements a custom socket option that determines whether or not an accept operation is permitted to fail with boost::asio::error::connection_aborted. By default the option is false. 
			boost::asio::socket_base::enable_connection_aborted option(true);
			m_acceptor.set_option(option);
			m_acceptor.bind(endpoint);

			if (IsTCPKeepAliveEnabled())
			{
				// Implements the SOL_SOCKET/SO_KEEPALIVE socket option. 
				boost::asio::socket_base::keep_alive option(true);
				m_acceptor.set_option(option);
			}

			if (IsTcpNoDelay())
			{
				// Implements the SOL_SOCKET/SO_KEEPALIVE socket option. 
				boost::asio::ip::tcp::no_delay option(true);
				m_acceptor.set_option(option);
			}

			// QUESTION: shall we set the maximum length of the queue of pending connections. 
			m_acceptor.listen(m_nMaxPendingConnections);
			// Register the actual endpoint only once it is listening. Client-only
			// startup and failed binds must not reserve the aliases at port zero.
			const auto bound = m_acceptor.local_endpoint();
			const auto host = bound.address().is_unspecified() ?
				(bound.address().is_v4() ? "127.0.0.1" : "::1") : bound.address().to_string();
			const auto port = std::to_string(bound.port());
			for (const auto* nid : {"localhost", "local", "127.0.0.1"})
				m_msg_dispatcher.AddNPLRuntimeAddress(NPLRuntimeAddress_ptr(new NPLRuntimeAddress(host, port, nid)));
			m_bIsServerStarted = true;
			OUTPUT_LOG("NPL server %s is listening on %s:%s\n", NPL_SERVER_VERSION, m_strServer.c_str(), port.c_str());
			OUTPUT_LOG("NPL max pending incoming connections allowed is %d\n", m_nMaxPendingConnections);
			// m_acceptor.listen();
			// OUTPUT_LOG("NPL max pending incoming connections allowed is %d\n", m_acceptor.max_connections);
		}
		catch (std::exception& e)
		{
			boost::system::error_code ignored;
			m_acceptor.close(ignored);
			OUTPUT_LOG1("warning: unable to accept NPL connection, because %s\n", e.what());
			return;
		}
		catch (...)
		{
			boost::system::error_code ignored;
			m_acceptor.close(ignored);
			OUTPUT_LOG1("warning: unable to accept NPL connection, because unknown error\n");
			return;
		}
		BeginAccept();
	}
	else
	{
		string sError = err.message();
		OUTPUT_LOG("warning: CNPLNetServer unable to resolve TCP end point %s \n", sError.c_str());
	}
}

void NPL::CNPLNetServer::BeginAccept()
{
	if (m_stopping || !m_acceptor.is_open() || m_new_connection)
		return;
	m_new_connection.reset(new CNPLConnection(m_io_service_dispatcher, m_connection_manager, m_msg_dispatcher));
	m_acceptor.async_accept(m_new_connection->socket(),
		[this, connection = m_new_connection](const boost::system::error_code& error) {
			// Retain the peer socket through cancellation. An old completion
			// must never consume a new run's pending socket.
			if (connection == m_new_connection) handle_accept(error);
		});
}

void NPL::CNPLNetServer::handle_accept(const boost::system::error_code& err)
{
	NPLConnection_ptr connection;
	connection.swap(m_new_connection);
	if (m_stopping || !m_acceptor.is_open())
		return;
	if (err)
	{
		const unsigned delay = m_acceptBackoff.RetryMs(!m_stopping && m_acceptor.is_open(),
			err == boost::asio::error::operation_aborted || err == boost::asio::error::bad_descriptor);
		if (!delay)
			return;
		OUTPUT_LOG("warning: NPL accept failed (%s), retry in %u ms\n", err.message().c_str(), delay);
		m_acceptRetry.expires_after(boost::chrono::milliseconds(delay));
		m_acceptRetry.async_wait([this, run = m_runId](const boost::system::error_code& timerError) {
			if (!timerError && run == m_runId) BeginAccept();
		});
		return;
	}
	m_acceptBackoff.Reset();
	if (connection)
	{
		connection->EnableIdleTimeout(IsIdleTimeoutEnabled());
		connection->SetIdleTimeoutPeriod(GetIdleTimeoutPeriod());
		connection->SetKeepAlive(IsKeepAliveEnabled());
		connection->SetNoDelay(IsTcpNoDelay());
		m_connection_manager.start(connection);
	}
	BeginAccept();
}

void NPL::CNPLNetServer::handle_stop()
{
	m_bIsServerStarted = false;
	boost::system::error_code ec;
	m_idle_timer.cancel();
	m_acceptRetry.cancel();
	m_resolver.cancel();
	m_acceptor.close(ec);
	if (ec)
	{
		// An error occurred.
		OUTPUT_LOG1("warning: m_acceptor.close() failed, because %s\n", ec.message().c_str());
	}
	m_connection_manager.stop_all();
	// stop_all queues socket closes on this same thread. Run those before
	// stopping, without waiting for every DNS or kernel cancellation to finish.
	// Any delayed completions are checked against their original run/socket.
	boost::asio::post(m_io_service_dispatcher, [this] {
		m_work_lifetime.reset();
		m_io_service_dispatcher.stop();
	});
}

std::string NPL::CNPLNetServer::GetBroadcastAddressList()
{
	using boost::asio::ip::tcp;
	std::string firstIP;
	try
	{
		boost::asio::io_context io_service;

		tcp::resolver resolver(io_service);
		auto results = resolver.resolve(boost::asio::ip::host_name(), "");

		for (auto it = results.begin(); it != results.end(); it++)
		{
			boost::asio::ip::address addr = it->endpoint().address();
			if (addr.is_v4())
			{
				auto bytes = addr.to_v4().to_bytes();

				if ((bytes[0] == 10)
					|| (bytes[0] == 172 && (bytes[1] >= 16 && bytes[1] <= 31))
					|| (bytes[0] == 192 && bytes[1] == 168))
				{
					{
						// this is temporary algorithm,  broadcast address = ip | (~mask)
						bytes[3] = 0xff;
					}

					addr = boost::asio::ip::make_address_v4(bytes);

					if (firstIP.empty())
						firstIP = addr.to_string();
					else
						firstIP += "," + addr.to_string();
				}
			}
		}
	}
	catch (...)
	{
		OUTPUT_LOG1("warning: failed getting external ip in CNPLNetServer::GetExternalIPList()\n");
	}
	return firstIP;
}

std::string NPL::CNPLNetServer::GetExternalIPList()
{
	using boost::asio::ip::tcp;
	std::string firstIP;
	try
	{
		boost::asio::io_context io_service;

		tcp::resolver resolver(io_service);
		auto results = resolver.resolve(boost::asio::ip::host_name(), "");

		for (auto it = results.begin(); it != results.end(); it++)
		{
			boost::asio::ip::address addr = it->endpoint().address();
			if (addr.is_v4())
			{
				if (firstIP.empty())
					firstIP = addr.to_string();
				else
					firstIP += "," + addr.to_string();
			}
		}

	}
	catch (...)
	{
		OUTPUT_LOG1("warning: failed getting external ip in CNPLNetServer::GetExternalIPList()\n");
	}
	return firstIP;
}

std::string NPL::CNPLNetServer::GetExternalIP()
{
	using boost::asio::ip::tcp;
	std::string firstIP;
	try
	{
		boost::asio::io_context io_service;

		tcp::resolver resolver(io_service);
		auto results = resolver.resolve(boost::asio::ip::host_name(), "");

		for (auto it = results.begin(); it != results.end(); it++)
		{
			boost::asio::ip::address addr = it->endpoint().address();
			if (firstIP.empty() && addr.is_v4())
			{
				firstIP = addr.to_string().c_str();
			}
			OUTPUT_LOG("ip %s\n", addr.to_string().c_str());
		}
	}
	catch (...)
	{
		OUTPUT_LOG1("warning: failed getting external ip in CNPLNetServer::GetExternalIP()\n");
	}
	return firstIP;
}

const std::string& NPL::CNPLNetServer::GetHostPort()
{
	return m_strPort;
}

const std::string& NPL::CNPLNetServer::GetHostIP()
{
	return m_strServer;
}

bool NPL::CNPLNetServer::IsServerStarted()
{
	return m_bIsServerStarted;
}

void NPL::CNPLNetServer::Cleanup()
{
	m_msg_dispatcher.Cleanup();
}

NPL::NPLConnection_ptr NPL::CNPLNetServer::CreateConnection(NPLRuntimeAddress_ptr pAddress)
{
	std::lock_guard<std::mutex> admission(m_admissionMutex);
	if (IsStopping()) return {};
	NPLConnection_ptr pConnection(new CNPLConnection(m_io_service_dispatcher, m_connection_manager, m_msg_dispatcher));
	pConnection->SetNPLRuntimeAddress(pAddress);
	m_connection_manager.add(pConnection);
	pConnection->connect();
	return pConnection;
}

bool NPL::CNPLNetServer::IsAnsiMode()
{
	return CNPLMsgOut_gen::g_enable_ansi_mode;
}

void NPL::CNPLNetServer::EnableAnsiMode(bool bEnable)
{
	CNPLMsgOut_gen::g_enable_ansi_mode = bEnable;
}

void NPL::CNPLNetServer::SetMaxPendingConnections(int val)
{
	m_nMaxPendingConnections = val;
}

int NPL::CNPLNetServer::GetMaxPendingConnections() const
{
	return m_nMaxPendingConnections;
}

#endif
