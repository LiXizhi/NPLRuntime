#include "ParaEngine.h"
#include "Core/ParaEngineAppBase.h"
#include "IO/FileManager.h"
#include "IO/FileSearchResult.h"
#include "IO/FileUtils.h"
#include "IO/ParaFile.h"
#include "IO/WindowsLongPath.h"
#include "IO/ZipWriter.h"
#include "IO/AsyncLoader.h"
#include "IO/AssetManifest.h"
#include <climits>
#include <cstdlib>
#include <new>
#include "util/StringHelper.h"
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <stdexcept>

using namespace ParaEngine;
namespace disk = std::filesystem;

static void Check(bool ok, const std::string& message)
{
	if (!ok) throw std::runtime_error(message);
}

static std::string Path(const disk::path& path)
{
	return StringHelper::WideCharToMultiByte(path.generic_wstring().c_str(), DEFAULT_FILE_ENCODING);
}

static void Put(const disk::path& path, const char* text)
{
	disk::create_directories(path.parent_path());
	std::ofstream file(path, std::ios::binary);
	file << text;
	file.close();
	Check(file.good(), "write fixture " + Path(path));
}

static void CheckSearch(const std::string& root, const std::string& name, int depth = 0)
{
	CSearchResult entries;
	entries.InitSearch(root);
	CFileUtils::FindDiskFiles(entries, entries.GetRootPath(), "*.probe", depth);
	Check(entries.GetNumOfResult() == 1 && entries.GetItem(0) == name &&
		CFileUtils::FileExistRaw((entries.GetRootPath() + name).c_str()), "relative search result for " + root);
}

static void CheckPaths(const disk::path& root, const std::string& relative)
{
	Check(CParaFile::GetCurDirectory(CParaFile::APP_DATABASE_DIR) == Path(root.parent_path()) + "/Database/",
		"Windows database directory spelling");
	Put(root / "dev/script/foo.npl", "dev");
	CParaFile::SetDevDirectory(Path(root / "dev"));
	CParaFileInfo info;
	bool found = CParaFile::GetFileInfo("script/foo.npl", info);
	CParaFile::SetDevDirectory("");
	Check(found && info.m_sFullpath == Path(root / "dev/script/foo.npl") &&
		info.m_dwFileAttributes != 0 && info.m_dwFileSize == 3, "development root metadata");

	Put(root / "scan/item.probe", "data");
	CheckSearch("./" + relative + "scan/", "item.probe");
	CheckSearch(relative + "scan", "item.probe");
	CheckSearch(relative + "scan\\..\\scan\\", "item.probe");
	CheckSearch(Path(root) + "/scan/../scan/", "item.probe");

	const std::string folders = std::string(130, 'x') + "/" + std::string(130, 'y') + "/";
	const std::string name = Path(L"\u4e16\u754c-\U0001f30d.probe");
	const auto dir = relative + "deep/" + folders;
	const auto path = dir + name;
	CParaFile file;
	Check(file.CreateNewFile(path.c_str()) && file.WriteString("long") == 4, "create deep Unicode path");
	file.close();
	Check(CParaFile::DoesFileExist(path.c_str(), false) && CFileUtils::GetFileSize(path.c_str()) == 4 &&
		CFileUtils::GetStringFromFile(path) == "long", "read deep Unicode path");
	CheckSearch(dir + "./", name);
	CheckSearch(relative + "deep/", folders + name, 2);
	const auto copy = dir + "copy.bin";
	const auto moved = dir + "moved.bin";
	Check(CParaFile::CopyFile(path.c_str(), copy.c_str(), false) && CParaFile::MoveFile(copy.c_str(), moved.c_str()) &&
		!CFileUtils::FileExistRaw(copy.c_str()) && CFileUtils::GetStringFromFile(moved) == "long", "copy and move deep file");
	Check(CParaFile::DeleteFile(path) == 1 && !CFileUtils::FileExistRaw(path.c_str()), "delete deep file");
}

