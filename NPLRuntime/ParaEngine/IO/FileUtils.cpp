
//-----------------------------------------------------------------------------
// Class: FileUtil
// Authors:	Li,Xizhi
// Emails:	LiXizhi@yeah.net
// Date:	2005.4, 2014.8
// Desc: file platform related API and helper functions
// three sets of API: 1. native win32  2. boost  3. cocos2dx
//-----------------------------------------------------------------------------
#include "ParaEngine.h"
#include "FileUtils.h"
#include "WorldSaveTransaction.h"
#include "WorldFileList.h"
#include "StringHelper.h"
#include "Framework/FileSystem/ParaFileUtils.h"
#include "ZipWriter.h"
#include <cerrno>
#include <climits>
#include <initializer_list>
#include <time.h>
#include <sys/stat.h>

#ifdef WIN32
#include "WindowsLongPath.h"
#include <direct.h>
#include <windows.h>
#include <memory>
#include <io.h>
#include <sys/locking.h>
#include <sys/utime.h>
#include <fcntl.h>
#define lfs_setmode(L,file,m)   ((void)L, _setmode(_fileno(file), m))
#define STAT_STRUCT struct _stati64
#define STAT_FUNC _stati64
#define LSTAT_FUNC STAT_FUNC

#ifndef S_ISDIR
#define S_ISDIR(mode)  (mode&_S_IFDIR)
#endif
#ifndef S_ISREG
#define S_ISREG(mode)  (mode&_S_IFREG)
#endif
#ifndef S_ISLNK
#define S_ISLNK(mode)  (0)
#endif
#ifndef S_ISSOCK
#define S_ISSOCK(mode)  (0)
#endif
#ifndef S_ISFIFO
#define S_ISFIFO(mode)  (0)
#endif
#ifndef S_ISCHR
#define S_ISCHR(mode)  (mode&_S_IFCHR)
#endif
#ifndef S_ISBLK
#define S_ISBLK(mode)  (0)
#endif

#else
#include <unistd.h>
#include <dirent.h>
#include <fcntl.h>
#include <sys/types.h>
#include <utime.h>
#define _O_TEXT               0
#define _O_BINARY             0
#define lfs_setmode(L,file,m)   0
#define STAT_STRUCT struct stat
#define STAT_FUNC stat
#define LSTAT_FUNC lstat
#endif

#ifdef NPLRUNTIME_STATICLIB
 	#ifndef USE_BOOST_FILE_API
		#define USE_BOOST_FILE_API
	#endif
#endif

#if defined(PARAENGINE_SERVER) && !defined(WIN32)
	// the following macro fixed a linking bug if boost lib is not compiled with C++11
	#define BOOST_NO_CXX11_SCOPED_ENUMS
#endif
#include <boost/system/config.hpp>
#include <boost/system/system_error.hpp>
#include <boost/system/error_code.hpp>
#include <boost/filesystem.hpp>
#include <boost/filesystem/operations.hpp>
#include <boost/filesystem/path.hpp>
#include <boost/filesystem/fstream.hpp>
#include <iostream>

namespace fs = boost::filesystem;
#define BOOST_FILESYSTEM_NO_DEPRECATED


std::map<std::string, ParaEngine::CFileUtils::EmbeddedResource> ParaEngine::CFileUtils::s_all_resources;

namespace ParaEngine
{
	std::string ParaEngine::CFileUtils::s_writepath;

#define CHECK_BIT(x,y) (((x)&(y))>0)

	/**
	A FILETIME is defined as : Contains a 64-bit value representing the number of 100-nanosecond intervals since January 1, 1601 (UTC).
	*/
	void TimetToFileTime(const std::time_t& t, FILETIME* pft)
	{
		// Microseconds between 1601-01-01 00:00:00 UTC and 1970-01-01 00:00:00 UTC
		int64_t ll = static_cast<int64_t>(t) * 10000000 + 116444736000000000;
		pft->dwLowDateTime = (DWORD)ll;
		pft->dwHighDateTime = ll >> 32;
	}

	/**
	A FILETIME is defined as : Contains a 64-bit value representing the number of 100-nanosecond intervals since January 1, 1601 (UTC).
	time_t is an integral value holding the number of seconds (not counting leap seconds) since 00:00, Jan 1 1970 UTC, corresponding to POSIX time
	*/
	time_t FileTimeToTimet(const FILETIME& ft)
	{
		// Microseconds between 1601-01-01 00:00:00 UTC and 1970-01-01 00:00:00 UTC
		static const uint64_t EPOCH_DIFFERENCE_MICROS = 11644473600000000ull;

		// First convert 100-ns intervals to microseconds, then adjust for the
		// epoch difference
		uint64_t total_us = (((uint64_t)ft.dwHighDateTime << 32) | (uint64_t)ft.dwLowDateTime) / 10;
		total_us -= EPOCH_DIFFERENCE_MICROS;
		return (time_t)(total_us / 1000000);
	}
}

ParaEngine::CParaFileInfo::CParaFileInfo() 
	: m_mode(ParaEngine::CParaFileInfo::ModeNoneExist), m_dwFileSize(0), m_dwFileAttributes(0), m_ftLastWriteTime(0), m_ftCreationTime(0), m_ftLastAccessTime(0)
{
}

void ParaEngine::CFileUtils::MakeFileNameFromRelativePath(char * output, const char* filename, const char* relativePath)
{
	int nLastSlash = -1;
	if (relativePath != NULL)
	{
		char c;
		for (int i = 0; (c = relativePath[i]) != '\0' && i < MAX_PATH_LENGTH; i++)
		{
			output[i] = c;
			if ((c == '/') || (c == '\\'))
				nLastSlash = i;
		}
	}
	if (filename != 0 && filename[0] != '\0')
	{
		strncpy(output + nLastSlash + 1, filename, MAX_PATH_LENGTH - nLastSlash - 1);
	}
	else
	{
		output[nLastSlash + 1] = '\0';
	}
}

#ifdef WIN32
namespace
{
	using ParaEngine::CFileUtils;

	const std::string& InstallRoot()
	{
		static const std::string initial = CFileUtils::GetInitialDirectory();
		return initial;
	}

	bool SeparateUserRoot()
	{
		// Both directories are absolute, canonical and have a trailing slash.
		// SetWritablePath can change between calls, including in tests.
		const auto& initial = InstallRoot();
		const auto& root = CFileUtils::GetWritablePath();
		return !root.empty() && _stricmp(root.c_str(), initial.c_str()) != 0;
	}

	std::wstring NativePath(const std::string& path)
	{
#ifdef DEFAULT_FILE_ENCODING
		return ParaEngine::StringHelper::MultiByteToWideChar(path.c_str(), DEFAULT_FILE_ENCODING);
#else
		return fs::path(path).wstring();
#endif
	}

	bool ValidUserName(const std::string& name)
	{
		return !name.empty() && name.back() != ' ' && name.back() != '.' && name.find_first_of(":*?") == std::string::npos;
	}

	bool HasExtension(const std::string& name, std::initializer_list<const char*> extensions)
	{
		const auto dot = name.find_last_of('.');
		if (dot != std::string::npos)
			for (const auto* ext : extensions)
				if (!_stricmp(name.c_str() + dot, ext)) return true;
		return false;
	}

	bool WorldSourceName(const std::string& name)
	{
		return HasExtension(name, { ".lua", ".luac", ".npl", ".js", ".fx", ".fxh", ".hlsl",
			".glsl", ".vert", ".frag", ".cso", ".pfxz", ".spv" });
	}

	bool ProgramName(const std::string& name)
	{
		return HasExtension(name, { ".dll", ".exe", ".com", ".bat", ".cmd", ".ps1", ".vbs" });
	}

	// A literal tilde is valid in a world name. Never use a DOS short name
	// (e.g. a truncated shader extension) to bypass the asset lookup policy.
	bool LiteralWorldName(const std::string& relative, const std::string& name)
	{
		const auto full = ParaEngine::WindowsLongPath(NativePath(CFileUtils::GetWritablePath() + relative));
		WIN32_FIND_DATAW data{};
		const HANDLE handle = FindFirstFileW(full.c_str(), &data);
		if (handle == INVALID_HANDLE_VALUE)
		{
			const auto error = GetLastError();
			return error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND;
		}
		FindClose(handle);
		return CompareStringOrdinal(NativePath(name).c_str(), -1, data.cFileName, -1, TRUE) == CSTR_EQUAL;
	}

