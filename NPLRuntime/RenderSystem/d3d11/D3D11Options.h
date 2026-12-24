#pragma once

#include <windows.h>

namespace ParaEngine
{
	namespace D3D11Options
	{
		inline unsigned Option(const char* name)
		{
			char buffer[2] = {};
			return ::GetEnvironmentVariableA(name, buffer, sizeof(buffer)) == 1 &&
				(buffer[0] == '1' || buffer[0] == '2') ? unsigned(buffer[0] - '0') : 0;
		}
	}
}
