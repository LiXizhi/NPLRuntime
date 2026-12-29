#pragma once

#include <windows.h>
#include <d3dcompiler.h>
#include <string>

namespace ParaEngine
{
	namespace WindowsD3DCompiler
	{
		// A local DLL with an unsupported import can mask a usable Windows 7
		// platform update. Try its system copy before reducing the compiler version.
		template<class TryLoad>
		bool Find(TryLoad tryLoad)
		{
			wchar_t directory[MAX_PATH] = {};
			UINT length = 0;
			for (const wchar_t* name : {L"d3dcompiler_47.dll", L"d3dcompiler_46.dll", L"d3dcompiler_43.dll"})
			{
				if (tryLoad(name))
					return true;
				if (!length)
					length = ::GetSystemDirectoryW(directory, MAX_PATH);
				if (length && length < MAX_PATH && tryLoad((std::wstring(directory) + L"\\" + name).c_str()))
					return true;
			}
			return false;
		}

		struct Api
		{
			decltype(&::D3DCompile) pfnCompile = nullptr;
			decltype(&::D3DReflect) pfnReflect = nullptr;

			Api()
			{
				Find([this](const wchar_t* path) {
					HMODULE module = ::LoadLibraryW(path);
					if (!module)
						return false;
					auto compile = reinterpret_cast<decltype(pfnCompile)>(::GetProcAddress(module, "D3DCompile"));
					auto reflect = reinterpret_cast<decltype(pfnReflect)>(::GetProcAddress(module, "D3DReflect"));
					if (!compile || !reflect)
					{
						::FreeLibrary(module);
						return false;
					}
					// Retain the successful module for the lifetime of the cached function pointers.
					pfnCompile = compile;
					pfnReflect = reflect;
					return true;
				});
			}
		};

		inline const Api& Get()
		{
			static const Api compiler;
			return compiler;
		}
	}
}