	enum class Lookup { Asset, WorldData, Mask };

	// Only the data subtree may shadow the installed copy.
	std::string UserDataPath(const char* filename, Lookup mode = Lookup::Asset)
	{
		if (!filename || !*filename || *filename == '/' || *filename == '\\' || !SeparateUserRoot())
			return {};
		std::string path(filename);
		std::replace(path.begin(), path.end(), '\\', '/');
		std::string normalized;
		bool world = false;
		for (size_t pos = 0; pos < path.size();)
		{
			const auto end = path.find('/', pos);
			const auto name = path.substr(pos, end - pos);
			pos = end == std::string::npos ? path.size() : end + 1;
			if (name.empty() || name == ".")
				continue;
			if (!ValidUserName(name)) return {}; // Includes '..' and its Win32 aliases.
			if (mode != Lookup::Mask)
			{
				if (ProgramName(name))
				{
					if (end == std::string::npos) return {};
					// A trailing slash or "/." is stripped below. Only a real directory may use this spelling.
					if (path.find_first_not_of("/.", end) == std::string::npos)
					{
						const auto dir = NativePath(CFileUtils::GetWritablePath() + normalized + "/" + name);
						const DWORD attr = GetFileAttributesW(ParaEngine::WindowsLongPath(dir).c_str());
						if (attr == INVALID_FILE_ATTRIBUTES || !(attr & FILE_ATTRIBUTE_DIRECTORY)) return {};
					}
				}
				if (WorldSourceName(name) && !(world && mode == Lookup::WorldData && end == std::string::npos)) return {};
				if (!world && (!_stricmp(name.c_str(), "windows-update.xml") || name.find('~') != std::string::npos)) return {};
			}
			if (normalized.empty())
			{
				world = !_stricmp(name.c_str(), "worlds");
				if (!world && _stricmp(name.c_str(), "config") &&
					_stricmp(name.c_str(), "temp") && _stricmp(name.c_str(), "database") &&
					_stricmp(name.c_str(), "userdata") && _stricmp(name.c_str(), "log.txt"))
					return {};
			}
			else
				normalized += '/';
			normalized += name;
			if (mode != Lookup::Mask && world && name.find('~') != std::string::npos && !LiteralWorldName(normalized, name))
				return {};
		}
		return normalized;
	}

	bool MissingError(DWORD error)
	{
		return error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND;
	}

	bool WorldPath(const std::string& relative)
	{
		return !_strnicmp(relative.c_str(), "worlds/", 7);
	}

	// Deletion in a split install must survive a restart without touching the
	// installation. Keep masks outside worlds, so a new world of the same name
	// can use its own files without inheriting stale regions from the old one.
	std::wstring WorldMasks()
	{
		return ParaEngine::WindowsLongPath(NativePath(CFileUtils::GetWritablePath() + ".pe-removed"), true);
	}

	bool WorldRemoved(const std::string& relative)
	{
		if (!WorldPath(relative)) return false;
		auto path = WorldMasks();
		for (const auto& part : fs::path(NativePath(relative)))
		{
			path += L"\\" + part.native();
			const DWORD attr = GetFileAttributesW((path + L"\\.deleted").c_str());
			if (attr != INVALID_FILE_ATTRIBUTES && !(attr & FILE_ATTRIBUTE_DIRECTORY)) return true;
			if (attr == INVALID_FILE_ATTRIBUTES && GetLastError() == ERROR_PATH_NOT_FOUND) break;
		}
		return false;
	}

