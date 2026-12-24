#include "ParaEngine.h"
#include "FileUtils.h"
#include "ReadFile.h"
#include <boost/filesystem.hpp>
#include <boost/filesystem/operations.hpp>
#include <boost/filesystem/path.hpp>
#include <boost/filesystem/fstream.hpp>
#include <iostream>
#include "ParaFileUtils.h"
#ifdef __EMSCRIPTEN__
#include <emscripten.h>
#include "WebFileMove.h"
#endif
#include "StringHelper.h"
#ifdef _WIN32
#include "IO/WindowsLongPath.h"
#endif

namespace fs = boost::filesystem;
#define BOOST_FILESYSTEM_NO_DEPRECATED
using namespace ParaEngine;

#if (PARA_TARGET_PLATFORM == PARA_PLATFORM_LINUX) || defined(MAC_SERVER) || defined(__EMSCRIPTEN__) || defined(NPLRUNTIME_SERVER)
CParaFileUtils* CParaFileUtils::GetInstance()
{
	static CParaFileUtils defaultImpl;
	return &defaultImpl;
}
#endif

ParaEngine::FileData CParaFileUtils::GetDataFromFile(const std::string& filename)
{
	FileData data;
	fs::ifstream file;
#if defined(_WIN32) && defined(DEFAULT_FILE_ENCODING)
	const auto filename16 = WindowsLongPath(StringHelper::MultiByteToWideChar(filename.c_str(), DEFAULT_FILE_ENCODING));
	file.open(fs::path(filename16), ios::in | ios::binary | ios::ate);
#else
	file.open(filename, ios::in | ios::binary | ios::ate);
#endif
	if (file.is_open())
	{
		size_t nSize = (size_t)file.tellg();
		char* pBuffer = new (std::nothrow) char[nSize + 1];
if (!pBuffer)
		{
			file.close();
			return data; // Return empty data on allocation failure
		}
		pBuffer[nSize] = '\0'; // always add an ending '\0' for ease for text parsing. 
		file.seekg(0, ios::beg);
		file.read(pBuffer, nSize);
		size_t nRead = (size_t)file.gcount();
		if (nRead > nSize) nRead = nSize;
		pBuffer[nRead] = '\0';
		file.close();
		data.SetOwnBuffer(pBuffer, nRead);
	}
	return data;
}

bool ParaEngine::CParaFileUtils::IsAbsolutePath(const std::string& filename)
{
	if (filename.find(":") != string::npos)
		return true;
	if (filename.size() > 0)
	{
		return filename[0] == '/' || filename[0] == '\\';
	}
	return false;
}

std::string g_writablePath;
const std::string& ParaEngine::CParaFileUtils::GetWritablePath()
{
	if (g_writablePath.empty())
	{
		g_writablePath = GetInitialDirectory();
		std::string sRootDir;
		CParaFile::ToCanonicalFilePath(sRootDir, g_writablePath);
		if (sRootDir.size() > 0 && (sRootDir[sRootDir.size() - 1] != '/' && sRootDir[sRootDir.size() - 1] != '\\'))
		{
			sRootDir += "/";
		}
		g_writablePath = sRootDir;
	}
	return g_writablePath;
}

const std::string& ParaEngine::CParaFileUtils::GetInitialDirectory()
{
	static std::string ret;
	try
    {
        fs::path workingDir = fs::initial_path();
        ret = workingDir.string();
    }
    catch (...)
    {
        OUTPUT_LOG("error: Unknown exception in GetInitialDirectory\n");
    }
	return ret;
}

bool ParaEngine::CParaFileUtils::Exists(const std::string& filename)
{
	boost::system::error_code err_code;
#if defined(WIN32) && defined(DEFAULT_FILE_ENCODING)
	const auto filename16 = WindowsLongPath(StringHelper::MultiByteToWideChar(filename.c_str(), DEFAULT_FILE_ENCODING));
#else
	const auto& filename16 = filename;
#endif
	bool exists = fs::exists(filename16, err_code);
	return exists;
}

ParaEngine::IReadFile* ParaEngine::CParaFileUtils::OpenFileForRead(const std::string& filename)
{
	return new ParaEngine::CReadFile(filename);
}

ParaEngine::IWriteFile* ParaEngine::CParaFileUtils::OpenFileForWrite(const std::string& filename)
{
	//throw std::logic_error("The method or operation is not implemented.");
	return nullptr;
}