static void CheckUpdates(const std::string& relative)
{
	const auto name = relative + "update.bin";
	Put(name, "abcdef");
	// Exercise the same seek and update sequences as NPL ParaIO.open in a, rw and w modes.
	CParaFile append;
	Check(append.OpenFile(name.c_str(), false), "open for append");
	append.SetFilePointer(0, FILE_END);
	Check(append.getPos() == 6 && append.WriteString("xy") == 2, "append at end");
	append.close();
	Check(CFileUtils::GetStringFromFile(name) == "abcdefxy", "append preserves contents");

	CParaFile update;
	Check(update.OpenFile(name.c_str(), false), "open for update");
	update.SetFilePointer(0, FILE_BEGIN);
	char ch = 0;
	Check(update.read(&ch, 1) == 1 && ch == 'a' && update.WriteString("Z") == 1 &&
		update.read(&ch, 1) == 1 && ch == 'c', "switch between reads and writes");
	Check(update.getPos() == 3 && update.SetEndOfFile(), "truncate at current position");
	update.close();
	Check(CFileUtils::GetStringFromFile(name) == "aZc", "keep bytes before truncation");
	CParaFile replace;
	Check(replace.CreateNewFile(name.c_str()) && replace.WriteString("X") == 1, "replace existing file");
	replace.close();
	Check(CFileUtils::GetStringFromFile(name) == "X", "replace removes old tail");
	Check(!CParaFile::CopyFile((relative + "missing.bin").c_str(), name.c_str(), true) &&
		CFileUtils::GetStringFromFile(name) == "X", "failed copy preserves destination");
}

static void CheckArchive(const disk::path& root)
{
	const auto zipPath = Path(root / "lookup.zip");
	const auto src = Path(root / "source.dat");
	Put(root / "source.dat", "stamp");
	{
		CZipWriter zip;
		zip.InitNewZip(zipPath.c_str());
		zip.ZipAdd("win32-lookup.dat", src.c_str());
	}
	auto* manager = CFileManager::GetInstance();
	Check(manager->OpenArchive(zipPath), "mount test ZIP");
	CParaFile entry;
	const bool opened = entry.OpenFile("win32-lookup.dat  ") && entry.getSize() == 5;
	entry.close();
	manager->CloseArchive(zipPath);
	Check(opened, "ignore trailing spaces in a package lookup");

	// DOS local time 2020-01-02 03:04:06. Inspect metadata before reading.
	const DWORD stamp = (40u << 25) | (1u << 21) | (2u << 16) | (3u << 11) | (4u << 5) | 3u;
	const auto output = root / "extracted.dat";
	CParaFile file;
	Check(file.CreateNewFile(Path(output).c_str()) && file.WriteString("stamp") == 5 &&
		file.WriteLastModifiedTime(stamp), "set archive timestamps");
	file.close();
	WIN32_FILE_ATTRIBUTE_DATA info{};
	SYSTEMTIME utc{};
	Check(GetFileAttributesExW(output.c_str(), GetFileExInfoStandard, &info) &&
		CompareFileTime(&info.ftCreationTime, &info.ftLastWriteTime) == 0 &&
		CompareFileTime(&info.ftLastAccessTime, &info.ftLastWriteTime) == 0 &&
		FileTimeToSystemTime(&info.ftLastWriteTime, &utc) && utc.wYear == 2020, "restore ZIP times on close");
}

// Only fail the selected buffer allocation on this test thread, without
// exhausting memory or throwing through an actual C library.
static thread_local size_t failBuffer;
void* operator new(size_t bytes)
{
	if (failBuffer && bytes == failBuffer)
	{
		failBuffer = 0;
		throw std::bad_alloc();
	}
	if (void* p = std::malloc(bytes ? bytes : 1)) return p;
	throw std::bad_alloc();
}

static void CheckDownloadAllocation()
{
	char bytes[4093] = {};
	CUrlProcessor processor;
	for (auto callback : {CUrlProcessor::CUrl_write_data_callback, CUrlProcessor::CUrl_write_header_callback})
	{
		failBuffer = sizeof(bytes);
		const auto result = callback(bytes, 1, sizeof(bytes), &processor);
		const bool injected = !failBuffer;
		failBuffer = 0;
		Check(injected && result == 0, "failed allocation aborts only the current transfer");
		Check(callback(bytes, 1, sizeof(bytes), &processor) == sizeof(bytes), "next transfer accepts bytes");
		Check(callback(bytes, 1, INT_MAX, &processor) == 0, "cumulative download size overflow");
	}
	Check(processor.GetData().size() == sizeof(bytes) && processor.GetHeader().size() == sizeof(bytes),
		"failed callback left partial data");
}