	bool MarkRemoved(const std::string& relative, std::wstring& marker)
	{
		auto path = WorldMasks();
		auto ensure = [](const std::wstring& dir) {
			if (!CreateDirectoryW(dir.c_str(), nullptr) && GetLastError() != ERROR_ALREADY_EXISTS) return false;
			const DWORD attr = GetFileAttributesW(dir.c_str());
			return attr != INVALID_FILE_ATTRIBUTES && (attr & FILE_ATTRIBUTE_DIRECTORY) && !(attr & FILE_ATTRIBUTE_REPARSE_POINT);
		};
		if (!ensure(path)) return false;
		for (const auto& part : fs::path(NativePath(relative)))
		{
			path += L"\\" + part.native();
			if (!ensure(path)) return false;
		}
		marker = path + L"\\.deleted";
		HANDLE handle = CreateFileW(marker.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
		return handle != INVALID_HANDLE_VALUE && CloseHandle(handle);
	}

	std::string UserReadPath(const char* filename, bool& removed, Lookup mode = Lookup::Asset)
	{
		const auto normalized = UserDataPath(filename, mode);
		removed = false;
		if (normalized.empty())
		{
			// A masked directory also hides its installed scripts. Their user
			// copies remain invisible to normal asset and module resolution.
			removed = WorldRemoved(UserDataPath(filename, Lookup::Mask));
			return {};
		}
		const auto& root = CFileUtils::GetWritablePath();
		std::string candidate = root + normalized;
		// Check the leaf first. Most misses only cost one extra probe. Do not
		// follow junctions/symlinks from the user directory into another tree.
		for (std::string current = candidate; current.size() > root.size();)
		{
#ifdef DEFAULT_FILE_ENCODING
			const auto path = ParaEngine::WindowsLongPath(ParaEngine::StringHelper::MultiByteToWideChar(current.c_str(), DEFAULT_FILE_ENCODING));
			const DWORD attr = GetFileAttributesW(path.c_str());
#else
			const DWORD attr = GetFileAttributesA(current.c_str());
#endif
			if (attr == INVALID_FILE_ATTRIBUTES || (attr & FILE_ATTRIBUTE_REPARSE_POINT))
			{
				// A denied or inaccessible profile file must not silently
				// substitute the older installed terrain.
				const bool blocked = attr == INVALID_FILE_ATTRIBUTES && !MissingError(GetLastError());
				removed = (blocked && WorldPath(normalized)) || WorldRemoved(normalized);
				return {};
			}
			const auto slash = current.find_last_of("/\\");
			if (slash == std::string::npos) break;
			current.resize(slash);
		}
		return candidate;
	}

	// Relative mutations must reach the same tree as OpenFile(Write), even
	// when a same-named file exists under the read-only installation.
	std::string WriteTarget(const std::string& filename)
	{
		if (filename.empty() || CFileUtils::IsAbsolutePath(filename) || !SeparateUserRoot()) return filename;
		return CFileUtils::GetWritableFullPathForFilename(filename);
	}

	int DeleteWorldEntry(const char* filename, bool directory)
	{
		const auto relative = UserDataPath(filename, Lookup::WorldData);
		if (directory && WorldPath(relative))
		{
			const std::string raw(filename);
			const auto last = raw.find_last_not_of("/\\");
			if (last == raw.npos || raw[last] == '.' || raw[last] == ' ') return 0;
		}
		const auto target = CFileUtils::IsAbsolutePath(filename) ? std::string(filename) :
			CFileUtils::GetWritableFullPathForFilename(filename);
		auto erase = [&]() {
			auto* files = ParaEngine::CParaFileUtils::GetInstance();
			return directory ? files->DeleteDirectory(target) : int(files->Delete(target));
		};
		if (!WorldPath(relative) || WorldRemoved(relative)) return erase();
		const auto installed = ParaEngine::WindowsLongPath(NativePath(InstallRoot() + relative));
		const DWORD original = GetFileAttributesW(installed.c_str());
		if (original == INVALID_FILE_ATTRIBUTES) return MissingError(GetLastError()) ? erase() : 0;
		if ((original & FILE_ATTRIBUTE_REPARSE_POINT) || bool(original & FILE_ATTRIBUTE_DIRECTORY) != directory) return 0;

		// A mask lives outside the world journal. Never create one as a
		// side-effect of a transaction that can still roll back.
#ifdef PE_HAS_WORLD_SAVE_TRANSACTION
		if (ParaEngine::WorldSaveTransaction::Active()) return 0;
#endif
		bool removed;
		const bool copy = !UserReadPath(filename, removed, Lookup::WorldData).empty();
		if (!copy)
		{
			const auto local = ParaEngine::WindowsLongPath(NativePath(CFileUtils::GetWritablePath() + relative));
			if (GetFileAttributesW(local.c_str()) != INVALID_FILE_ATTRIBUTES || !MissingError(GetLastError())) return 0;
		}
		std::wstring marker;
		if (!MarkRemoved(relative, marker)) return 0;
		if (!copy) return 1;
		const int result = erase();
		if (!result) ::DeleteFileW(marker.c_str());
		return result;
	}

	// First append/update must retain installed bytes. Publish a complete
	// copy without replacing a concurrent writer's file. Never seed downloads.
	bool SeedUserData(const char* filename, const std::string& target)
	{
		const auto relative = UserDataPath(filename, Lookup::WorldData);
		if (relative.empty() || !_strnicmp(relative.c_str(), "temp/", 5) ||
			CFileUtils::FileExistRaw(target.c_str()) || !CFileUtils::FileExistRaw(relative.c_str()) || WorldRemoved(relative))
			return true;
		if (!CFileUtils::MakeDirectoryFromFilePath(target.c_str())) return false;
		const auto finalPath = ParaEngine::WindowsLongPath(NativePath(target));
		const auto scratch = ParaEngine::WindowsLongPath(finalPath + L".copy-" + std::to_wstring(GetCurrentProcessId()) +
			L"-" + std::to_wstring(GetCurrentThreadId()) + L"-" + std::to_wstring(GetTickCount64()));
		if (!::CopyFileW(ParaEngine::WindowsLongPath(NativePath(relative)).c_str(), scratch.c_str(), TRUE)) return false;
		if (::SetFileAttributesW(scratch.c_str(), FILE_ATTRIBUTE_NORMAL) &&
			::MoveFileExW(scratch.c_str(), finalPath.c_str(), 0)) return true;
		const auto err = GetLastError();
		::DeleteFileW(scratch.c_str());
		return err == ERROR_ALREADY_EXISTS || err == ERROR_FILE_EXISTS;
	}
}
#endif

bool ParaEngine::CFileUtils::FileExist(const char* filename)
{
	return FileExist2(filename, nullptr);
}

bool ParaEngine::CFileUtils::FileExist2(const char * filename, std::string * pDiskFile)
{
#ifdef WIN32
	bool removed;
	const auto user = UserReadPath(filename, removed);
	if (removed) return false;
	if (!user.empty())
	{
		if (pDiskFile) *pDiskFile = user;
		return true;
	}
#endif
	if (FileExistRaw(filename))
	{
		if (pDiskFile)
			*pDiskFile = filename;
		return true;
	}
	else
	{
		if (!CParaFile::GetDevDirectory().empty())
		{
			if (filename[0] != '\0' && filename[1] != ':')
			{
				std::string sAbsFilePath = CParaFile::GetDevDirectory() + filename;
				if (FileExistRaw(sAbsFilePath.c_str()))
				{
					if (pDiskFile)
						*pDiskFile = sAbsFilePath;
					return true;
				}
			}
		}
	}
	return false;
}

bool ParaEngine::CFileUtils::IsAbsolutePath(const std::string& filename)
{
	return CParaFileUtils::GetInstance()->IsAbsolutePath(filename);
}

void ParaEngine::CFileUtils::TrimString(std::string & str)
{
	int nLast = (int)str.size() - 1;
	int nTo = nLast;
	for (; nTo >= 0 && str[nTo] == ' '; --nTo)
	{
	}
	int nFrom = 0;
	for (; nFrom <= nLast && str[nFrom] == ' '; ++nFrom)
	{
	}

	if (nFrom == 0 && nTo == nLast)
		return;
	else
	{
		str = str.substr(nFrom, nTo - nFrom + 1);
	}
}

bool ParaEngine::CFileUtils::CopyFile(const char* src, const char* dest, bool bOverride)
{
#ifdef PE_HAS_WORLD_SAVE_TRANSACTION
	if (WorldSaveTransaction::HasReservations() && !WorldSaveTransaction::Protect(dest)) return false;
#endif
	if (!bOverride)
	{
		if (FileExist(dest)) return false;
#ifdef WIN32
		// NPL and shader files are deliberately absent from the asset overlay.
		if (!WorldSourcePath(dest).empty()) return false;
#endif
	}
	CParaFile fileFrom;
	fileFrom.OpenAssetFile(src);
	if (!fileFrom.isEof())
	{
		CParaFile fileTo;
		const auto size = fileFrom.getSize();
		if (size <= INT_MAX && fileTo.CreateNewFile(dest))
		{
			const bool complete = fileTo.write(fileFrom.getBuffer(), (int)size) == (int)size;

			//try to restore timestamp of the file
			if(fileFrom.GetLastModifiedTime()>0)
				fileTo.WriteLastModifiedTime(fileFrom.GetLastModifiedTime());
			return fileTo.CloseChecked() && complete;
		}
	}
	else
	{
#ifdef WIN32
		bool removed;
		const auto source = UserReadPath(src, removed);
		if (removed) return false;
		const auto input = source.empty() ? std::string(src) : source;
		if (!FileExistRaw(input.c_str())) return false;
		return CParaFileUtils::GetInstance()->Copy(input, WriteTarget(dest), bOverride);
#else
		return CParaFileUtils::GetInstance()->Copy(src, dest, bOverride);
#endif
	}
	return false;
}

bool ParaEngine::CFileUtils::MoveFile(const char* src, const char* dest)
{
#ifdef PE_HAS_WORLD_SAVE_TRANSACTION
	if (WorldSaveTransaction::HasReservations() && (!WorldSaveTransaction::Protect(src) || !WorldSaveTransaction::Protect(dest))) return false;
#endif
#ifdef WIN32
	return CParaFileUtils::GetInstance()->Move(WriteTarget(src), WriteTarget(dest));
#else
	return CParaFileUtils::GetInstance()->Move(src, dest);
#endif
}

bool ParaEngine::CFileUtils::MakeDirectoryFromFilePath(const char * filename)
{
#ifdef WIN32
	return CParaFileUtils::GetInstance()->MakeDirectoryFromFilePath(WriteTarget(filename));
#else
	return CParaFileUtils::GetInstance()->MakeDirectoryFromFilePath(filename);
#endif
}

std::string ParaEngine::CFileUtils::GetFileName(const std::string& sfilename)
{
	for (int i = (int)sfilename.size() - 1; i >= 0; --i)
	{
		if (sfilename[i] == '/' || sfilename[i] == '\\')
		{
			int nCount = (int)sfilename.size() - i - 1;
			if (nCount > 0)
				return sfilename.substr(i + 1, nCount);
			else
				return "";
		}
	}
	return sfilename;
}

std::string ParaEngine::CFileUtils::GetParentDirectoryFromPath(const std::string& sfilename, int nParentCounts)
{
	int nSlashCount = 0;
	int i;
	for (i = (int)sfilename.size() - 1; i >= 0; --i)
	{
		if (sfilename[i] == '\\' || sfilename[i] == '/')
		{
			if (nSlashCount >= nParentCounts)
			{
				return sfilename.substr(0, i + 1);
			}
			else
				nSlashCount++;
		}
	}
	return "";
}

bool ParaEngine::CFileUtils::SaveBufferToFile(const string& filename, bool bReplace, char* buffer, DWORD nBufSize)
{
#ifdef PE_HAS_WORLD_SAVE_TRANSACTION
	if (WorldSaveTransaction::HasReservations() && (!WorldSaveTransaction::Protect(filename))) return false;
#endif
#ifdef WIN32
	return CParaFileUtils::GetInstance()->SaveBufferToFile(WriteTarget(filename), bReplace, buffer, nBufSize);
#else
	return CParaFileUtils::GetInstance()->SaveBufferToFile(filename, bReplace, buffer, nBufSize);
#endif
}

bool ParaEngine::CFileUtils::DeleteFile(const char* filename)
{
#ifdef WIN32
	if (!filename || !*filename) return false;
#endif
#ifdef PE_HAS_WORLD_SAVE_TRANSACTION
	if (WorldSaveTransaction::HasReservations() && (!WorldSaveTransaction::Protect(filename))) return false;
#endif
#ifdef WIN32
	return DeleteWorldEntry(filename, false) > 0;
#else
	return CParaFileUtils::GetInstance()->Delete(filename);
#endif
}

int ParaEngine::CFileUtils::DeleteDirectory(const char* filename)
{
#ifdef WIN32
	if (!filename || !*filename) return 0;
#endif
#ifdef PE_HAS_WORLD_SAVE_TRANSACTION
	// Directory removal would bypass the per-file journal. A protected
	// directory is rejected by Capture and the outer save must roll back.
	if (WorldSaveTransaction::HasReservations() && !WorldSaveTransaction::Protect(filename)) return 0;
#endif
#ifdef WIN32
	return DeleteWorldEntry(filename, true);
#else
	return CParaFileUtils::GetInstance()->DeleteDirectory(filename);
#endif
}

int ParaEngine::CFileUtils::DeleteFiles(const std::string& sFilePattern, bool bSecureFolderOnly /*= true*/, int nSubFolderCount)
{
	if (bSecureFolderOnly)
	{
		if (!CParaFile::IsWritablePath(sFilePattern, false))
		{
			OUTPUT_LOG("security alert: some one is telling the engine to delete a file %s which is not allowed\r\n", sFilePattern.c_str());
			return 0;
		}
	}

#ifdef WIN32
	// Win32 file patterns apply to the final component only. Recursion is
	// requested explicitly by a directory path with a trailing separator.
	if (sFilePattern.empty() || sFilePattern.find('\0') != std::string::npos) return 0;
	// Drive-relative patterns (D:*.tmp) could enumerate on one drive and
	// subsequently resolve the matched names against another.
	if (sFilePattern.size() >= 2 && sFilePattern[1] == ':' &&
		(sFilePattern.size() == 2 || (sFilePattern[2] != '/' && sFilePattern[2] != '\\'))) return 0;
	const auto path = IsAbsolutePath(sFilePattern) ? sFilePattern : GetWritableFullPathForFilename(sFilePattern);
	if (path.back() == '/' || path.back() == '\\')
		return CFileUtils::DeleteDirectory(sFilePattern.c_str()) > 0 ? 1 : 0;

	const auto pattern = GetFileName(path);
	const bool wildcard = pattern.find_first_of("*?") != std::string::npos;
	if (pattern.empty() || pattern.back() == ' ' || (!wildcard && pattern.back() == '.')) return 0;
	const auto nativePattern = WindowsLongPath(NativePath(path));
	WIN32_FIND_DATAW data{};
	HANDLE handle = ::FindFirstFileW(nativePattern.c_str(), &data);
	if (handle == INVALID_HANDLE_VALUE)
	{
		if (!wildcard && MissingError(GetLastError()) && WorldPath(UserDataPath(sFilePattern.c_str())))
			return CFileUtils::DeleteFile(sFilePattern.c_str()) ? 1 : 0;
		return 0;
	}
	std::unique_ptr<void, decltype(&::FindClose)> search(handle, &::FindClose);
	if (!wildcard)
	{
		// Keep native case matching but reject trailing-dot and short-name
		// aliases. Never turn a file removal into a directory removal.
		if ((data.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_READONLY)) ||
			::CompareStringOrdinal(NativePath(pattern).c_str(), -1, data.cFileName, -1, TRUE) != CSTR_EQUAL)
			return 0;
		search.reset();
		return CFileUtils::DeleteFile(sFilePattern.c_str()) ? 1 : 0;
	}

