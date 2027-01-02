#include "ParaEngine.h"
#include "IO/FileUtils.h"
#include "InfoCenter/ICDBManager.h"
#include <sqlite3.h>
#include "Core/ParaEngineAppBase.h"
#include "Core/ParaWorldAsset.h"
#include "BlockEngine/BlockWorld.h"
#include "BlockEngine/BlockIndex.h"
#include "BlockEngine/BlockRegion.h"
#include "BlockEngine/ChunkGeneratorFast.h"
#include "BlockEngine/AsyncWorldSave.h"
#include "BlockEngine/RegionSaveSnapshot.h"
#include "WindowsStorage.h"
#include "IO/WindowsLongPath.h"
#include "IO/FileManager.h"
#include "IO/FileSearchResult.h"
#include "IO/ParaFile.h"
#include "IO/WorldSaveTransaction.h"
#include "IO/WorldFileList.h"
#include "IO/AsyncWorldBackup.h"
#include "IO/ZipWriter.h"
#include "util/Log.h"
#include "util/StringBuilder.h"
#include "StringHelper.h"
extern "C" {
#include "lua.h"
#include "lauxlib.h"
#include "lualib.h"
}
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <future>
#include <map>
#include <memory>
#include <stdexcept>
#include <thread>
#include <vector>

using namespace ParaEngine;
namespace disk = std::filesystem;

static void Check(bool ok, const char* message)
{
	if (!ok) throw std::runtime_error(message);
}

