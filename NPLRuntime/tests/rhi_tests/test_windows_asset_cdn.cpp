#include "AssetCdnDns.h"
#include "WindowsAssetCdn.h"
#include <cstdio>

using namespace ParaEngine::AssetCdn;

#define CHECK(condition) do { if (!(condition)) { std::fprintf(stderr, "Failed at line %d: %s\n", __LINE__, #condition); return 1; } } while (0)

int main()
{
	const std::string prefix = "https://cdn.keepwork.com/update61/assetdownload/update/";
	const std::string entry = "texture/start.png.p,0123456789abcdef0123456789abcdef,120";
	CHECK(ConnectTimeout("") == 20L);
	CHECK(ConnectTimeout("192.0.2.1") == 4L);
	CHECK(IsAsset(prefix + entry));
	CHECK(IsAsset(prefix + "model/test%20file.x.z,0123456789abcdef0123456789abcdef,5050"));
	CHECK(!IsAsset("http://cdn.keepwork.com/update61/assetdownload/update/" + entry));
	CHECK(!IsAsset("https://cdn.keepwork.com.example.org/update61/assetdownload/update/" + entry));
	CHECK(!IsAsset("https://cdn.keepwork.com/update61/coredownload/" + entry));
	CHECK(!IsAsset(prefix + entry + "?query=value"));
	CHECK(!IsAsset(prefix + "broken.p,abc,12"));

	for (const char* ip : {"127.0.0.1", "10.0.0.1", "172.31.255.255", "192.168.1.1", "169.254.0.3",
		"100.64.1.1", "198.18.1.1", "203.0.113.10", "224.0.0.1", "255.255.255.255"})
	{
		IN_ADDR value = {};
		CHECK(InetPtonA(AF_INET, ip, &value) == 1 && !Detail::IsPublicAddress(value));
	}

	const Result success{CURLE_OK, 200, "healthy"};
	const Result failed{CURLE_SSL_CONNECT_ERROR, 0, "bad"};
	const Result timeout{CURLE_OPERATION_TIMEDOUT, 0, ""};
	std::vector<std::string> attempts;
	int queries = 0;
	auto resolve = [&] {
		++queries;
		return std::vector<std::string>{"bad", "slow", "healthy", "fourth"};
	};
	auto ready = [] { return true; };
	Routes routes;
	auto fetch = [&](const std::string& ip) {
		attempts.push_back(ip);
		if (ip.empty()) return failed;
		return ip == "healthy" ? success : timeout;
	};
	CHECK(routes.Download(fetch, resolve, ready).http == 200);
	CHECK(attempts == std::vector<std::string>({"", "slow", "healthy"}));
	attempts.clear();
	CHECK(routes.Download(fetch, resolve, ready).http == 200);
	CHECK(attempts == std::vector<std::string>({"healthy"}) && queries == 1);

	// A failing preferred address falls back to the ordinary resolver.
	attempts.clear();
	CHECK(routes.Download([&](const std::string& ip) {
		attempts.push_back(ip);
		return ip.empty() ? success : timeout;
	}, resolve, ready).http == 200);
	CHECK(attempts == std::vector<std::string>({"healthy", ""}) && queries == 1);

	// Do not retry an HTTP response, invalid certificate, cancelled or partial transfer.
	for (auto outcome : {success, Result{CURLE_OK, 404, ""}, Result{CURLE_OPERATION_TIMEDOUT, 200, ""},
		Result{CURLE_PEER_FAILED_VERIFICATION, 0, ""}, Result{CURLE_ABORTED_BY_CALLBACK, 0, ""}})
	{
		CHECK(routes.Download([&](const std::string&) { return outcome; }, resolve, ready).code == outcome.code);
	}
	CHECK(routes.Download(fetch, resolve, [] { return false; }).code == failed.code);
	CHECK(queries == 1);
	attempts.clear();
	CHECK(routes.Download([&](const std::string& ip) {
		attempts.push_back(ip);
		return timeout;
	}, resolve, ready).code == timeout.code);
	CHECK(attempts.size() == 3 && queries == 2);
	return 0;
}