	// Collect matches before mutating the directory. Route each deletion
	// through DeleteFile so an active world save can journal it.
	std::vector<std::string> matches;
	do
	{
		if (data.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_READONLY)) continue;
#ifdef DEFAULT_FILE_ENCODING
		const std::string name = StringHelper::WideCharToMultiByte(data.cFileName, DEFAULT_FILE_ENCODING);
#else
		const std::string name = fs::path(data.cFileName).string();
#endif
		// A normal Win32 delete trims trailing dots and spaces. Do not
		// resolve such an entry to a different file with a similar name.
		if (!name.empty() && name.back() != '.' && name.back() != ' ' && NativePath(name) == data.cFileName)
			matches.push_back(name);
	} while (::FindNextFileW(handle, &data));
	if (::GetLastError() != ERROR_NO_MORE_FILES) return 0;
	search.reset();

	int count = 0;
	const auto parent = GetParentDirectoryFromPath(path);
	for (const auto& name : matches)
		if (CFileUtils::DeleteFile((parent + name).c_str())) ++count;
	return count;
#else
	// search in writable disk files
	int nCount = 0;
	std::string sRootPath = GetParentDirectoryFromPath(sFilePattern);
	std::string sPattern = GetFileName(sFilePattern);
	sRootPath = GetWritableFullPathForFilename(sRootPath);
	std::string sFullPattern = GetWritableFullPathForFilename(sFilePattern);
	boost::system::error_code err_code;
	const auto& sFullPattern16 = sFullPattern;
	if (fs::is_directory(sFullPattern16, err_code))
	{
		nCount = CFileUtils::DeleteDirectory(sFullPattern.c_str());
	}
	else
	{
		CSearchResult result;
		result.InitSearch(sRootPath, 0, 10000, 0);
		FindDiskFiles(result, result.GetRootPath(), sPattern, nSubFolderCount);

		nCount = result.GetNumOfResult();
		for (int i = 0; i < nCount; ++i)
		{
			const CFileFindData* pFileDesc = result.GetItemData(i);
			if (pFileDesc)
			{
				std::string sFilePath = sRootPath + result.GetItem(i);
				CFileUtils::DeleteFile(sFilePath.c_str());
			}
		}
		OUTPUT_LOG("%d files removed from directory %s\n", nCount, sFilePattern.c_str());
	}
	return nCount;
#endif
}

namespace ParaEngine
{
	bool _GetFileInfo_(const char* filename, CParaFileInfo& fileInfo)
	{
		STAT_STRUCT info;
#ifdef WIN32
		const auto filename16 = WindowsLongPath(NativePath(filename));
		if (_wstati64(filename16.c_str(), &info)) {
			// file not found
			return false;
		}
#else
		if (STAT_FUNC(filename, &info)) {
			// file not found
			return false;
		}
#endif
		auto mode = info.st_mode;
		if (S_ISREG(mode))
			fileInfo.m_mode = CParaFileInfo::ModeFile;
		else if (S_ISDIR(mode))
			fileInfo.m_mode = CParaFileInfo::ModeDirectory;
		else if (S_ISLNK(mode))
			fileInfo.m_mode = CParaFileInfo::ModeLink;
		else if (S_ISSOCK(mode))
			fileInfo.m_mode = CParaFileInfo::ModeSocket;
		else if (S_ISFIFO(mode))
			fileInfo.m_mode = CParaFileInfo::ModeNamedPipe;
		else if (S_ISCHR(mode))
			fileInfo.m_mode = CParaFileInfo::ModeCharDevice;
		else if (S_ISBLK(mode))
			fileInfo.m_mode = CParaFileInfo::ModeBlockDevice;
		else
			fileInfo.m_mode = CParaFileInfo::ModeOther;

		fileInfo.m_ftLastWriteTime = info.st_mtime;
#if defined(__APPLE__)
		fileInfo.m_ftCreationTime = info.st_birthtimespec.tv_sec;
#else
		fileInfo.m_ftCreationTime = info.st_ctime;
#endif
		fileInfo.m_ftLastAccessTime = info.st_atime;
		fileInfo.m_dwFileSize = (DWORD)info.st_size;
		fileInfo.m_dwFileAttributes = (DWORD)info.st_mode;
		return true;
	}
}

