#if defined(_WIN32) && (defined(USE_MUJOCO) || defined(USE_ONNXRUNTIME))
#include "RobotRuntimeLibrary.h"
#include "util/RuntimeCapabilities.h"
#include <stdexcept>
#include <string>

namespace ParaScripting
{
	RobotRuntimeLibrary::RobotRuntimeLibrary(const char* module, bool requiresAvx)
	{
		using namespace ParaEngine::RuntimeCapabilities;
		if (!CanUseAvxLibrary(Current(), requiresAvx))
			throw std::runtime_error(std::string(module) + " requires CPU and operating system AVX support");
		static const wchar_t anchor = 0;
		HMODULE host = nullptr;
		if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
			&anchor, &host))
			throw std::runtime_error("Cannot locate robotics host module");
		std::wstring path(32768, L'\0');
		const DWORD length = GetModuleFileNameW(host, &path[0], static_cast<DWORD>(path.size()));
		if (!length || length >= path.size())
			throw std::runtime_error("Cannot locate robotics runtime directory");
		path.resize(length);
		const auto slash = path.find_last_of(L"\\/");
		if (slash == std::wstring::npos)
			throw std::runtime_error("Robotics host path is not absolute");
		path.resize(slash + 1);
		for (const char* cursor = module; *cursor; ++cursor)
			path += static_cast<wchar_t>(*cursor);
#ifdef _DEBUG
		handle = LoadLibraryExW((path + L"_d.dll").c_str(), nullptr, LOAD_WITH_ALTERED_SEARCH_PATH);
#endif
		if (!handle)
			handle = LoadLibraryExW((path + L".dll").c_str(), nullptr, LOAD_WITH_ALTERED_SEARCH_PATH);
		if (!handle)
		{
			const DWORD error = GetLastError();
			throw std::runtime_error(std::string("Cannot load optional ") + module + ".dll (Windows error " + std::to_string(error) + ")");
		}
	}

	RobotRuntimeLibrary::~RobotRuntimeLibrary()
	{
		if (handle)
			FreeLibrary(static_cast<HMODULE>(handle));
	}

	RobotRuntimeLibrary::Symbol RobotRuntimeLibrary::Require(const char* name) const
	{
		auto address = GetProcAddress(static_cast<HMODULE>(handle), name);
		if (!address)
			throw std::runtime_error(std::string("Incompatible robotics DLL, missing export ") + name);
		return reinterpret_cast<Symbol>(address);
	}
}
#endif
