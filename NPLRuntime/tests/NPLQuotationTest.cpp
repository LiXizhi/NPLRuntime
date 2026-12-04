#include "ParaEngine.h"
#include "NPL/NPLHelper.h"
#include "util/StringBuilder.h"
#include <climits>
#include <cstdio>
#include <stdexcept>
#include <string>

namespace
{
	template <typename Buffer>
	bool CheckQuotation(const char* label, const char* input, int length,
		const std::string& initial, int offset, const std::string& expected)
	{
		Buffer output(initial);
		NPL::NPLHelper::EncodeStringInQuotation(output, offset, input, length);
		if (std::string(output.c_str(), output.size()) == expected)
			return true;
		std::fprintf(stderr, "%s produced unexpected quoted bytes\n", label);
		return false;
	}

	template <typename Buffer>
	bool TestBuffer()
	{
		std::string input;
		std::string expected = "msg=\"";
		for (int byte = 0; byte <= 255; ++byte)
		{
			input.push_back(static_cast<char>(byte));
			switch (byte)
			{
			case 0: expected += "\\000"; break;
			case '\r': expected += "\\r"; break;
			case '\n': expected += "\\n"; break;
			case '"': expected += "\\\""; break;
			case '\\': expected += "\\\\"; break;
			default: expected.push_back(static_cast<char>(byte)); break;
			}
		}
		expected += '"';
		if (!CheckQuotation<Buffer>("all byte values", input.data(), static_cast<int>(input.size()),
			"msg=old contents", 4, expected))
			return false;
		if (!CheckQuotation<Buffer>("NUL-terminated length", "plain\0tail", -1, "", 0, "\"plain\""))
			return false;
		if (!CheckQuotation<Buffer>("empty input", nullptr, 0, "x=old", 2, "x=\"\""))
			return false;

		Buffer output("unchanged");
		for (int offset : {-1, INT_MAX})
		{
			try
			{
				NPL::NPLHelper::EncodeStringInQuotation(output, offset, "", 0);
				std::fprintf(stderr, "Invalid output offset %d was accepted\n", offset);
				return false;
			}
			catch (const std::length_error&)
			{
				if (std::string(output.c_str(), output.size()) != "unchanged")
					return false;
			}
		}
		return true;
	}
}

int main()
{
	return TestBuffer<std::string>() && TestBuffer<ParaEngine::StringBuilder>() ? 0 : 1;
}