bool ParaEngine::CFileUtils::GetFileInfo(const char* filename, CParaFileInfo& fileInfo)
{
#ifdef WIN32
	bool removed;
	const auto user = UserReadPath(filename, removed);
	if (removed) return false;
	if (!user.empty())
	{
		if (!_GetFileInfo_(user.c_str(), fileInfo)) return false;
		fileInfo.m_sFullpath = user;
		return true;
	}
#endif
	if (!CParaFile::GetDevDirectory().empty())
	{
		std::string sAbsFilePath = CParaFile::GetDevDirectory() + filename;
		if (_GetFileInfo_(sAbsFilePath.c_str(), fileInfo))
		{
#ifdef WIN32
			fileInfo.m_sFullpath = sAbsFilePath;
#else
			fileInfo.m_dwFileAttributes = 0;
#endif
			return true;
		}
	}
	if (_GetFileInfo_(filename, fileInfo))
	{
		fileInfo.m_sFullpath = filename;
		return true;
	}
#if (PARA_TARGET_PLATFORM == PARA_PLATFORM_ANDROID)
	else if (!IsAbsolutePath(filename))
	{
		// we will also search in asset folder in APK file for android version only. 
		ParaEngine::IReadFile* pFile = CParaFileUtils::GetInstance()->OpenFileForRead(filename);
		if (pFile)
		{
			bool bExist = pFile->isOpen();
			if (bExist)
			{
				fileInfo.m_dwFileSize = pFile->getSize();
				fileInfo.m_mode = CParaFileInfo::ModeFileInZip;
			}
			SAFE_DELETE(pFile);
			return bExist;
		}
	}
#endif
	return false;
}

ParaEngine::FileData ParaEngine::CFileUtils::GetDataFromFile(const char* filename)
{
#ifdef WIN32
	bool removed;
	const auto user = UserReadPath(filename, removed);
	if (removed) return {};
	if (!user.empty())
		return CParaFileUtils::GetInstance()->GetDataFromFile(user);
#endif
	FileData data;
	if (!CParaFile::GetDevDirectory().empty() && !IsAbsolutePath(filename))
	{
		std::string devFilePath = CParaFile::GetDevDirectory() + filename;
		data = CParaFileUtils::GetInstance()->GetDataFromFile(devFilePath.c_str());
		if (data.isNull())
		{
			data = CParaFileUtils::GetInstance()->GetDataFromFile(filename);
		}
	}
	else 
	{
		data = CParaFileUtils::GetInstance()->GetDataFromFile(filename);
	}
	return data;
}

#ifdef WIN32
std::string ParaEngine::WorldSourcePath(const char* filename)
{
	if (!filename || !SeparateUserRoot()) return {};
	const auto* extension = strrchr(filename, '.');
	if (!extension || !WorldSourceName(extension)) return {};
	bool removed;
	return UserReadPath(filename, removed, Lookup::WorldData);
}
#endif

std::string ParaEngine::CFileUtils::GetStringFromFile(const std::string& filename)
{
	const auto* path = filename.c_str();
#ifdef WIN32
	const auto source = WorldSourcePath(path);
	if (!source.empty()) path = source.c_str();
#endif
	auto data = GetDataFromFile(path);
	if (data.isNull())
		return "";

	std::string ret((const char*)data.GetBytes());
	return ret;
}

ParaEngine::FileData ParaEngine::CFileUtils::GetResDataFromFile(const std::string& filename)
{
	FileData data;
	// always search for code embedded data first
	auto it = s_all_resources.find(filename);
	if (it != s_all_resources.end())
	{
		size_t nSize = (size_t)(it->second.size());
		char* buffer = (char*)(it->second.data());
		data.SetOwnBuffer(buffer, nSize);
		return data;
	}
	return data;
}

bool ParaEngine::CFileUtils::DoesResFileExist(const std::string& filename)
{
	FileData data = GetResDataFromFile(filename);
	if (!data.isNull())
	{
		data.ReleaseOwnership();
		return true;
	}
	return false;
}

void ParaEngine::CFileUtils::AddEmbeddedResource(const char* name, const char* buffer, size_t nSize)
{
	s_all_resources[name] = EmbeddedResource(buffer, nSize);
}

void RemoveDoubleSlashesInString(std::string& sFilePath)
{
	const char* path = sFilePath.c_str();
	char lastChar = *path;
	for (path++; (*path) != '\0'; ++path) {
		// path points to next char to read
		if (lastChar == *path && (lastChar == '\\' || lastChar == '/')) {
			// duplicate slash
			int nIndex = path - sFilePath.c_str();
			sFilePath.erase(nIndex, 1);
			path = sFilePath.c_str() + nIndex - 1;
		}
		lastChar = *path;
	}
}

std::string ParaEngine::CFileUtils::GetWritableFullPathForFilename(const std::string& filename)
{
	std::string sFilePath = filename;
	if (!IsAbsolutePath(sFilePath))
	{
		sFilePath = GetWritablePath() + sFilePath;
	}

	RemoveDoubleSlashesInString(sFilePath);

	return sFilePath;
}

std::string ParaEngine::CFileUtils::GetFullPathForFilename(const std::string &filename)
{
#ifdef WIN32
	bool removed;
	const auto user = UserReadPath(filename.c_str(), removed);
	if (removed) return {};
	if (!user.empty())
		return user;
#endif
	return CParaFileUtils::GetInstance()->GetFullPathForFilename(filename);
}

bool ParaEngine::CFileUtils::FileExistRaw(const char* filename)
{

	return CParaFileUtils::GetInstance()->Exists(filename);
}

bool ParaEngine::CFileUtils::IsDiskFileMissing(const char* filename)
{
	if (!filename || !*filename) return false;
#ifdef WIN32
	auto missing = [](const std::string& path) {
		const auto full = WindowsLongPath(NativePath(path));
		return !full.empty() && GetFileAttributesW(full.c_str()) == INVALID_FILE_ATTRIBUTES && MissingError(GetLastError());
	};
	const auto relative = UserDataPath(filename);
	if (!relative.empty() && !missing(GetWritablePath() + relative)) return false;
	if (WorldRemoved(relative)) return true;
	if (!relative.empty() && !missing(InstallRoot() + relative)) return false;
	if (!missing(filename)) return false;
	const auto& dev = CParaFile::GetDevDirectory();
	return dev.empty() || IsAbsolutePath(filename) || missing(dev + filename);
#else
	// A denied stat or an I/O error does not imply an uncreated region.
	auto missing = [](const std::string& path) {
		STAT_STRUCT info;
		return LSTAT_FUNC(path.c_str(), &info) != 0 && errno == ENOENT;
	};
	return !FileExist(filename) && missing(GetWritableFullPathForFilename(filename)) && missing(filename);
#endif
}

int ParaEngine::CFileUtils::GetFileSize(const char* sFilePath)
{
#ifdef WIN32
	bool removed;
	const auto user = UserReadPath(sFilePath, removed);
	if (removed) return 0;
	if (!user.empty()) sFilePath = user.c_str();
#endif
	int nResult = 0;
	try
	{
#ifdef WIN32
		const auto sFilePath16 = WindowsLongPath(NativePath(sFilePath));
#else 
		const auto& sFilePath16 = sFilePath;
#endif
		nResult = (int)fs::file_size(sFilePath16);
	}
	catch (...)
	{
		OUTPUT_LOG("error: failed to get file size of %s\n", sFilePath);
	}
	return nResult;
}

ParaEngine::FileHandle ParaEngine::CFileUtils::OpenFile(const char* filename, bool bRead /*= false*/, bool bWrite/*=true*/)
{
	return OpenFile(filename, !bWrite ? DiskFileMode::Read : bRead ? DiskFileMode::Update : DiskFileMode::Write);
}