bool ParaEngine::CParaFileUtils::Copy(const std::string& src, const std::string& dest, bool override)
{
	try
	{
#if defined(WIN32) && defined(DEFAULT_FILE_ENCODING)
		const auto src16 = WindowsLongPath(StringHelper::MultiByteToWideChar(src.c_str(), DEFAULT_FILE_ENCODING));
		const auto dest16 = WindowsLongPath(StringHelper::MultiByteToWideChar(dest.c_str(), DEFAULT_FILE_ENCODING));
#else
		const auto& src16 = src;
		const auto& dest16 = dest;
#endif
		fs::path destFile(dest16);
		if (fs::exists(destFile))
		{
			if (override)
			{
				if (!fs::remove(destFile))
				{
					return false;
				}
			}
			else
			{
				return false;
			}
		}
		fs::copy_file(fs::path(src16), destFile);
	}
	catch (...)
	{
		return false;
	}
	return true;
}

bool ParaEngine::CParaFileUtils::Move(const std::string& src, const std::string& dest)
{
	try
	{
#ifdef __EMSCRIPTEN__
		return MoveWebFile(src, dest);
#elif defined(_WIN32)
#ifdef DEFAULT_FILE_ENCODING
		const auto src16 = WindowsLongPath(StringHelper::MultiByteToWideChar(src.c_str(), DEFAULT_FILE_ENCODING));
		const auto dest16 = WindowsLongPath(StringHelper::MultiByteToWideChar(dest.c_str(), DEFAULT_FILE_ENCODING));
#else
		const auto src16 = WindowsLongPath(fs::path(src).wstring());
		const auto dest16 = WindowsLongPath(fs::path(dest).wstring());
#endif
		return ::MoveFileExW(src16.c_str(), dest16.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) != FALSE;
#else
		const auto& src16 = src;
		const auto& dest16 = dest;
		fs::path sSrc(src16);
		boost::system::error_code err_code;
		fs::rename(sSrc, fs::path(dest16), err_code);
		OUTPUT_LOG("info (boost-fs): moved file/directory from %s to %s result message: %s\n", src.c_str(), dest.c_str(), err_code.message().c_str());
		return err_code.value() == 0;
#endif
	}
	catch (...)
	{
		return false;
	}
}

bool ParaEngine::CParaFileUtils::MakeDirectoryFromFilePath(const std::string filename)
{
	try
	{
#if defined(WIN32) && defined(DEFAULT_FILE_ENCODING)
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


bool ParaEngine::CParaFileUtils::Delete(const std::string& filename)
{
	try
	{
#if defined(WIN32) && defined(DEFAULT_FILE_ENCODING)
		const auto filename16 = WindowsLongPath(StringHelper::MultiByteToWideChar(filename.c_str(), DEFAULT_FILE_ENCODING));
#else
		const auto& filename16 = filename;
#endif
		return fs::remove(filename16);
	}
	catch (...)
	{
		return false;
	}
}

int ParaEngine::CParaFileUtils::DeleteDirectory(const std::string& filename)
{
	try
	{
#if defined(WIN32) && defined(DEFAULT_FILE_ENCODING)
		const auto filename16 = WindowsLongPath(StringHelper::MultiByteToWideChar(filename.c_str(), DEFAULT_FILE_ENCODING), true);
#else
		const auto& filename16 = filename;
#endif
		return (int)fs::remove_all(filename16);
	}
	catch (...)
	{
		return 0;
	}
}

std::string ParaEngine::CParaFileUtils::GetFullPathForFilename(const std::string& filename)
{
#if defined(WIN32) && defined(DEFAULT_FILE_ENCODING)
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

const std::string& ParaEngine::CParaFileUtils::GetExternalStoragePath()
{
	return CGlobals::GetString();
}

bool ParaEngine::CParaFileUtils::SaveBufferToFile(const std::string& filename, bool replace, const char* buffer, uint32_t bufSize)
{
	try
	{
		if (MakeDirectoryFromFilePath(filename.c_str()) == false)
			return false;
#if defined(WIN32) && defined(DEFAULT_FILE_ENCODING)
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
			bool ok = !file.fail();
			file.close();
			return ok;
		}
	}
	catch (...) {}
	return false;
}

void ParaEngine::CParaFileUtils::FindLocalFiles(CSearchResult& result, const std::string& sRootPath, const std::string& sFilePattern, int nSubLevel)
{
	// TODO
}


