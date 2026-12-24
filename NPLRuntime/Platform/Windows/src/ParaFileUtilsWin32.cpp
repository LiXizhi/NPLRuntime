#include "ParaFileUtilsWin32.h"
#include "WindowsStorage.h"
#include "ParaEngine.h"
#include <zlib.h>
#include "UrlLoaders.h"
#include "AsyncLoader.h"
#include "AssetManifest.h"
#include "ZipArchive.h"
#include "IParaEngineApp.h"
#include "FileUtils.h"
#include "util/StringBuilder.h"
#include "ParaEngineSettings.h"
#include "IO/ParaFile.h"
#include <boost/system/config.hpp>
#include <boost/system/system_error.hpp>
#include <boost/system/error_code.hpp>
#include <boost/filesystem.hpp>
#include <boost/filesystem/operations.hpp>
#include <boost/filesystem/path.hpp>
#include <boost/filesystem/fstream.hpp>
#include <iostream>
#include <limits>
#include <memory>
#include "ReadFileWin32.h"
#include "StringHelper.h"
#ifdef _WIN32
#include "IO/WindowsLongPath.h"
#endif

namespace fs = boost::filesystem;
#define BOOST_FILESYSTEM_NO_DEPRECATED
using namespace ParaEngine;

CParaFileUtils* CParaFileUtils::GetInstance()
{
	static CParaFileUtilsWin32 win32Impl;
	return &win32Impl;
}

ParaEngine::FileData CParaFileUtilsWin32::GetDataFromFile(const std::string& filename)
{
	FileData data;
	fs::ifstream file;
#if WIN32 && defined(DEFAULT_FILE_ENCODING)
	const auto filename16 = WindowsLongPath(StringHelper::MultiByteToWideChar(filename.c_str(), DEFAULT_FILE_ENCODING));
#else
	const auto& filename16 = filename;
#endif
	file.open(fs::path(filename16), ios::in | ios::binary | ios::ate);
	if (file.is_open())
	{
		const std::streamoff length = file.tellg();
		if (length < 0 || static_cast<uint64_t>(length) >= (std::numeric_limits<size_t>::max)() ||
			length > (std::numeric_limits<std::streamsize>::max)()) return data;
		const auto size = static_cast<size_t>(length);
		std::unique_ptr<char[]> bytes(new char[size + 1]);
		// Do not publish an incomplete read if a save changed after tellg().
		if (!file.seekg(0, ios::beg) || !file.read(bytes.get(), static_cast<std::streamsize>(size)))
			return data;
		bytes[size] = '\0';
		data.SetOwnBuffer(bytes.release(), size);
	}
	return data;
}

bool ParaEngine::CParaFileUtilsWin32::IsAbsolutePath(const std::string& filename)
{
	if (filename.find(":") != string::npos)
		return true;
	if (filename.size() > 0)
	{
		return filename[0] == '/' || filename[0] == '\\';
	}
	return false;
}

const std::string& ParaEngine::CParaFileUtilsWin32::GetWritablePath()
{
	if (m_writeAblePath.empty())
	{
		const auto initial = fs::initial_path();
		wchar_t local[MAX_PATH] = {};
		if (FAILED(SHGetFolderPathW(nullptr, CSIDL_LOCAL_APPDATA, nullptr, SHGFP_TYPE_CURRENT, local)))
			local[0] = 0;
		const auto root = WindowsStorage::WritableRoot(initial.wstring(), local);
		if (root.empty())
			OutputDebugStringW(L"ParaEngine: cannot write to install or user data directory.\n");
#if defined(DEFAULT_FILE_ENCODING)
		m_writeAblePath = root.empty() ? GetInitialDirectory() :
			std::string(StringHelper::WideCharToMultiByte(root.c_str(), DEFAULT_FILE_ENCODING));
#else
		m_writeAblePath = root.empty() ? GetInitialDirectory() : fs::path(root).string();
#endif
		std::string sRootDir;
		CParaFile::ToCanonicalFilePath(sRootDir, m_writeAblePath, false);
		if (sRootDir.size() > 0 && (sRootDir[sRootDir.size() - 1] != '/' && sRootDir[sRootDir.size() - 1] != '\\'))
		{
			sRootDir += "/";
		}
		m_writeAblePath = sRootDir;
	}
	return m_writeAblePath;
}