ParaEngine::FileHandle ParaEngine::CFileUtils::OpenFile(const char* filename, DiskFileMode mode)
{
	const bool bWrite = mode != DiskFileMode::Read;
	std::string sFilePath;
	if (bWrite && !IsAbsolutePath(filename))
	{
#ifdef __EMSCRIPTEN__
		// 设置可写路径情况 排除 temp 目录
		if (strncmp(filename, "temp/", 5) != 0 && strncmp(filename, "/temp/", 6) != 0) sFilePath = GetWritablePath() + filename;
		else sFilePath = filename;
#else
		sFilePath = GetWritablePath() + filename;
#endif
	}
	else {
#ifdef WIN32
		if (!bWrite)
		{
			bool removed;
			sFilePath = UserReadPath(filename, removed);
			if (removed) return {};
		}
		if (sFilePath.empty())
#endif
		sFilePath = filename;
	}

#ifdef PE_HAS_WORLD_SAVE_TRANSACTION
	if (bWrite && WorldSaveTransaction::HasReservations() && !WorldSaveTransaction::Protect(sFilePath)) return FileHandle();
#endif
#ifdef WIN32
	if ((mode == DiskFileMode::Update || mode == DiskFileMode::Append) && !SeedUserData(filename, sFilePath))
	{
		OUTPUT_LOG("failed to copy installed data for update: %s\n", filename);
		return FileHandle();
	}
#endif
	const char* flags = mode == DiskFileMode::Read ? "rb" :
		mode == DiskFileMode::Write ? "wb" : mode == DiskFileMode::Truncate ? "w+b" :
		mode == DiskFileMode::Append ? "a+b" : "r+b";
#if WIN32 && defined(DEFAULT_FILE_ENCODING)
	const auto path = WindowsLongPath(NativePath(sFilePath));
	auto openStream = [&](const char* f) {
		const std::wstring wideFlags(f, f + strlen(f));
		return _wfopen(path.c_str(), wideFlags.c_str());
	};
#else
	auto openStream = [&](const char* f) { return fopen(sFilePath.c_str(), f); };
#endif
	FILE* pFile = openStream(flags);
	if (!pFile && bWrite && errno == ENOENT)
	{
		MakeDirectoryFromFilePath(sFilePath.c_str());
		// Never turn permission/sharing failures into truncation. If another writer
		// created the file after our first attempt, retry in non-truncating mode.
		pFile = openStream(mode == DiskFileMode::Update ? "w+bx" : flags);
		if (!pFile && mode == DiskFileMode::Update && errno == EEXIST)
			pFile = openStream(flags);
	}
	if (!pFile)
		OUTPUT_LOG("failed to open file: %s with mode %s (errno=%d)\n", sFilePath.c_str(), flags, errno);
	FileHandle fileHandle;
	fileHandle.m_pFile = pFile;
	return fileHandle;
}

bool ParaEngine::CFileUtils::SetFilePointer(FileHandle& fileHandle, int lDistanceToMove, int dwMoveMethod)
{
	if (fileHandle.IsValid())
	{
		if (dwMoveMethod == 0)
			dwMoveMethod = FILE_BEGIN;
		else if (dwMoveMethod == 1)
			dwMoveMethod = FILE_CURRENT;
		else if (dwMoveMethod == 2)
			dwMoveMethod = FILE_END;
		else
		{
			OUTPUT_LOG("error: unknown SetFilePointer() move method\r\n");
			return false;
		}
#ifdef WIN32
		return fseek(fileHandle.m_pFile, lDistanceToMove, dwMoveMethod) == 0 && !ferror(fileHandle.m_pFile);
#else
		return fseek(fileHandle.m_pFile, lDistanceToMove, dwMoveMethod) == 0;
#endif
	}
	return false;
}

int ParaEngine::CFileUtils::GetFilePosition(FileHandle& fileHandle)
{
	if (fileHandle.IsValid())
	{
		const auto pos = ftell(fileHandle.m_pFile);
		return pos >= 0 && pos <= INT_MAX ? static_cast<int>(pos) : -1;
	}
	return -1;
}

bool ParaEngine::CFileUtils::SetEndOfFile(FileHandle& fileHandle)
{
	if (!fileHandle.IsValid())
		return false;
	FILE* stream = fileHandle.m_pFile;
	// Synchronize buffered input as well as output before resizing the descriptor.
	if (fseek(stream, 0, SEEK_CUR) != 0 || !FlushFile(fileHandle))
		return false;
#ifdef WIN32
	const auto pos = _ftelli64(stream);
	return pos >= 0 && _chsize_s(_fileno(stream), pos) == 0 && _fseeki64(stream, pos, SEEK_SET) == 0;
#else
	const auto pos = ftello(stream);
	return pos >= 0 && ftruncate(fileno(stream), pos) == 0 && fseeko(stream, pos, SEEK_SET) == 0;
#endif
}

int ParaEngine::CFileUtils::WriteBytes(FileHandle& fileHandle, const void* src, int bytes)
{
	if (fileHandle.IsValid())
	{
		return (int)fwrite(src, 1, bytes, fileHandle.m_pFile);
	}
	return 0;
}

int ParaEngine::CFileUtils::ReadBytes(FileHandle& fileHandle, void* dest, int bytes)
{
	if (fileHandle.IsValid())
	{
		return (int)fread(dest, 1, bytes, fileHandle.m_pFile);		
	}
	return 0;
}

bool ParaEngine::CFileUtils::FlushFile(FileHandle& fileHandle)
{
	return fileHandle.IsValid() && fflush(fileHandle.m_pFile) == 0 && !ferror(fileHandle.m_pFile);
}

bool ParaEngine::CFileUtils::CloseFile(FileHandle& fileHandle)
{
	if (fileHandle.IsValid())
	{
		const bool ok = !ferror(fileHandle.m_pFile);
		const int result = fclose(fileHandle.m_pFile);
		fileHandle.m_pFile = nullptr;
		return result == 0 && ok;
	}
	return false;
}

const std::string& ParaEngine::CFileUtils::GetInitialDirectory()
{
	std::string sWorkingDir = CParaFileUtils::GetInstance()->GetInitialDirectory();
	static std::string sRootDir;
	sRootDir = "";
	CParaFile::ToCanonicalFilePath(sRootDir, sWorkingDir, false);
	if(sRootDir.size()>0 && (sRootDir[sRootDir.size()-1] != '/' && sRootDir[sRootDir.size()-1] != '\\'))
	{
		sRootDir += "/";
	}
	return sRootDir;
}

const std::string& ParaEngine::CFileUtils::GetExternalStoragePath()
{
	return CParaFileUtils::GetInstance()->GetExternalStoragePath();
}

const std::string& ParaEngine::CFileUtils::GetWritablePath()
{
#ifdef WIN32
	// The platform probes disk permissions once, even on concurrent reads.
	if (!s_writepath.empty()) return s_writepath;
	static const std::string root = CParaFileUtils::GetInstance()->GetWritablePath();
	return root;
#else
	if (s_writepath.empty())
	{
		s_writepath = CParaFileUtils::GetInstance()->GetWritablePath();
	}
	return s_writepath;
#endif
}

void ParaEngine::CFileUtils::SetWritablePath(const std::string& writable_path)
{
	if (s_writepath != writable_path)
	{
		s_writepath = writable_path;
		if (!writable_path.empty())
		{
			if (MakeDirectoryFromFilePath(writable_path.c_str()))
			{
				s_writepath = writable_path;
			}
			else
			{
				OUTPUT_LOG("warn: failed to set writable path to %s\n", writable_path.c_str());
			}
		}

		if (!s_writepath.empty())
		{
			char nLastChar = writable_path[writable_path.size() - 1];
			if (nLastChar != '/' && nLastChar != '\\')
			{
				s_writepath = s_writepath + "/";
			}
#ifdef WIN32
			CParaFile::ToCanonicalFilePath(s_writepath, s_writepath, false);
#else
			CParaFile::ToCanonicalFilePath(s_writepath, s_writepath);
#endif
		}
	}
}


// Size-only scans avoid a CSearchResult and an NPL table per entry.
// Only a split install needs names, and only for its writable layer.
struct WorldSizeCounter
{
	uint64_t bytes = 0;
#ifdef WIN32
	struct Less
	{
		bool operator()(const std::wstring& a, const std::wstring& b) const
		{
			return CompareStringOrdinal(a.c_str(), -1, b.c_str(), -1, TRUE) == CSTR_LESS_THAN;
		}
	};
	std::set<std::wstring, Less> overrides;
	size_t rootChars = 0;
#endif
	bool Add(const fs::path& file, bool userData)
	{
#ifdef WIN32
		if (userData || !overrides.empty())
		{
			const auto relative = file.native().substr(rootChars);
			if (userData) overrides.insert(relative);
			else if (overrides.count(relative)) return true;
		}
#endif
		const auto size = fs::file_size(file);
		if (size > (uint64_t(1) << 53) - bytes) return false;
		bytes += size;
		return true;
	}
};

