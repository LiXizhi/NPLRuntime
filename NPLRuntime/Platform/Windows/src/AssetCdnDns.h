#pragma once
#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
#include <iphlpapi.h>
#include <windns.h>
#include <algorithm>
#include <cstring>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#ifdef _MSC_VER
#pragma comment(lib, "Iphlpapi.lib")
#pragma comment(lib, "Dnsapi.lib")
#pragma comment(lib, "Ws2_32.lib")
#endif

namespace ParaEngine::AssetCdn
{
	namespace Detail
	{
		inline bool IsPublicAddress(const IN_ADDR& address)
		{
			const auto ip = ntohl(address.s_addr);
			const auto a = ip >> 24, b = (ip >> 16) & 255, c = (ip >> 8) & 255;
			// Reject non-routable, documentation and benchmarking ranges.
			return a != 0 && a < 224 && a != 10 && a != 127 &&
				!(a == 100 && b >= 64 && b <= 127) && !(a == 169 && b == 254) &&
				!(a == 172 && b >= 16 && b <= 31) && !(a == 192 && b == 168) &&
				!(a == 198 && (b == 18 || b == 19)) &&
				!(a == 192 && b == 0 && (c == 0 || c == 2)) && !(a == 192 && b == 88 && c == 99) &&
				!(a == 198 && b == 51 && c == 100) && !(a == 203 && b == 0 && c == 113);
		}

		struct Query
		{
			DNS_ADDR_ARRAY server = {};
			DNS_QUERY_REQUEST request = {};
			DNS_QUERY_RESULT result = {};
			DNS_QUERY_CANCEL cancel = {};
			std::shared_ptr<Query> pending;
			HANDLE done = CreateEventW(nullptr, TRUE, FALSE, nullptr);

			~Query()
			{
				if (result.pQueryRecords) DnsFree(result.pQueryRecords, DnsFreeRecordList);
				if (done) CloseHandle(done);
			}

			static void WINAPI Complete(void* context, DNS_QUERY_RESULT*)
			{
				// DnsCancelQuery may return before this callback runs.
				auto owner = std::move(static_cast<Query*>(context)->pending);
				SetEvent(owner->done);
			}
		};
	}

	inline std::vector<std::string> ResolveAddresses()
	{
		// Pre-Windows 8 clients can still use the normal resolver.
		const auto dns = GetModuleHandleW(L"dnsapi.dll");
		if (!dns) return {};
		const auto query = reinterpret_cast<decltype(&DnsQueryEx)>(GetProcAddress(dns, "DnsQueryEx"));
		const auto cancel = reinterpret_cast<decltype(&DnsCancelQuery)>(GetProcAddress(dns, "DnsCancelQuery"));
		if (!query || !cancel) return {};

		std::vector<unsigned char> storage;
		ULONG size = 15000;
		IP_ADAPTER_ADDRESSES* adapters = nullptr;
		const ULONG flags = GAA_FLAG_SKIP_UNICAST | GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST | GAA_FLAG_SKIP_FRIENDLY_NAME;
		ULONG status = ERROR_BUFFER_OVERFLOW;
		for (int i = 0; i < 3 && status == ERROR_BUFFER_OVERFLOW; ++i)
		{
			storage.resize(size);
			adapters = reinterpret_cast<IP_ADAPTER_ADDRESSES*>(storage.data());
			status = GetAdaptersAddresses(AF_UNSPEC, flags, nullptr, adapters, &size);
		}
		if (status != NO_ERROR) return {};

		std::vector<std::shared_ptr<Detail::Query>> requests;
		for (auto adapter = adapters; adapter; adapter = adapter->Next)
		{
			if (adapter->OperStatus != IfOperStatusUp) continue;
			for (auto server = adapter->FirstDnsServerAddress; server && requests.size() < 16; server = server->Next)
			{
				auto addr = server->Address.lpSockaddr;
				if (!addr || (addr->sa_family != AF_INET && addr->sa_family != AF_INET6)) continue;
				const int len = addr->sa_family == AF_INET ? sizeof(sockaddr_in) : sizeof(sockaddr_in6);
				if (server->Address.iSockaddrLength < len) continue;
				if (std::any_of(requests.begin(), requests.end(), [&](const auto& r) {
					return std::memcmp(r->server.AddrArray[0].MaxSa, addr, len) == 0;
				})) continue;
				auto q = std::make_shared<Detail::Query>();
				if (!q->done) continue;
				q->server.MaxCount = q->server.AddrCount = 1;
				q->server.Family = addr->sa_family;
				std::memcpy(q->server.AddrArray[0].MaxSa, addr, len);
				q->server.AddrArray[0].Data.DnsAddrUserDword[0] = len;
				q->request.Version = DNS_QUERY_REQUEST_VERSION1;
				q->request.QueryName = L"cdn.keepwork.com";
				q->request.QueryType = DNS_TYPE_A;
				q->request.QueryOptions = DNS_QUERY_BYPASS_CACHE | DNS_QUERY_NO_NETBT | DNS_QUERY_NO_MULTICAST | DNS_QUERY_TREAT_AS_FQDN;
				q->request.pDnsServerList = &q->server;
				q->request.pQueryCompletionCallback = Detail::Query::Complete;
				q->request.pQueryContext = q.get();
				q->result.Version = DNS_QUERY_RESULTS_VERSION1;
				requests.emplace_back(std::move(q));
			}
		}

		// Query the configured servers concurrently with one shared deadline.
		const auto deadline = GetTickCount64() + 1500;
		for (const auto& q : requests)
		{
			q->pending = q;
			const auto result = query(&q->request, &q->result, &q->cancel);
			if (result != DNS_REQUEST_PENDING)
			{
				q->pending.reset(); // Synchronous completion has no callback.
				q->result.QueryStatus = result;
				SetEvent(q->done);
			}
		}
		std::vector<std::string> addresses;
		for (const auto& q : requests)
		{
			const auto now = GetTickCount64();
			if (WaitForSingleObject(q->done, now < deadline ? DWORD(deadline - now) : 0) != WAIT_OBJECT_0)
			{
				cancel(&q->cancel);
				continue;
			}
			if (q->result.QueryStatus != ERROR_SUCCESS) continue;
			for (auto record = q->result.pQueryRecords; record; record = record->pNext)
			{
				if (record->wType != DNS_TYPE_A || record->Flags.S.Section != DnsSectionAnswer) continue;
				IN_ADDR ip;
				ip.s_addr = record->Data.A.IpAddress;
				char text[INET_ADDRSTRLEN];
				if (Detail::IsPublicAddress(ip) && InetNtopA(AF_INET, &ip, text, sizeof(text)) &&
					std::find(addresses.begin(), addresses.end(), text) == addresses.end())
					addresses.emplace_back(text);
			}
		}
		return addresses;
	}
}
#endif