const std::string& ParaEngine::CParaFileUtilsWin32::GetInitialDirectory()
{
	fs::path workingDir = fs::initial_path();
#if WIN32 && defined(DEFAULT_FILE_ENCODING)
	static std::string ret = StringHelper::WideCharToMultiByte(workingDir.wstring().c_str(), DEFAULT_FILE_ENCODING);
#else
	static std::string ret = workingDir.string();
#endif
	
	return ret;
}

bool ParaEngine::CParaFileUtilsWin32::Exists(const std::string& filename)
{
	boost::system::error_code err_code;
#if WIN32 && defined(DEFAULT_FILE_ENCODING)
	const auto filename16 = WindowsLongPath(StringHelper::MultiByteToWideChar(filename.c_str(), DEFAULT_FILE_ENCODING));
#else
	const auto& filename16 = filename;
#endif
	bool exists = fs::exists(filename16, err_code);
	return exists;
}

ParaEngine::IReadFile* ParaEngine::CParaFileUtilsWin32::OpenFileForRead(const std::string& filename)
{
	return new ParaEngine::CReadFileWin32(filename);
}

ParaEngine::IWriteFile* ParaEngine::CParaFileUtilsWin32::OpenFileForWrite(const std::string& filename)
{
	//throw std::logic_error("The method or operation is not implemented.");
	return nullptr;
}

bool ParaEngine::CParaFileUtilsWin32::Copy(const std::string& src, const std::string& dest, bool override)
{
	try
	{
#if WIN32 && defined(DEFAULT_FILE_ENCODING)
		const auto src16 = WindowsLongPath(StringHelper::MultiByteToWideChar(src.c_str(), DEFAULT_FILE_ENCODING));
		const auto dest16 = WindowsLongPath(StringHelper::MultiByteToWideChar(dest.c_str(), DEFAULT_FILE_ENCODING));
#else
		const auto& src16 = src;
		const auto& dest16 = dest;
#endif
		// Never unlink the old destination before opening the source.
		return ::CopyFileW(fs::path(src16).c_str(), fs::path(dest16).c_str(), !override) != FALSE;
	}
	catch (...)
	{
		return false;
	}
}

//bool ParaEngine::CParaFileUtilsWin32::Move(const std::string& src, const std::string& dest)
//{
//	try
//	{
//		fs::path sSrc(src);
//		fs::copy_file(sSrc, fs::path(dest));
//		return fs::remove(sSrc);
//	}
//	catch (...)
//	{
//		return false;
//	}
//}

bool ParaEngine::CParaFileUtilsWin32::MakeDirectoryFromFilePath(const std::string filename)
{
	try
	{
#if WIN32 && defined(DEFAULT_FILE_ENCODING)
		const auto filename16 = WindowsLongPath(StringHelper::MultiByteToWideChar(filename.c_str(), DEFAULT_FILE_ENCODING));
#else
		const auto& filename16 = filename;
#endif
		fs::path filePath(filename16);
		fs::path fileDir = filePath.parent_path();
		if (fileDir.empty() || fs::exists(fileDir))
			return true;
		else
			return fs::create_directories(fileDir);
	}
	catch (...) {}
	return false;
}


bool ParaEngine::CParaFileUtilsWin32::Delete(const std::string& filename)
{
	try
	{
#if WIN32 && defined(DEFAULT_FILE_ENCODING)
		const auto filename16 = WindowsLongPath(StringHelper::MultiByteToWideChar(filename.c_str(), DEFAULT_FILE_ENCODING));
#else
		const auto filename16 = WindowsLongPath(fs::path(filename).wstring());
#endif
		// Boost remove also accepts empty directories and clears read-only.
		return ::DeleteFileW(filename16.c_str()) != FALSE;
	}
	catch (...)
	{
		return false;
	}
}

