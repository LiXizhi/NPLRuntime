#pragma once
#include "FileUtils.h"
#include <algorithm>
#include <climits>
#include <cstring>

namespace ParaEngine
{
	enum class WorldFileMatch { Same, Different, Error };

	namespace WorldFileComparison
	{
		// Read the physical write target, never a package or the installed
		// fallback. An absent file must be created even for an empty payload.
		inline WorldFileMatch Compare(const std::string& target, FileHandle* source,
			const char* text, int size, int& targetBytes)
		{
			targetBytes = 0;
			const auto path = CFileUtils::GetWritableFullPathForFilename(target);
			if (!CFileUtils::FileExistRaw(path.c_str())) return WorldFileMatch::Different;
			auto file = CFileUtils::OpenFile(path.c_str(), DiskFileMode::Read);
			if (!file.IsValid()) return WorldFileMatch::Error;

			auto compare = [&]() {
				if (!CFileUtils::SetFilePointer(file, 0, FILE_END) ||
					(targetBytes = CFileUtils::GetFilePosition(file)) < 0) return WorldFileMatch::Error;
				if (targetBytes != size) return WorldFileMatch::Different;
				if (!CFileUtils::SetFilePointer(file, 0, FILE_BEGIN)) return WorldFileMatch::Error;
				char original[16384], staged[16384];
				for (int pos = 0; pos < size; )
				{
					const int n = (std::min)(size - pos, static_cast<int>(sizeof(original)));
					if (CFileUtils::ReadBytes(file, original, n) != n ||
						(source && CFileUtils::ReadBytes(*source, staged, n) != n)) return WorldFileMatch::Error;
					if (std::memcmp(original, source ? staged : text + pos, n)) return WorldFileMatch::Different;
					pos += n;
				}
				// A file that grew after enumeration cannot be treated as unchanged.
				if (CFileUtils::ReadBytes(file, original, 1) ||
					(source && CFileUtils::ReadBytes(*source, staged, 1))) return WorldFileMatch::Error;
				return WorldFileMatch::Same;
			};
			const auto match = compare();
			return CFileUtils::CloseFile(file) ? match : WorldFileMatch::Error;
		}
	}

	inline WorldFileMatch MatchWorldText(const std::string& target, const std::string& text)
	{
		if (target.empty() || text.size() > INT_MAX) return WorldFileMatch::Error;
		int previousSize;
		return WorldFileComparison::Compare(target, nullptr, text.data(), static_cast<int>(text.size()), previousSize);
	}

	inline WorldFileMatch MatchWorldFile(const std::string& target, const std::string& source,
		int sourceBytes, int& targetBytes)
	{
		if (target.empty() || source.empty() || sourceBytes < 0) return WorldFileMatch::Error;
		auto file = CFileUtils::OpenFile(source.c_str(), DiskFileMode::Read);
		if (!file.IsValid()) return WorldFileMatch::Error;
		const auto match = WorldFileComparison::Compare(target, &file, nullptr, sourceBytes, targetBytes);
		return CFileUtils::CloseFile(file) ? match : WorldFileMatch::Error;
	}
}