static bool FindFiles_Recursive(ParaEngine::CSearchResult& result, fs::path rootPath, const std::string& reFilePattern, int nSubLevel,
	bool userData, bool strict = false, bool recursive = false, WorldSizeCounter* total = nullptr, const std::string& overlay = {})
{
	try
	{
		int nFileCount = 0;
#ifdef WIN32
		const bool masks = !userData && !overlay.empty() &&
			GetFileAttributesW((fs::path(WorldMasks()) / NativePath(overlay)).make_preferred().c_str()) != INVALID_FILE_ATTRIBUTES;
#endif

		fs::directory_iterator end_itr; // default construction yields past-the-end
		for (fs::directory_iterator iter(rootPath); iter != end_itr; ++iter)
		{
			//cellfy: file_attr is only marked with directory(16) and regular_file(32) for now
			DWORD file_attr = 0;
#if defined(WIN32) && defined(DEFAULT_FILE_ENCODING)
			std::wstring wEntryName = iter->path().filename().wstring();
			const char* pUtf8EntryName = ParaEngine::StringHelper::WideCharToMultiByte(wEntryName.c_str(), DEFAULT_FILE_ENCODING);
			std::string sEntryName = pUtf8EntryName ? pUtf8EntryName : "";
#else
			std::string sEntryName = iter->path().filename().string();
#endif
			// The terrain worker renames these files asynchronously. They are
			// never published, and may disappear before the first stat.
			if (strict && sEntryName.size() > 8 && sEntryName.compare(sEntryName.size() - 8, 8, ".writing") == 0 &&
				sEntryName.find(".raw.lod.") != std::string::npos)
				continue;
			bool physicalSource = false;
#ifdef WIN32
			if (masks && WorldRemoved(overlay + "/" + sEntryName)) continue;
			if ((strict || userData) && (!ValidUserName(sEntryName) || NativePath(sEntryName) != iter->path().filename().wstring() ||
				(GetFileAttributesW(iter->path().c_str()) & FILE_ATTRIBUTE_REPARSE_POINT)))
			{
				if (strict) return false;
				continue;
			}
			if (userData)
			{
				const bool world = WorldPath(overlay) || !_stricmp(overlay.c_str(), "worlds");
				if (world && ProgramName(sEntryName) && fs::is_regular_file(iter->status()))
				{
					// Count physical bytes without exposing an untrusted program
					// through the overlay or copying it into a world archive.
					if (total && !total->Add(iter->path(), true)) return false;
					if (strict && !total) OUTPUT_LOG("world scan skipped program file: %s\n", sEntryName.c_str());
					continue;
				}
				// Pin the actual profile file for backup and Save As without
				// enabling script or shader shadowing in the asset loader.
				physicalSource = world && WorldSourceName(sEntryName) && fs::is_regular_file(iter->status());
				if (!physicalSource && (WorldSourceName(sEntryName) ||
					(ProgramName(sEntryName) && !fs::is_directory(iter->status())) ||
					(!world && (sEntryName.find('~') != std::string::npos || !_stricmp(sEntryName.c_str(), "windows-update.xml")))))
				{
					if (strict) return false;
					continue;
				}
			}
#endif
			if (strict && fs::is_symlink(iter->symlink_status())) return false;
			if (fs::is_directory(iter->status()))
			{
				// Found directory;
				file_attr = 16;
				if (nSubLevel > 0)
				{
					const auto child = overlay.empty() ? std::string() : overlay + "/" + sEntryName;
					if (!FindFiles_Recursive(result, iter->path(), reFilePattern, nSubLevel - 1, userData, strict, recursive, total, child) && strict) return false;
				}
				if (strict && recursive && nSubLevel == 0) return false;
				if (total) continue;
				if (reFilePattern == "*." || reFilePattern == "*.*")
				{
					// both directory and sub directory files are turned. we will return directory in the end to allow recursive file deletion in a folder. 
					nFileCount++;
					auto lastWriteTime = fs::last_write_time(iter->path());
					FILETIME fileLastWriteTime;
					ParaEngine::TimetToFileTime(lastWriteTime, &fileLastWriteTime);

#if defined(WIN32) && defined(DEFAULT_FILE_ENCODING)
					const auto sFullPath16 = ParaEngine::WindowsPathWithoutPrefix(iter->path().native());
					const char* pUtf8Full = ParaEngine::StringHelper::WideCharToMultiByte(sFullPath16.c_str(), DEFAULT_FILE_ENCODING);
					std::string sFullPath = pUtf8Full ? pUtf8Full : "";
#else
					std::string sFullPath = iter->path().string();
#endif
#ifdef WIN32
					ParaEngine::CParaFile::ToCanonicalFilePath(sFullPath, sFullPath, false);
#endif

					if (!result.AddResult(sFullPath, 0, file_attr, &fileLastWriteTime, &fileLastWriteTime, &fileLastWriteTime))
						return false;
				}
				else if (ParaEngine::StringHelper::MatchWildcard(sEntryName, reFilePattern))
				{
					nFileCount++;
					auto lastWriteTime = fs::last_write_time(iter->path());
					FILETIME fileLastWriteTime;
					ParaEngine::TimetToFileTime(lastWriteTime, &fileLastWriteTime);
#if defined(WIN32) && defined(DEFAULT_FILE_ENCODING)
					const auto sFullPath16 = ParaEngine::WindowsPathWithoutPrefix(iter->path().native());
					const char* pUtf8Full = ParaEngine::StringHelper::WideCharToMultiByte(sFullPath16.c_str(), DEFAULT_FILE_ENCODING);
					std::string sFullPath = pUtf8Full ? pUtf8Full : "";
#else
					std::string sFullPath = iter->path().string();
#endif
#ifdef WIN32
					ParaEngine::CParaFile::ToCanonicalFilePath(sFullPath, sFullPath, false);
#endif

					if (!result.AddResult(sFullPath, 0, file_attr, &fileLastWriteTime, &fileLastWriteTime, &fileLastWriteTime))
						return false;
				}
			}
			else if (fs::is_regular_file(iter->status()))
			{
#ifdef WIN32
				// Do not add the installed script a second time under a case
				// variant. Save As would overwrite the just-copied edit.
				if (strict && !userData && WorldPath(overlay) && WorldSourceName(sEntryName) &&
					CFileUtils::FileExistRaw((CFileUtils::GetWritablePath() + overlay + "/" + sEntryName).c_str())) continue;
#endif
				if (total)
				{
					if (!total->Add(iter->path(), userData)) return false;
					continue;
				}
				file_attr = 32;
				if (ParaEngine::StringHelper::MatchWildcard(sEntryName, reFilePattern))
				{
					// Found file;
					nFileCount++;
					auto lastWriteTime = fs::last_write_time(iter->path());
					FILETIME fileLastWriteTime;
					ParaEngine::TimetToFileTime(lastWriteTime, &fileLastWriteTime);
#if defined(WIN32) && defined(DEFAULT_FILE_ENCODING)
					const auto sFullPath16 = ParaEngine::WindowsPathWithoutPrefix(iter->path().native());
					const char* pUtf8Full = ParaEngine::StringHelper::WideCharToMultiByte(sFullPath16.c_str(), DEFAULT_FILE_ENCODING);
					std::string sFullPath = pUtf8Full ? pUtf8Full : "";
#else
					std::string sFullPath = iter->path().string();
#endif
#ifdef WIN32
					ParaEngine::CParaFile::ToCanonicalFilePath(sFullPath, sFullPath, false);
#endif
					const auto size = fs::file_size(iter->path());
					if (strict && size > INT_MAX) return false;
					const int index = result.GetNumOfResult();
					if (!result.AddResult(sFullPath, (DWORD)size, file_attr, &fileLastWriteTime, &fileLastWriteTime, &fileLastWriteTime))
						return false;
					if (physicalSource && result.GetNumOfResult() > index) result.SetWorldSource(index, sFullPath);
				}
			}
			else if (strict) return false;
		}
	}
	catch (...) { return false; }
	return true;
}