int ParaEngine::CParaFileUtilsWin32::DeleteDirectory(const std::string& filename)
{
	try
	{
		// Never let normalization turn an empty name, "." or ".." into a
		// recursive removal of the working directory or a parent.
		const auto last = filename.find_last_not_of("/\\");
		if (last == std::string::npos || filename[last] == ':' || filename[last] == '.' || filename[last] == ' ' ||
			filename.find('\0') != std::string::npos) return 0;
		auto absolute = [](const std::string& name) {
#ifdef DEFAULT_FILE_ENCODING
			return WindowsLongPath(StringHelper::MultiByteToWideChar(name.c_str(), DEFAULT_FILE_ENCODING), true);
#else
			return WindowsLongPath(fs::path(name).wstring(), true);
#endif
		};
		const auto path = absolute(filename.substr(0, last + 1));
		// Require a child of a drive or share, not a root or device name.
		if (path.compare(0, 8, L"\\\\?\\UNC\\") == 0)
		{
			const auto server = path.find(L'\\', 8);
			if (server == path.npos || path.find(L'\\', server + 1) == path.npos) return 0;
		}
		else if (path.size() < 8 || path.compare(0, 4, L"\\\\?\\") != 0 || path[5] != L':' || path[6] != L'\\')
			return 0;

		auto containsRoot = [&](const std::string& root) {
			if (root.empty()) return false;
			const auto full = absolute(root);
			const int n = static_cast<int>(path.size());
			if (full.size() >= path.size() && (full.size() == path.size() || full[path.size()] == L'\\') &&
				::CompareStringOrdinal(path.c_str(), n, full.c_str(), n, TRUE) == CSTR_EQUAL)
				return true;
			// A short name or junction in the parent path may hide the same
			// directory. Check the identities of the protected root and its parents.
			boost::system::error_code ec;
			for (fs::path ancestor(full); ancestor.has_relative_path(); ancestor = ancestor.parent_path())
				if (fs::equivalent(path, ancestor, ec)) return true;
			return false;
		};
		if (containsRoot(CFileUtils::GetWritablePath()) || containsRoot(CFileUtils::GetInitialDirectory()) ||
			containsRoot(CParaFile::GetDevDirectory())) return 0;
		const auto attributes = ::GetFileAttributesW(path.c_str());
		if (attributes == INVALID_FILE_ATTRIBUTES || !(attributes & FILE_ATTRIBUTE_DIRECTORY) ||
			(attributes & FILE_ATTRIBUTE_REPARSE_POINT)) return 0;
		return (int)fs::remove_all(path);
	}
	catch (...)
	{
		return 0;
	}
}

std::string ParaEngine::CParaFileUtilsWin32::GetFullPathForFilename(const std::string &filename)
{
#if WIN32 && defined(DEFAULT_FILE_ENCODING)
	LPCWSTR filename16 = StringHelper::MultiByteToWideChar(filename.c_str(), DEFAULT_FILE_ENCODING);
	fs::path filepath(filename16);
	fs::path abs_path = fs::absolute(filepath);
	return StringHelper::WideCharToMultiByte(abs_path.wstring().c_str(), DEFAULT_FILE_ENCODING);
#else
	fs::path filepath(filename);
	fs::path abs_path = fs::absolute(filepath);
	return abs_path.string();
#endif
}

bool ParaEngine::CParaFileUtilsWin32::SaveBufferToFile(const std::string& filename, bool replace, const char* buffer, uint32_t bufSize)
{
	try
	{
		if (MakeDirectoryFromFilePath(filename.c_str()) == false)
			return false;
#if WIN32 && defined(DEFAULT_FILE_ENCODING)
		const auto filename16 = WindowsLongPath(StringHelper::MultiByteToWideChar(filename.c_str(), DEFAULT_FILE_ENCODING));
#else
		const auto& filename16 = filename;
#endif
		fs::path filePath(filename16);
		if (fs::exists(filePath) && (replace == false))
			return false;

		fs::ofstream file(filePath, ios::out | ios::binary | ios::trunc);
		if (file.is_open())
		{
			if (buffer && bufSize > 0)
			{
				file.write(buffer, bufSize);
			}
			file.close();
			return !file.fail();
		}
	}
	catch (...) {}
	return false;
}


