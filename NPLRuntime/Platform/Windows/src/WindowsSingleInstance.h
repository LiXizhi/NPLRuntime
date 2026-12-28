#pragma once

#include <windows.h>
#include <string>
#include <string_view>

namespace ParaEngine::WindowsSingleInstance
{
	// Haqi and Paracraft share the ParaWorld window class. Only Paracraft
	// windows advertise a protocol, after config.txt has supplied the channel.
	enum class Client : INT_PTR { Unmarked, Paracraft, PalakaEdu, PalakaAI, Any };
	inline constexpr wchar_t ProtocolProperty[] = L"ParaEngine.ParacraftProtocol";

	inline void MarkWindow(HWND window, const char* mc, const char* channelId)
	{
		if (!window || !mc || std::string_view(mc) != "true")
			return;
		const std::string_view channel = channelId ? channelId : "";
		const auto client = channel == "431" ? Client::PalakaEdu :
			channel == "shenzhen_ai5" ? Client::PalakaAI : Client::Paracraft;
		::SetPropW(window, ProtocolProperty, reinterpret_cast<HANDLE>(static_cast<INT_PTR>(client)));
	}

	inline Client ProtocolTarget(std::string_view args)
	{
		const auto colon = args.find("://");
		if (colon == args.npos)
			return Client::Any;
		const auto prefix = args.substr(0, colon);
		const auto scheme = prefix.substr(prefix.find_last_of(" \t\"") + 1);
		if (scheme == "palakaedu") return Client::PalakaEdu;
		if (scheme == "palakaai") return Client::PalakaAI;
		if (scheme == "paracraft") return Client::Paracraft;
		if (scheme == "haqi" || scheme == "paraenginearies") return Client::Unmarked;
		return Client::Any;
	}

	inline bool IsParacraft(Client client)
	{
		return client != Client::Any && client != Client::Unmarked;
	}

	inline std::wstring ProcessImage(HANDLE process)
	{
		wchar_t image[32768];
		DWORD length = _countof(image);
		return ::QueryFullProcessImageNameW(process, 0, image, &length) ? std::wstring(image, length) : std::wstring();
	}

	inline bool SameInstallation(HWND window, const std::wstring& executable)
	{
		DWORD pid = 0;
		if (!::GetWindowThreadProcessId(window, &pid))
			return false;
		HANDLE process = ::OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
		if (!process)
			return false;
		const auto image = ProcessImage(process);
		::CloseHandle(process);
		return !image.empty() && ::CompareStringOrdinal(image.c_str(), -1, executable.c_str(), -1, TRUE) == CSTR_EQUAL;
	}

	inline HWND FindWindowForClient(Client client, const wchar_t* windowClass)
	{
		// A running older 431 copy must not intercept a link opened by the
		// registered installation. If either image is unknown, start normally.
		std::wstring executable;
		if (client == Client::PalakaEdu)
		{
			executable = ProcessImage(::GetCurrentProcess());
			if (executable.empty())
				return nullptr;
		}
		HWND window = nullptr;
		while ((window = ::FindWindowExW(nullptr, window, windowClass, nullptr)) != nullptr)
		{
			if (client != Client::Any &&
				reinterpret_cast<INT_PTR>(::GetPropW(window, ProtocolProperty)) != static_cast<INT_PTR>(client))
				continue;
			if (client != Client::PalakaEdu || SameInstallation(window, executable))
				return window;
		}
		return nullptr;
	}

	// Course URLs end in %20single=%22true%22. Check the flag in the raw
	// command line so both Windows entry points forward the original URL intact.
	inline bool HasSingleInstanceFlag(std::string_view args)
	{
		constexpr std::string_view key = "single=";
		constexpr std::string_view separators = " \t,;";
		// Search backwards so the last explicit option wins, including single=false.
		for (auto end = args.size(); end > 0; )
		{
			const auto pos = args.rfind(key, end - 1);
			if (pos == args.npos)
				break;
			end = pos;
			const auto prefix = pos >= 3 ? args.substr(pos - 3, 3) : std::string_view{};
			if (pos && separators.find(args[pos - 1]) == separators.npos && prefix != "%20" && prefix != "://")
				continue;

			auto value = args.substr(pos + key.size());
			while (!value.empty() && value.front() == ' ')
				value.remove_prefix(1);
			value = value.substr(0, value.find_first_of(separators));
			const auto nextOption = value.find("%20");
			value = value.substr(0, nextOption);
			if (value == "\"true\"")
				return true;
			if (!value.empty() && value.back() == '"')
				value.remove_suffix(1); // closing quote around the entire URL
			// ShellExecute may append one slash to an otherwise pathless URI.
			if ((prefix == "%20" || prefix == "://") && nextOption == value.npos &&
				!value.empty() && value.back() == '/')
				value.remove_suffix(1);
			return value == "true" || value == "\"true\"" || value == "%22true%22";
		}
		return false;
	}
}