static void CheckWorkerReuse(const disk::path& root)
{
	struct Worker : IProcessorWorkerData
	{
		CURL* easy = curl_easy_init();
		void* GetCurlInterface(int) override { return easy; }
		~Worker() { if (easy) curl_easy_cleanup(easy); }
	} worker;
	Check(worker.easy != nullptr, "initialize shared curl handle");
	const auto file = root / "download.bin";
	const std::string bytes(4093, 'x');
	Put(file, bytes.c_str());
	const std::string url = "file:///" + file.generic_string();
	CUrlProcessor first(url, ""), next(url, "");
	first.SetProcessorWorkerData(&worker);
	next.SetProcessorWorkerData(&worker);
	failBuffer = bytes.size();
	first.Process(nullptr, 0);
	const bool injected = !failBuffer;
	failBuffer = 0;
	Check(injected && first.m_returnCode == CURLE_WRITE_ERROR, "transfer reports failed allocation");
	next.Process(nullptr, 0);
	Check(next.m_returnCode == CURLE_OK && std::string(next.GetData().begin(), next.GetData().end()) == bytes,
		"same worker downloads a full file after allocation failure");
}

static void CheckAssetAllocation(const disk::path& root)
{
	// The transfer has already completed when the asset expands its first
	// ZIP entry. A failed allocation must reach the normal completion path.
	const auto path = root / "cached.bin";
	const std::string bytes(65437, 'a');
	Put(path, "previous");
	Put(root / "payload", bytes.c_str());
	{
		CZipWriter zip;
		zip.InitNewZip(Path(root / "payload.zip").c_str());
		zip.ZipAdd("payload", Path(root / "payload").c_str());
	}
	std::ifstream file(root / "payload.zip", std::ios::binary);
	const std::string packed{std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>()};
	AssetFileEntry entry;
	entry.m_localFileName = Path(path);
	entry.m_bIsZipFile = true;
	failBuffer = bytes.size();
	const bool saved = entry.SaveToDisk(packed.data(), static_cast<int>(packed.size()), false);
	const bool injected = !failBuffer;
	failBuffer = 0;
	Check(injected && !saved && entry.GetStatus() == AssetFileEntry::AssetFileStatus_Unknown &&
		CFileUtils::GetStringFromFile(Path(path)) == "previous" && !disk::exists(root / "cached.bin.tmp"),
		"asset allocation failure preserves the existing file");
	Check(entry.SaveToDisk(packed.data(), static_cast<int>(packed.size()), false) &&
		CFileUtils::GetStringFromFile(Path(path)) == bytes, "retry after asset allocation failure");
}

