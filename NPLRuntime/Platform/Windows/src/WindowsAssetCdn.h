#pragma once

#include <chrono>
#include <memory>
#include <mutex>
#include <string>
#include <vector>
#include <curl/curl.h>

namespace ParaEngine::AssetCdn
{
	// Only ordinary public manifest GETs can change route. Keep login, updates,
	// custom asset servers and other uses of the shared curl handles untouched.
	inline bool IsAsset(const std::string& url)
	{
		constexpr char prefix[] = "https://cdn.keepwork.com/update61/assetdownload/update/";
		if (url.compare(0, sizeof(prefix) - 1, prefix) != 0 || url.find_first_of("?#") != std::string::npos)
			return false;
		const auto size = url.rfind(',');
		if (size == std::string::npos || size < sizeof(prefix) + 35 || size + 1 == url.size() ||
			url.find_first_not_of("0123456789", size + 1) != std::string::npos)
			return false;
		const auto suffix = size - 35;
		return (url.compare(suffix, 3, ".p,") == 0 || url.compare(suffix, 3, ".z,") == 0) &&
			url.find_first_not_of("0123456789abcdefABCDEF", suffix + 3) == size;
	}

	struct Result
	{
		CURLcode code;
		long http;
		std::string address;

		bool CanRetry() const
		{
			return !http && (code == CURLE_COULDNT_CONNECT || code == CURLE_COULDNT_RESOLVE_HOST ||
				code == CURLE_SSL_CONNECT_ERROR || code == CURLE_OPERATION_TIMEDOUT);
		}
	};

	// Keep the normal resolver's original handshake budget on slow networks.
	// A speculative edge must not consume another full connection window.
	inline long ConnectTimeout(const std::string& address)
	{
		return address.empty() ? 20L : 4L;
	}

	template<class Configure>
	Result Fetch(CURL* curl, const std::string& address, Configure configure)
	{
		// CURLOPT_RESOLVE persists in the curl DNS cache even after easy_reset.
		// Alternate connections therefore get an isolated handle and keep the
		// original URL, SNI and certificate verification.
		std::unique_ptr<curl_slist, decltype(&curl_slist_free_all)> hosts(nullptr, curl_slist_free_all);
		std::unique_ptr<CURL, decltype(&curl_easy_cleanup)> alternate(nullptr, curl_easy_cleanup);
		CURL* request = curl;
		if (!address.empty())
		{
			alternate.reset(curl_easy_init());
			hosts.reset(curl_slist_append(nullptr, ("cdn.keepwork.com:443:" + address).c_str()));
			request = alternate.get();
			if (!request || !hosts)
				return {CURLE_OUT_OF_MEMORY, 0, {}};
			configure(request);
			if (curl_easy_setopt(request, CURLOPT_RESOLVE, hosts.get()) != CURLE_OK)
				return {CURLE_FAILED_INIT, 0, {}};
		}
		curl_easy_setopt(request, CURLOPT_SSL_VERIFYHOST, 2L);
		curl_easy_setopt(request, CURLOPT_SSL_VERIFYPEER, 1L);
		curl_easy_setopt(request, CURLOPT_REDIR_PROTOCOLS, static_cast<long>(CURLPROTO_HTTPS));
		curl_easy_setopt(request, CURLOPT_CONNECTTIMEOUT, ConnectTimeout(address));
		const auto code = curl_easy_perform(request);
		long http = 0;
		char* ip = nullptr;
		curl_easy_getinfo(request, CURLINFO_RESPONSE_CODE, &http);
		curl_easy_getinfo(request, CURLINFO_PRIMARY_IP, &ip);
		return {code, http, ip ? ip : ""};
	}

	// Share a successful edge briefly across the download workers. An empty
	// address always means the normal OS resolver. No persistent DNS overrides.
	class Routes
	{
		using Clock = std::chrono::steady_clock;
		std::mutex lock;
		std::string preferred;
		Clock::time_point expires;

	public:
		template<class Fetch, class Resolve, class CanContinue>
		Result Download(Fetch fetch, Resolve resolve, CanContinue canContinue)
		{
			std::string first;
			{
				std::lock_guard<std::mutex> guard(lock);
				if (Clock::now() < expires)
					first = preferred;
			}
			Result result = fetch(first);
			if (!result.CanRetry() || !canContinue())
				return result;

			if (!first.empty())
			{
				{
					std::lock_guard<std::mutex> guard(lock);
					if (preferred == first)
						preferred.clear();
				}
				result = fetch({});
				if (!result.CanRetry() || !canContinue())
					return result;
			}

			const auto failed = result.address;
			int remaining = 2;
			for (const auto& address : resolve())
			{
				if (address.empty() || address == first || address == failed)
					continue;
				if (remaining == 0 || !canContinue())
					break;
				--remaining;
				result = fetch(address);
				if (result.code == CURLE_OK && result.http == 200)
				{
					std::lock_guard<std::mutex> guard(lock);
					preferred = address;
					expires = Clock::now() + std::chrono::minutes(2);
				}
				if (!result.CanRetry())
					break;
			}
			return result;
		}
	};
}
