#include "WindowsStorage.h"
#include <filesystem>
#include <cstdio>
namespace fs = std::filesystem;
using namespace ParaEngine::WindowsStorage;

int main()
{
	auto root = fs::temp_directory_path() / (L"Para-test-" + std::to_wstring(GetCurrentProcessId()) + L"-" + std::to_wstring(GetTickCount64()));
	if (!fs::create_directory(root)) return 1;
	// A regular file in place of a directory deterministically denies child
	// creation, including when this test runs with administrator rights.
	auto broken = root / L"read-only";
	auto local = root / L"local";
	auto handle = CreateFileW(broken.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, 0, nullptr);
	if (handle == INVALID_HANDLE_VALUE) return 1;
	CloseHandle(handle);
	auto user = WritableRoot(broken.wstring(), local.wstring());
	bool ok = !user.empty() && user == UserDirectory(broken.wstring(), local.wstring()) &&
		user != UserDirectory(root.wstring(), local.wstring()) && CanWrite(user) &&
		WritableRoot(root.wstring(), local.wstring()) == root.wstring() && fs::is_empty(user) &&
		WritableRoot(broken.wstring(), L"").empty();
	fs::remove_all(root);
	std::puts(ok ? "PASS storage fallback, isolated roots, probe cleanup" : "FAIL storage fallback");
	return ok ? 0 : 1;
}