static void CheckNplSaveSlices()
{
	// The export is optional on older runtimes. Use the same DLL as the test.
	using Resume = int (*)(lua_State*, int, int (*)(void*), void*, int*);
	auto runtime = GetModuleHandleW(L"lua.dll");
	if (!runtime) runtime = GetModuleHandleW(L"lua_d.dll");
	const auto resume = runtime ? reinterpret_cast<Resume>(GetProcAddress(runtime, "lua_npl_resumeslice")) : nullptr;
	if (!resume)
	{
		std::puts("SKIP NPL save callback slices (optional runtime export unavailable)");
		return;
	}
	std::unique_ptr<lua_State, decltype(&lua_close)> owner(luaL_newstate(), &lua_close);
	auto* L = owner.get();
	Check(L != nullptr, "create NPL test state");
	luaL_openlibs(L);
	using CanSlice = int (*)(lua_State*);
	static const auto canSlice = reinterpret_cast<CanSlice>(GetProcAddress(runtime, "lua_npl_canslicecall"));
	Check(canSlice && !canSlice(L), "native work only in sliced callbacks");
	lua_pushcfunction(L, +[](lua_State* state) {
		lua_pushboolean(state, canSlice(state));
		return 1;
	});
	lua_setglobal(L, "canSlice");
	lua_pushcfunction(L, +[](lua_State* state) {
		if (lua_pcall(state, 0, 1, 0)) return lua_error(state);
		return 1;
	});
	lua_setglobal(L, "nativeProtected");
	auto script = [L](const char* program) {
		auto* thread = lua_newthread(L); // Keep the coroutine rooted across slices.
		Check(luaL_loadstring(thread, program) == 0, "compile NPL callback");
		return thread;
	};
	// Expire on every budget check, independently of machine speed.
	auto expired = +[](void*) { return 1; };
	int slices = 0;
	auto drain = [&](lua_State* thread, int nargs = 0) {
		slices = 0;
		for (;;)
		{
			int interrupted = -1;
			const int status = resume(thread, nargs, expired, nullptr, &interrupted);
			Check(!lua_gethook(L) && !lua_gethookmask(L), "release NPL hook between resumes");
			if (interrupted == 0) return status;
			Check(interrupted == 1 && status == LUA_YIELD && lua_gettop(thread) == 0 && ++slices < 128,
				"bounded NPL slices without visible results");
			nargs = 0;
		}
	};
	Check(luaL_dostring(L, R"(
		enabled = jit.status()
		local sum = 0
		for i = 1, 20000 do sum = sum + i end
		util = package.loaded["jit.util"]
		trace = enabled and util and util.traceinfo(1)
		function listener(n, warm)
			local s = 0
			for i = 1, n do s = s + i end
			if not warm then coroutine.yield(17) end
			for i = 1, n do s = s + i end
			return s
		end
		listener(20000, true)
	)") == 0, "warm NPL callback and unrelated JIT code");
	auto* task = lua_newthread(L);
	lua_getglobal(task, "listener");
	lua_pushinteger(task, 20000);
	Check(drain(task, 1) == LUA_YIELD && slices > 1 && lua_gettop(task) == 1 && lua_tointeger(task, 1) == 17,
		"distinguish cooperative yield from automatic slices");
	lua_pop(task, 1);
	Check(drain(task) == 0 && slices > 1 && lua_tointeger(task, 1) == 400020000,
		"resume automatic slices after cooperative yield without replay");
	Check(luaL_dostring(L, "assert(jit.status() == enabled and (not trace or util.traceinfo(1)))") == 0,
		"preserve JIT state and unrelated compiled code");

	auto* failure = script("local n=0 for i=1,20000 do n=n+i end error('slice failure', 0)");
	Check(drain(failure) == LUA_ERRRUN && slices > 1 && lua_isstring(failure, -1) &&
		std::string(lua_tostring(failure, -1)) == "slice failure", "propagate NPL error after suspension");
	auto* protectedTask = script(R"(
		assert(canSlice())
		local calls = 0
		local ok, inner, sum, missing, tag = pcall(function()
			return xpcall(function(name, ...)
				calls = calls + 1
				assert(canSlice())
				local total = 0
				for i = 1, 20000 do total = total + i end
				coroutine.yield(total)
				for i = 1, 20000 do total = total + i end
				assert(canSlice())
				return total, nil, name
			end, debug.traceback, 'test')
		end)
		assert(ok and inner and sum == 400020000 and missing == nil and tag == 'test' and calls == 1)
	)");
	Check(drain(protectedTask) == LUA_YIELD && slices > 1 && lua_tointeger(protectedTask, 1) == 200010000,
		"automatic and cooperative slices inside nested pcall and xpcall");
	lua_pop(protectedTask, 1);
	Check(drain(protectedTask) == 0 && slices > 1, "resume protected call and preserve its results");
	auto* caught = script(R"(
		local marker, total = {}, 0
		local ok, err = pcall(function()
			for i = 1, 20000 do total = total + i end
			error(marker)
		end)
		assert(not ok and err == marker and total == 200010000 and canSlice())
	)");
	Check(drain(caught) == 0 && slices > 1, "preserve error object after a sliced pcall");
	auto* handler = script(R"(
		local ok, value = xpcall(function() error('expected', 0) end, function(err)
			assert(not canSlice() and err == 'expected')
			local n = 0
			for i = 1, 20000 do n = n + i end
			return n
		end)
		assert(not ok and value == 200010000 and canSlice())
	)");
	Check(drain(handler) == 0 && slices == 0, "never suspend xpcall error handling");
	auto* nested = script(R"(
		local function busy()
			assert(not canSlice())
			local n = 0
			for i = 1, 20000 do n = n + i end
			return n
		end
		local ok, value = coroutine.resume(coroutine.create(busy))
		assert(ok and value == 200010000)
		assert(nativeProtected(busy) == 200010000)
		table.sort({2, 1}, function(a, b)
			local success, total = pcall(busy)
			assert(success and total == 200010000)
			return a < b
		end)
		assert(setmetatable({}, {__index = busy}).key == 200010000)
	)");
	Check(drain(nested) == 0 && slices == 0, "avoid nested, native, lua_pcall and metamethod stacks");
	auto* debug = script("local n=0 for i=1,20000 do n=n+i end return n");
	auto hook = +[](lua_State*, lua_Debug*) {};
	lua_sethook(L, hook, LUA_MASKCOUNT, 100);
	int interrupted = -1;
	Check(resume(debug, 0, expired, nullptr, &interrupted) == 0 && interrupted == 0 &&
		lua_gethook(L) == hook && lua_gethookmask(L) == LUA_MASKCOUNT && lua_gethookcount(L) == 100,
		"leave an existing debugger hook intact");
	lua_sethook(L, nullptr, 0, 0);
	auto* replacement = script("debug.sethook(function() end, '', 200) assert(not canSlice())");
	Check(resume(replacement, 0, expired, nullptr, &interrupted) == 0 && !interrupted &&
		lua_gethook(L) && lua_gethookcount(L) == 200, "keep debugger installed by NPL callback");
	lua_sethook(L, nullptr, 0, 0);
	Check(luaL_dostring(L, "jit.off()") == 0 && drain(script("for i=1,20000 do end")) == 0 && slices > 1 &&
		luaL_dostring(L, "assert(not jit.status())") == 0, "respect explicitly disabled JIT");
	std::puts("PASS NPL save callback slices");
}

static std::string Path(const disk::path& path)
{
#ifdef DEFAULT_FILE_ENCODING
	return StringHelper::WideCharToMultiByte(path.generic_wstring().c_str(), DEFAULT_FILE_ENCODING);
#else
	return path.generic_string();
#endif
}

static void Put(const disk::path& path, const char* bytes)
{
	disk::create_directories(path.parent_path());
	std::ofstream output(path, std::ios::binary);
	output << bytes;
	output.close();
	Check(output.good(), "cannot create storage fixture");
}

static void CheckDatabaseSeed(const disk::path& app, const disk::path& data)
{
	const char* name = "Database/seed.db";
	const auto original = app / name;
	const auto bytes = [&]() {
		std::ifstream in(original, std::ios::binary);
		return std::string(std::istreambuf_iterator<char>(in), {});
	};
	const auto open = [](const char* path) {
		auto* db = CDBManager::OpenDBEntity(path);
		Check(db && db->IsValid(), "open existing database in writable root");
		return db;
	};
	const auto checkRow = [](DBEntity* db, int expected) {
		sqlite3_stmt* query = nullptr;
		Check(sqlite3_prepare_v2(db->GetDBHandle(), "SELECT value FROM sample", -1, &query, nullptr) == SQLITE_OK,
			"retain installed table");
		const bool found = sqlite3_step(query) == SQLITE_ROW && sqlite3_column_int(query, 0) == expected;
		sqlite3_finalize(query);
		Check(found, "read expected database row");
	};

	disk::create_directory(data);
	disk::create_directories(original.parent_path());
	CFileUtils::SetWritablePath(Path(app));
	sqlite3* fixture = nullptr;
	Check(sqlite3_open(name, &fixture) == SQLITE_OK &&
		sqlite3_exec(fixture, "CREATE TABLE sample(value); INSERT INTO sample VALUES(17);", nullptr, nullptr, nullptr) == SQLITE_OK &&
		sqlite3_close(fixture) == SQLITE_OK, "create installed database");
	const auto before = bytes();
	const auto stamp = disk::last_write_time(original);
	auto* db = open(name);
	checkRow(db, 17);
	CDBManager::CloseDBEntity(db);
	Check(!before.empty() && bytes() == before && disk::last_write_time(original) == stamp, "unsplit open leaves database intact");

	CFileUtils::SetWritablePath(Path(data));
	Check(!disk::exists(data / "Database"), "fresh database profile");
	db = open(name);
	checkRow(db, 17);
	Check(sqlite3_exec(db->GetDBHandle(), "UPDATE sample SET value=23", nullptr, nullptr, nullptr) == SQLITE_OK,
		"update profile database");
	CDBManager::CloseDBEntity(db);
	Check(disk::exists(data / name) && bytes() == before, "write only to the profile");
	db = open(name);
	checkRow(db, 23);
	CDBManager::CloseDBEntity(db);
	db = open(Path(original).c_str());
	checkRow(db, 17);
	CDBManager::CloseDBEntity(db);
}

static void CheckWebCache(const disk::path& data)
{
	const char* zip = "temp/x.com/a.zip";
	Put(data / zip, "archive");
	Put(data / "temp/a.exe", "program");
	Put(data / "temp/x.com/a.dll", "library");
	Check(CFileUtils::GetStringFromFile(zip) == "archive", "read cached archive under a .com directory");
	Check(CParaFile::CopyFile(zip, "temp/archive.zip", true) &&
		CFileUtils::GetStringFromFile("temp/archive.zip") == "archive", "copy cached archive");

	const auto listed = [](const char* root, const char* name) {
		CSearchResult entries;
		entries.InitSearch(root);
		CFileUtils::FindDiskFiles(entries, entries.GetRootPath(), "*.*", 0);
		for (int i = 0; i < entries.GetNumOfResult(); ++i)
			if (std::string(entries.GetItem(i)) == name) return true;
		return false;
	};
	Check(listed("temp/", "x.com") && listed("temp/x.com/", "a.zip"), "list cache directory and archive");
	Check(!listed("temp/", "a.exe") && !listed("temp/x.com/", "a.dll"), "hide cached programs in listings");
	for (const char* name : { "temp/a.exe", "temp/x.com/a.dll", "temp/a.exe/", "temp/x.com/a.dll/." })
		Check(!CFileUtils::FileExist(name) && CFileUtils::GetStringFromFile(name).empty(), "hide cached programs");
	Check(CParaFile::DeleteFile(zip) == 1 && !disk::exists(data / zip), "delete cached archive");
}

static void CheckExactDeletes(const disk::path& profile)
{
	// The download callback removes one cache entry, even if another
	// download in a child directory uses exactly the same name.
	const auto root = profile / "temp/delete-one";
	Check(disk::create_directories(root), "create isolated deletion fixture");
	const auto file = root / "Sample.bin";
	const auto nested = root / "child/Sample.bin";
	const auto other = root / "Other.bin";
	const auto keep = root / "Sample.txt";
	Put(file, "cache");
	Put(nested, "nested");
	Put(other, "other");
	Put(keep, "keep");
	Check(CParaFile::DeleteFile("temp/delete-one/sample.bin") == 1 && !disk::exists(file) &&
		disk::exists(nested) && disk::exists(other) && disk::exists(keep), "Win32 exact file lookup, current level only");
	Check(CParaFile::DeleteFile(Path(file)) == 0 && disk::exists(nested),
		"missing absolute file must not match a descendant");
#ifdef DEFAULT_FILE_ENCODING
	const auto unicode = root / L"\u4e16\u754c-\U0001f30d.bin";
	Put(unicode, "unicode");
	Check(CParaFile::DeleteFile(Path(unicode)) == 1 && !disk::exists(unicode), "delete exact Unicode path");
#endif
	const auto locked = root / "locked.bin";
	Put(locked, "locked");
	Check(SetFileAttributesW(locked.c_str(), FILE_ATTRIBUTE_READONLY), "mark read-only fixture");
	Check(CParaFile::DeleteFile("temp/delete-one/locked.bin") == 0 && disk::exists(locked), "preserve read-only file");
	Check(CParaFile::DeleteFile("temp/delete-one/*.BIN") == 1 && disk::exists(nested) &&
		!disk::exists(other) && disk::exists(locked) && disk::exists(keep), "Win32 wildcard matches current level only");
	Check(SetFileAttributesW(locked.c_str(), FILE_ATTRIBUTE_NORMAL), "reset read-only fixture");
	Check(CParaFile::DeleteFile("temp/delete-one/child") == 0 && disk::exists(nested), "directory needs a trailing separator");
	Check(CParaFile::DeleteFile("temp/delete-one/child/") == 1 && !disk::exists(nested.parent_path()) &&
		disk::exists(keep), "explicit directory deletion");
}

static void CheckWindowsPaths(const disk::path& app, const disk::path& data)
{
	Check(CParaFile::GetCurDirectory(CParaFile::APP_DATABASE_DIR) == Path(app) + "/Database/", "database spelling");
	const auto dev = app.parent_path() / "dev";
	Put(dev / "script/sample.npl", "dev");
	CParaFile::SetDevDirectory(Path(dev));
	CParaFileInfo info;
	const bool found = CParaFile::GetFileInfo("script/sample.npl", info);
	CParaFile::SetDevDirectory("");
	Check(found && info.m_sFullpath == Path(dev / "script/sample.npl") && info.m_dwFileAttributes != 0,
		"development file metadata and resolved path");

	const auto search = [](const std::string& root, const char* name) {
		CSearchResult entries;
		entries.InitSearch(root);
		CFileUtils::FindDiskFiles(entries, entries.GetRootPath(), "*.probe", 0);
		Check(entries.GetNumOfResult() == 1 && entries.GetItem(0) == std::string(name), ("relative result from " + root).c_str());
	};
	Put(app / "script/check.probe", "installed");
	Put(data / "temp/scan/user.probe", "user");
	search("./script/", "check.probe");
	search("script", "check.probe");
	search("script\\", "check.probe");
	search(Path(app) + "/script/../script/", "check.probe");
	search("./temp/scan/", "user.probe");
	const auto deep = data / "temp" / std::string(140, 'x') / std::string(120, 'y');
	Put(disk::path(WindowsLongPath(deep.wstring())) / "deep.probe", "long");
	search(Path(deep) + "/./", "deep.probe");
}

static void CheckWindowsArchive(const disk::path& data)
{
	const auto path = Path(data / "timestamp.zip");
	const auto src = data / "temp/stamp.dat";
	Put(src, "stamp");
	CZipWriter zip;
	zip.InitNewZip(path.c_str());
	zip.ZipAdd("win32-lookup.dat", Path(src).c_str());
	Check(zip.CloseVerified(), "create Windows lookup archive");
	auto* manager = CFileManager::GetInstance();
	Check(manager->OpenArchive(path), "mount Windows lookup archive");
	CParaFile entry;
	const bool opened = entry.OpenFile("win32-lookup.dat  ") && entry.getSize() == 5;
	entry.close();
	manager->CloseArchive(path);
	Check(opened, "trailing spaces in a package file lookup");

	// DOS local time: 2020-01-02 03:04:06. Check before reading the file.
	const DWORD stamp = (40u << 25) | (1u << 21) | (2u << 16) | (3u << 11) | (4u << 5) | 3u;
	CParaFile target;
	Check(target.CreateNewFile("temp/extracted.dat") && target.WriteString("stamp", 5) == 5 &&
		target.WriteLastModifiedTime(stamp) && target.CloseChecked(), "apply archive time");
	WIN32_FILE_ATTRIBUTE_DATA info{};
	Check(GetFileAttributesExW((data / "temp/extracted.dat").c_str(), GetFileExInfoStandard, &info) &&
		CompareFileTime(&info.ftCreationTime, &info.ftLastWriteTime) == 0 &&
		CompareFileTime(&info.ftLastAccessTime, &info.ftLastWriteTime) == 0, "restore all three archive times");
	SYSTEMTIME utc{};
	Check(FileTimeToSystemTime(&info.ftLastWriteTime, &utc) && utc.wYear == 2020, "archive timestamp retained after close");
}

static void CheckWorldSources(const disk::path& app, const disk::path& profile)
{
	const std::string world = "worlds/Source/";
	for (const auto* name : {"code/main.lua", "code/other.NPL", "code/test.js"})
		Put(profile / world / name, "edit");
	Put(app / world / "code/MAIN.LUA", "base");
	const auto installed = CFileUtils::GetDataFromFile((world + "code/main.lua").c_str());
	Check(!installed.isNull() && installed.GetSize() == 4 && std::string(installed.GetBytes(), 4) == "base" &&
		!CFileUtils::FileExist((world + "code/test.js").c_str()), "world text cannot override module lookup");
	Check(CFileUtils::GetStringFromFile(world + "code/main.lua") == "edit" &&
		CFileUtils::GetStringFromFile(world + "code/test.js") == "edit", "editor reads world text as data");
	Check(!CParaFile::CopyFile((world + "code/main.lua").c_str(), (world + "code/other.NPL").c_str(), false) &&
		CFileUtils::GetStringFromFile(world + "code/other.NPL") == "edit", "no overwrite includes profile-only NPL files");
	CSearchResult files;
	Check(ListWorldFiles(files, world, true) && files.GetNumOfResult() == 4 &&
		WorldSizeBytes(world) == 12, "count user world source bytes once");
	for (int i = 0; i < files.GetNumOfResult(); ++i)
	{
		if (files.GetItemData(i)->IsDirectory()) continue;
		const auto* source = files.GetWorldSource(i);
		Check(source && *source == Path(profile / world / files.GetItem(i)) &&
			CFileUtils::GetStringFromFile(*source) == "edit", "strict scan pins the profile source for Save As");
	}
	files.Release();
	Check(!files.GetWorldSource(0), "release profile source mappings");
#ifdef PE_HAS_ASYNC_WORLD_SAVE
	Put(profile / world / ".codeblock/test.lua", "export");
	Put(profile / world / ".codeblock/settings.json", "local");
	Put(profile / world / ".codeblock/.private.lua", "hidden");
	Put(profile / world / ".codeblock/sub/local.js", "nested");
	Put(profile / world / ".vscode/local.js", "local");
	const auto zip = Path(profile / "source.zip");
	Check(WorldSaveTransaction::Begin(world), "lock source world");
	Check(AsyncWorldBackup::Start(world, "Source", zip, false), "start source backup");
	int status = 0;
	for (int i = 0; i < 5000 && status >= 0 && status < 100; ++i)
	{
		status = AsyncWorldBackup::Poll();
		std::this_thread::sleep_for(std::chrono::milliseconds(1));
	}
	AsyncWorldBackup::Release();
	Check(WorldSaveTransaction::Finish(true) && status == 100, "publish verified source backup");
	auto* manager = CFileManager::GetInstance();
	Check(manager->OpenArchive(zip), "mount source backup");
	CParaFile entry;
	const bool ok = entry.OpenFile("Source/code/main.lua") && entry.getSize() == 4 &&
		std::string(entry.getBuffer(), 4) == "edit";
	entry.close();
	// CParaFile retains its first lookup name for archive fallback after close().
	CParaFile codeEntry;
	const bool exported = codeEntry.OpenFile("Source/.codeblock/test.lua") && codeEntry.getSize() == 6 &&
		std::string(codeEntry.getBuffer(), 6) == "export";
	codeEntry.close();
	const bool skipped = !manager->DoesFileExist("Source/.codeblock/settings.json") &&
		!manager->DoesFileExist("Source/.codeblock/.private.lua") && !manager->DoesFileExist("Source/.codeblock/sub/local.js") &&
		!manager->DoesFileExist("Source/.vscode/local.js");
	manager->CloseArchive(zip);
	Check(exported, "back up exported code block text");
	Check(skipped, "exclude local settings and hidden files");
	Check(ok, "ZIP contains edited text even when installed source has equal size");
#endif
}

static void CheckWorldDeletes(const disk::path& app, const disk::path& profile)
{
	const auto root = "worlds/DesignHouse/";
	const auto world = "worlds/DesignHouse/Old/";
	const auto tag = "worlds/DesignHouse/Old/tag.xml";
	const auto region = "worlds/DesignHouse/Old/blockWorld/0_0.raw";
	const auto zip = "worlds/DesignHouse/Old.zip";
	Put(app / tag, "original");
	Put(app / zip, "archive");
	Put(app / region, "old");
	Put(profile / tag, "edited");
	Check(!CFileUtils::IsDiskFileMissing(tag) && !CFileUtils::IsDiskFileMissing(region) &&
		CFileUtils::IsDiskFileMissing("worlds/absent.raw"), "distinguish missing, installed and profile files");
	Check(CParaFile::DeleteFile(zip) == 1 && CParaFile::DeleteFile(zip) == 0 &&
		!CFileUtils::FileExist(zip) && disk::exists(app / zip), "hide installed-only world exactly once");
	Check(!CParaFile::DeleteFile(std::string(world) + "./"), "dot alias cannot create a removal mask");
	Check(CParaFile::DeleteFile(world) == 1 && !disk::exists(profile / world) &&
		CFileUtils::GetStringFromFile(Path(app / tag)) == "original", "remove only the profile world");
	CParaFileInfo info;
	Check(!CFileUtils::FileExist(world) && !CFileUtils::GetFileInfo(tag, info) &&
		CFileUtils::IsDiskFileMissing(region) && CFileUtils::GetStringFromFile("./WORLDS\\DesignHouse/old/tag.xml").empty() &&
		!CFileUtils::OpenFile(tag, DiskFileMode::Read).IsValid(), "hidden world cannot fall back to installed files");
	CSearchResult files;
	files.InitSearch(root);
	CFileUtils::FindDiskFiles(files, files.GetRootPath(), "*.*", 3);
	Check(files.GetNumOfResult() == 0 && !ListWorldFiles(files, world, true), "hidden worlds omitted from merged scans");
	CParaFile append;
	Check(append.OpenAppendFile(tag) && append.WriteString("new") == 3 && append.CloseChecked(), "recreate world");
	Check(CFileUtils::GetStringFromFile(tag) == "new" && !CFileUtils::FileExist(region) &&
		WorldSizeBytes(world) == 3 && ListWorldFiles(files, world, true) && files.GetNumOfResult() == 1,
		"recreation must not seed old files or merge the previous terrain");
}

#ifdef PE_HAS_ASYNC_WORLD_SAVE
static void CheckGeneratedTerrainAndTemplates(const disk::path& app, const disk::path& profile);
#endif

static void Run(const disk::path& fixture)
{
	CheckNplSaveSlices();
	const auto app = fixture / "installation";
	const auto data = fixture / "profile";
	disk::create_directory(app);
	disk::create_directory(data);
	disk::current_path(app);
	CFileUtils::SetWritablePath(Path(data));

	const char* world = "worlds/Test/save.txt";
	Put(app / world, "factory");
	Put(app / "worlds/Test/original.txt", "legacy");
	Check(CFileUtils::GetStringFromFile(world) == "factory", "installation fallback");
	auto writer = CFileUtils::OpenFile(world, DiskFileMode::Write);
	Check(writer.m_pFile && CFileUtils::WriteBytes(writer, "user", 4) == 4 && CFileUtils::CloseFile(writer), "relative save");
	std::string actual;
	Check(CFileUtils::FileExist2(world, &actual) && actual == Path(data / world), "FileExist2 user priority");
	Check(CFileUtils::GetStringFromFile(world) == "user", "relative read after save");
	Check(CFileUtils::GetStringFromFile("./WoRlDs\\Test//./save.txt") == "user", "case and slashes");
	Check(CFileUtils::GetStringFromFile(Path(app / world)) == "factory", "explicit installation file unchanged");
	Check(CFileUtils::GetFullPathForFilename(world) == Path(data / world), "absolute user path");
	CParaFileInfo info;
	Check(CFileUtils::GetFileInfo(world, info) && info.m_dwFileSize == 4 && info.m_sFullpath == actual, "file information");
	Check(CFileUtils::GetFileSize(world) == 4, "disk size");
	auto reader = CFileUtils::OpenFile(world, DiskFileMode::Read);
	char bytes[5] = {};
	Check(reader.m_pFile && CFileUtils::ReadBytes(reader, bytes, 4) == 4 && CFileUtils::CloseFile(reader) &&
		std::string(bytes) == "user", "stream read");

	for (const char* name : { "config/preferences.xml", "temp/cache.dat", "database/save.db", "userdata/file.txt", "log.txt" })
	{
		Put(data / name, "user");
		Check(CFileUtils::FileExist(name) && !CFileUtils::FileExistRaw(name), "relative and raw probes");
		Check(CFileUtils::GetStringFromFile(name) == "user", name);
	}
	for (const char* name : { "config/windows-update.xml", "script/load.lua", "shaders/effect.fx",
		"worlds/Test/bad.DLL", "temp/load.lua", "config/override.hlsl", "bin64/PhysicsBT.dll" })
	{
		Put(app / name, "installed");
		Put(data / name, "shadow");
		Check(CFileUtils::GetStringFromFile(name) == "installed", name);
	}
	Check(CFileUtils::GetStringFromFile("CONFIG\\./Windows-Update.XML") == "installed", "installer policy aliases");
	Check(!CFileUtils::FileExist("worlds/../config/preferences.xml"), "parent traversal");
	Check(!CFileUtils::FileExist("worlds/.. /config/preferences.xml"), "Win32 parent alias");
	Check(!CFileUtils::FileExist("config/preferences.xml::$DATA"), "alternate streams");

	Put(data / "worlds/Test/new.txt", "new");
	CSearchResult result;
	result.InitSearch("worlds/Test/");
	CFileUtils::FindDiskFiles(result, result.GetRootPath(), "*.txt", 0);
	Check(result.GetNumOfResult() == 3, "merged search with duplicate suppression");
	for (int i = 0; i < result.GetNumOfResult(); ++i)
	{
		const auto& name = result.GetItem(i);
		const auto text = CFileUtils::GetStringFromFile(result.GetRootPath() + name);
		Check((name == "save.txt" && text == "user" && result.GetItemData(i)->m_dwFileSize == 4) ||
			(name == "new.txt" && text == "new") || (name == "original.txt" && text == "legacy"), "merged search read");
	}
	Put(app / "worlds/Test/load.lua", "installed");
	Put(data / "worlds/Test/load.lua", "shadow");
	Put(data / "worlds/Test/a~1.txt", "tilde");
	Check(CFileUtils::GetStringFromFile("worlds/Test/load.lua") == "shadow" &&
		CFileUtils::GetStringFromFile("worlds/Test/a~1.txt") == "tilde", "read edited text and a literal tilde");
	Check(ListWorldFiles(result, "worlds/Test", true) && result.GetNumOfResult() == 6, "exclude profile program from archive");
	for (int i = 0; i < result.GetNumOfResult(); ++i)
		if (result.GetItem(i) == "bad.DLL")
			Check(result.GetItemData(i)->m_dwFileSize == 9 && !result.GetWorldSource(i), "only installed DLL is visible");
	Check(WorldSizeBytes("worlds/Test") == 30, "count profile program bytes without publishing them");
	disk::remove(app / "worlds/Test/load.lua");
	disk::remove(data / "worlds/Test/load.lua");
	disk::remove(data / "worlds/Test/a~1.txt");
	disk::remove(data / "worlds/Test/bad.DLL");
	Check(ListWorldFiles(result, "worlds/Test", true) && result.GetNumOfResult() == 4, "strict merged world scan");
	Check(WorldSizeBytes("worlds/Test") == 4 + 6 + 3 + 9, "streamed size with shadowed installed files");
	Check(WorldSizeBytes(Path(data / "worlds/Test")) == 7, "physical size");
	Check(WorldSizeBytes(Path(data / "absent")) < 0, "scan failure is not an empty world");
	Check(WorldFreeBytes("worlds/Test/not-yet-created/deeper/") > 0 &&
		WorldFreeBytes(Path(data / "worlds/Test/new.txt")) < 0 && WorldFreeBytes("") < 0, "volume space for new directory");
	const auto raw = data / "worlds/Test/blockWorld.lastsave";
	Put(raw / "0_0.raw", "data");
	Put(raw / "1_0.region.xml", "region");
	Put(raw / "0_0.raw.lod.scratch.writing", "in progress");
	Check(!ListWorldFiles(result, Path(raw), false, 1) && !result.GetNumOfResult(), "reject truncated publication");
	Check(ListWorldFiles(result, Path(raw), false, 2) && result.GetNumOfResult() == 2, "accept exact scan limit");
	Check(!ListWorldFiles(result, Path(data / "missing"), false), "missing publication root");
	Check(!ListWorldFiles(result, Path(raw / "0_0.raw"), false), "invalid publication root");
	// Archive lookups can consult the asset manager when a source disappears.
	CParaEngineAppBase application;
	CheckWebCache(data);
	CheckExactDeletes(data);
	CheckWindowsPaths(app, data);
	CParaWorldAsset assets;
	CheckWindowsArchive(data);
	CheckWorldSources(app, data);
	CheckWorldDeletes(app, data);
#ifdef PE_HAS_ASYNC_WORLD_SAVE
	CheckGeneratedTerrainAndTemplates(app, data);
#endif
	for (bool missing : {false, true})
	{
		CZipWriter backup;
		backup.InitNewZip(Path(data / "snapshot.writing").c_str());
		backup.ZipAdd("Test/blockWorld.lastsave/0_0.raw", Path(raw / "0_0.raw").c_str());
		backup.ZipAdd("Test/region.xml", Path(raw / (missing ? "absent.xml" : "1_0.region.xml")).c_str());
		Check(backup.CloseVerified() == !missing, "verify ZIP data, not just entry count");
	}
	CZipWriter broken;
	broken.InitNewZip(Path(raw).c_str());
	broken.ZipAdd("file", Path(raw / "0_0.raw").c_str());
	Check(!broken.CloseVerified(), "unwritable ZIP destination");
	result.InitSearch("config/");
	CFileUtils::FindDiskFiles(result, result.GetRootPath(), "*.xml", 0);
	Check(result.GetNumOfResult() == 2, "configuration enumeration");
	for (int i = 0; i < result.GetNumOfResult(); ++i)
		if (result.GetItem(i) == "windows-update.xml")
			Check(result.GetItemData(i)->m_dwFileSize == 9, "user policy metadata shadowed installation");
	CheckDatabaseSeed(app, fixture / "fresh");
	CFileUtils::SetWritablePath(Path(app));
	Check(CFileUtils::GetStringFromFile(world) == "factory", "switch back to installation");
	const char* exact = "temp/delete-target.txt";
	Put(app / exact, "selected");
	Put(data / exact, "untouched");
	disk::current_path(data);
	const auto removed = CParaFile::DeleteFile(exact);
	disk::current_path(app);
	Check(removed == 1 && !disk::exists(app / exact) && disk::exists(data / exact),
		"delete the validated writable target even when the working directory changes");
}

static std::string ReadBytes(const char* path)
{
	auto data = CFileUtils::GetDataFromFile(path);
	Check(!data.isNull(), path);
	return std::string(reinterpret_cast<const char*>(data.GetBytes()), data.GetSize());
}

static constexpr auto world = "worlds/Test/";
static constexpr auto dataFile = "worlds/Test/blockWorld/0_0.raw";
static constexpr auto staging = "worlds/Test/blockWorld.lastsave/0_0.raw";
static constexpr auto tagFile = "worlds/Test/tag.xml";
static constexpr auto tagWriting = "worlds/Test/tag.xml.writing";
static constexpr auto revisionFile = "worlds/Test/revision.xml";
static constexpr auto installedOnly = "worlds/Test/blockWorld.lastsave/stale.raw";
static constexpr auto newFile = "worlds/Test/blockWorld/5_6.raw";

static void WriteFileBytes(const char* path, const std::string& bytes)
{
	CParaFile file;
	Check(file.CreateNewFile(path) && file.WriteString(bytes) == static_cast<int>(bytes.size()) &&
		file.CloseChecked(), path);
}

static void ModifyMetadata()
{
	// A tag can be replaced twice in one save. Rollback needs its first pre-image.
	for (const char* text : {"intermediate", "partial"})
	{
		WriteFileBytes(tagWriting, text);
		Check(CParaFile::MoveFile(tagWriting, tagFile), "replace tag");
	}
	Check(CFileUtils::DeleteFile(revisionFile), "delete revision");
	Check(CParaFile::CopyFile(staging, newFile, true), "create new region");
	WriteFileBytes(installedOnly, "temporary user copy");
	Check(ReadBytes(tagFile) == "partial" && !CFileUtils::FileExist(revisionFile) &&
		ReadBytes(newFile) == ReadBytes(staging) && ReadBytes(installedOnly) == "temporary user copy",
		"expected partial overwrite, deletion and newly created files");
}

static void CheckRestoredFiles(const disk::path& profile)
{
	Check(ReadBytes(tagFile) == "committed" && ReadBytes(revisionFile) == "3", "restore metadata and deleted revision");
	Check(!disk::exists(profile / tagWriting) && !disk::exists(profile / newFile), "remove uncommitted files");
	Check(!disk::exists(profile / installedOnly) && ReadBytes(installedOnly) == "stale",
		"remove user copy to reveal installed data");
}

static void CheckJournalIntegrity(const disk::path& profile)
{
	const auto journal = profile / "worlds/.pe-save-Test.v1";
	const auto pending = journal / "pending";
	const auto oldTag = pending / "old/tag.xml";
	const auto marker = pending / "added/blockWorld/5_6.raw";
	const auto index = pending / "index";
	const auto head = pending / "head";
	const auto spare = profile / "journal-fixture-copy";

	Check(WorldSaveTransaction::Begin(world), "start corrupt journal test");
	WriteFileBytes(revisionFile, "4");
	WriteFileBytes(newFile, "created");
	WriteFileBytes(tagFile, "updated");
	auto unchanged = [&] {
		Check(ReadBytes(revisionFile) == "4" && ReadBytes(newFile) == "created" &&
			ReadBytes(tagFile) == "updated" && disk::exists(pending / "old/revision.xml"),
			"invalid journal must not restore any target or consume a record");
	};
	// The corrupted record is last, after a replacement and a creation.
	Put(oldTag, "trunc");
	Check(!WorldSaveTransaction::Finish(false), "reject truncated before-image");
	unchanged();
	Put(oldTag, "corrupted"); // same length as "committed"
	Check(!WorldSaveTransaction::Recover(world) && !WorldSaveTransaction::Begin(world),
		"reject changed bytes, including when starting a subsequent save");
	unchanged();
	Put(oldTag, "committed");
	for (const auto& record : {oldTag, marker, index, head})
	{
		disk::rename(record, spare);
		Check(!WorldSaveTransaction::Recover(world), "reject missing image, marker or manifest");
		unchanged();
		disk::rename(spare, record);
	}
	for (const auto& file : {index, head})
	{
		disk::copy_file(file, spare);
		disk::resize_file(file, disk::file_size(file) - 1);
		Check(!WorldSaveTransaction::Recover(world), "reject torn journal metadata");
		unchanged();
		disk::rename(spare, file);
	}
	const auto extra = pending / "added/unexpected.xml";
	Put(extra, "");
	Check(!WorldSaveTransaction::Recover(world), "reject unrecorded marker");
	unchanged();
	disk::remove(extra);
	Check(WorldSaveTransaction::Recover(world) && !disk::exists(pending), "retry after repairing journal");
	CheckRestoredFiles(profile);

	// A crash can leave an unpublished row after the last complete index.
	Check(WorldSaveTransaction::Begin(world), "start unpublished tail test");
	WriteFileBytes(tagFile, "changed");
	Put(pending / "draft", "interrupted");
	std::ofstream(index, std::ios::binary | std::ios::app) << "torn";
	Check(WorldSaveTransaction::Finish(false), "recover prior complete records despite interrupted append");
	CheckRestoredFiles(profile);

	// The head may already be published while the final backup is still
	// staged. Its live target was never touched.
	Check(WorldSaveTransaction::Begin(world), "start unpublished image test");
	WriteFileBytes(tagFile, "changed");
	Check(WorldSaveTransaction::Protect(revisionFile), "prepare last image");
	disk::rename(pending / "old/revision.xml", pending / "draft");
	Check(WorldSaveTransaction::Finish(false), "recover prepared image before publication");
	CheckRestoredFiles(profile);

	// Old pending records have no integrity information. Do not silently
	// promote them. A leftover committed directory is cleanup-only.
	Put(oldTag, "legacy");
	Check(!WorldSaveTransaction::Recover(world) && disk::exists(oldTag), "preserve unverifiable legacy journal");
	CheckRestoredFiles(profile);
	disk::rename(pending, journal / "done");
	Check(WorldSaveTransaction::Recover(world) && !disk::exists(journal / "done"), "clean legacy committed journal");
	CheckRestoredFiles(profile);
}

#ifdef PE_HAS_ASYNC_WORLD_SAVE
static void MeasureRollbackCallbacks(const char* dir)
{
	using Tx = WorldSaveTransaction;
	using Clock = std::chrono::steady_clock;
	const auto owner = std::this_thread::get_id();
	constexpr int count = 65536;
	for (bool wait : {true, false})
	{
		// Model the region-cache lookup and dirty-bit update with a fixed
		// permutation. Do not include setup, disk replay or idle polls.
		std::map<int, bool> dirty;
		for (int i = 0; i < count; ++i) dirty.emplace(i, false);
		Check(Tx::Begin(dir), "begin callback measurement");
		int visited = 0;
		bool ordered = true;
		Clock::time_point firstCallback;
		for (int i = 0; i < count; ++i)
		{
			Tx::OnRollback([&, i] {
				if (i == 0) firstCallback = Clock::now();
				const int key = (i * 25173 + 13849) & (count - 1);
				const auto entry = dirty.find(key);
				if (visited != i || std::this_thread::get_id() != owner ||
					entry == dirty.end() || entry->second) ordered = false;
				else entry->second = true;
				++visited;
			});
		}
		Check(Tx::StartRollback(), "start callback measurement");
		int batches = 0;
		double peak = 0, total = 0;
		int result;
		do
		{
			const int before = visited;
			const auto start = Clock::now();
			result = Tx::PollWork(wait);
			const auto end = Clock::now();
			if (visited > before)
			{
				const double ms = std::chrono::duration<double, std::milli>(end - (before ? start : firstCallback)).count();
				++batches;
				total += ms;
				if (ms > peak) peak = ms;
			}
			else if (result == 0) Sleep(1);
			if (result == 0)
				Check(!wait && Tx::Active() && Tx::WorkPending() && !Tx::Owns(dir), "retain callback ownership");
		} while (result == 0);
		Check(result == 1 && visited == count && ordered && !Tx::Active() && !Tx::WorkPending() &&
			(wait ? batches == 1 : batches > 1), "each dirty bit restored once in order on the owner");
		std::printf("WORLD_SAVE_ROLLBACK mode=%s callbacks=%d batches=%d peak_ms=%.3f total_ms=%.3f\n",
			wait ? "drain" : "sliced", visited, batches, peak, total);
	}
}

static void CheckAsyncJournal(const disk::path& profile)
{
	using Tx = WorldSaveTransaction;
	const char* dir = "worlds/AsyncJournal/";
	const char* tag = "worlds/AsyncJournal/tag.xml";
#ifdef _MSC_VER
	// Both begin and ordinary work use CollectJournalWork. Hold a worker
	// past result publication to exercise the gap before its handle signals.
	struct ExitGate
	{
		std::atomic<bool>& entered;
		std::atomic<bool>& release;
		~ExitGate()
		{
			const auto start = GetTickCount64();
			entered = true;
			while (!release && GetTickCount64() - start < 250) Sleep(1);
		}
	};
	std::atomic<bool> entered{false}, releaseExit{false};
	Check(Tx::Begin(dir) && Tx::StartWork([&] {
		thread_local ExitGate gate{entered, releaseExit};
		return true;
	}, false), "start journal exit guard");
	const auto until = GetTickCount64() + 5000;
	while (!entered && GetTickCount64() < until) Sleep(1);
	const auto pollStart = std::chrono::steady_clock::now();
	const int polled = Tx::PollWork(false);
	const auto elapsed = std::chrono::steady_clock::now() - pollStart;
	const bool retained = Tx::WorkPending();
	releaseExit = true;
	const int drained = Tx::PollWork(true);
	std::printf("WORLD_SAVE_EXIT_POLL status=%d elapsed_ms=%.3f\n", polled,
		std::chrono::duration<double, std::milli>(elapsed).count());
	Check(entered && polled == 0 && retained && drained == 1 && Tx::Owns(dir) && Tx::Finish(false),
		"nonblocking journal poll must not join a worker in thread teardown");
#endif
	// A single locked output must fail a grouped flush. The other files
	// must all be recoverable even when their own flushes succeeded.
	for (bool fail : {true, false})
	{
		Check(Tx::Begin(dir), "start grouped flush");
		for (int i = 0; i < 8; ++i)
		{
			auto name = std::string(dir) + std::to_string(i) + ".xml";
			Put(profile / name, "old");
			Check(Tx::Protect(name), "protect grouped output");
			Put(profile / name, "new");
		}
		HANDLE held = INVALID_HANDLE_VALUE;
		if (fail)
		{
			held = CreateFileW((profile / dir / "4.xml").c_str(), GENERIC_READ, FILE_SHARE_READ,
				nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
			Check(held != INVALID_HANDLE_VALUE, "lock for grouped flush");
		}
		Check(Tx::StartWork({}, true), "start grouped seal");
		const int result = Tx::PollWork(true);
		if (fail)
		{
			CloseHandle(held);
			Check(result == -1 && Tx::StartRollback() && Tx::PollWork(true) == 1, "recover grouped flush failure");
		}
		else Check(result == 1, "grouped flush succeeded");
		for (int i = 0; i < 8; ++i)
			Check(ReadBytes((std::string(dir) + std::to_string(i) + ".xml").c_str()) == (fail ? "old" : "new"),
				"all grouped output bytes");
	}
	const auto asyncRevision = profile / dir / "revision.xml";
	for (const auto& value : std::vector<std::string>{"", "invalid", "7", "12\r\n", "9.1", std::string(64, '1')})
	{
		Put(asyncRevision, value.c_str());
		Check(Tx::StartBegin(dir) && Tx::TakeOpenedRevision(dir).empty() && Tx::PollBegin(true) == 1,
			"revision unavailable before lock handoff");
		const auto expected = value == "7" || value == "12\r\n" ? value : std::string();
		Check(Tx::TakeOpenedRevision("worlds/other/").empty() && Tx::Pause(true) &&
			Tx::TakeOpenedRevision(dir).empty() && Tx::Pause(false) &&
			Tx::TakeOpenedRevision(dir) == expected && Tx::TakeOpenedRevision(dir).empty() &&
			Tx::Finish(false), "opening revision belongs to its unpaused owner and is consumed once");
	}
	Put(asyncRevision, "99");
	const auto heldRevision = CreateFileW(asyncRevision.c_str(), GENERIC_READ, 0, nullptr, OPEN_EXISTING, 0, nullptr);
	Check(heldRevision != INVALID_HANDLE_VALUE && Tx::StartBegin(dir) && Tx::PollBegin(true) == 1 &&
		Tx::TakeOpenedRevision(dir).empty() && Tx::Finish(false), "locked revision requires a fresh check");
	CloseHandle(heldRevision);
	disk::remove(asyncRevision);
	Put(profile / tag, "original");
	const auto owner = std::this_thread::get_id();
	int rollbacks = 0;
	std::thread::id restored;
	auto rollback = [&] { ++rollbacks; restored = std::this_thread::get_id(); };
	auto guarded = [&] {
		return Tx::Active() && !Tx::Owns(dir) && !Tx::Begin(dir) && !Tx::Finish(true) &&
			!Tx::Protect("worlds/ASYNCJOURNAL/./tag.xml") && !CFileUtils::DeleteFile(tag) &&
			Tx::Protect("worlds/AsyncJournal2/tag.xml") && Tx::Protect("temp/settings.xml");
	};
	Check(Tx::StartBegin(dir) && Tx::WorkPending() && guarded() && !Tx::StartBegin(dir) &&
		!Tx::Recover(dir) && !Tx::Pause(true) && !Tx::StartWork({}, true) && !Tx::StartRollback() &&
		Tx::PollWork(true) == -1, "pending begin is guarded until accepted by its owner");
	bool blocked = false;
	std::thread contender([&] {
		const auto alias = Path(profile / "worlds/ASYNCJOURNAL");
		blocked = !Tx::Recover(alias) && !Tx::Begin(alias) && !Tx::StartBegin(alias) &&
			Tx::PollBegin(true) == -1 && !CFileUtils::DeleteFile(tag) && Tx::Protect("temp/settings.xml");
	});
	contender.join();
	Check(blocked && Tx::PollBegin(true) == 1 && !Tx::WorkPending() && Tx::PollBegin(false) == -1 &&
		Tx::Owns(dir) && Tx::Pause(true), "accept one async begin and pause before backup");
	auto foreignBlocked = [&] {
		bool denied = false;
		std::thread writer([&] {
			const auto alias = Path(profile / "worlds/ASYNCJOURNAL");
			denied = Tx::IsReserved(alias) && !Tx::IsReserved("worlds/AsyncJournal2/") &&
				!Tx::Begin(alias + "/sub") && !Tx::Protect("worlds/ASYNCJOURNAL/./tag.xml") &&
				!CFileUtils::DeleteFile(tag) && !CFileUtils::OpenFile(tag, DiskFileMode::Write).IsValid() &&
				Tx::Begin("worlds/AsyncJournal2/") && Tx::Protect("temp/settings.xml") &&
				!Tx::Protect(tag) && Tx::Finish(false);
		});
		writer.join();
		return denied;
	};
	Check(foreignBlocked(), "a paused journal still rejects unrelated NPL writers");
	Check(guarded() && !Tx::StartWork({}, true) && !Tx::StartRollback() && Tx::Pause(false) && Tx::Owns(dir),
		"paused world write guard");
	Check(foreignBlocked(), "foreign writes remain blocked after the owner accepts its journal");
	const auto lod = std::string(dir) + "blockWorld.lastsave/0_0.raw.lod";
	const auto tempLod = lod + ".20270102T040506.123456-5.writing";
	disk::create_directories((profile / lod).parent_path());
	bool cacheWritten = false;
	std::thread cacheWriter([&] {
		CParaFile file;
		cacheWritten = file.CreateNewFile(tempLod.c_str(), true) && file.WriteString("tile", 4) == 4 &&
			file.CloseChecked() && CParaFile::MoveFile(tempLod.c_str(), lod.c_str()) &&
			!Tx::Protect(std::string(dir) + "blockWorld.lastsave/0_0.raw") &&
			!Tx::Protect(std::string(dir) + "blockWorld.lastsave/0_0.raw.lod.xml") &&
			!Tx::Protect(std::string(dir) + "outside/0_0.raw.lod");
	});
	cacheWriter.join();
	Check(cacheWritten && ReadBytes(lod.c_str()) == "tile", "distant terrain cache writer during a save");
	Tx::OnRollback(rollback);
	// Keep the handoff open deterministically without relying on disk speed.
	std::promise<void> release;
	auto gate = release.get_future().share();
	Check(Tx::StartWork([=] {
		if (gate.wait_for(std::chrono::seconds(10)) != std::future_status::ready) return false;
		if (std::this_thread::get_id() == owner || !Tx::Owns(dir) || Tx::Finish(false)) return false;
		WriteFileBytes(tag, "staged");
		return true;
	}, false), "start journal work");
	const bool protectedWorld = Tx::WorkPending() && Tx::PollBegin(false) == -1 && Tx::PollWork(false) == 0 && guarded() &&
		!Tx::Pause(false) && !Tx::StartWork({}, true) && !Tx::StartRollback() && foreignBlocked();
	release.set_value();
	Check(Tx::PollWork(true) == 1 && protectedWorld && !Tx::WorkPending() && Tx::Owns(dir) &&
		ReadBytes(tag) == "staged", "handoff guards and owner resume");
	Check(Tx::Finish(false) && !Tx::IsReserved(dir) && !Tx::HasReservations() &&
		rollbacks == 1 && restored == owner && ReadBytes(tag) == "original" && ReadBytes(lod.c_str()) == "tile",
		"cancel after successful staging");

	for (bool raise : {false, true})
	{
		Check(Tx::Begin(dir), "begin failing worker");
		Tx::OnRollback(rollback);
		const int before = rollbacks;
		Check(Tx::StartWork([=] {
			WriteFileBytes(tag, "partial");
			if (raise) throw std::runtime_error("injected worker failure");
			return false;
		}, raise), "dispatch failing worker");
		Check(Tx::PollWork(true) == -1 && Tx::Owns(dir) && rollbacks == before && ReadBytes(tag) == "partial",
			"failed work must return the journal to the owner");
		Check(Tx::StartRollback() && Tx::WorkPending() && guarded() && !Tx::StartRollback() &&
			rollbacks == before, "failed worker permits one rollback with the original lock");
		const auto started = GetTickCount64();
		int status;
		while ((status = Tx::PollWork(false)) == 0)
		{
			Check(GetTickCount64() - started < 20000 && rollbacks == before, "async rollback timeout");
			Sleep(1);
		}
		Check(status == 1 && !Tx::Active() && !Tx::WorkPending() && Tx::PollWork(true) == -1 &&
			rollbacks == before + 1 && restored == owner && ReadBytes(tag) == "original",
			"failed worker restores on disk and returns callbacks to the original thread once");
	}

	Check(Tx::Begin(dir), "begin failed async flush");
	WriteFileBytes(tag, "unsealed");
	HANDLE lock = CreateFileW((profile / tag).c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE,
		nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
	Check(lock != INVALID_HANDLE_VALUE, "lock pending async data");
	const bool denied = Tx::StartWork({}, true) && Tx::PollWork(true) == -1;
	CloseHandle(lock);
	Check(denied && Tx::StartRollback() && Tx::PollWork(true) == 1 && !Tx::Active() &&
		ReadBytes(tag) == "original", "failed async seal can be rolled back");

	Check(Tx::Begin(dir), "begin interrupted async rollback");
	WriteFileBytes(tag, "blocked");
	bool guardedCallback = false;
	Tx::OnRollback([&] {
		guardedCallback = guarded() && !Tx::StartRollback() && Tx::PollWork(false) == -1 && Tx::PollWork(true) == -1;
		throw std::runtime_error("injected rollback callback failure");
	});
	int resumed = 0;
	for (int i = 0; i < 32768; ++i) Tx::OnRollback([&] { ++resumed; });
	Tx::OnRollback(rollback);
	lock = CreateFileW((profile / tag).c_str(), GENERIC_READ, FILE_SHARE_READ,
		nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
	Check(lock != INVALID_HANDLE_VALUE, "hold replacement target open");
	Check(Tx::StartRollback(), "start failed replay with many callbacks");
	const auto replayStart = GetTickCount64();
	while (!resumed)
	{
		Check(Tx::PollWork(false) == 0 && GetTickCount64() - replayStart < 20000, "wait for first callback batch");
		if (!resumed) Sleep(1);
	}
	const bool suspended = resumed < 32768 && rollbacks == 3 && guarded() && Tx::WorkPending() &&
		!Tx::Recover(dir) && !Tx::StartRollback() && !Tx::Pause(false);
	const bool pending = Tx::PollWork(true) == -1 && resumed == 32768 && !Tx::Active() &&
		!Tx::WorkPending() && !Tx::StartRollback() && Tx::PollWork(true) == -1;
	const bool failedBegin = Tx::StartBegin(dir) && Tx::PollBegin(true) == -1 &&
		!Tx::WorkPending() && !Tx::Active() && !Tx::Finish(false);
	CloseHandle(lock);
	Check(suspended && pending && failedBegin && guardedCallback && rollbacks == 4 && restored == owner && ReadBytes(tag) == "blocked",
		"blocked replay terminates and runs remaining callbacks under guard");
	Check(Tx::StartBegin(dir), "retry async begin after releasing the locked target");
	const auto beginStart = GetTickCount64();
	int beginResult;
	while ((beginResult = Tx::PollBegin(false)) == 0)
	{
		Check(GetTickCount64() - beginStart < 20000, "async begin timeout");
		Sleep(1);
	}
	Check(beginResult == 1 && Tx::Owns(dir) && ReadBytes(tag) == "original" && rollbacks == 4,
		"async begin replays the preserved record without repeating callbacks");
	WriteFileBytes(tag, "reopened");
	Check(Tx::Finish(false) && ReadBytes(tag) == "original", "new journal captures the recovered file again");

	bool dispatched = false;
	std::thread abandoned([&] { dispatched = Tx::StartBegin(dir); });
	abandoned.join();
	const auto exitStart = GetTickCount64();
	while (Tx::Active())
	{
		Check(GetTickCount64() - exitStart < 20000, "abandoned begin timeout");
		Sleep(1);
	}
	Check(dispatched && Tx::Recover(dir), "owner exit releases an uncollected begin for recovery");

	Check(Tx::Begin(dir) && !Tx::Protect("worlds/") && Tx::Finish(false),
		"the writer cannot remove an ancestor of its journal");
	Check(Tx::Begin(dir), "begin async commit");
	Tx::OnRollback(rollback);
	bool detached = false;
	Check(Tx::StartWork([=] { WriteFileBytes(tag, "published"); return true; }, true, [&](bool ok) {
		detached = ok && std::this_thread::get_id() != owner && !Tx::Owns(dir) &&
			!Tx::Protect(tag) && !Tx::Protect("worlds/AsyncJournal/cache.imp") &&
			Tx::Protect("worlds/AsyncJournal/cache.region.imp") && foreignBlocked();
		throw std::runtime_error("injected optional cache failure");
	}), "dispatch async seal");
	const auto start = GetTickCount64();
	int result;
	while ((result = Tx::PollWork(false)) == 0)
	{
		Check(GetTickCount64() - start < 20000, "async commit timeout");
		Sleep(1);
	}
	Check(result == 1 && detached && !Tx::Active() && !Tx::WorkPending() && rollbacks == 4 &&
		Tx::Recover(dir) && ReadBytes(tag) == "published", "successful async seal persists and releases the lock");
	MeasureRollbackCallbacks(dir);
}

class AsyncSaveTestWorld : public CBlockWorld
{
public:
	BlockRegion region;
	std::vector<std::unique_ptr<BlockRegion>> extra;
	const std::thread::id owner = std::this_thread::get_id();
	int cached = 0;
	bool ownerOnly = true;

	void CacheDistantRegion(BlockRegion& saved, const std::string& raw) override
	{
		if (raw.empty()) return;
		ownerOnly = ownerOnly && std::this_thread::get_id() == owner && !saved.IsModified();
		++cached;
	}

	void SetExtendedForTest(bool extended) { m_requiresExtendedHeight = extended; }
	void AddRegions(int count)
	{
		m_requiresExtendedHeight = true;
		for (int i = 1; i < count; ++i)
		{
			extra.emplace_back(std::make_unique<BlockRegion>(i % 64, i / 64, this));
			m_pRegions[i] = m_regionCache[i] = extra.back().get();
		}
	}
	AsyncSaveTestWorld() : region(0, 0, this)
	{
		GetWorldInfo().ResetWorldName("worlds/AsyncTest/worldconfig.txt");
		m_pRegions[0] = &region;
		m_regionCache[0] = &region;
	}
	~AsyncSaveTestWorld()
	{
		AsyncWorldSave::Release();
		m_regionCache.clear();
		m_pRegions[0] = nullptr;
	}
};

static void CheckGeneratedTerrainAndTemplates(const disk::path& app, const disk::path& profile)
{
	const std::string dir = "worlds/InstalledTerrain/";
	const auto raw = dir + "blockWorld/0_0.raw";
	const auto xml = dir + "blockWorld/0_0.region.xml";
	const auto stage = dir + "blockWorld.lastsave/0_0.region.xml";
	disk::create_directories((app / raw).parent_path());
	disk::create_directories((profile / stage).parent_path());
	const auto flags = BlockTemplate::batt_obstruction | BlockTemplate::batt_solid | BlockTemplate::batt_cubeModel;
	{
		AsyncSaveTestWorld blocks;
		blocks.GetWorldInfo().ResetWorldName((dir + "worldconfig.txt").c_str());
		auto* single = blocks.RegisterTemplate(4011, flags, 0);
		auto* grouped = blocks.RegisterTemplate(4012, flags, 0);
		auto& region = blocks.region;
		blocks.SetGeneratingTerrain(true);
		region.SetBlockTemplateByIndex(3, 8, 2, single);
		region.SetBlockUserDataByIndex(3, 8, 2, 77889);
		blocks.SetGeneratingTerrain(false);
		Check(region.IsModified() && !region.HasBlockEdits(), "flat terrain needs saving but permits recovery");
		WorldGen::ChunkColumnBuffer column;
		column.Reset(1, 0);
		column.FillBox(0, 1, 0, 15, 4, 15, grouped->GetID(), 311);
		Check(column.CommitToRegion(&blocks, &region, 1, 0) && !blocks.IsGeneratingTerrain() &&
			region.IsModified() && !region.HasBlockEdits(), "native generator distinguishes edits");
		Check(WorldSaveTransaction::Begin(dir) && blocks.SaveToFile(true) && !region.IsModified() &&
			WorldSaveTransaction::Finish(false) && region.IsModified() && !region.HasBlockEdits(),
			"rolling back a save restores the original dirty reason");
		region.SetBlockUserDataByIndex(3, 8, 2, 77890);
		Check(region.HasBlockEdits() && column.CommitToRegion(&blocks, &region, 1, 0) && region.HasBlockEdits(),
			"generation cannot erase an earlier user edit");
		region.SaveToFile(Path(app / raw).c_str());
		Check(!region.IsModified() && !region.HasBlockEdits(), "save clears both dirty flags");
	}
	AsyncSaveTestWorld loaded;
	loaded.GetWorldInfo().ResetWorldName((dir + "worldconfig.txt").c_str());
	loaded.SetUseAsyncLoadWorld(false);
	loaded.region.Load();
	auto verify = [](BlockRegion& region) {
		auto* hidden = region.GetBlockTemplateByIndex(3, 8, 2);
		Check(hidden && hidden->GetID() == 4011 && hidden->IsMatchAttribute(BlockTemplate::batt_invisible) &&
			!hidden->IsMatchAttribute(BlockTemplate::batt_obstruction) &&
			region.GetBlockUserDataByIndex(3, 8, 2) == 77890 &&
			region.GetBlockTemplateIdByIndex(21, 2, 5) == 4012 && region.GetBlockUserDataByIndex(21, 2, 5) == 311,
			"single and grouped plugin blocks retain their IDs and data");
	};
	verify(loaded.region);
	RegionXmlRules rules;
	rules.regional["EntityCode"] = true;
	const auto text = "<entities><entity class=\"EntityCode\" item_id=\"4011\" bx=\"3\" by=\"8\" bz=\"2\"/></entities>";
	WriteFileBytes(stage.c_str(), text);
	Check(loaded.SaveToFile(false, &rules) && !loaded.GetNumOfFailedBlockRegion() &&
		ReadBytes(xml.c_str()) == text && !disk::exists(profile / raw), "pair a user XML edit with installed terrain");
	loaded.region.SetBlockTemplateByIndex(1, 9, 1, loaded.RegisterTemplate(44, flags, 0));
	Check(loaded.SaveToFile(false, &rules) && !loaded.GetNumOfFailedBlockRegion(), "resave while the plugin is missing");
	AsyncSaveTestWorld reopened;
	reopened.GetWorldInfo().ResetWorldName((dir + "worldconfig.txt").c_str());
	reopened.SetUseAsyncLoadWorld(false);
	reopened.region.Load();
	verify(reopened.region);
	auto* hidden = reopened.region.GetBlockTemplateByIndex(3, 8, 2);
	Check(!reopened.GetBlockTemplate(4011) && reopened.RegisterTemplate(4011, flags, 0) == hidden &&
		hidden->IsMatchAttribute(BlockTemplate::batt_obstruction) && !hidden->IsMatchAttribute(BlockTemplate::batt_invisible) &&
		reopened.region.GetBlockUserDataByIndex(3, 8, 2) == 77890, "plugin reactivates the original cell in place");
	Check(reopened.UnregisterTemplate(4011) && !reopened.GetBlockTemplate(4011), "unregister plugin");
	verify(reopened.region);
}

static void WaitForSnapshot()
{
	int percent = 0;
	const auto start = GetTickCount64();
	while (percent < 100)
	{
		const int next = AsyncWorldSave::Poll();
		Check(next >= percent && next <= 100, "snapshot failed or progress went backwards");
		Check(GetTickCount64() - start < 20000, "snapshot timeout");
		percent = next;
		if (percent < 100) Sleep(1);
	}
}

static void CheckRegionBatches(const disk::path& profile)
{
	using Tx = WorldSaveTransaction;
	using Clock = std::chrono::steady_clock;
	AsyncSaveTestWorld blocks;
	constexpr int count = 64;
	const char* dir = "worlds/RawBatches/";
	auto& info = blocks.GetWorldInfo();
	info.ResetWorldName("worlds/RawBatches/worldconfig.txt");
	disk::create_directories(profile / info.GetBlockGameSaveDir(true));
	blocks.AddRegions(count);
	const auto material = profile / info.GetBlockMaterialFileName(true);
	const auto height = profile / info.GetBlockGameSaveDir(true) / "extended-height.xml";
	auto raw = [&](int i) { return info.GetBlockRegionFileName(i, 0, true); };
	for (int i = 0; i < count; ++i)
	{
		auto* region = blocks.GetRegion(i, 0);
		region->SetChunkColumnTimeStamp(0, 0, i + 1);
		region->SetModified(true);
	}
	auto prepare = [&](bool precapture = false) {
		blocks.cached = 0;
		Check(AsyncWorldSave::Start(&blocks), "prepare RAW batch");
		WaitForSnapshot();
		Check(AsyncWorldSave::PreparedCount() == count && AsyncWorldSave::Arm(&blocks) && Tx::Begin(dir), "arm RAW batch");
		if (precapture) Check(AsyncWorldSave::PrepareUndo() && Tx::PollWork(true) == 1, "prepare all RAW before-images");
	};
	auto rollback = [&] {
		Check(Tx::StartRollback() && Tx::PollWork(true) == 1, "restore RAW batch");
		AsyncWorldSave::Release();
		for (int i = 0; i < count; ++i)
			Check(blocks.GetRegion(i, 0)->IsModified() && !disk::exists(profile / raw(i)), "restore RAW and dirty bit");
		Check(!disk::exists(material) && !disk::exists(height), "restore native metadata");
	};
	// Cancel after preparation but before publishing any files. A retry
	// may use the same world immediately while old scratch files retire.
	prepare();
	const auto parent = (profile / dir).parent_path().parent_path();
	disk::path abandoned;
	for (const auto& file : disk::directory_iterator(parent))
		if (file.path().filename().string().find(".pe-prep-") == 0 && disk::exists(file.path() / "63.raw"))
			abandoned = file.path();
	Check(!abandoned.empty(), "find unpublished RAW batch");
	// Deny delete sharing on two files. The last unlocked RAW disappearing
	// proves the initial pass hit both locks before either one is released.
	auto waitRemoved = [](const disk::path& path, const char* message) {
		const auto start = GetTickCount64();
		while (disk::exists(path))
		{
			Check(GetTickCount64() - start < 5000, message);
			Sleep(1);
		}
	};
	const auto reused = abandoned / "0.raw", locked = abandoned / "1.raw";
	const auto unrelated = parent / ".pe-prep-other-client" / "0.raw";
	Put(unrelated, "other client");
	const auto replacement = abandoned / "replacement.tmp";
	Put(replacement, "replacement");
	HANDLE blocked = CreateFileW(locked.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr,
		OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
	HANDLE replaced = CreateFileW(reused.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr,
		OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
	Check(blocked != INVALID_HANDLE_VALUE && replaced != INVALID_HANDLE_VALUE, "lock two unconsumed RAW files");
	rollback();
	waitRemoved(abandoned / "63.raw", "retire unlocked snapshots without waiting for locked RAW files");
	Check(disk::exists(locked) && disk::exists(reused), "both injected sharing violations reached cleanup");
	CloseHandle(replaced);
	Check(MoveFileExW(replacement.c_str(), reused.c_str(), MOVEFILE_REPLACE_EXISTING) != FALSE,
		"replace a locked name between delete attempts");
	CloseHandle(blocked);
	waitRemoved(locked, "retry locked RAW after the owner stopped polling");
	Check(disk::exists(reused) && disk::file_size(reused) == 11 && disk::exists(unrelated),
		"retry never removes a replacement at the same path or another client's batch");
	disk::remove(reused);
	waitRemoved(abandoned, "retry removal of the original empty directory");
	disk::remove(unrelated);
	disk::remove(unrelated.parent_path());

	// Cancel immediately after dispatch, before polling a completed write.
	// No subsequent save should be required to join the last writer.
	DWORD handlesBefore = 0, handlesAfter = 0;
	Check(GetProcessHandleCount(GetCurrentProcess(), &handlesBefore) != FALSE, "count handles before RAW cancellation");
	const auto burst = GetTickCount64();
	for (int i = 0; i < 16; ++i)
	{
		while (!AsyncWorldSave::Start(&blocks))
		{
			Check(GetTickCount64() - burst < 20000, "drain cancelled RAW batches under backpressure");
			Sleep(1);
		}
		while (AsyncWorldSave::IsCapturing())
			Check(AsyncWorldSave::Poll() >= 0, "dispatch snapshot writer before cancellation");
		AsyncWorldSave::Release();
	}
	int idle = 0;
	while (idle < 3)
	{
		bool found = false;
		for (const auto& file : disk::directory_iterator(parent))
			if (file.path().filename().string().find(".pe-prep-") == 0) found = true;
		Check(GetProcessHandleCount(GetCurrentProcess(), &handlesAfter) != FALSE, "count handles after RAW cancellation");
		idle = !found && handlesAfter <= handlesBefore + 4 ? idle + 1 : 0;
		Check(GetTickCount64() - burst < 20000, "join cancelled RAW writers and retire their private files");
		Sleep(5);
	}
	Check(blocks.region.IsModified() && !disk::exists(profile / raw(0)),
		"cancelled RAW writes leave live data dirty and publish nothing");
	std::vector<std::string> expected;
	for (bool deferred : {false, true})
	{
		blocks.SetExtendedForTest(!deferred);
		prepare(true); // Compare publication alone with identical prepared journals.
		double peak = 0, total = 0;
		int calls = 0, workers = 0;
		const auto start = Clock::now();
		auto measure = [&](auto call) {
			const auto before = Clock::now();
			const auto result = call();
			const double ms = std::chrono::duration<double, std::milli>(Clock::now() - before).count();
			total += ms;
			if (ms > peak) peak = ms;
			++calls;
			return result;
		};
		if (!deferred)
			Check(measure([&] { return blocks.SaveToFile(true); }), "synchronous prepared RAW baseline");
		else
		{
			for (;;)
			{
				const int step = measure(AsyncWorldSave::StepRegions);
				Check(step >= 0, "step prepared RAW batch");
				if (step == 1) break;
				if (step == 2)
				{
					++workers;
					blocks.SetExtendedForTest(true); // First tall block appeared after capture.
					Check(!AsyncWorldSave::Publish(false) && Tx::PollWork(true) == 1 &&
						blocks.region.IsModified() && !blocks.cached, "worker must not update live regions");
				}
				else Check(Tx::Pause(true) && Tx::Pause(false), "suspend RAW owner slice");
			}
			Check(workers == 1 && !disk::exists(material) && !disk::exists(height), "one RAW batch and deferred headers");
			Check(measure([] { return AsyncWorldSave::Publish(false); }) && Tx::PollWork(true) == 1, "write native headers");
		}
		const double wall = std::chrono::duration<double, std::milli>(Clock::now() - start).count();
		Check(AsyncWorldSave::ConsumedCount() == count && blocks.cached == count && blocks.ownerOnly &&
			disk::exists(material) && disk::exists(height), "accept RAW once on the owner and publish both headers");
		for (int i = 0; i < count; ++i)
		{
			const auto bytes = ReadBytes(raw(i).c_str());
			if (!deferred) expected.push_back(bytes);
			Check(!blocks.GetRegion(i, 0)->IsModified() && bytes.size() > 14 && bytes == expected[i], "RAW bytes match");
		}
		std::printf("WORLD_SAVE_RAW mode=%s regions=%d calls=%d peak_ms=%.3f owner_ms=%.3f wall_ms=%.3f\n",
			deferred ? "worker" : "synchronous", count, calls, peak, total, wall);
		rollback();
	}
	int step;
	// New NPL brackets object traversal. Even a native-only edit in that
	// interval invalidates the object snapshot, including a newly dirty key.
	prepare();
	auto* late = blocks.GetRegion(count - 1, 0);
	late->SetModified(false);
	Check(AsyncWorldSave::SnapshotRegions(false) == 1 && AsyncWorldSave::StepRegions() < 0,
		"object traversal must finish before RAW capture");
	late->SetModified(true);
	Check(AsyncWorldSave::SnapshotRegions(true) == -2 && !AsyncWorldSave::Publish(false),
		"dirty set changed during object traversal");
	rollback();

	prepare();
	late->SetModified(false);
	Check(AsyncWorldSave::SnapshotRegions(false) == 1 && AsyncWorldSave::SnapshotRegions(true) == 1,
		"freeze the exact set of object-matched RAW versions");
	blocks.region.SetChunkColumnTimeStamp(0, 0, 78);
	late->SetModified(true);
	while ((step = AsyncWorldSave::StepRegions()) == 0) {}
	Check(step == 2 && Tx::PollWork(true) == 1, "write frozen RAW versions");
	while ((step = AsyncWorldSave::StepRegions()) == 0) {}
	Check(step == 1 && AsyncWorldSave::Publish(false) && Tx::PollWork(true) == 1 &&
		ReadBytes(raw(0).c_str()) == expected[0] && !disk::exists(profile / raw(count - 1)) &&
		blocks.region.IsModified() && late->IsModified() && blocks.cached == count - 2,
		"preserve the old bytes and defer both later edits");
	rollback();

	prepare();
	blocks.region.SetChunkColumnTimeStamp(0, 0, 79); // preparation is too old
	Check(AsyncWorldSave::SnapshotRegions(false) == 1 && AsyncWorldSave::SnapshotRegions(true) == 1,
		"snapshot after an edit during preparation");
	blocks.region.SetChunkColumnTimeStamp(0, 0, 80);
	Check(AsyncWorldSave::StepRegions() == -2 && !AsyncWorldSave::Publish(false),
		"missing generation must retry instead of capturing newer RAW");
	rollback();

	prepare();
	blocks.region.SetChunkColumnTimeStamp(0, 0, 81);
	while ((step = AsyncWorldSave::StepRegions()) == 0) {}
	Check(step == 2 && Tx::PollWork(true) == 1, "recapture edited RAW on worker path");
	BlockRegion decoded(0, 0, &blocks);
	Check(BlockRegion::LoadFromFile_s(&decoded, raw(0).c_str()) == S_OK && decoded.GetChunkColumnTimeStamp(0, 0) == 81,
		"latest edit is present in the published RAW");
	// The last region changes after its move, before the owner accepts it.
	blocks.GetRegion(count - 1, 0)->SetChunkColumnTimeStamp(0, 0, 82);
	while ((step = AsyncWorldSave::StepRegions()) == 0) {}
	Check(step == 1 && blocks.GetRegion(count - 1, 0)->IsModified() && blocks.cached == count - 1 &&
		AsyncWorldSave::Publish(false) && Tx::PollWork(true) == 1,
		"late edit stays dirty without caching a mismatched surface or vetoing publication");
	rollback();

	for (int i = 0; i < 500 && disk::exists(abandoned); ++i)
		std::this_thread::sleep_for(std::chrono::milliseconds(10));
	Check(!disk::exists(abandoned), "remove unconsumed scratch files after early rollback");

	// Fail the second move after the first RAW was already replaced.
	Put(profile / raw(1), "previous");
	prepare();
	HANDLE lock = CreateFileW((profile / raw(1)).c_str(), GENERIC_READ, FILE_SHARE_READ,
		nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
	Check(lock != INVALID_HANDLE_VALUE, "lock second RAW");
	while ((step = AsyncWorldSave::StepRegions()) == 0) {}
	const int outcome = step == 2 ? Tx::PollWork(true) : 0;
	CloseHandle(lock);
	Check(outcome == -1 && !blocks.cached && disk::exists(profile / raw(0)) &&
		!AsyncWorldSave::Publish(false) && Tx::StartRollback() && Tx::PollWork(true) == 1,
		"failed RAW move rolls back the partial batch without touching live regions");
	AsyncWorldSave::Release();
	Check(!disk::exists(profile / raw(0)) && ReadBytes(raw(1).c_str()) == "previous" && blocks.region.IsModified(),
		"partial batch restored previous files and retained edits");
}

// A dropped item is regional but does not require a matching block in the
// empty terrain used by these fixtures. Keep its coordinates in the named file.
static std::string RegionItemXml(size_t rx, size_t rz, const std::string& name)
{
	return "<entities><entity class=\"EntityItem\" bx=\"" + std::to_string(rx * 512 + 1) +
		"\" by=\"64\" bz=\"" + std::to_string(rz * 512 + 1) + "\" name=\"" + name +
		"\"><itemstack id=\"1\" count=\"1\"/></entity></entities>";
}

static void CheckRegionLoadFailures(const disk::path& profile)
{
	const char* file = "worlds/BadRegion/blockWorld.lastsave/0_0.raw";
	const char* saved = "worlds/BadRegion/blockWorld/0_0.raw";
	const char* stagedEntities = "worlds/BadRegion/blockWorld.lastsave/0_0.region.xml";
	const char* savedEntities = "worlds/BadRegion/blockWorld/0_0.region.xml";
	const auto newer = RegionItemXml(0, 0, "staged");
	const auto previous = RegionItemXml(0, 0, "saved");
	for (bool async : {false, true})
	{
		// The reopen at the end of each pass publishes the repaired pair.
		Put(profile / stagedEntities, newer.c_str());
		Put(profile / savedEntities, previous.c_str());
		Put(profile / saved, "installed");
		AsyncSaveTestWorld blocks;
		blocks.GetWorldInfo().ResetWorldName("worlds/BadRegion/worldconfig.txt");
		blocks.SetIsServerWorld(false);
		blocks.SetUseAsyncLoadWorld(async);
		auto& region = blocks.region;
		Put(profile / file, "broken");
		region.Load();
		for (int i = 0; i < 3000 && !region.CanUnload(); ++i)
		{
			Sleep(1);
			region.OnFrameMove();
		}
		Check(region.HasLoadFailed() && region.CanUnload() && !region.CanClear() && region.IsLocked() &&
			blocks.GetNumOfLockedBlockRegion() == 0, "reject invalid RAW without consuming a loader slot");
		region.SetModified();
		region.SaveToFile();
		blocks.AddRegions(3);
		auto& healthy = *blocks.extra.front();
		healthy.SetModified();
		healthy.SetChunkColumnTimeStamp(0, 0, async ? 24 : 23);
		// Clean region 2 was loaded successfully before its quick save was
		// damaged. Saving region 1 must not publish either half of pair 2.
		const auto stagedRaw = "worlds/BadRegion/blockWorld.lastsave/2_0.raw";
		const auto savedRaw = "worlds/BadRegion/blockWorld/2_0.raw";
		const auto stagedXml = "worlds/BadRegion/blockWorld.lastsave/2_0.region.xml";
		const auto savedXml = "worlds/BadRegion/blockWorld/2_0.region.xml";
		const auto previousLoaded = RegionItemXml(2, 0, "saved");
		const auto newerLoaded = RegionItemXml(2, 0, "staged");
		Put(profile / savedXml, previousLoaded.c_str());
		Put(profile / stagedXml, newerLoaded.c_str());
		BlockRegion seed(2, 0, &blocks);
		seed.SetModified();
		seed.SetChunkColumnTimeStamp(0, 0, 17);
		seed.SaveToFile(savedRaw);
		const auto before = ReadBytes(savedRaw);
		seed.SetModified();
		seed.SetChunkColumnTimeStamp(0, 0, 31);
		seed.SaveToFile(stagedRaw);
		const auto intact = ReadBytes(stagedRaw);
		auto& loaded = *blocks.extra.back();
		blocks.SetUseAsyncLoadWorld(false);
		loaded.Load();
		Check(!loaded.IsLoading() && !loaded.HasLoadFailed() && !loaded.IsModified() &&
			loaded.GetChunkColumnTimeStamp(0, 0) == 31 && intact != before,
			"load the newer RAW before damaging its on-disk copy");
		auto damaged = intact;
		if (async) damaged[0] ^= 0x40; // same length, invalid magic
		else damaged.resize(6);
		WriteFileBytes(stagedRaw, damaged);
		// After a restart the failed region may not have been visited. Its
		// staging pair must stay out of publication, even if XML is seen first.
		const auto unseen = "worlds/BadRegion/blockWorld.lastsave/3_4.raw";
		const auto committed = "worlds/BadRegion/blockWorld/3_4.raw";
		const auto xml = "worlds/BadRegion/blockWorld/3_4.region.xml";
		Put(profile / committed, "original");
		const auto previousUnseen = RegionItemXml(3, 4, "saved");
		const auto newerUnseen = RegionItemXml(3, 4, "staged");
		Put(profile / xml, previousUnseen.c_str());
		Put(profile / "worlds/BadRegion/blockWorld.lastsave/3_4.region.xml", newerUnseen.c_str());
		WriteFileBytes(unseen, std::string("colb\0\0\0\0\4\0\0\x40", 12));
		if (async)
		{
			Check(AsyncWorldSave::Start(&blocks), "prepare healthy region despite failed neighbor");
			WaitForSnapshot();
			Check(AsyncWorldSave::Arm(&blocks) && WorldSaveTransaction::Begin("worlds/BadRegion/"), "arm partial save");
			int step;
			do {
				step = AsyncWorldSave::StepRegions();
				if (step == 2) Check(WorldSaveTransaction::PollWork(true) == 1, "write healthy neighbor");
			} while (step == 0 || step == 2);
			Check(step == 1 && AsyncWorldSave::Publish(true) && WorldSaveTransaction::PollWork(true) == 1 &&
				AsyncWorldSave::Seal() && WorldSaveTransaction::PollWork(true) == 1, "seal partial save");
			AsyncWorldSave::Release();
		}
		else Check(blocks.SaveToFile(true) && blocks.SaveToFile(false), "publish healthy neighbor");
		Check(!loaded.IsModified() && blocks.FailedRegionFiles()[2] && ReadBytes(savedRaw) == before &&
			ReadBytes(savedXml) == previousLoaded && ReadBytes(stagedRaw) == damaged && ReadBytes(stagedXml) == newerLoaded,
			"damage after load preserves the committed pair and both quick-save files");
		Check(!region.IsModified() && !healthy.IsModified() && blocks.GetNumOfFailedBlockRegion() == 3 &&
			ReadBytes(committed) == "original" && ReadBytes(xml) == previousUnseen &&
			ReadBytes(file) == "broken" && ReadBytes(saved) == "installed" &&
			ReadBytes(stagedEntities) == newer && ReadBytes(savedEntities) == previous,
			"failed load protects both RAW and entity copies");
		const auto good = ReadBytes("worlds/BadRegion/blockWorld/1_0.raw");
		WriteFileBytes(file, good);
		blocks.SetUseAsyncLoadWorld(false);
		Check(region.RetryLoad() && !region.IsLocked() && blocks.GetNumOfFailedBlockRegion() == 2 &&
			region.GetChunkColumnTimeStamp(0, 0) == (async ? 24 : 23), "retry reads repaired file");
		WriteFileBytes(unseen, good);
		WriteFileBytes(stagedRaw, intact);
		Check(blocks.SaveToFile(true) && blocks.GetNumOfFailedBlockRegion() == 2 &&
			blocks.SaveToFile(false) && !blocks.GetNumOfFailedBlockRegion() &&
			ReadBytes(savedRaw) == intact && ReadBytes(savedXml) == newerLoaded && ReadBytes(committed) == good,
			"a full save revalidates repaired files without a world restart");
		AsyncSaveTestWorld reopened;
		reopened.GetWorldInfo().ResetWorldName("worlds/BadRegion/worldconfig.txt");
		Check(reopened.SaveToFile(false) && !reopened.GetNumOfFailedBlockRegion() && ReadBytes(committed) == good &&
			ReadBytes(xml) == newerUnseen, "reopen publishes valid unvisited quick saves");
		Check(ReadBytes(savedRaw) == intact && ReadBytes(savedXml) == newerLoaded,
			"reopen after repair publishes a valid RAW with no chunks and its matching XML");
	}

	AsyncSaveTestWorld blocks;
	blocks.GetWorldInfo().ResetWorldName("worlds/BadRegion/worldconfig.txt");
	// A good committed region cannot mask an inaccessible newer quick save.
	blocks.region.SetModified();
	blocks.region.SaveToFile(saved);
	Check(!blocks.region.IsModified(), "create valid fallback");
	{
		BlockRegion imported(0, 0, &blocks);
		Check(BlockRegion::LoadFromFile_s(&imported, "worlds/BadRegion/missing.raw") == E_FAIL &&
			imported.HasLoadFailed(), "explicit import cannot fall back to another RAW");
	}
	{
		BlockRegion truncated(0, 0, &blocks);
		const char* legacy = "worlds/BadRegion/truncated.raw";
		WriteFileBytes(legacy, std::string("colb\0\0\0\0\4\0\0\x40", 12));
		Check(BlockRegion::LoadFromFile_s(&truncated, legacy) == E_FAIL && truncated.HasLoadFailed(),
			"legacy RAW missing its custom-data terminator cannot trigger generation");
		const std::string prefix("colb\0\0\0\0\4\0\0\x40\x64\0\0\0\x40\1", 18);
		for (const auto& field : {std::string("\x02\x01\x02\x01\x80", 5), std::string("\x0d", 1),
			std::string("\x0d\x80\x80\x80\x80\x10", 6)})
		{
			BlockRegion invalid(0, 0, &blocks);
			WriteFileBytes(legacy, prefix + field);
			Check(BlockRegion::LoadFromFile_s(&invalid, legacy) == E_FAIL && invalid.HasLoadFailed(),
				"truncated or overflowing encoded values must fail the entire RAW");
		}
	}
	Put(profile / file, "broken");
	HANDLE lock = CreateFileW((profile / file).c_str(), GENERIC_READ, 0, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
	Check(lock != INVALID_HANDLE_VALUE, "lock staging RAW");
	const auto shadow = Path(profile / "shadow") + "/";
	WriteFileBytes((shadow + file).c_str(), ReadBytes(saved));
	auto* manager = CFileManager::GetInstance();
	Check(manager->AddSearchPath(shadow.c_str()), "same-name older region on search path");
	blocks.SetUseAsyncLoadWorld(false);
	blocks.region.Load();
	CloseHandle(lock);
	manager->RemoveSearchPath(shadow.c_str());
	Check(blocks.region.HasLoadFailed() && ReadBytes(file) == "broken", "unreadable staging is not missing");

	AsyncSaveTestWorld streaming;
	streaming.GetWorldInfo().ResetWorldName("worlds/Streaming/worldconfig.txt");
	streaming.SetIsServerWorld(false);
	streaming.SetUseAsyncLoadWorld(true);
	streaming.AddRegions(2);
	streaming.extra.front()->Load(); // No owner tick until after the save.
	streaming.region.SetModified();
	streaming.region.SetChunkColumnTimeStamp(0, 0, 41);
	Check(streaming.extra.front()->IsLoading() && AsyncWorldSave::Start(&streaming), "prepare during streaming");
	WaitForSnapshot();
	Check(AsyncWorldSave::Arm(&streaming) && WorldSaveTransaction::Begin("worlds/Streaming/"),
		"native loading of an unrelated region does not veto save");
	int step;
	do { step = AsyncWorldSave::StepRegions(); } while (step == 0);
	Check(step == 2, "transfer RAW to worker");
	streaming.region.SetChunkColumnTimeStamp(0, 0, 42);
	Check(WorldSaveTransaction::PollWork(true) == 1, "publish snapshot");
	do { step = AsyncWorldSave::StepRegions(); } while (step == 0);
	Check(step == 1 && AsyncWorldSave::Publish(true) && WorldSaveTransaction::PollWork(true) == 1 &&
		AsyncWorldSave::Seal() && WorldSaveTransaction::PollWork(true) == 1, "seal while streaming");
	AsyncWorldSave::Release();
	const auto path = streaming.GetWorldInfo().GetBlockRegionFileName(0, 0, false);
	auto timestamp = [&]() {
		BlockRegion diskRegion(0, 0, &streaming);
		Check(BlockRegion::LoadFromFile_s(&diskRegion, path.c_str()) == S_OK, "decode full save");
		return diskRegion.GetChunkColumnTimeStamp(0, 0);
	};
	Check(streaming.region.IsModified() && timestamp() == 41 && !streaming.cached, "seal snapshot and retain new edit");
	Check(streaming.SaveToFile(false) && !streaming.region.IsModified() && timestamp() == 42,
		"next full save publishes the later edit");
	streaming.region.SetLocked(true);
	Check(streaming.SaveToFile(true), "clean script batch may be skipped");
	streaming.region.SetModified();
	Check(!streaming.SaveToFile(true) && AsyncWorldSave::Start(&streaming), "dirty batch waits during async save");
	WaitForSnapshot();
	Check(AsyncWorldSave::Arm(&streaming) && WorldSaveTransaction::Begin("worlds/Streaming/") &&
		AsyncWorldSave::StepRegions() == 0, "wait for script batch to finish");
	streaming.region.SetLocked(false);
	// Force a multi-slice capture without a machine-specific time assertion.
	// Every yield invalidates the last partial snapshot of this same region.
	const std::string largeTag(8 * 1024 * 1024, 't');
	BlockRegion::SetTag_s(&streaming.region, largeTag.c_str());
	for (int tries = 0; tries < 100; ++tries)
	{
		step = AsyncWorldSave::StepRegions();
		if (step == 2) Check(WorldSaveTransaction::PollWork(true) == 1, "write after unlock");
		if (step == 1) break;
		streaming.region.SetChunkColumnTimeStamp(0, 0, 43 + tries);
	}
	Check(step == 1 && streaming.region.IsModified() && AsyncWorldSave::Publish(true) &&
		WorldSaveTransaction::PollWork(true) == 1 && AsyncWorldSave::Seal() && WorldSaveTransaction::PollWork(true) == 1,
		"continuous changes progress without dropping edits");
	BlockRegion captured(0, 0, &streaming);
	const char* tag = nullptr;
	Check(BlockRegion::LoadFromFile_s(&captured, path.c_str()) == S_OK &&
		BlockRegion::GetTag_s(&captured, &tag) == S_OK && tag && largeTag == tag &&
		captured.GetChunkColumnTimeStamp(0, 0) < streaming.region.GetChunkColumnTimeStamp(0, 0),
		"continuous changes leave a complete readable snapshot");
	AsyncWorldSave::Release();
}

// No region XML in this world. Verify the actual archived bytes and prove
// that a failed selection leaves the last usable ZIP available for recovery.
static void CheckTerrainOnlyBackup(const disk::path& profile, const std::string& oldRaw, const std::string& newRaw)
{
	using Tx = WorldSaveTransaction;
	const std::string dir = "worlds/TerrainOnly/";
	const auto full = dir + "blockWorld/", stage = dir + "blockWorld.lastsave/";
	disk::create_directories(profile / full);
	disk::create_directories(profile / stage);
	const auto zip = Path(profile / "terrain-only.zip");
	auto rules = std::make_shared<RegionXmlRules>();
	rules->privateKey = "owner";
	rules->regional["EntityCode"] = true;
	auto backup = [&] {
		Check(Tx::Begin(dir) && AsyncWorldBackup::StartChecked(dir, "TerrainOnly", zip, false, rules),
			"start terrain backup");
		int status = 0;
		for (int i = 0; i < 5000 && status >= 0 && status < 100; ++i)
		{
			status = AsyncWorldBackup::Poll();
			if (status >= 0 && status < 100) std::this_thread::sleep_for(std::chrono::milliseconds(1));
		}
		AsyncWorldBackup::Release();
		Check(Tx::Finish(status == 100) && (status == 100 || status < 0), "finish terrain-only backup");
		return status == 100;
	};
	auto verify = [&](const char* name, const std::string& bytes, bool expectCache) {
		auto* manager = CFileManager::GetInstance();
		Check(manager->OpenArchive(zip), "mount terrain-only backup");
		const std::string root = "TerrainOnly/blockWorld.lastsave/";
		CParaFile entry;
		const bool matched = entry.OpenFile((root + name).c_str()) && entry.getSize() == bytes.size() &&
			std::string(entry.getBuffer(), entry.getSize()) == bytes;
		entry.close();
		const bool cache = manager->DoesFileExist((root + "0_0.region.imp").c_str());
		const bool duplicate = manager->DoesFileExist((root +
			(std::string(name) == "0_0.raw" ? "Old_House_0_0.raw" : "0_0.raw")).c_str());
		manager->CloseArchive(zip);
		Check(matched && !duplicate && cache == expectCache, "one verified terrain generation and its cache");
	};
	const auto original = full + "0_0.raw", quick = stage + "0_0.raw", legacy = full + "Old_House_0_0.raw";
	const auto cache = stage + "0_0.region.imp";
	const auto truncated = newRaw.substr(0, newRaw.size() - 1);
	WriteFileBytes(original.c_str(), oldRaw);
	Check(backup(), "published terrain alone needs no XML");
	verify("0_0.raw", oldRaw, false);
	WriteFileBytes(quick.c_str(), truncated);
	WriteFileBytes(cache.c_str(), "new cache");
	Check(backup(), "fall back to published terrain without XML");
	verify("0_0.raw", oldRaw, false);
	Check(ReadBytes(original.c_str()) == oldRaw && ReadBytes(quick.c_str()) == truncated &&
		ReadBytes(cache.c_str()) == "new cache", "a backup must not repair source files in place");
	disk::rename(profile / original, profile / legacy);
	Check(backup(), "restore legacy terrain name on fallback");
	verify("Old_House_0_0.raw", oldRaw, false);

	const auto previous = ReadBytes(zip.c_str());
	auto reject = [&](const char* reason) {
		Check(!backup() && ReadBytes(zip.c_str()) == previous, reason);
	};
	WriteFileBytes(original.c_str(), newRaw);
	reject("ambiguous published terrain");
	disk::remove(profile / original);
	disk::remove(profile / legacy);
	reject("truncated staged terrain without a fallback");
	Put(profile / quick, "");
	reject("zero-byte terrain is not an empty region");
	WriteFileBytes(quick.c_str(), truncated);
	auto invalid = oldRaw;
	invalid[0] = 0; // intact length, invalid RAW magic
	WriteFileBytes(original.c_str(), invalid);
	reject("both terrain generations invalid");
	disk::remove(profile / quick);
	reject("invalid published terrain alone");
	WriteFileBytes(quick.c_str(), newRaw);
	WriteFileBytes((stage + "Old_House_0_0.raw").c_str(), oldRaw);
	reject("ambiguous staged terrain");
	disk::remove(profile / stage / "Old_House_0_0.raw");
	Check(backup(), "a valid staged repair supersedes corrupt terrain");
	verify("0_0.raw", newRaw, true);
	disk::remove(profile / original);
	Check(backup(), "new terrain without a published copy");
	verify("0_0.raw", newRaw, true);

	const auto xml = stage + "0_0.region.xml";
	const std::string plugin = "<entities privateKey=\"owner\"><entity class=\"Plugin\" bx=\"2\" by=\"3\" bz=\"4\"/></entities>";
	WriteFileBytes(xml.c_str(), plugin);
	Check(backup(), "unvisited missing plugin must not veto a backup");
	auto* manager = CFileManager::GetInstance();
	Check(manager->OpenArchive(zip), "open missing-plugin backup");
	CParaFile entry;
	Check(entry.OpenFile("TerrainOnly/blockWorld.lastsave/0_0.region.xml") &&
		std::string(entry.getBuffer(), entry.getSize()) == plugin, "unknown XML survives byte for byte");
	entry.close();
	manager->CloseArchive(zip);
	const auto preserved = ReadBytes(zip.c_str());
	for (const auto bad : {
		"<entities privateKey=\"another\"><entity class=\"Plugin\" bx=\"2\" by=\"3\" bz=\"4\"/></entities>",
		"<entities><entity class=\"Plugin\" bx=\"512\" by=\"3\" bz=\"4\"/></entities>",
		"<entities><entity class=\"Plugin\"/></entities>",
		"<entities><entity class=\"Plugin\" bx=\"2\" by=\"3\" bz=\"4\"><voxel hash=\"missing\"/></entity></entities>"})
	{
		WriteFileBytes(xml.c_str(), bad);
		Check(!backup() && ReadBytes(zip.c_str()) == preserved, "structural and owner checks remain mandatory");
	}
	disk::remove(profile / quick);
	WriteFileBytes(xml.c_str(), "<entities><entity class=\"EntityCode\" item_id=\"219\" bx=\"2\" by=\"3\" bz=\"4\"/></entities>");
	Check(!backup() && ReadBytes(zip.c_str()) == preserved, "known fixed entities still need a RAW");
}

static void CheckRegionXmlPublication(const disk::path& profile)
{
	using Tx = WorldSaveTransaction;
	const char* dir = "worlds/RegionXml/";
	const char* config = "worlds/RegionXml/worldconfig.txt";
	const auto stage = std::string(dir) + "blockWorld.lastsave/";
	const auto full = std::string(dir) + "blockWorld/";
	const auto previous = [](size_t x) { return RegionItemXml(x, 0, "saved"); };
	const auto valid = [](size_t x) {
		return "<?xml version=\"1.0\"?>\n" + RegionItemXml(x, 0, "a &amp; b") + "\n";
	};
	const std::string broken = "<entities><entity></entities>";
	// Region 0 is already loaded. Each following sample has an unvisited
	// region of its own, so no NPL load callback can flag it before publication.
	struct Sample { bool valid; std::string xml; bool paired = true; };
	std::vector<Sample> samples = {{false, broken}, {true, valid(1)}, {false, ""}};
	std::string zip, pkg, badZip, badPkg;
	Check(AsyncWorldBackup::EncodeXml(valid(samples.size()), zip) &&
		AsyncWorldBackup::EncodePrivateXml(valid(samples.size() + 1), pkg) &&
		AsyncWorldBackup::EncodeXml(broken, badZip) && AsyncWorldBackup::EncodePrivateXml(broken, badPkg),
		"encode public and private region fixtures");
	samples.push_back({true, zip});
	samples.push_back({true, pkg});
	// Use coordinate-independent content so a wrong-region check cannot
	// accidentally hide a regression in the archive validation.
	std::string crcMismatch, invalidPkg;
	Check(AsyncWorldBackup::EncodeXml("<entities/>", crcMismatch) &&
		AsyncWorldBackup::EncodePrivateXml("<entities/>", invalidPkg) && invalidPkg.size() > 24,
		"encode region archives for corruption checks");
	// Keep both ZIP header CRCs consistent with each other, but incorrect
	// for the decoded XML. A parser-only check would accept this file.
	const auto central = crcMismatch.rfind("PK\001\002");
	Check(central != std::string::npos && central + 16 < crcMismatch.size(), "locate ZIP directory");
	crcMismatch[14] ^= 1;
	crcMismatch[central + 16] ^= 1;
	invalidPkg[24] = char(0xff); // comment length outside the archive
	samples.insert(samples.end(), {
		{false, "<entities><entity/>"}, {false, "<entity/>"},
		{false, "<entities/>trailing"}, {false, "<entities/><entities/>"},
		{false, std::string("<entities/>") + '\0' + "tail"}, {false, badZip}, {false, badPkg},
		{false, zip.substr(0, zip.size() / 2)}, {false, pkg.substr(0, pkg.size() / 2)},
		{true, "<entities/>", false}, {false, "not XML", false},
		{false, crcMismatch}, {false, invalidPkg}, {true, "<entities><voxelData/></entities>"},
		{false, "<entities>garbage</entities>"}, {true, "<entities>\n <!-- empty -->\n</entities>"},
		{false, "<entities><entity/></entities>"},
		{false, "<entities><unexpected/></entities>"},
		{false, "<entities railSpans=\"false\"/>"}, {false, "<entities railSpans=\"{[0]={}}\"/>"},
		{true, "<entities railSpans=\"{}\"/>"},
		{false, "<entities><entity class=\"EntityItem\" by=\"64\" bz=\"1\"/></entities>"},
		{false, RegionItemXml(0, 0, "wrong X")}, {false, "<entities><unexpected/></entities>", false}
	});
	samples.push_back({false, RegionItemXml(samples.size(), 1, "wrong Z")});
	// Well-formed files that cannot be loaded must not replace good data,
	// even when the first entity is valid, or the archive checksum matches.
	auto partial = valid(samples.size());
	partial.insert(partial.find("</entities>"), "<entity/>");
	samples.push_back({false, partial});
	const std::string type = "class=\"EntityItem\"";
	for (const auto replacement : {"", "class=\"\""})
	{
		auto xml = valid(samples.size());
		xml.replace(xml.find(type), type.size(), replacement);
		samples.push_back({false, xml});
	}
	std::string missingClass, unknownNode;
	Check(AsyncWorldBackup::EncodeXml("<entities><entity/></entities>", missingClass) &&
		AsyncWorldBackup::EncodePrivateXml("<entities><unexpected/></entities>", unknownNode),
		"encode well-formed but incomplete entity lists");
	samples.push_back({false, missingClass});
	samples.push_back({false, unknownNode});
	samples.push_back({true, valid(samples.size())});
	disk::create_directories(profile / stage);
	disk::create_directories(profile / full);
	for (bool async : {false, true})
	{
		AsyncSaveTestWorld blocks;
		blocks.GetWorldInfo().ResetWorldName(config);
		auto makeRaw = [&](int stamp) {
			blocks.region.SetModified(true);
			blocks.region.SetChunkColumnTimeStamp(0, 0, stamp);
			blocks.region.SaveToFile();
			Check(!blocks.region.IsModified(), "save XML test terrain");
			return ReadBytes((stage + "0_0.raw").c_str());
		};
		const auto oldRaw = makeRaw(17);
		const auto newRaw = makeRaw(31);
		Check(oldRaw != newRaw, "distinct valid terrain generations");
		if (!async) CheckTerrainOnlyBackup(profile, oldRaw, newRaw);
		// On initial load a broken entity file must not reach OnLoadBlockRegion:
		// the script would otherwise serialize an empty region over the source.
		for (bool staged : {true, false})
		{
			const auto folder = std::string("worlds/") + (staged ? "InvalidQuickXml/" : "InvalidPublishedXml/");
			const auto xml = folder + (staged ? "blockWorld.lastsave/" : "blockWorld/") + "0_0.region.xml";
			disk::create_directories(profile / folder / "blockWorld.lastsave");
			disk::create_directories(profile / folder / "blockWorld");
			WriteFileBytes(xml.c_str(), staged ? broken : crcMismatch);
			WriteFileBytes((folder + "blockWorld.lastsave/0_0.raw").c_str(), newRaw);
			if (staged) WriteFileBytes((folder + "blockWorld/0_0.region.xml").c_str(), previous(0));
			AsyncSaveTestWorld loading;
			loading.GetWorldInfo().ResetWorldName((folder + "worldconfig.txt").c_str());
			loading.SetIsServerWorld(false);
			loading.SetUseAsyncLoadWorld(async);
			loading.region.Load();
			for (int i = 0; i < 3000 && !loading.region.CanUnload(); ++i)
			{
				Sleep(1);
				loading.region.OnFrameMove();
			}
			Check(loading.region.HasLoadFailed() && loading.region.IsLocked() && loading.region.CanUnload() &&
				!loading.region.IsModified() && !loading.region.CanClear() && !loading.GetNumOfLockedBlockRegion(),
				"quarantine failed XML loads without consuming a loader slot");
			Check(loading.SaveToFile(false) && loading.GetNumOfFailedBlockRegion() == 1 &&
				ReadBytes(xml.c_str()) == (staged ? broken : crcMismatch) &&
				(!staged || ReadBytes((folder + "blockWorld/0_0.region.xml").c_str()) == previous(0)),
				"a full save preserves the failed load and the previous published XML");
		}
		for (size_t i = 0; i < samples.size(); ++i)
		{
			Check(!i || !blocks.GetRegion(static_cast<uint16_t>(i), 0), "publish without first loading the region");
			const auto stem = std::to_string(i) + "_0";
			if (samples[i].paired)
			{
				WriteFileBytes((full + stem + ".raw").c_str(), oldRaw);
				WriteFileBytes((stage + stem + ".raw").c_str(), newRaw);
			}
			WriteFileBytes((full + stem + ".region.xml").c_str(), previous(i));
			WriteFileBytes((stage + stem + ".region.xml").c_str(), samples[i].xml);
		}
		if (async)
		{
			Check(AsyncWorldSave::Start(&blocks), "prepare region XML publication");
			WaitForSnapshot();
			Check(AsyncWorldSave::Arm(&blocks) && Tx::Begin(dir) && AsyncWorldSave::Publish(true) &&
				Tx::PollWork(true) == 1 && AsyncWorldSave::Seal() && Tx::PollWork(true) == 1,
				"worker publishes healthy neighbors of corrupt region XML");
			AsyncWorldSave::Release();
		}
		else Check(blocks.SaveToFile(false), "publish healthy neighbors of corrupt region XML");
		const auto failed = blocks.FailedRegionFiles();
		for (size_t i = 0; i < samples.size(); ++i)
		{
			const auto& sample = samples[i];
			const auto stem = std::to_string(i) + "_0";
			const auto xml = stem + ".region.xml";
			Check(failed[i] == !sample.valid, ("unexpected publication status for " + xml).c_str());
			Check(ReadBytes((full + xml).c_str()) == (sample.valid ? sample.xml : previous(i)),
				"only valid region XML may replace the committed copy");
			Check(sample.xml.empty() ? disk::file_size(profile / stage / xml) == 0 :
				ReadBytes((stage + xml).c_str()) == sample.xml, "retain original staged XML for repair");
			if (sample.paired)
				Check(ReadBytes((full + stem + ".raw").c_str()) == (sample.valid ? newRaw : oldRaw) &&
					ReadBytes((stage + stem + ".raw").c_str()) == newRaw, "preserve RAW and XML as one generation");
			if (!sample.valid) WriteFileBytes((stage + xml).c_str(), valid(i));
		}
		AsyncSaveTestWorld reopened;
		reopened.GetWorldInfo().ResetWorldName(config);
		Check(reopened.SaveToFile(false) && !reopened.GetNumOfFailedBlockRegion(), "reopen after XML repair");
		for (size_t i = 0; i < samples.size(); ++i)
		{
			if (samples[i].valid) continue;
			const auto stem = std::to_string(i) + "_0";
			Check(ReadBytes((full + stem + ".region.xml").c_str()) == valid(i) &&
				(!samples[i].paired || ReadBytes((full + stem + ".raw").c_str()) == newRaw),
				"repair publishes each rejected XML with its retained terrain");
		}
	}
}

static void CheckRegionPairPublication(const disk::path& profile)
{
	using Tx = WorldSaveTransaction;
	auto rules = std::make_shared<RegionXmlRules>();
	rules->regional["EntityCode"] = true;
	rules->blocks[219] = "EntityCode";
	rules->remap[722] = 219;
	// /copyregion shifts XML coordinates but copies the RAW as-is. Keep
	// the original region stamp, and use a nontrivial local cell in both.
	auto terrain = [](uint16_t id, int16_t y, bool grouped = false) {
		CParaFile file;
		Check(file.OpenFile("<memory>", false), "create region pair terrain");
		if (grouped)
			file.WriteDWORD(0x626c6f63); // legacy header
		else
		{
			file.WriteDWORD(0x626c6f64);
			file.WriteWORD(0x0101);
			file.WriteDWORD(20); // two header fields and one single-cell chunk
			file.WriteDWORD(0);
		}
		file.WriteDWORD((37u << 16) | 37u);
		file.WriteDWORD(4);
		const auto chunk = CalcPackedChunkID(265, y, 260);
		const auto cell = CalcPackedBlockID(265, y, 260);
		if (grouped)
		{
			file.WriteDWORD(chunk | ChunkDataMask_HasCustomData);
			file.WriteEncodedUInt(1);
			file.WriteEncodedUInt(ChunkCustomDataType_Blocks);
			file.WriteEncodedUInt(id);
			file.WriteEncodedUInt(1);
			file.WriteWORD(cell);
		}
		else
		{
			file.WriteDWORD(chunk);
			file.WriteDWORD(1);
			file.WriteWORD(cell);
			file.WriteWORD(id);
		}
		const auto* bytes = static_cast<StringBuilder*>(file.GetHandlePtr());
		return std::string(bytes->c_str(), bytes->size());
	};
	auto xml = [](int x, int y, int dx = 0, const char* text = "edited") {
		return "<entities><entity class=\"EntityCode\" item_id=\"219\" bx=\"" +
			std::to_string(x * 512 + 265 + dx) + "\" by=\"" + std::to_string(y) +
			"\" bz=\"20740\"><cmd>" + text + "</cmd></entity></entities>";
	};
	const auto saved = terrain(219, 13), other = terrain(228, 13), grouped = terrain(219, 13, true);
	const auto negative = terrain(219, -17), high = terrain(219, 9000);
	std::string zipped;
	Check(AsyncWorldBackup::EncodeXml(xml(42, 13, 1), zipped), "pack displaced code block");
	// Empty strings indicate absent files. Cases 43-46 change just one
	// member, including both identical and missing copies of its companion.
	struct Sample { int x; bool valid; std::string beforeRaw, beforeXml, stagedRaw, stagedXml; };
	const std::vector<Sample> samples{
		{40, true,  saved, xml(40, 13, 0, "old"), grouped, xml(40, 13)},
		{41, false, saved, xml(41, 13, 0, "old"), other, xml(41, 13)},
		{42, false, saved, xml(42, 13), grouped, zipped},
		{43, false, saved, xml(43, 13), other, xml(43, 13)},
		{44, false, saved, xml(44, 13), other, {}},
		{45, false, saved, xml(45, 13), {}, xml(45, 9001)},
		{46, true,  saved, xml(46, 13, 0, "old"), {}, xml(46, 13)},
		{47, false, {}, "<entities/>", {}, xml(47, 13)},
		{48, true,  saved, xml(48, 13), negative, xml(48, -17)},
		{49, true,  saved, xml(49, 13), high, xml(49, 9000)},
		{50, false, saved, xml(50, 13), saved, xml(50, 14)},
		{51, true,  saved, xml(51, 13, 0, "old"), terrain(722, 13), xml(51, 13)},
	};
	for (bool async : {false, true})
	{
		const std::string dir = async ? "worlds/PairWorker/" : "worlds/PairSync/";
		const auto stage = dir + "blockWorld.lastsave/", full = dir + "blockWorld/";
		disk::create_directories(profile / stage);
		disk::create_directories(profile / full);
		AsyncSaveTestWorld blocks;
		blocks.GetWorldInfo().ResetWorldName((dir + "worldconfig.txt").c_str());
		for (const auto& row : samples)
		{
			const auto stem = std::to_string(row.x) + "_40";
			Check(!blocks.GetRegion(static_cast<uint16_t>(row.x), 40), "pair check must cover unvisited terrain");
			if (!row.beforeRaw.empty()) WriteFileBytes((full + stem + ".raw").c_str(), row.beforeRaw);
			WriteFileBytes((full + stem + ".region.xml").c_str(), row.beforeXml);
			if (!row.stagedRaw.empty()) WriteFileBytes((stage + stem + ".raw").c_str(), row.stagedRaw);
			if (!row.stagedXml.empty()) WriteFileBytes((stage + stem + ".region.xml").c_str(), row.stagedXml);
		}
		auto accepts = [&](int x, const RegionXmlRules& snapshot) {
			const auto base = CFileUtils::GetWritableFullPathForFilename(stage + std::to_string(x) + "_40");
			const auto entities = base + ".region.xml", raw = base + ".raw";
			std::string xmlBytes, rawBytes;
			return BlockRegion::ReadRegionPair(entities, CFileUtils::GetFileSize(entities.c_str()),
				raw, CFileUtils::GetFileSize(raw.c_str()), x + 64 * 40, &snapshot, xmlBytes, rawBytes);
		};
		auto legacy = *rules;
		legacy.legacyHeight = true;
		Check(accepts(40, legacy) && !accepts(48, legacy) && !accepts(49, legacy),
			"legacy sessions reject matching terrain outside 0..255");
		Check(accepts(51, legacy), "compare against remapped terrain IDs");
		legacy.remap.clear();
		Check(!accepts(51, legacy), "remaps must belong to the selected world");
		if (async)
		{
			Check(AsyncWorldSave::Start(&blocks), "prepare region pairs");
			WaitForSnapshot();
			Check(AsyncWorldSave::Arm(&blocks) && Tx::Begin(dir) && AsyncWorldSave::PublishChecked(true, rules) &&
				Tx::PollWork(true) == 1 && AsyncWorldSave::Seal() && Tx::PollWork(true) == 1, "publish checked region pairs");
			AsyncWorldSave::Release();
		}
		else Check(blocks.SaveToFile(false, rules.get()), "publish checked region pairs synchronously");
		const auto failed = blocks.FailedRegionFiles();
		auto expect = [&](const std::string& path, const std::string& bytes) {
			Check(bytes.empty() ? !disk::exists(profile / path) : ReadBytes(path.c_str()) == bytes, path.c_str());
		};
		for (const auto& row : samples)
		{
			const auto stem = std::to_string(row.x) + "_40";
			Check(failed[row.x + 64 * 40] == !row.valid, ("wrong region pair status: " + stem).c_str());
			expect(full + stem + ".raw", row.valid && !row.stagedRaw.empty() ? row.stagedRaw : row.beforeRaw);
			expect(full + stem + ".region.xml", row.valid && !row.stagedXml.empty() ? row.stagedXml : row.beforeXml);
			expect(stage + stem + ".raw", row.stagedRaw);
			expect(stage + stem + ".region.xml", row.stagedXml);
		}
	}
}

static void CheckScriptSaveCompatibility(const disk::path& profile)
{
	using Tx = WorldSaveTransaction;
	AsyncSaveTestWorld blocks;
	auto& region = blocks.region;
	auto& info = blocks.GetWorldInfo();
	info.ResetWorldName("worlds/ScriptSave/worldconfig.txt");
	const char* dir = "worlds/ScriptSave/";
	const char* xml = "worlds/ScriptSave/entity.xml";
	const auto raw = info.GetBlockRegionFileName(0, 0, true);
	disk::create_directories(profile / info.GetBlockGameSaveDir(true));
	auto edit = [&](int stamp) {
		region.SetModified(true);
		region.SetChunkColumnTimeStamp(0, 0, stamp);
	};
	auto prepare = [&] {
		Check(AsyncWorldSave::Start(&blocks), "prepare script save");
		WaitForSnapshot();
		Check(AsyncWorldSave::Arm(&blocks, true) && Tx::Begin(dir), "arm before NPL traversal");
	};
	auto reject = [&](int stamp) {
		const auto previous = ReadBytes(raw.c_str());
		const auto entity = ReadBytes(xml);
		Check(AsyncWorldSave::StepRegions() == -2 && !AsyncWorldSave::Publish(false) &&
			!AsyncWorldSave::Seal() && Tx::StartRollback() && Tx::PollWork(true) == 1,
			"old NPL cannot publish newer RAW with stale XML");
		AsyncWorldSave::Release();
		Check(previous == ReadBytes(raw.c_str()) && entity == ReadBytes(xml) &&
			region.IsModified() && region.GetChunkColumnTimeStamp(0, 0) == stamp,
			"rollback preserves previous files and latest live edit");
	};
	auto seal = [&](int stamp) {
		int result;
		do
		{
			result = AsyncWorldSave::StepRegions();
			if (result == 2) Check(Tx::PollWork(true) == 1, "write script RAW");
		} while (result == 0 || result == 2);
		Check(result == 1 && AsyncWorldSave::Publish(false) && Tx::PollWork(true) == 1 &&
			AsyncWorldSave::Seal() && Tx::PollWork(true) == 1, "seal script save");
		AsyncWorldSave::Release();
		BlockRegion diskRegion(0, 0, &blocks);
		Check(BlockRegion::LoadFromFile_s(&diskRegion, raw.c_str()) == S_OK &&
			diskRegion.GetChunkColumnTimeStamp(0, 0) == stamp &&
			ReadBytes(xml) == "<entity>" + std::to_string(stamp) + "</entity>", "matching RAW and XML on disk");
	};
	edit(40);
	Check(blocks.SaveToFile(true), "initial script RAW");
	WriteFileBytes(xml, "<entity>40</entity>");
	edit(41);
	prepare();
	Check(AsyncWorldSave::QueueText(xml, "<entity>41</entity>", false) == 1 && Tx::Pause(true),
		"old NPL yielded after serializing objects");
	edit(42);
	Check(Tx::Pause(false), "resume legacy script");
	reject(42);

	// Without explicit snapshot calls, the first RAW step must still freeze
	// versions before yielding to a script batch. A later edit stays dirty.
	prepare();
	region.SetLocked(true);
	Check(AsyncWorldSave::QueueText(xml, "<entity>42</entity>", false) == 1 &&
		AsyncWorldSave::StepRegions() == 0, "wait for locked script region");
	region.SetLocked(false);
	edit(43);
	seal(42);
	Check(region.IsModified(), "preserve the newer script edit");

	// A locked region was not prepared. There are no matching bytes to reuse.
	region.SetLocked(true);
	prepare();
	Check(AsyncWorldSave::QueueText(xml, "<entity>43</entity>", false) == 1 &&
		AsyncWorldSave::StepRegions() == 0, "old NPL waits without a prepared version");
	region.SetLocked(false);
	edit(44);
	reject(44);

	// New NPL deliberately takes its baseline after opening the journal.
	prepare();
	edit(45);
	Check(AsyncWorldSave::SnapshotRegions(false) == 1 &&
		AsyncWorldSave::QueueText(xml, "<entity>45</entity>", false) == 1 &&
		AsyncWorldSave::SnapshotRegions(true) == 1, "explicit snapshot supersedes Arm");
	seal(45);
	Check(!region.IsModified(), "new script committed the latest edit");
}

static void CheckAsyncSave(const disk::path& profile)
{
	Check(AsyncWorldSave::EscapeXmlPart("a  b   c    d\r\n\t<&>\"'", false) ==
		"a &#32;b &#32; c &#32; &#32;d&#13;&#10;\t&lt;&amp;&gt;\"'", "text escaping");
	Check(AsyncWorldSave::EscapeXmlPart("\r\n\t  <&>\"'", true) ==
		"\r\n\t  &lt;&amp;&gt;&quot;&apos;", "attribute escaping");
	CheckAsyncJournal(profile);
	CheckRegionBatches(profile);
	CheckRegionLoadFailures(profile);
	CheckRegionXmlPublication(profile);
	CheckRegionPairPublication(profile);
	CheckScriptSaveCompatibility(profile);
	AsyncSaveTestWorld blocks;
	auto& region = blocks.region;
	const char* dir = "worlds/AsyncTest/";
	const char* file = "worlds/AsyncTest/blockWorld.lastsave/0_0.raw";
	disk::create_directories(profile / dir / "blockWorld.lastsave");
	region.SetChunkColumnTimeStamp(0, 0, 19);
	region.SetModified(true);
	Check(AsyncWorldSave::Start(&blocks) && !AsyncWorldSave::Start(&blocks), "exclusive snapshot");
	Check(AsyncWorldSave::IsCapturing() && !AsyncWorldSave::Arm(&blocks) &&
		AsyncWorldSave::PreparedCount() == 0 && AsyncWorldSave::IsCapturing(), "defer capture until poll");
	AsyncWorldSave::Release();
	Check(!AsyncWorldSave::IsCapturing() && AsyncWorldSave::Poll() == -1 && region.IsModified() &&
		!disk::exists(profile / file), "cancel queued capture without publishing");
	Check(AsyncWorldSave::Start(&blocks) && AsyncWorldSave::IsCapturing(), "restart after capture cancellation");
	WaitForSnapshot();
	Check(!AsyncWorldSave::IsCapturing() && region.IsModified() && !disk::exists(profile / file),
		"prepare does not publish or clear dirty state");
	Check(AsyncWorldSave::PreparedCount() == 1 && AsyncWorldSave::Arm(&blocks, true), "prepared region");
	Check(WorldSaveTransaction::Begin(dir) && blocks.SaveToFile(true), "quick publish in outer transaction");
	Check(AsyncWorldSave::ConsumedCount() == 1 && disk::exists(profile / file), "consumed prepared bytes");
	Check(WorldSaveTransaction::Finish(false), "rollback prepared save");
	AsyncWorldSave::Release();
	Check(region.IsModified() && !disk::exists(profile / file), "rollback retains edits");

	const auto lod = profile / dir / "blockWorld.lastsave/0_0.raw.lod";
	Put(lod, "transient worker cache");
	Check(AsyncWorldSave::Start(&blocks), "retry snapshot");
	WaitForSnapshot();
	Check(AsyncWorldSave::Arm(&blocks) && WorldSaveTransaction::Begin(dir), "start async publish");
	Check(AsyncWorldSave::PrepareUndo() && WorldSaveTransaction::PollWork(true) == 1, "prepare region undo");
	Check(blocks.SaveToFile(true) && !blocks.UnloadRegion(0, 0, 0, false), "retain region until seal");
	const char* metadata = "worlds/AsyncTest/blockWorld.lastsave/extra.xml";
	const auto xml = "<state>" + std::string(65536, 'x') + "</state>";
	Check(AsyncWorldSave::QueueText(metadata, xml, true) == 1 && !disk::exists(profile / metadata),
		"defer compressed metadata");
	const char* privateFile = "worlds/AsyncTest/blockWorld.lastsave/private.xml";
	Check(AsyncWorldSave::QueuePrivateXml(privateFile, xml) == 1 && !disk::exists(profile / privateFile),
		"defer private metadata");
	const char* zippedParts = "worlds/AsyncTest/compressed-parts.xml";
	const char* privateParts = "worlds/AsyncTest/private-parts.xml";
	const char* plainParts = "worlds/AsyncTest/plain-parts.xml";
	Check(!AsyncWorldSave::AppendPart(xml, true) && WorldSaveTransaction::Pause(true) &&
		AsyncWorldSave::BeginParts(plainParts, false, false) == -1 && WorldSaveTransaction::Pause(false),
		"reject orphan parts and paused begins");
	auto queueParts = [&](const char* name, bool compress, bool privateXml) {
		Check(AsyncWorldSave::BeginParts(name, compress, privateXml) == 1 &&
			AsyncWorldSave::AppendPart(xml.substr(0, 3), false), "start a split XML tag");
		Check(WorldSaveTransaction::Pause(true) && !AsyncWorldSave::AppendPart("unexpected", true) &&
			WorldSaveTransaction::Pause(false), "reject paused appends without disturbing the save");
		Check(AsyncWorldSave::BeginParts(name, false, false) == -1 &&
			AsyncWorldSave::QueueText(name, "interleaved", false) == -1 &&
			!AsyncWorldSave::Publish(true) && !AsyncWorldSave::Seal() && !disk::exists(profile / name),
			"no interleaving or publication of unfinished parts");
		Check(AsyncWorldSave::AppendPart(xml.substr(3, 32768), false) &&
			AsyncWorldSave::AppendPart(xml.substr(32771), true) && !disk::exists(profile / name),
			"defer completed parts to the worker");
	};
	queueParts(zippedParts, true, false);
	queueParts(privateParts, true, true);
	queueParts(plainParts, false, false);
	Check(AsyncWorldSave::Publish(true) && WorldSaveTransaction::PollWork(true) == 1 &&
		AsyncWorldSave::PublishedSize() > 0, "publish and measure on worker");
	const auto zipped = ReadBytes(metadata);
	Check(zipped.size() > 4 && zipped.substr(0, 2) == "PK" && zipped == ReadBytes("worlds/AsyncTest/blockWorld/extra.xml"),
		"metadata published before seal");
	const auto encoded = ReadBytes(privateFile);
	Check(!encoded.empty() && encoded != xml && encoded != zipped &&
		encoded == ReadBytes("worlds/AsyncTest/blockWorld/private.xml"), "private XML published before seal");
	Check(ReadBytes(zippedParts) == zipped && ReadBytes(privateParts) == encoded && ReadBytes(plainParts) == xml,
		"split XML matches single-string writes in all formats");
	const char* version = "worlds/AsyncTest/revision.xml";
	Check(AsyncWorldSave::QueueText(version, "12", false) == 1 && !disk::exists(profile / version) &&
		AsyncWorldSave::Seal() && WorldSaveTransaction::PollWork(true) == 1 &&
		!WorldSaveTransaction::Active() && ReadBytes(version) == "12", "seal revision after metadata");
	Check(!region.IsModified() && AsyncWorldSave::ConsumedCount() == 1, "dirty cleared only after publication");
	AsyncWorldSave::Release();
	const char* entity = "worlds/AsyncTest/blockWorld.lastsave/0_0.region.xml";
	const char* cache = "worlds/AsyncTest/blockWorld.lastsave/0_0.region.imp";
	const auto regionXml = RegionItemXml(0, 0, std::string(65536, 'x'));
	const auto payload = "PIMP" + std::string(16, '\0');
	for (int pass = 0; pass < 3; ++pass)
	{
		Check(AsyncWorldSave::Start(&blocks) && AsyncWorldSave::Arm(&blocks) && WorldSaveTransaction::Begin(dir),
			"start region cache transaction");
		Check(AsyncWorldSave::QueueText(entity, regionXml, true) == 1 &&
			!AsyncWorldSave::QueueRegionCache(metadata, payload, "") &&
			!AsyncWorldSave::QueueRegionCache(entity, "PIMP", "") &&
			AsyncWorldSave::QueueRegionCache(entity, payload, "") &&
			!AsyncWorldSave::QueueRegionCache(entity, payload, ""), "attach once to current region only");
		Check(AsyncWorldSave::Publish(false) && WorldSaveTransaction::PollWork(true) == 1 &&
			AsyncWorldSave::RegionCacheSignature(entity).empty() && !disk::exists(profile / cache), "cache waits for seal");
		if (pass == 0)
		{
			Check(WorldSaveTransaction::StartRollback() && WorldSaveTransaction::PollWork(true) == 1 &&
				AsyncWorldSave::RegionCacheSignature(entity).empty() && !disk::exists(profile / cache) &&
				!disk::exists(profile / entity), "rollback discards pending cache");
		}
		else
		{
			if (pass == 2)
				Check(AsyncWorldSave::QueuePrivateXml(entity, regionXml) == 1 &&
					!AsyncWorldSave::QueueRegionCache(entity, payload, ""), "private xml rejects cache");
			Check(AsyncWorldSave::Seal() && WorldSaveTransaction::PollWork(true) == 1, "seal region");
			if (pass == 1)
			{
				const auto sig = StringHelper::md5(ReadBytes(entity), true).substr(0, 8);
				Check(AsyncWorldSave::RegionCacheSignature(entity) == sig &&
					ReadBytes(cache) == payload.substr(0, 12) + sig, "cache signs final compressed bytes");
				disk::remove(profile / cache);
			}
			else
				Check(AsyncWorldSave::RegionCacheSignature(entity).empty() && !disk::exists(profile / cache),
					"private replacement cancels queued cache");
		}
		AsyncWorldSave::Release();
	}
	Check(AsyncWorldSave::Start(&blocks) && AsyncWorldSave::Arm(&blocks) && WorldSaveTransaction::Begin(dir),
		"start failed parts save without dirty regions");
	Check(AsyncWorldSave::BeginParts(plainParts, false, false) == 1 &&
		AsyncWorldSave::AppendPart("prefix", false) && !AsyncWorldSave::AppendPart("", false) &&
		!AsyncWorldSave::AppendPart("suffix", true) && !AsyncWorldSave::Publish(false) && !AsyncWorldSave::Seal(),
		"failed part invalidates the entire document");
	Check(WorldSaveTransaction::Finish(false) && ReadBytes(plainParts) == xml, "failed parts preserve previous bytes");
	AsyncWorldSave::Release();
	Check(disk::exists(lod) && !disk::exists(profile / dir / "blockWorld/0_0.raw.lod"), "worker cache excluded from publication");
	const auto original = ReadBytes(file);
	Check(original == ReadBytes("worlds/AsyncTest/blockWorld/0_0.raw"), "full and staged match");
	BlockRegion loaded(0, 0, &blocks);
	Check(BlockRegion::LoadFromFile_s(&loaded, file) == S_OK && loaded.GetChunkColumnTimeStamp(0, 0) == 19,
		"prepared RAW round trip");
	region.SetChunkColumnTimeStamp(0, 0, 21);
	region.SetModified(true);
	Check(AsyncWorldSave::Start(&blocks), "start before concurrent edit");
	const auto captured = region.GetSaveGeneration();
	region.SetChunkColumnTimeStamp(0, 0, 22);
	Check(captured != region.GetSaveGeneration(), "timestamp invalidates snapshot");
	const auto beforeLoad = region.GetSaveGeneration();
	region.SetLocked(true);
	region.LoadBlockAsync(0, 1, 0, 0, 0);
	region.SetLocked(false);
	Check(beforeLoad != region.GetSaveGeneration(), "script chunk batch invalidates snapshot");
	WaitForSnapshot();
	Check(ReadBytes(file) == original && AsyncWorldSave::Arm(&blocks) && blocks.SaveToFile(true),
		"latest edit publish");
	Check(AsyncWorldSave::PreparedCount() == 0 && AsyncWorldSave::ConsumedCount() == 0,
		"edit before first slice skips stale capture");
	AsyncWorldSave::Release();
	BlockRegion latest(0, 0, &blocks);
	Check(BlockRegion::LoadFromFile_s(&latest, file) == S_OK && latest.GetChunkColumnTimeStamp(0, 0) == 22,
		"edit during preparation retained");
	const auto final = ReadBytes(file);
	region.SetChunkColumnTimeStamp(0, 0, 23);
	region.SetModified(true);
	Check(AsyncWorldSave::Start(&blocks), "start cancelled save");
	AsyncWorldSave::Release();
	Check(!AsyncWorldSave::Arm(&blocks) && region.IsModified() && ReadBytes(file) == final, "cancel without publication");

	// Force a slice boundary independently of machine speed. An edit while
	// suspended must invalidate the cursor, and a fresh retry must encode
	// the same RAW payload as an uninterrupted capture.
	using Clock = std::chrono::steady_clock;
	const auto expired = (Clock::time_point::min)();
	const auto unlimited = (Clock::time_point::max)();
	std::shared_ptr<RegionSaveCursor> cursor;
	RegionSaveSnapshot abandoned, sliced, uninterrupted;
	Check(region.CaptureSaveSnapshot(abandoned, cursor, expired) && cursor, "pause region serialization");
	region.SetChunkColumnTimeStamp(0, 0, 24);
	Check(!region.CaptureSaveSnapshot(abandoned, cursor, unlimited), "reject stale partial snapshot");
	cursor.reset();
	Check(region.CaptureSaveSnapshot(sliced, cursor, expired) && cursor &&
		region.CaptureSaveSnapshot(sliced, cursor, unlimited) && !cursor, "restart and resume a single region");
	Check(region.CaptureSaveSnapshot(uninterrupted, cursor, unlimited) && !cursor &&
		!sliced.bytes.empty() && sliced.bytes == uninterrupted.bytes && sliced.generation == uninterrupted.generation &&
		region.IsModified() && ReadBytes(file) == final, "sliced RAW matches uninterrupted capture without publication");
}
#endif

static void CheckIncrementalPublish(CBlockWorld& blocks, const disk::path& profile)
{
	const auto stage = (profile / staging).parent_path();
	const auto full = (profile / dataFile).parent_path();
	const auto old = profile / "worlds/.pe-save-Test.v1/pending/old/blockWorld";
	const auto name = [](int index) { return "increment-" + std::to_string(index) + ".xml"; };
	for (int i = 0; i < 128; ++i)
	{
		Put(stage / name(i), i == 0 ? "" : "same");
		Put(full / name(i), i == 0 ? "" : "same");
	}
	// A quick save can change a region before the next full save. A size
	// and timestamp match alone cannot establish that it was published.
	Put(stage / name(93), "edit");
	disk::last_write_time(stage / name(93), disk::last_write_time(full / name(93)));
	HANDLE lock = CreateFileW((profile / dataFile).c_str(), GENERIC_READ, FILE_SHARE_READ,
		nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
	Check(lock != INVALID_HANDLE_VALUE, "lock unchanged file");
	Check(WorldSaveTransaction::Begin(world), "incremental transaction");
	const bool ok = blocks.SaveToFile(false);
	CloseHandle(lock);
	Check(ok && ReadBytes(Path(full / name(93)).c_str()) == "edit", "same length, new contents");
	Check(!disk::exists(old / "0_0.raw") && disk::exists(old / name(93)), "skip unchanged region undo image");
	for (int i = 0; i < 128; ++i)
		Check(disk::exists(old / name(i)) == (i == 93), "only one of 128 files journaled");
	Check(WorldSaveTransaction::Finish(true), "publish pending quick save");
	Check(WorldSaveTransaction::Begin(world) && blocks.SaveToFile(false), "repeat full publish");
	Check(!disk::exists(old), "unchanged publish created undo copies");
	Check(WorldSaveTransaction::Finish(true), "finish repeat publish");
	for (int i = 0; i < 128; ++i)
	{
		disk::remove(stage / name(i));
		disk::remove(full / name(i));
	}
}

static void CheckDurabilityFailures(const disk::path& profile)
{
	const auto pending = profile / "worlds/.pe-save-Test.v1/pending";
	// A short-lived directory reader can briefly deny the final rename.
	Check(WorldSaveTransaction::Begin(world), "begin transient journal lock");
	HANDLE reader = CreateFileW(pending.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE,
		nullptr, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, nullptr);
	Check(reader != INVALID_HANDLE_VALUE, "open journal without delete sharing");
	std::thread release([reader] { Sleep(10); CloseHandle(reader); });
	const bool sealed = WorldSaveTransaction::Finish(true);
	release.join();
	Check(sealed && !disk::exists(pending), "retry a transient journal directory lock");

	Check(WorldSaveTransaction::Begin(world), "begin journal barrier failure");
	HANDLE lock = CreateFileW((pending / "index").c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE,
		nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
	Check(lock != INVALID_HANDLE_VALUE, "deny index update");
	const bool captured = WorldSaveTransaction::Protect(tagFile);
	CloseHandle(lock);
	Check(!captured && !WorldSaveTransaction::Finish(true), "no mutation after journal failure");
	Check(WorldSaveTransaction::Recover(world), "recover after index failure");
	CheckRestoredFiles(profile);

	Check(WorldSaveTransaction::Begin(world), "begin data flush failure");
	WriteFileBytes(tagFile, "new");
	WriteFileBytes(revisionFile, "4");
	lock = CreateFileW((profile / tagFile).c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE,
		nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
	Check(lock != INVALID_HANDLE_VALUE, "deny write access required by FlushFileBuffers");
	const bool committed = WorldSaveTransaction::Finish(true);
	CloseHandle(lock);
	Check(!committed && WorldSaveTransaction::Recover(world), "failed flush must veto commit");
	CheckRestoredFiles(profile);
}

static void CheckOuterTransaction(CBlockWorld& blocks, BlockRegion& region, const disk::path& profile)
{
	const auto saved = ReadBytes(dataFile);
	Check(WorldSaveTransaction::Begin(world), "begin metadata commit");
	WriteFileBytes(tagFile, "committed");
	WriteFileBytes(revisionFile, "3");
	Check(WorldSaveTransaction::Finish(true) && WorldSaveTransaction::Recover(world), "commit metadata");
	CheckRestoredFiles(profile);
	CheckJournalIntegrity(profile);
	CheckDurabilityFailures(profile);
	CheckIncrementalPublish(blocks, profile);

	Check(WorldSaveTransaction::Begin(world), "acquire save lock");
	Check(!WorldSaveTransaction::Begin(world), "reject reentrant begin");
	bool blocked = false;
	std::thread other([&] {
		const std::string alias = Path(profile / "worlds/TEST");
		blocked = !WorldSaveTransaction::Recover(alias) && !WorldSaveTransaction::Begin(alias);
	});
	other.join();
	Check(blocked, "second writer or recovery must not interrupt a live transaction");
	WriteFileBytes(tagFile, "not committed");
	Check(!CFileUtils::DeleteDirectory("worlds/Test/blockWorld"), "reject recursive removal");
	Check(!WorldSaveTransaction::Finish(true), "failed journal capture must veto commit");
	CheckRestoredFiles(profile);
	Check(ReadBytes(dataFile) == saved, "recursive removal changed data");

	for (bool blockRollback : {false, true})
	{
		Check(WorldSaveTransaction::Begin(world), "begin multi-file save");
		region.SetChunkColumnTimeStamp(0, 0, blockRollback ? 45 : 44);
		region.SetModified(true);
		region.SaveToFile();
		Check(!region.IsModified() && blocks.SaveToFile(false) && ReadBytes(dataFile) != saved &&
			ReadBytes(dataFile) == ReadBytes(staging), "native publish inside outer transaction");
		ModifyMetadata();
		if (blockRollback)
		{
			HANDLE lock = CreateFileW((profile / tagFile).c_str(), GENERIC_READ, FILE_SHARE_READ,
				nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
			Check(lock != INVALID_HANDLE_VALUE, "lock changed tag");
			const bool rolledBack = WorldSaveTransaction::Finish(false);
			CloseHandle(lock);
			Check(!rolledBack && ReadBytes(tagFile) == "partial", "blocked restoration must report failure");
			Check(WorldSaveTransaction::Recover(world), "retry interrupted rollback after releasing lock");
		}
		else
			Check(WorldSaveTransaction::Finish(false), "rollback multi-file save");
		CheckRestoredFiles(profile);
		Check(ReadBytes(dataFile) == saved && ReadBytes(staging) == saved, "restore both block directories byte for byte");
	}
}

static int CheckInstalledData(const std::string& phase)
{
	if (phase == "--find-install")
	{
		// A protocol launch inherits a directory outside the installation.
		const auto install = disk::current_path() / "Install Test";
		struct StartupApp : CParaEngineAppBase { using CParaEngineAppBase::FindParaEngineDirectory; };
		StartupApp application;
		Check(application.FindParaEngineDirectory() && disk::equivalent(disk::current_path(), install),
			"locate installation from executable");
		Check(CFileUtils::GetInitialDirectory() == Path(install) + "/", "resource root after protocol launch");
		Check(CFileUtils::GetWritablePath() == Path(install) + "/", "writable root after protocol launch");
		return 0;
	}
	const auto app = disk::current_path();
	wchar_t local[MAX_PATH] = {};
	Check(SUCCEEDED(SHGetFolderPathW(nullptr, CSIDL_LOCAL_APPDATA, nullptr, SHGFP_TYPE_CURRENT, local)), "local app data");
	const auto profile = disk::path(WindowsStorage::UserDirectory(app.wstring(), local));
	if (phase == "--id")
	{
		std::printf("PROFILE=%s\n", profile.filename().string().c_str());
		return 0;
	}
	Check(phase == "--save" || phase == "--interrupt" || phase == "--recover" ||
		phase == "--commit-exit" || phase == "--reload" || phase == "--deny-list" || phase == "--restored", "unknown phase");
	Check(WindowsStorage::CanWrite(app.wstring()) == (phase == "--restored"), "fixture ACL");
	Check(CFileUtils::GetWritablePath() == Path(profile) + "/", "persistent writable root");
	CParaEngineAppBase application;
	const char* oldFile = "worlds/Test/history.txt";
	const char* config = "config/config.txt";
	const auto unicode = Path(L"worlds/Test/\u4e16\u754c~1.txt");
	if (phase == "--save")
	{
		CheckExactDeletes(profile);
		WriteFileBytes("worlds/Test/.codeblock/test.lua", "edited");
		WriteFileBytes("worlds/Test/www/camera.js", "camera");
		WriteFileBytes(unicode.c_str(), "unicode");
		Put(profile / "worlds/Deleted/tag.xml", "local");
		Check(CParaFile::DeleteFile("worlds/Deleted/") == 1, "remove a world in a protected installation");
		Check(CFileUtils::GetStringFromFile(oldFile) == "old", "read installed world");
		Check(CParaFile::CreateDirectory("worlds/Test/extra/") && disk::is_directory(profile / world / "extra"), "create user directory");
		CParaFile append;
		Check(append.OpenAppendFile(oldFile) && append.WriteString("+new") == 4 && append.CloseChecked(), "first append");
		CParaFile update;
		Check(update.OpenFile("worlds/Test/edit.txt", false) && update.WriteString("X") == 1 && update.CloseChecked(), "first update");
		char bytes[] = "profile";
		Check(CFileUtils::SaveBufferToFile(config, true, bytes, 7), "config write");
		Check(CFileUtils::GetFullPathForFilename(config) == Path(profile / config), "config selection");
		Check(!CParaFile::CopyFile("worlds/Test/not-found", config, true) &&
			CFileUtils::GetStringFromFile(config) == "profile", "copy failure preserves destination");
		// The client creates the block material manager when it loads world assets.
		CParaWorldAsset assets;
		CBlockWorld blocks;
		blocks.GetWorldInfo().ResetWorldName("worlds/Test/worldconfig.txt");
		BlockRegion region(0, 0, &blocks);
		region.SetChunkColumnTimeStamp(0, 0, 17);
		region.SetModified(true);
		region.SaveToFile();
		Check(!region.IsModified() && disk::file_size(profile / staging) > 14, "region lastsave");
		Check(blocks.SaveToFile(false), "publish world");
		Check(!disk::exists(profile / "worlds/Test/blockWorld/stale.raw"), "stale installed staging not promoted");
		const auto original = ReadBytes(dataFile);
		Check(original.size() > 14 && original == ReadBytes(staging), "published bytes");
		// A reader disallowing deletion must keep the old save intact on failed replace.
		HANDLE lock = CreateFileW((profile / dataFile).c_str(), GENERIC_READ, FILE_SHARE_READ,
			nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
		Check(lock != INVALID_HANDLE_VALUE, "lock destination");
		region.SetChunkColumnTimeStamp(0, 0, 33);
		region.SetModified(true);
		region.SaveToFile();
		const bool published = blocks.SaveToFile(false);
		CloseHandle(lock);
		Check(!published && ReadBytes(dataFile) == original, "failed move retained old world");
		Check(blocks.SaveToFile(false) && ReadBytes(dataFile) != original, "retry publish");
		CheckOuterTransaction(blocks, region, profile);
#ifdef PE_HAS_ASYNC_WORLD_SAVE
		CheckAsyncSave(profile);
#endif
	}
	else if (phase == "--deny-list")
	{
		CParaWorldAsset assets;
		CBlockWorld blocks;
		blocks.GetWorldInfo().ResetWorldName("worlds/Test/worldconfig.txt");
		const auto saved = ReadBytes(dataFile);
		Check(WorldSaveTransaction::Begin(world), "begin failed listing");
		WriteFileBytes(tagFile, "partial");
		Check(WorldSizeBytes(Path(profile / world)) < 0, "no partial size after enumeration error");
		Check(!blocks.SaveToFile(false), "inaccessible staging enumeration must veto publication");
		Check(WorldSaveTransaction::Finish(false), "undo incomplete scan");
		Check(ReadBytes(dataFile) == saved && ReadBytes(tagFile) == "committed", "preserve previous version on scan error");
	}
	else if (phase == "--commit-exit")
	{
		Check(WorldSaveTransaction::Begin(world), "start committed exit");
		WriteFileBytes("worlds/Test/exit-proof.txt", "persisted");
		Check(WorldSaveTransaction::Finish(true), "commit before process exit");
		std::_Exit(0);
	}
	else if (phase == "--interrupt")
	{
		Check(WorldSaveTransaction::Begin(world), "begin interrupted save");
		WriteFileBytes(staging, "partial stage");
		WriteFileBytes(dataFile, "partial publish");
		ModifyMetadata();
		// Exit without Finish or global destructors. The next process must recover from disk alone.
		std::_Exit(0);
	}
	else if (phase == "--recover")
	{
		Check(ReadBytes(staging) == "partial stage" && ReadBytes(dataFile) == "partial publish" &&
			ReadBytes(tagFile) == "partial", "previous process stopped mid-save");
		Check(WorldSaveTransaction::Recover(world), "restart recovery");
		CheckRestoredFiles(profile);
		Check(WorldSaveTransaction::Recover(world), "repeated recovery");
	}
	CheckRestoredFiles(profile);
	if (phase == "--reload" || phase == "--restored")
		Check(ReadBytes("worlds/Test/exit-proof.txt") == "persisted", "committed change survived process exit");
	Check(CFileUtils::GetStringFromFile(oldFile) == "old+new", "append retained original bytes");
	Check(CFileUtils::GetStringFromFile("worlds/Test/edit.txt") == "Xbc", "update retained untouched bytes");
	Check(CFileUtils::GetStringFromFile(config) == "profile", "settings on restart");
	Check(CFileUtils::GetStringFromFile("worlds/Test/.codeblock/test.lua") == "edited" &&
		CFileUtils::GetStringFromFile("worlds/Test/www/camera.js") == "camera" &&
		CFileUtils::GetStringFromFile(unicode) == "unicode", "world source text and Unicode on restart");
	Check(!CFileUtils::FileExist("worlds/Deleted/tag.xml") && !CFileUtils::FileExist("worlds/Deleted/") &&
		CFileUtils::GetStringFromFile(Path(app / "worlds/Deleted/tag.xml")) == "factory", "deleted world stays hidden on restart");
	Check(CFileUtils::GetStringFromFile(Path(app / oldFile)) == "old", "installed file preserved");
	Check(CFileUtils::GetStringFromFile(Path(app / config)) == "installed", "installed settings preserved");
	Check(ReadBytes(dataFile) == ReadBytes(staging), "world on restart");
	if (phase != "--save")
	{
		CParaWorldAsset assets;
		CBlockWorld blocks;
		blocks.GetWorldInfo().ResetWorldName("worlds/Test/worldconfig.txt");
		BlockRegion region(0, 0, &blocks);
		Check(BlockRegion::LoadFromFile_s(&region, dataFile) == S_OK && region.GetChunkColumnTimeStamp(0, 0) == 33, "decode committed region");
	}
	Check(disk::file_size(profile / dataFile) > 14 && !disk::exists(profile / (std::string(dataFile) + ".writing")), "committed world");
	std::printf("PASS %s\n", phase.c_str());
	return 0;
}

int main(int argc, char** argv)
{
	if (argc == 2)
	{
		try { return CheckInstalledData(argv[1]); }
		catch (const std::exception& e) { std::fprintf(stderr, "FAIL %s: %s\n", argv[1], e.what()); return 1; }
	}
	const auto cwd = disk::current_path();
	const auto dir = disk::temp_directory_path() / ("NPLUserPaths-" + std::to_string(GetCurrentProcessId()) +
		"-" + std::to_string(GetTickCount64()));
	if (!disk::create_directory(dir)) return 1;
	int status = 0;
	try { Run(dir); }
	catch (const std::exception& error)
	{
		std::fprintf(stderr, "FAIL %s\n", error.what());
		status = 1;
	}
	CFileUtils::SetWritablePath("");
	disk::current_path(cwd);
	// The standalone archive fixture creates a logger under the temporary profile.
	CLogger::GetSingleton().CloseLog();
	// The search fixtures contain paths beyond MAX_PATH even when their root is short.
	std::error_code cleanup;
	disk::remove_all(disk::path(WindowsLongPath(dir.wstring(), true)), cleanup);
	if (cleanup) { std::fprintf(stderr, "FAIL cleanup: %s\n", cleanup.message().c_str()); return 1; }
	if (!status) std::puts("PASS Windows user data, readback, enumeration and protected installation assets");
	return status;
}