static void CheckAssetWrite(const disk::path& root, const char* name, const std::string& bytes, bool zipped)
{
	const auto path = root / name;
	const auto temporary = root / (std::string(name) + ".tmp");
	AssetFileEntry entry;
	entry.m_localFileName = Path(path);
	entry.m_bIsZipFile = zipped;
	if (zipped) Put(path, "previous");
	// A byte-range lock allows fopen and truncation but rejects the write.
	// The small fixture fails at fclose, the larger one can fail in fwrite.
	HANDLE lock = CreateFileW(temporary.c_str(), GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
		nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
	Check(lock != INVALID_HANDLE_VALUE && LockFile(lock, 0, 0, 1, 0), "lock temporary cache file");
	const bool saved = entry.SaveToDisk(bytes.data(), static_cast<int>(bytes.size()), false);
	CloseHandle(lock);
	Check(!saved && entry.GetStatus() == AssetFileEntry::AssetFileStatus_Unknown &&
		(zipped ? CFileUtils::GetStringFromFile(Path(path)) == "previous" : !disk::exists(path)) &&
		!disk::exists(temporary), "failed asset write must not publish " + Path(path));
	Check(entry.SaveToDisk(bytes.data(), static_cast<int>(bytes.size()), false) &&
		entry.GetStatus() == AssetFileEntry::AssetFileStatus_Downloaded &&
		CFileUtils::GetStringFromFile(Path(path)) == (zipped ? "stamp" : bytes), "retry after write failure");
}

static void CheckDeletes(const std::string& dir)
{
	Put(dir + "a.bin", "one");
	Put(dir + "child/a.bin", "nested");
	Put(dir + "b.bin", "two");
	Put(dir + "keep.txt", "keep");
	Check(CParaFile::DeleteFile(dir + "keep.txt.") == 0 && CParaFile::DeleteFile(dir + "keep.txt ") == 0 &&
		CParaFile::DeleteFile(dir + "k*.txt ") == 0 && disk::exists(dir + "keep.txt"), "reject deletion aliases");
	Check(CParaFile::DeleteFile(dir + "A.bin") == 1 && !disk::exists(dir + "a.bin") &&
		CParaFile::DeleteFile(dir + "a.bin") == 0 && disk::exists(dir + "child/a.bin"), "exact deletion scope");
	const disk::path locked = dir + "b.bin";
	Check(SetFileAttributesW(locked.c_str(), FILE_ATTRIBUTE_READONLY), "set read-only attribute");
	const auto removed = CParaFile::DeleteFile(dir + "b.bin");
	Check(SetFileAttributesW(locked.c_str(), FILE_ATTRIBUTE_NORMAL) && removed == 0, "preserve read-only file");
	Check(CParaFile::DeleteFile(dir + "*.BIN") == 1 && !disk::exists(locked) &&
		disk::exists(dir + "child/a.bin") && disk::exists(dir + "keep.txt"), "wildcard deletion scope");
	CParaFile::SetDevDirectory(dir + "child");
	const auto protectedCount = CParaFile::DeleteFile(dir + "child/");
	CParaFile::SetDevDirectory("");
	Check(protectedCount == 0 && disk::exists(dir + "child/a.bin"), "preserve development root");
	Check(CParaFile::DeleteFile(dir + "child") == 0 && disk::exists(dir + "child/a.bin") &&
		CParaFile::DeleteFile(dir + "child/") > 0 && !disk::exists(dir + "child"), "explicit directory deletion");
}

int main()
{
	try
	{
		wchar_t exe[1024] = {};
		const DWORD n = GetModuleFileNameW(nullptr, exe, 1024);
		Check(n && n < 1024, "locate test executable");
		const auto install = disk::path(exe).parent_path();
		const auto root = install / ("fixture-" + std::to_string(GetCurrentProcessId()));
		Check(disk::create_directory(root), "create isolated fixture");
		struct Cleanup
		{
			disk::path previous, root;
			~Cleanup()
			{
				std::error_code ignored;
				disk::current_path(previous, ignored);
				disk::remove_all(disk::path(WindowsLongPath(root.native(), true)), ignored);
			}
		} cleanup{disk::current_path(), root};

		// Protocol launches inherit a working directory without ParaEngine.sig.
		disk::current_path(root);
		struct StartupApp : CParaEngineAppBase { using CParaEngineAppBase::FindParaEngineDirectory; };
		StartupApp app;
		Check(app.FindParaEngineDirectory() && disk::equivalent(disk::current_path(), install), "locate installation");
		Check(CFileUtils::GetInitialDirectory() == Path(install) + "/" &&
			CFileUtils::GetWritablePath() == Path(install) + "/", "cache installation after startup");
		// A signature visible via resource fallback must not count as a
		// signature in the launcher's current directory.
		disk::current_path(root);
		CParaFile::SetDevDirectory(Path(install));
		Check(app.FindParaEngineDirectory() && disk::equivalent(disk::current_path(), install),
			"ignore development directory during installation detection");
		CParaFile::SetDevDirectory("");

		const auto relative = Path(root.filename()) + "/";
		CheckPaths(root, relative);
		CheckUpdates(relative);
		CheckArchive(root);
		CheckDownloadAllocation();
		CheckWorkerReuse(root);
		CheckAssetAllocation(root);
		CheckAssetWrite(root, "short", "small", false);
		CheckAssetWrite(root, "large", std::string(32768, 'z'), false);
		std::ifstream archive(root / "lookup.zip", std::ios::binary);
		const std::string packed{std::istreambuf_iterator<char>(archive), std::istreambuf_iterator<char>()};
		Check(!packed.empty() && packed.find('\0') != std::string::npos, "read complete ZIP fixture");
		CheckAssetWrite(root, "packed", packed, true);
		CheckDeletes(relative + "delete/");
		return 0;
	}
	catch (const std::exception& e)
	{
		std::fprintf(stderr, "Windows file I/O: %s\n", e.what());
		return 1;
	}
}