static bool ScanWorldFiles(ParaEngine::CSearchResult& result, const std::string& directory, bool recursive,
	int maxFiles, WorldSizeCounter* total)
{
	using namespace ParaEngine;
	result.Release();
	if (directory.empty() || maxFiles <= 0) return false;
	std::string root = directory;
	if (root.back() != '/' && root.back() != '\\') root += '/';
	const int depth = recursive ? 64 : 0;
	result.InitSearch(root, depth, maxFiles, 0);
	bool found = false;
	auto scan = [&](const std::string& dir, bool userData, const std::string& overlay = {}) {
#ifdef WIN32
		fs::path path(WindowsLongPath(NativePath(dir), true));
		if (total) total->rootChars = path.native().size();
#else
		fs::path path(dir);
#endif
		// A trailing slash can make symlink_status follow a directory link.
		if (path.has_relative_path() && (path.filename().empty() || path.filename() == "."))
			path = path.parent_path();
		// A split world may have just one layer. Only an absent layer can
		// be skipped, never an inaccessible one or a link to another tree.
		const auto state = fs::symlink_status(path);
		if (!fs::exists(state)) return true;
		if (!fs::is_directory(state) || fs::is_symlink(state)) return false;
#ifdef WIN32
		const DWORD attrs = GetFileAttributesW(path.c_str());
		if (attrs == INVALID_FILE_ATTRIBUTES || (attrs & FILE_ATTRIBUTE_REPARSE_POINT)) return false;
		bool removed;
		if (userData && UserReadPath(overlay.c_str(), removed).empty()) return false;
#endif
		result.SetRootPath(dir);
		found = true;
		return FindFiles_Recursive(result, path, "*", depth, userData, true, recursive, total, overlay);
	};
	try
	{
		bool complete;
#ifdef WIN32
		if (recursive && !CFileUtils::IsAbsolutePath(root) && SeparateUserRoot())
		{
			const auto user = UserDataPath(root.c_str());
			if (user.empty()) return false;
			complete = scan(CFileUtils::GetWritableFullPathForFilename(user + "/"), true, user)
				&& (WorldRemoved(user) || scan(InstallRoot() + user + "/", false, user));
		}
		else
#endif
			complete = scan(CFileUtils::GetWritableFullPathForFilename(root), false);
		if (complete && found)
		{
			result.SetRootPath(root);
			return true;
		}
	}
	catch (...) {}
	result.Release();
	OUTPUT_LOG("incomplete world directory scan: %s\n", root.c_str());
	return false;
}

bool ParaEngine::ListWorldFiles(CSearchResult& result, const std::string& directory, bool recursive, int maxFiles)
{
	return ScanWorldFiles(result, directory, recursive, maxFiles, nullptr);
}

double ParaEngine::WorldSizeBytes(const std::string& directory)
{
	CSearchResult unused;
	WorldSizeCounter total;
	return ScanWorldFiles(unused, directory, true, INT_MAX, &total) ? static_cast<double>(total.bytes) : -1.;
}

double ParaEngine::WorldFreeBytes(const std::string& directory)
{
	if (directory.empty()) return -1.;
	try
	{
		const auto resolved = CFileUtils::GetWritableFullPathForFilename(directory);
#ifdef WIN32
		fs::path path(WindowsLongPath(NativePath(resolved)));
#else
		fs::path path(resolved);
#endif
		// A new Save As or autosave destination may not exist yet.
		while (!fs::exists(path))
		{
			const auto parent = path.parent_path();
			if (parent.empty() || parent == path) return -1.;
			path = parent;
		}
		if (!fs::is_directory(path)) return -1.;
#ifdef WIN32
		ULARGE_INTEGER available;
		if (!GetDiskFreeSpaceExW(path.c_str(), &available, nullptr, nullptr)) return -1.;
		return static_cast<double>(available.QuadPart);
#else
		const auto available = fs::space(path).available;
		return available == static_cast<decltype(available)>(-1) ? -1. : static_cast<double>(available);
#endif
	}
	catch (...) { return -1.; }
}

void ParaEngine::CFileUtils::FindDiskFiles(CSearchResult& result, const std::string& sRootPath, const std::string& sFilePattern, int nSubLevel)
{
	auto scan = [&](const std::string& path, bool userData, const std::string& overlay = {}) {
#if defined(WIN32) && defined(DEFAULT_FILE_ENCODING)
		fs::path rootPath(WindowsLongPath(NativePath(path), true));
#else
		fs::path rootPath(path);
#endif
		boost::system::error_code error;
		if (!fs::is_directory(rootPath, error))
			return;
#ifdef WIN32
		// Match the names produced by FindFiles_Recursive. WindowsLongPath
		// resolves dot segments, so the original path may no longer be a prefix.
#ifdef DEFAULT_FILE_ENCODING
		const auto root16 = WindowsPathWithoutPrefix(rootPath.native());
		std::string root = StringHelper::WideCharToMultiByte(root16.c_str(), DEFAULT_FILE_ENCODING);
#else
		std::string root = rootPath.string();
#endif
		CParaFile::ToCanonicalFilePath(root, root, false);
		if (root.empty()) return;
		if (root.back() != '/') root += '/';
		result.SetRootPath(root);
#else
		result.SetRootPath(path);
#endif
		FindFiles_Recursive(result, rootPath, sFilePattern, nSubLevel, userData, false, false, nullptr, overlay);
	};
#ifdef WIN32
	if (!IsAbsolutePath(sRootPath) && SeparateUserRoot())
	{
		// sRootPath may alias result.GetRootPath(). Add user entries first
		// so CSearchResult de-duplicates names and paginates the merged list.
		std::string relative = sRootPath;
		if (!relative.empty() && relative.back() != '/' && relative.back() != '\\')
			relative += '/';
		bool removed;
		const auto user = UserReadPath(relative.c_str(), removed);
		const auto overlay = UserDataPath(relative.c_str(), Lookup::Mask);
		const auto installed = CParaFileUtils::GetInstance()->GetFullPathForFilename(relative);
		if (!user.empty()) scan(user + "/", true, overlay);
		if (!removed && !WorldRemoved(overlay)) scan(installed, false, overlay);
		if (!user.empty() || removed) result.SetRootPath(relative);
		return;
	}
#endif
	scan(GetWritableFullPathForFilename(sRootPath), false);
}

void ParaEngine::CFileUtils::FindLocalFiles(CSearchResult& result, const std::string& sRootPath, const std::string& sFilePattern, int nSubLevel)
{
	CParaFileUtils::GetInstance()->FindLocalFiles(result, sRootPath, sFilePattern, nSubLevel);
}


bool ParaEngine::CFileUtils::AddDiskSearchPath(const std::string& sFile, bool nFront /*= false*/)
{
	OUTPUT_LOG("warn: AddDiskSearchPath :%s not supported. ", sFile.c_str());
	return false;
}

bool ParaEngine::CFileUtils::WriteLastModifiedTimeToDisk(FileHandle& fileHandle, const std::string& fileName, const time_t& lastModifiedTime)
{
#ifdef WIN32
	// The stream already identifies the writable file. Reopening by name can
	// select a different copy (search paths, a user root or a concurrent rename).
	if (lastModifiedTime == static_cast<time_t>(-1) || fileHandle.m_pArchive || !FlushFile(fileHandle))
		return false;
	const int fd = _fileno(fileHandle.m_pFile);
	if (fd < 0)
		return false;
	const HANDLE handle = reinterpret_cast<HANDLE>(_get_osfhandle(fd));
	if (handle == INVALID_HANDLE_VALUE || !handle)
		return false;

	// DOS local time was converted by mktime. Keep the full 64-bit epoch
	// value, including ZIP dates after 2038. The CRT still owns this handle.
	FILETIME stamp;
	TimetToFileTime(lastModifiedTime, &stamp);
	return ::SetFileTime(handle, &stamp, &stamp, &stamp) != FALSE;
#else
	bool op_result = false;
	if (!fileName.empty())
	{
		std::string sFilePath;
		if (IsAbsolutePath(fileName))
		{
			sFilePath = GetFullPathForFilename(fileName);
		}
		else
		{
			sFilePath = GetWritablePath() + fileName;
			sFilePath = GetFullPathForFilename(sFilePath);
		}
		auto sFilePath16 = sFilePath;
		fs::path filePath(sFilePath16);
		boost::system::error_code err_code;
		fs::last_write_time(filePath, lastModifiedTime, err_code);
		op_result = (err_code.value() == boost::system::errc::success);
	}

	return op_result;
#endif
}
