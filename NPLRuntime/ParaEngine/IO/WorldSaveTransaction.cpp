#include "ParaEngine.h"
#include "WorldSaveTransaction.h"

#ifdef PE_HAS_WORLD_SAVE_TRANSACTION
#include "FileUtils.h"
#include "StringHelper.h"
#include <zlib.h>
#include <array>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#ifndef EMSCRIPTEN_SINGLE_THREAD
#include <thread>
#endif
#include <vector>
#ifdef _WIN32
#include <windows.h>
#else
#include <cerrno>
#include <sys/file.h>
#include <fcntl.h>
#include <unistd.h>
#endif

namespace ParaEngine
{
namespace
{
	namespace disk = std::filesystem;
	using Path = disk::path;

	Path PhysicalPath(const std::string& name)
	{
		if (name.empty()) return {};
		const auto full = CFileUtils::GetWritableFullPathForFilename(name);
#if defined(_WIN32) && defined(DEFAULT_FILE_ENCODING)
		Path path(StringHelper::MultiByteToWideChar(full.c_str(), DEFAULT_FILE_ENCODING));
#else
		Path path(full);
#endif
		if (path.empty()) return {};
		path = disk::absolute(path).lexically_normal();
		if (!path.has_filename()) path = path.parent_path();
		return path;
	}

	bool Same(const Path& a, const Path& b)
	{
#ifdef _WIN32
		return CompareStringOrdinal(a.c_str(), -1, b.c_str(), -1, TRUE) == CSTR_EQUAL;
#else
		return a == b;
#endif
	}

	// Never accept a directory link from a downloaded world or a journal.
	// symlink_status alone misses directory junctions on Windows.
	bool Plain(const Path& path)
	{
#ifdef _WIN32
		const DWORD attrs = GetFileAttributesW(path.c_str());
		if (attrs == INVALID_FILE_ATTRIBUTES)
		{
			const DWORD error = GetLastError();
			return error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND;
		}
		return !(attrs & FILE_ATTRIBUTE_REPARSE_POINT);
#else
		return !disk::is_symlink(disk::symlink_status(path));
#endif
	}

	bool SafeChild(const Path& root, const Path& relative)
	{
		if (relative.empty() || relative.has_root_path()) return false;
		Path current = root;
		for (const auto& part : relative)
		{
			if (part.empty() || part == "." || part == "..") return false;
#ifdef _WIN32
			const auto& s = part.native();
			if (s.back() == L'.' || s.back() == L' ' || s.find(L':') != std::wstring::npos) return false;
#endif
			current /= part;
			if (!Plain(current)) return false;
		}
		return true;
	}

