#pragma once

#include <windows.h>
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

	inline HWND FindWindowForClient(Client client, const wchar_t* windowClass)
	{
		HWND window = nullptr;
		while ((window = ::FindWindowExW(nullptr, window, windowClass, nullptr)) != nullptr)
		{
			if (client == Client::Any ||
				reinterpret_cast<INT_PTR>(::GetPropW(window, ProtocolProperty)) == static_cast<INT_PTR>(client))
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
			value = value.substr(0, value.find("%20"));
			if (value == "\"true\"")
				return true;
			if (!value.empty() && value.back() == '"')
				value.remove_suffix(1); // closing quote around the entire URL
			return value == "true" || value == "\"true\"" || value == "%22true%22";
		}
		return false;
	}
}