	// A stream close only drains userspace buffers. Finish each physical
	// before-image and its index entry before exposing a new journal head.
#ifdef _WIN32
	bool FlushData(const Path& file)
	{
		const HANDLE handle = CreateFileW(file.c_str(), GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_DELETE,
			nullptr, OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
		if (handle == INVALID_HANDLE_VALUE) return false;
		const bool flushed = FlushFileBuffers(handle) != FALSE;
		return CloseHandle(handle) && flushed;
	}

	// Windows has no portable directory fsync. Publish the namespace changes
	// via same-volume write-through moves, including the final commit marker.
	bool FlushDirectory(const Path&) { return true; }
	bool Rename(const Path& from, const Path& to)
	{
		return MoveFileExW(from.c_str(), to.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) != FALSE;
	}
#else
	bool FlushPath(const Path& path, bool directory)
	{
		const int flags = directory ? (O_RDONLY | O_DIRECTORY) : O_WRONLY;
		const int fd = open(path.c_str(), flags | O_CLOEXEC | O_NOFOLLOW);
		if (fd < 0) return false;
		int rc;
		do
		{
#ifdef F_FULLFSYNC
			if (!directory)
			{
				rc = fcntl(fd, F_FULLFSYNC);
				if (rc == 0 || (errno != EINVAL && errno != ENOTSUP && errno != ENOTTY)) continue;
			}
#endif
			rc = fsync(fd);
		} while (rc < 0 && errno == EINTR);
		return close(fd) == 0 && rc == 0;
	}

	bool FlushData(const Path& file) { return FlushPath(file, false); }
	bool FlushDirectory(const Path& dir) { return FlushPath(dir, true); }
	bool Rename(const Path& from, const Path& to)
	{
		std::error_code ec;
		disk::rename(from, to, ec);
		return !ec;
	}
#endif

	bool Publish(const Path& from, const Path& to)
	{
		if (!Rename(from, to)) return false;
#ifndef _WIN32
		const auto parent = to.parent_path();
		if (!FlushDirectory(parent)) return false;
		if (from.parent_path() != parent) return FlushDirectory(from.parent_path());
#endif
		return true;
	}

	bool EnsureDirectories(const Path& dir)
	{
#ifdef _WIN32
		disk::create_directories(dir);
#else
		auto existing = dir;
		while (!disk::exists(existing))
		{
			if (existing == existing.root_path()) return false;
			existing = existing.parent_path();
		}
		disk::create_directories(dir);
		for (auto path = dir; path != existing; )
		{
			path = path.parent_path();
			if (!FlushDirectory(path)) return false;
		}
#endif
		return true;
	}

	// Local, binary undo index. Each append publishes a constant-size checked
	// header by rename, so N changed files never require N rewrites of the index.
	constexpr uint32_t IndexVersion = 0x32535750; // PWS2
	constexpr uint32_t MaxNameBytes = 128 * 1024;
	struct IndexHead
	{
		uint64_t bytes = 0;
		uint32_t version = IndexVersion;
		uint32_t count = 0;
		uint32_t dataCRC = 0;
		uint32_t headCRC = 0;
	};

	struct IndexRow
	{
		uint64_t size = 0;
		uint32_t fileCRC = 0;
		uint32_t nameBytes = 0;
	};
	static_assert(sizeof(IndexHead) == 24 && sizeof(IndexRow) == 16);

	uint32_t Checksum(const void* ptr, size_t size, uint32_t seed = 0)
	{
		return static_cast<uint32_t>(crc32(seed, static_cast<const Bytef*>(ptr), static_cast<uInt>(size)));
	}

	// Read physical bytes without asset lookup or falling back to the installed
	// copy. Buffering is bounded even when the save contains very large regions.
	bool Measure(const Path& path, IndexRow& row)
	{
		if (!disk::is_regular_file(path)) return false;
		std::ifstream data(path, std::ios::binary);
		if (!data) return false;
		std::array<char, 65536> bytes;
		while (data)
		{
			data.read(bytes.data(), bytes.size());
			const auto n = static_cast<size_t>(data.gcount());
			row.size += n;
			row.fileCRC = Checksum(bytes.data(), n, row.fileCRC);
		}
		return data.eof() && !data.bad() && disk::file_size(path) == row.size;
	}

	struct NameLess
	{
		bool operator()(const Path& a, const Path& b) const
		{
#ifdef _WIN32
			return CompareStringOrdinal(a.c_str(), -1, b.c_str(), -1, TRUE) == CSTR_LESS_THAN;
#else
			return a < b;
#endif
		}
	};

	// Test path components so saving "Demo" never blocks writes to "Demo2".
	bool ContainsPath(const Path& root, const Path& path, Path* relative = nullptr)
	{
		auto it = path.begin();
		for (const auto& dir : root)
		{
			if (it == path.end() || !Same(dir, *it)) return false;
			++it;
		}
		if (relative)
			for (; it != path.end(); ++it) *relative /= *it;
		return true;
	}

	// The OS lock is taken on the worker. Reserve first so another thread
	// cannot race startup, even before the journal directory exists. Never
	// hold the registry mutex during disk IO, worker joins or callbacks.
	std::mutex reservationMutex;
	std::map<Path, bool, NameLess> reservations; // true until PollBegin
	std::atomic<unsigned> openingCount{0};
	std::atomic<unsigned> reservationCount{0};

	struct Reservation
	{
		decltype(reservations)::iterator entry;
		bool held = false;

		bool Take(const Path& root, bool opening = false)
		{
			std::lock_guard<std::mutex> guard(reservationMutex);
			for (const auto& other : reservations)
				if (ContainsPath(other.first, root) || ContainsPath(root, other.first)) return false;
			const auto result = reservations.emplace(root, opening);
			if (!result.second) return false;
			entry = result.first;
			held = true;
			++reservationCount;
			if (opening) ++openingCount;
			return true;
		}

		void Accept()
		{
			std::lock_guard<std::mutex> guard(reservationMutex);
			entry->second = false;
			--openingCount;
		}

		~Reservation()
		{
			if (!held) return;
			std::lock_guard<std::mutex> guard(reservationMutex);
			if (entry->second) --openingCount;
			reservations.erase(entry);
			--reservationCount;
		}
	};

	bool Conflicts(const Path& path, const Path* allowed, Path* conflict = nullptr)
	{
		std::lock_guard<std::mutex> guard(reservationMutex);
		for (const auto& entry : reservations)
		{
			if (allowed && Same(*allowed, entry.first)) continue;
			if (ContainsPath(entry.first, path) || ContainsPath(path, entry.first))
			{
				if (conflict) *conflict = entry.first;
				return true;
			}
		}
		return false;
	}

	// The distant terrain worker checks the RAW signature before using
	// a tile. It may install that derived file independently of a save.
	bool TerrainCache(const Path& root, const Path& path)
	{
		const auto folder = path.parent_path();
		if (!Same(folder.parent_path(), root) ||
			(!Same(folder.filename(), "blockWorld") && !Same(folder.filename(), "blockWorld.lastsave"))) return false;
		const auto name = path.filename();
		const bool tile = name.extension() == ".lod" && name.stem().extension() == ".raw";
		const bool staging = name.extension() == ".writing" &&
			name.native().find(Path(".raw.lod.").native()) != Path::string_type::npos;
		return (tile || staging) && Plain(root) && SafeChild(root, folder.filename() / name);
	}

	struct Journal
	{
		Reservation reservation;
		Path root, folder, pending, done;
		std::string openedRevision;
		IndexHead head;
		std::set<Path, NameLess> captured;
		bool failed = false;
		std::vector<std::function<void()>> rollback;
#ifdef _WIN32
		HANDLE lock = INVALID_HANDLE_VALUE;
#else
		int lock = -1;
#endif

		explicit Journal(const std::string& name) : root(PhysicalPath(name))
		{
			if (root.empty() || root == root.root_path()) return;
			// Sibling on the same volume. No backups in the world, its size
			// calculation, .lastsave publication, upload or export.
			folder = root.parent_path() / ".pe-save-";
			folder += root.filename();
			folder += ".v1";
			pending = folder / "pending";
			done = folder / "done";
		}

		bool Acquire()
		{
			if (folder.empty() || !Plain(root) || !Plain(folder)) return false;
			if (!EnsureDirectories(root) || !EnsureDirectories(folder)) return false;
#ifdef _WIN32
			const auto file = folder / "lock";
			if (!Plain(file)) return false;
			lock = CreateFileW(file.c_str(), GENERIC_WRITE | DELETE, 0, nullptr, OPEN_ALWAYS,
				FILE_ATTRIBUTE_HIDDEN | FILE_FLAG_DELETE_ON_CLOSE | FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
			return lock != INVALID_HANDLE_VALUE;
#else
			lock = open(root.c_str(), O_DIRECTORY | O_RDONLY | O_CLOEXEC | O_NOFOLLOW);
			if (lock < 0) return false;
			if (!flock(lock, LOCK_EX | LOCK_NB)) return true;
			close(lock);
			lock = -1;
			return false;
#endif
		}

		~Journal()
		{
#ifdef _WIN32
			if (lock == INVALID_HANDLE_VALUE) return;
			CloseHandle(lock);
#else
			if (lock < 0) return;
			close(lock);
#endif
			// Only an empty directory can disappear here. Other owners may
			// already have opened the lock or left pending work for recovery.
			std::error_code ec;
			disk::remove(folder, ec);
		}

		bool PublishHead(const Path& dir)
		{
			const auto next = dir / "head.new";
			if (!Plain(next) || disk::exists(next)) return false;
			head.headCRC = Checksum(&head, offsetof(IndexHead, headCRC));
			std::ofstream out(next, std::ios::binary);
			out.write(reinterpret_cast<const char*>(&head), sizeof(head));
			out.close();
			return out && FlushData(next) && Publish(next, dir / "head");
		}

		bool Start()
		{
			// Begin may have just replayed a failed save on this same Journal.
			// Those paths belonged to the previous index, not the new one.
			captured.clear();
			// A pending journal must always have a header, even at entry zero.
			const auto init = folder / "starting";
			if (!disk::create_directory(init)) return false;
			std::ofstream index(init / "index", std::ios::binary);
			index.close();
			return index && FlushData(init / "index") && PublishHead(init) && Publish(init, pending);
		}

		bool Open()
		{
			return Acquire() && Restore() && Start();
		}

		void PrefetchRevision()
		{
			// Only fast-path the short decimal text written by WorldRevision.
			// The NPL reader handles missing files, legacy encodings and errors.
			try
			{
				const auto path = root / "revision.xml";
				if (!Plain(path) || !disk::is_regular_file(path)) return;
				std::ifstream file(path, std::ios::binary);
				char bytes[64];
				file.read(bytes, sizeof(bytes));
				if (file.bad() || !file.eof() || file.gcount() <= 0) return;
				std::string text(bytes, static_cast<size_t>(file.gcount()));
				if (text.find_first_not_of("0123456789 \t\r\n") == std::string::npos)
					openedRevision.swap(text);
			}
			catch (...) {} // Optional read. Never change the result of Open().
		}

		bool Append(const Path& relative, IndexRow& row)
		{
			// Physical names round-trip as UTF-16 on Windows or native bytes on
			// Unix. The journal is always on the same volume as the local world.
			const auto& name = relative.native();
			const auto bytes = name.size() * sizeof(Path::value_type);
			const auto index = pending / "index";
			if (bytes == 0 || bytes > MaxNameBytes || !Plain(index) ||
				!disk::is_regular_file(index) || disk::file_size(index) != head.bytes) return false;
			row.nameBytes = static_cast<uint32_t>(bytes);
			std::ofstream out(index, std::ios::binary | std::ios::app);
			out.write(reinterpret_cast<const char*>(&row), sizeof(row));
			out.write(reinterpret_cast<const char*>(name.data()), bytes);
			out.close();
			if (!out || !FlushData(index)) return false;
			head.bytes += sizeof(row) + bytes;
			head.dataCRC = Checksum(name.data(), bytes, Checksum(&row, sizeof(row), head.dataCRC));
			++head.count;
			return PublishHead(pending);
		}

		bool Capture(const std::string& name)
		{
			const auto path = PhysicalPath(name);
			Path rel;
			// Removing or moving an ancestor would bypass every file record.
			if (!ContainsPath(root, path, &rel)) return !ContainsPath(path, root);
			if (!SafeChild(root, rel) || disk::is_directory(path)) return false;
			const auto old = pending / "old" / rel;
			const auto added = pending / "added" / rel;
			if (!captured.insert(rel).second) return disk::exists(old) || disk::exists(added);
			if (disk::exists(old) || disk::exists(added)) return false;

			// One before-image per file, even if tag.xml is written twice.
			// A partial backup is never a recovery record. No mutation of the
			// destination is permitted until the record is visible.
			const auto draft = pending / "draft";
			const bool existed = disk::exists(path);
			const auto& record = existed ? old : added;
			if (!Plain(draft) || disk::exists(draft) || !SafeChild(pending, record.lexically_relative(pending))) return false;
			if (!EnsureDirectories(record.parent_path())) return false;
			IndexRow row;
			if (existed)
			{
				if (!disk::is_regular_file(path) || !disk::copy_file(path, draft)) return false;
				if (!Measure(draft, row) || disk::file_size(path) != row.size) return false;
				disk::last_write_time(draft, disk::last_write_time(path));
			}
			else
			{
				std::ofstream marker(draft, std::ios::binary);
				marker.close();
				if (!marker) return false;
			}
			// Recovery accepts a torn append only when the unpublished
			// draft still exists. Persist its directory entry first.
			if (!FlushData(draft) || !FlushDirectory(pending)) return false;
			return Append(record.lexically_relative(pending), row) && Publish(draft, record);
		}

		// Even a partially cleaned 'done' directory must have a safe layout.
		// Committed journals are cleanup-only and never a source for recovery.
		bool Inspect(const Path& dir, size_t& files)
		{
			if (!Plain(dir) || !disk::is_directory(dir)) return false;
			for (const auto& file : disk::recursive_directory_iterator(dir))
			{
				if (!Plain(file.path())) return false;
				const auto rel = file.path().lexically_relative(dir);
				if ((rel == "draft" || rel == "index" || rel == "head" ||
					rel == "head.new" || rel == "replaying") && file.is_regular_file()) continue;
				const auto group = *rel.begin();
				if (group != "old" && group != "added") return false;
				if (file.is_directory()) continue;
				if (!file.is_regular_file() || rel == group ||
					(group == "added" && file.file_size() != 0)) return false;
				++files;
			}
			return true;
		}

		// Validate the complete recorded set before touching any target. A
		// legacy pending journal has no trustworthy index: preserve it in place.
		bool Verify(std::vector<Path>& records)
		{
			size_t remaining = 0;
			if (!Inspect(pending, remaining)) return false;
			const auto writing = pending / "head";
			const auto replay = pending / "replaying";
			const auto draft = pending / "draft";
			const auto index = pending / "index";
			const bool resuming = disk::exists(replay);
			if (resuming == disk::exists(writing) || !disk::is_regular_file(index)) return false;
			const auto& header = resuming ? replay : writing;
			if (disk::file_size(header) != sizeof(IndexHead)) return false;
			IndexHead expected;
			{
				std::ifstream input(header, std::ios::binary);
				if (!input.read(reinterpret_cast<char*>(&expected), sizeof(expected)) ||
					expected.version != IndexVersion ||
					expected.headCRC != Checksum(&expected, offsetof(IndexHead, headCRC))) return false;
			}

			// An interrupted append may leave one unpublished tail while the
			// before-image is still 'draft'. Its live file cannot yet be changed.
			const auto length = disk::file_size(index);
			if (length < expected.bytes || (length != expected.bytes &&
				(!disk::exists(draft) || length - expected.bytes > sizeof(IndexRow) + MaxNameBytes))) return false;
			std::ifstream input(index, std::ios::binary);
			if (!input) return false;
			std::set<Path, NameLess> names;
			uint64_t bytes = 0;
			uint32_t crc = 0;
			for (uint32_t i = 0; i < expected.count; ++i)
			{
				IndexRow row;
				if (!input.read(reinterpret_cast<char*>(&row), sizeof(row)) ||
					!row.nameBytes || row.nameBytes > MaxNameBytes ||
					row.nameBytes % sizeof(Path::value_type) != 0) return false;
				Path::string_type text(row.nameBytes / sizeof(Path::value_type), 0);
				if (!input.read(reinterpret_cast<char*>(text.data()), row.nameBytes) ||
					text.find(Path::value_type(0)) != Path::string_type::npos) return false;
				bytes += sizeof(row) + row.nameBytes;
				crc = Checksum(text.data(), row.nameBytes, Checksum(&row, sizeof(row), crc));
				const Path rel(text);
				if (!SafeChild(pending, rel)) return false;
				const auto group = *rel.begin();
				if (group != "old" && group != "added") return false;
				const auto name = rel.lexically_relative(group);
				if (!names.insert(name).second || !SafeChild(root, name)) return false;
				const auto target = root / name;
				if (disk::is_directory(target)) return false;
				const auto file = pending / rel;
				const bool present = disk::exists(file);
				const bool unpublished = !present && i + 1 == expected.count && disk::exists(draft);
				if (present)
				{
					if (!remaining || !disk::is_regular_file(file)) return false;
					--remaining;
					records.push_back(rel);
				}
				// Between head replacement and draft publication, the original
				// must still match. After replay begins, a consumed old record
				// is valid only if the target already holds the recorded bytes.
				if (group == "old")
				{
					IndexRow actual;
					if ((!present && !unpublished && !resuming) ||
						!Measure(present ? file : target, actual) ||
						actual.size != row.size || actual.fileCRC != row.fileCRC) return false;
				}
				else if (row.size || row.fileCRC || (!present && (!unpublished || disk::exists(target)))) return false;
			}
			if (remaining || bytes != expected.bytes || crc != expected.dataCRC) return false;
			if (!resuming && !Publish(writing, replay)) return false;
			captured.swap(names);
			return true;
		}

		bool Restore()
		{
			if (!Plain(pending)) return false;
			for (const auto& path : { done, folder / "starting" })
			{
				if (!Plain(path)) return false;
				if (!disk::exists(path)) continue;
				size_t files = 0;
				if (!Inspect(path, files) || (path != done && files != 0)) return false;
				disk::remove_all(path);
			}
			if (!disk::exists(pending)) return true;
			std::vector<Path> records;
			if (!Verify(records))
			{
				OUTPUT_LOG("world save journal incomplete, unreadable or damaged; automatic recovery stopped\n");
				return false;
			}

			// Restoring consumes old records by atomic rename without needing
			// space for another copy. Added markers survive until cleanup.
			bool restored = true;
			for (const auto& rel : records)
			{
				const auto group = *rel.begin();
				const auto target = root / rel.lexically_relative(group);
				bool ok;
				if (group == "old")
					ok = Publish(pending / rel, target);
				else
				{
					if (disk::is_directory(target)) return false;
					std::error_code ec;
					disk::remove(target, ec);
					ok = !ec;
				}
				if (!ok)
				{
					OUTPUT_LOG("world save recovery remains pending while restoring a journal entry\n");
					restored = false;
				}
			}
			return restored && Seal(false);
		}

		// Flush only files touched by this transaction, once each. A source
		// renamed into place (or an intentional delete) can already be absent.
		// Old records were flushed before use and restored by durable rename.
		bool FlushWorld(bool commit, bool background)
		{
#if defined(_WIN32) && !defined(EMSCRIPTEN_SINGLE_THREAD)
			// Allow the filesystem to coalesce independent destination flushes.
			// The journal and before-images are already durable. No thread can
			// publish the commit marker until every file has been checked.
			if (commit && background && captured.size() >= 3)
			{
				std::vector<const Path*> files;
				files.reserve(captured.size());
				for (const auto& rel : captured) files.push_back(&rel);
				std::atomic<size_t> next{0};
				std::atomic<bool> success{true};
				auto drain = [&]() noexcept {
					try
					{
						while (success.load())
						{
							const auto i = next.fetch_add(1);
							if (i >= files.size()) return;
							const auto& rel = *files[i];
							const auto file = root / rel;
							if (!SafeChild(root, rel) || (disk::exists(file) &&
								(!disk::is_regular_file(file) || !FlushData(file))))
								success.store(false);
						}
					}
					catch (...) { success.store(false); }
				};
				std::array<std::thread, 2> helpers;
				try { for (auto& helper : helpers) helper = std::thread(drain); }
				catch (...) {} // The journal worker drains any remaining paths.
				drain();
				for (auto& helper : helpers) if (helper.joinable()) helper.join();
				return success.load();
			}
#endif
#ifndef _WIN32
			std::set<Path> directories;
#endif
			for (const auto& rel : captured)
			{
				if (!SafeChild(root, rel)) return false;
				const auto file = root / rel;
				if (commit && disk::exists(file) && (!disk::is_regular_file(file) || !FlushData(file)))
					return false;
#ifndef _WIN32
				// Include ancestors of deletions and entries consumed by an
				// earlier replay. Flush each existing child before its parent.
				for (Path dir = file.parent_path(); ; dir = dir.parent_path())
					if (!directories.insert(dir).second || dir == root) break;
#endif
			}
#ifndef _WIN32
			for (auto it = directories.rbegin(); it != directories.rend(); ++it)
				if (disk::exists(*it) && !FlushDirectory(*it)) return false;
#endif
			return true;
		}

		bool Seal(bool commit, bool background = false)
		{
			if (!FlushWorld(commit, background))
			{
				OUTPUT_LOG("world save failed to flush changes before sealing the journal\n");
				return false;
			}
			// The rename is the commit point. Failed cleanup must never turn a
			// successful save back into a rollback on the next launch.
#ifdef _WIN32
			// A reader that briefly omits FILE_SHARE_DELETE can block the
			// directory rename after all writes have already been flushed.
			// Keep the journal locked and retry only this atomic operation.
			for (unsigned attempt = 0; !Rename(pending, done); ++attempt)
			{
				const DWORD error = GetLastError();
				if (attempt >= 4 || (error != ERROR_SHARING_VIOLATION && error != ERROR_LOCK_VIOLATION &&
					error != ERROR_ACCESS_DENIED))
				{
					OUTPUT_LOG("world save could not seal journal (error %lu)\n", error);
					return false;
				}
				if (!attempt) OUTPUT_LOG("world save retrying journal rename (error %lu)\n", error);
				Sleep(2u << attempt);
			}
#else
			if (!Rename(pending, done)) return false;
#endif
			if (!FlushDirectory(folder))
			{
				// The rename became visible but its persistence is uncertain.
				// Keep every record and try to re-establish the pending state.
				if (!Publish(done, pending))
					OUTPUT_LOG("world save could not persist the journal state; manual verification required\n");
				return false;
			}
			std::error_code ec;
			disk::remove_all(done, ec);
			return true;
		}
	};

	// The owner retains the journal. Only the worker accesses mutable
	// journal state between dispatch and the corresponding poll.
	struct Work
	{
		enum class Kind { Begin, Write, Seal, Rollback };
		explicit Work(Kind kind) : kind(kind) {}
		Kind kind;
		std::atomic<int> result{0};
		size_t nextCallback = 0;
		bool completing = false;
#ifndef EMSCRIPTEN_SINGLE_THREAD
		std::thread writer;
		// The owner always joins on collection. An abandoned begin keeps
		// its own journal alive and may release the last reference here.
		~Work() { if (writer.joinable()) writer.detach(); }
#endif
	};

	struct Session
	{
		std::shared_ptr<Journal> active;
		std::shared_ptr<Work> work;
		bool paused = false;

#ifndef EMSCRIPTEN_SINGLE_THREAD
		~Session()
		{
			// Startup captures no application objects. If the owner exits
			// without polling, let the worker close the lock and leave the
			// journal for recovery. A TLS destructor cannot wait for a new
			// thread to start while holding the Windows loader lock.
			if (work && work->kind != Work::Kind::Begin && work->writer.joinable())
				work->writer.join();
		}
#endif

		bool Suspended() const { return paused || work != nullptr; }
	};
	thread_local Session session;
	thread_local Journal* borrowed = nullptr;
	thread_local const Path* cacheRoot = nullptr;

	Journal* Writer()
	{
		if (borrowed) return borrowed;
		return session.Suspended() ? nullptr : session.active.get();
	}
}

// Keep unrelated local save sessions independent. FileUtils must check
// reservations even on a thread which has never owned a journal.
bool WorldSaveTransaction::Active() { return borrowed || session.active != nullptr || openingCount.load() != 0; }

bool WorldSaveTransaction::HasReservations() { return reservationCount.load() != 0; }

bool WorldSaveTransaction::IsReserved(const std::string& worldDir)
{
	try
	{
		const auto root = PhysicalPath(worldDir);
		return root.empty() || Conflicts(root, nullptr);
	}
	catch (...) { return true; }
}

bool WorldSaveTransaction::Owns(const std::string& worldDir)
{
	auto* journal = Writer();
	try { return journal && Same(journal->root, PhysicalPath(worldDir)); }
	catch (...) { return false; }
}

void WorldSaveTransaction::OnRollback(std::function<void()> action)
{
	if (auto* journal = Writer()) journal->rollback.emplace_back(std::move(action));
}

bool WorldSaveTransaction::Recover(const std::string& worldDir)
{
	try
	{
		Journal journal(worldDir);
		if (journal.folder.empty() || !journal.reservation.Take(journal.root) || !Plain(journal.folder)) return false;
		if (!disk::exists(journal.folder)) return true;
		return journal.Acquire() && journal.Restore();
	}
	catch (...) { return false; }
}

bool WorldSaveTransaction::Begin(const std::string& worldDir)
{
	if (borrowed || session.active) return false;
	try
	{
		auto journal = std::make_shared<Journal>(worldDir);
		if (journal->folder.empty() || !journal->reservation.Take(journal->root) || !journal->Open()) return false;
		session.active = std::move(journal);
		return true;
	}
	catch (...) { return false; }
}

bool WorldSaveTransaction::Protect(const std::string& filename)
{
	auto* journal = Writer();
	if (!journal || reservationCount.load() > 1)
	{
		// A denied write while paused must not invalidate the save.
		try
		{
			const auto path = PhysicalPath(filename);
			if (cacheRoot && path.extension() == ".imp" && path.stem().extension() == ".region")
			{
				Path relative;
				if (ContainsPath(*cacheRoot, path, &relative)) return SafeChild(*cacheRoot, relative);
			}
			Path conflict;
			if (Conflicts(path, journal ? &journal->root : nullptr, &conflict))
				return !journal && TerrainCache(conflict, path);
			if (!journal) return true;
		}
		catch (...) { return false; }
	}
	if (journal->failed) return false;
	try { if (journal->Capture(filename)) return true; }
	catch (...) {}
	journal->failed = true;
	OUTPUT_LOG("could not journal world save file %s\n", filename.c_str());
	return false;
}

bool WorldSaveTransaction::Finish(bool commit)
{
	if (borrowed || !session.active || session.Suspended()) return false;
	auto journal = std::move(session.active);
	if (commit && !journal->failed)
	{
		try { if (journal->Seal(true)) return true; }
		catch (...) {}
	}
	for (auto& action : journal->rollback) action();
	try { return disk::exists(journal->pending) && journal->Restore() && !commit; }
	catch (...) { return false; }
}

bool WorldSaveTransaction::Pause(bool paused)
{
	if (borrowed || !session.active || session.work) return false;
	session.paused = paused;
	return true;
}

static bool DispatchJournalWork(std::function<bool()> action, Work::Kind kind, std::function<void(bool)> afterSeal = {})
{
#ifdef EMSCRIPTEN_SINGLE_THREAD
	return false;
#else
	if (borrowed || !session.active || session.Suspended()) return false;
	if (kind != Work::Kind::Rollback && session.active->failed) return false;
	try
	{
		auto work = std::make_shared<Work>(kind);
		work->writer = std::thread([job = work, journal = session.active, action = std::move(action),
			afterSeal = std::move(afterSeal)]() mutable
		{
			borrowed = journal.get();
			bool ok = false;
			try
			{
				if (job->kind == Work::Kind::Begin)
				{
					ok = journal->Open();
					if (ok) journal->PrefetchRevision();
				}
				else if (job->kind == Work::Kind::Rollback)
					ok = disk::exists(journal->pending) && journal->Restore();
				else
					ok = (!action || action()) && !journal->failed &&
						(job->kind != Work::Kind::Seal || journal->Seal(true, true));
			}
			catch (...) {}
			if (!ok) journal->failed = true;
			// Terminal work no longer needs the potentially large path index.
			// Reclaim it here while the owner still holds the journal lock.
			if (job->kind == Work::Kind::Rollback || job->kind == Work::Kind::Begin ||
				(ok && job->kind == Work::Kind::Seal))
				journal->captured.clear();
			borrowed = nullptr;
			// Derived files are not part of the undo journal. Never reopen a
			// sealed journal, or turn an optional cache failure into a rollback.
			if (job->kind == Work::Kind::Seal && afterSeal)
			{
				// Only the seal worker may install derived display caches
				// while the world remains reserved for the final owner poll.
				if (ok) cacheRoot = &journal->root;
				try { afterSeal(ok); }
				catch (...) { OUTPUT_LOG("world save post-seal action failed\n"); }
				cacheRoot = nullptr;
				afterSeal = {};
			}
			// Release potentially large snapshots before signalling completion.
			action = {};
			job->result.store(ok ? 1 : -1);
		});
		session.work = std::move(work);
		return true;
	}
	catch (...) { return false; }
#endif
}

bool WorldSaveTransaction::StartBegin(const std::string& worldDir)
{
#ifdef EMSCRIPTEN_SINGLE_THREAD
	return false;
#else
	if (borrowed || session.active) return false;
	try
	{
		auto journal = std::make_shared<Journal>(worldDir);
		if (journal->folder.empty() || !journal->reservation.Take(journal->root, true)) return false;
		session.active = std::move(journal);
		if (DispatchJournalWork({}, Work::Kind::Begin)) return true;
		session.active.reset();
	}
	catch (...) {}
	return false;
#endif
}

bool WorldSaveTransaction::StartWork(std::function<bool()> action, bool seal, std::function<void(bool)> afterSeal)
{
	if (!seal && (!action || afterSeal)) return false;
	return DispatchJournalWork(std::move(action), seal ? Work::Kind::Seal : Work::Kind::Write, std::move(afterSeal));
}

bool WorldSaveTransaction::StartRollback()
{
	return DispatchJournalWork({}, Work::Kind::Rollback);
}

bool WorldSaveTransaction::WorkPending() { return session.work != nullptr; }

static int CollectJournalWork(bool wait, bool beginning)
{
	if (!session.work || session.work->completing || (session.work->kind == Work::Kind::Begin) != beginning)
		return -1;
	auto& work = *session.work;
	if (!wait && work.result.load() == 0) return 0;
#ifndef EMSCRIPTEN_SINGLE_THREAD
	// Later polls may still be draining callbacks from the same worker.
	if (work.writer.joinable())
	{
#if defined(_WIN32) && defined(_MSC_VER)
		// The result is visible before thread-local and DLL teardown. Keep
		// ownership suspended until even that work has finished. A blocking
		// drain (exit/cancel) still joins unconditionally.
		if (!wait && WaitForSingleObject(work.writer.native_handle(), 0) == WAIT_TIMEOUT)
			return 0;
#endif
		work.writer.join();
	}
#endif
	const int result = work.result.load();
	if (beginning && result == 1) session.active->reservation.Accept();
	const bool committed = result == 1 && work.kind == Work::Kind::Seal;
	const bool rolledBack = work.kind == Work::Kind::Rollback;
	if (rolledBack)
	{
		// Even if a locked file prevented replay, all live regions must
		// become dirty again. Keep the lock and the suspended state until
		// the last callback returns, including on reentrant save attempts.
		using Clock = std::chrono::steady_clock;
		const auto deadline = Clock::now() + std::chrono::microseconds(1500);
		const size_t first = work.nextCallback;
		auto& callbacks = session.active->rollback;
		work.completing = true;
		while (work.nextCallback < callbacks.size())
		{
			auto& action = callbacks[work.nextCallback++];
			try { action(); }
			catch (...) { OUTPUT_LOG("world save memory rollback callback failed\n"); }
			// Release captures within the same budget, under the reentry guard.
			action = nullptr;
			if (!wait && work.nextCallback < callbacks.size() &&
				(work.nextCallback - first >= 16384 || Clock::now() >= deadline))
			{
				work.completing = false;
				return 0;
			}
		}
	}
	session.work.reset();
	if (committed || rolledBack || (beginning && result != 1)) session.active.reset();
	return result;
}

int WorldSaveTransaction::PollBegin(bool wait) { return CollectJournalWork(wait, true); }

std::string WorldSaveTransaction::TakeOpenedRevision(const std::string& worldDir)
{
	std::string text;
	if (!borrowed && Owns(worldDir)) text.swap(session.active->openedRevision);
	return text;
}
int WorldSaveTransaction::PollWork(bool wait) { return CollectJournalWork(wait, false); }
}
#endif
