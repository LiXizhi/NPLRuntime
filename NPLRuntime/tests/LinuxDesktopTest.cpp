#include "LinuxDesktop.h"
#include "Framework/Common/Helper/ClipboardText.h"
#include "Core/FramePacing.h"
#include "util/MonotonicTime.h"
#include "dirmonitor/inotify/record_reader.hpp"
#include <stdexcept>
#include "math/Arm64VertexMath.h"
#include <cmath>
#include <cstdio>
#include <sstream>

#if defined(__linux__) && !defined(ANDROID) && !defined(__ANDROID__) && !defined(__EMSCRIPTEN__)
#include "LinuxInstanceSocket.h"
#include "dirmonitor/dir_monitor.hpp"
#include "dirmonitor/inotify/linux_watch.hpp"
#include <cstdlib>
#include <fcntl.h>
#include <poll.h>
#include <sys/wait.h>
#include <time.h>

namespace
{
#define LINUX_CHECK(expr) do { if (!(expr)) throw std::runtime_error(#expr); } while (false)
	struct NativeFd
	{
		explicit NativeFd(int fd) : value(fd) { LINUX_CHECK(value >= 0); }
		~NativeFd() { ::close(value); }
		NativeFd(const NativeFd&) = delete;
		NativeFd& operator=(const NativeFd&) = delete;
		const int value;
	};

	struct DesktopTestDir
	{
		char root[64] = "/tmp/npl-desktop-test-XXXXXX";
		DesktopTestDir() { LINUX_CHECK(::mkdtemp(root)); }
		std::string Path(const char* name) const { return std::string(root) + "/" + name; }
		~DesktopTestDir()
		{
			boost::system::error_code ec;
			boost::filesystem::remove_all(Path("recovery"), ec);
			for (auto name : {"instance.sock", "link", "initial", "saved", "later"})
				::unlink(Path(name).c_str());
			::rmdir(Path("vanished").c_str());
			::rmdir(root);
		}
	};

	void TestNativeClock()
	{
		auto sample = [] {
			timespec stamp = {};
			LINUX_CHECK(::clock_gettime(CLOCK_MONOTONIC, &stamp) == 0);
			return std::int64_t(stamp.tv_sec) * 1000000 + stamp.tv_nsec / 1000;
		};
		const auto outerStart = sample();
		const auto start = ParaEngine::MonotonicTimeUs();
		const auto innerStart = sample();
		LINUX_CHECK(::poll(nullptr, 0, 3) == 0);
		const auto innerEnd = sample();
		const auto delta = ParaEngine::MonotonicTimeUs() - start;
		const auto outerEnd = sample();
		// Bracket the elapsed interval instead of relying on exact sleep timing.
		LINUX_CHECK(delta > 0 && delta >= innerEnd - innerStart - 2 && delta <= outerEnd - outerStart + 2);
	}

	void TestNativeMonitor(const DesktopTestDir& dir)
	{
		NativeFd fd(ParaEngine::OpenDirectoryMonitor());
		LINUX_CHECK((::fcntl(fd.value, F_GETFL) & O_NONBLOCK) != 0);
		LINUX_CHECK((::fcntl(fd.value, F_GETFD) & FD_CLOEXEC) != 0);
		const int watch = ParaEngine::WatchDirectory(fd.value, dir.root);
		LINUX_CHECK(watch >= 0);
		const auto vanished = dir.Path("vanished"), initial = dir.Path("initial"), saved = dir.Path("saved");
		LINUX_CHECK(::mkdir(vanished.c_str(), 0700) == 0);
		LINUX_CHECK(::rmdir(vanished.c_str()) == 0);
		{
			NativeFd file(::open(initial.c_str(), O_CREAT | O_EXCL | O_WRONLY | O_CLOEXEC, 0600));
			LINUX_CHECK(::write(file.value, "x", 1) == 1);
		}
		LINUX_CHECK(::rename(initial.c_str(), saved.c_str()) == 0);
		LINUX_CHECK(ParaEngine::WatchDirectory(fd.value, saved.c_str()) < 0);
		LINUX_CHECK(::symlink(dir.root, dir.Path("link").c_str()) == 0);
		LINUX_CHECK(ParaEngine::WatchDirectory(fd.value, dir.Path("link").c_str()) < 0);
		LINUX_CHECK(ParaEngine::WatchDirectory(fd.value, dir.Path("link").c_str(), true) == watch);

		std::string pending;
		int failed = 0;
		bool missing = false, created = false, modified = false, renamed = false, later = false, ignored = false;
		uint32_t cookie = 0;
		auto receive = [&] {
			pollfd ready{fd.value, POLLIN, 0};
			LINUX_CHECK(::poll(&ready, 1, 500) == 1 && (ready.revents & POLLIN));
			char buffer[4096];
			const auto bytes = ::read(fd.value, buffer, sizeof(buffer));
			LINUX_CHECK(bytes > 0);
			pending.append(buffer, static_cast<size_t>(bytes));
			ParaEngine::ReadDirectoryRecords<inotify_event>(pending,
				[&](const inotify_event& record, const char* name) {
					if (record.wd != watch) return;
					if ((record.mask & IN_CREATE) && (record.mask & IN_ISDIR) && !std::strcmp(name, "vanished"))
					{
						// The real directory was removed before the queued IN_CREATE was handled.
						if (ParaEngine::WatchDirectory(fd.value, vanished.c_str()) < 0)
						{
							missing = errno == ENOENT;
							throw std::runtime_error("directory no longer exists");
						}
					}
					if (!std::strcmp(name, "initial"))
					{
						if (record.mask & IN_CREATE) created = true;
						if (record.mask & IN_MODIFY) modified = true;
						if (record.mask & IN_MOVED_FROM) cookie = record.cookie;
					}
					if ((record.mask & IN_MOVED_TO) && !std::strcmp(name, "saved"))
						renamed = cookie != 0 && cookie == record.cookie;
					if ((record.mask & IN_CREATE) && !std::strcmp(name, "later")) later = true;
					if ((record.mask & IN_IGNORED) && !record.len && !*name) ignored = true;
				}, [&](const char*) { ++failed; });
		};
		for (int i = 0; i < 4 && !renamed; ++i) receive();
		LINUX_CHECK(missing && failed == 1 && created && modified && renamed);
		NativeFd file(::open(dir.Path("later").c_str(), O_CREAT | O_EXCL | O_WRONLY | O_CLOEXEC, 0600));
		LINUX_CHECK(::inotify_rm_watch(fd.value, watch) == 0);
		for (int i = 0; i < 4 && !ignored; ++i) receive();
		LINUX_CHECK(later && ignored && failed == 1 && pending.empty());
	}

	void TestMonitorRecovery(const DesktopTestDir& dir)
	{
		using Event = boost::asio::dir_monitor_event;
		const auto base = dir.Path("recovery");
		const auto a = base + "/a", ab = base + "/ab", sub = a + "/child", moved = base + "/moved";
		auto mkdir = [](const std::string& path) { LINUX_CHECK(::mkdir(path.c_str(), 0700) == 0); };
		auto touch = [](const std::string& path) {
			NativeFd file(::open(path.c_str(), O_CREAT | O_EXCL | O_WRONLY | O_CLOEXEC, 0600));
		};
		mkdir(base);
		mkdir(a);
		mkdir(ab);
		boost::asio::io_context io;
		boost::asio::dir_monitor idle(io), active(io);
		idle.async_monitor([](const boost::system::error_code&, const Event&) {});
		std::vector<Event> events;
		std::function<void()> listen = [&] {
			active.async_monitor([&](const boost::system::error_code& error, const Event& ev) {
				LINUX_CHECK(!error);
				events.push_back(ev);
				listen();
			});
		};
		listen();
		auto count = [&](const std::string& path, Event::event_type type) {
			return std::count_if(events.begin(), events.end(), [&](const Event& ev) {
				return ev.type == type && ev.path.string() == path;
			});
		};
		auto wait = [&](const std::string& path, Event::event_type type = Event::added) {
			for (int i = 0; i < 400; ++i)
			{
				io.poll();
				if (count(path, type)) return;
				::poll(nullptr, 0, 5);
			}
			throw std::runtime_error("missing directory notification: " + path);
		};

		active.add_directory(a + "/");
		active.add_directory(ab);
		LINUX_CHECK(::rmdir(a.c_str()) == 0);
		touch(ab + "/live");
		wait(ab + "/live"); // A separate idle monitor must not block this one.
		mkdir(a);
		mkdir(sub);
		wait(a + "/", Event::recursive_rescan);
		touch(sub + "/restored");
		wait(sub + "/restored");

		// A parent scan may restore an explicit child before its own retry.
		active.add_directory(sub + "/");
		events.clear();
		LINUX_CHECK(::unlink((sub + "/restored").c_str()) == 0);
		LINUX_CHECK(::rmdir(sub.c_str()) == 0 && ::rmdir(a.c_str()) == 0);
		touch(ab + "/during");
		wait(ab + "/during");
		mkdir(a);
		mkdir(sub);
		wait(a + "/", Event::recursive_rescan);
		wait(sub + "/", Event::recursive_rescan);
		LINUX_CHECK(count(sub + "/", Event::recursive_rescan) == 1);
		events.clear();

		// Nested explicit roots remain subscribed when their parent is removed.
		active.remove_directory(a);
		touch(a + "/silent");
		touch(sub + "/nested");
		wait(sub + "/nested");
		LINUX_CHECK(count(a + "/silent", Event::added) == 0);
		LINUX_CHECK(::rename(sub.c_str(), moved.c_str()) == 0);
		touch(moved + "/outside");
		mkdir(sub);
		wait(sub + "/", Event::recursive_rescan);
		touch(sub + "/new");
		wait(sub + "/new");
		LINUX_CHECK(count(sub + "/outside", Event::added) == 0);

		LINUX_CHECK(::unlink((sub + "/new").c_str()) == 0 && ::rmdir(sub.c_str()) == 0);
		active.remove_directory(sub);
		active.add_directory(base + "/late");
		mkdir(sub);
		mkdir(base + "/late");
		wait(base + "/late/", Event::recursive_rescan);
		touch(sub + "/cancelled");
		touch(ab + "/after");
		wait(ab + "/after");
		LINUX_CHECK(count(sub + "/cancelled", Event::added) == 0);
		LINUX_CHECK(count(sub + "/nested", Event::added) == 1 && count(ab + "/after", Event::added) == 1);
	}

	void TestConcurrentLaunch(const DesktopTestDir& dir)
	{
		using Socket = ParaEngine::LinuxInstanceSocket;
		const auto path = dir.Path("instance.sock");
		const pid_t child = ::fork();
		LINUX_CHECK(child >= 0);
		Socket instance;
		const auto result = instance.Start(path, child ? "parent" : "child");
		bool received = false;
		if (result == Socket::Result::Primary)
		{
			for (int i = 0; i < 500 && !received; ++i)
			{
				instance.Poll(i * 2, [&](const std::string& cmd) { received = cmd == (child ? "child" : "parent"); });
				if (!received) ::poll(nullptr, 0, 2);
			}
		}
		instance.Close();
		if (!child)
			::_exit(received ? 1 : result == Socket::Result::Forwarded ? 2 : 3);
		int status = 0;
		LINUX_CHECK(::waitpid(child, &status, 0) == child && WIFEXITED(status));
		LINUX_CHECK((received && WEXITSTATUS(status) == 2) ||
			(result == Socket::Result::Forwarded && WEXITSTATUS(status) == 1));
	}

	void TestNativeIPC(const DesktopTestDir& dir)
	{
		using Socket = ParaEngine::LinuxInstanceSocket;
		using Result = Socket::Result;
		const auto path = dir.Path("instance.sock");
		sockaddr_un address = {};
		address.sun_family = AF_UNIX;
		LINUX_CHECK(path.size() < sizeof(address.sun_path));
		std::memcpy(address.sun_path, path.c_str(), path.size() + 1);
		const auto* addr = reinterpret_cast<const sockaddr*>(&address);
		auto openPeer = [] { return ::socket(AF_UNIX, SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0); };
		{
			NativeFd stale(openPeer());
			LINUX_CHECK(::bind(stale.value, addr, sizeof(address)) == 0);
		}
		Socket primary, other;
		LINUX_CHECK(primary.Start(path, "initial") == Result::Primary && !other.Listen(path));
		std::vector<std::string> commands;
		auto tick = [&](int now) { primary.Poll(now, [&](const std::string& cmd) { commands.push_back(cmd); }); };
		tick(0); // discard the other listener's empty probe
		NativeFd slow(openPeer());
		LINUX_CHECK(::connect(slow.value, addr, sizeof(address)) == 0);
		LINUX_CHECK(Socket::Send(slow.value, "pending"));
		tick(100);
		LINUX_CHECK(commands.empty());
		NativeFd split(openPeer());
		LINUX_CHECK(::connect(split.value, addr, sizeof(address)) == 0);
		LINUX_CHECK(Socket::Send(split.value, "paracraft://"));
		tick(110);
		LINUX_CHECK(commands.empty());
		LINUX_CHECK(Socket::Send(split.value, "world") && ::shutdown(split.value, SHUT_WR) == 0);
		tick(120);
		LINUX_CHECK(commands.size() == 1 && commands.front() == "paracraft://world");

		const std::string longCommand(ParaEngine::LinuxCommandReader::MaxBytes, 'a');
		LINUX_CHECK(other.Start(path, longCommand) == Result::Forwarded);
		tick(130);
		LINUX_CHECK(commands.size() == 1); // at most 4 x 1 KiB per client per poll
		for (int i = 0; i < 8 && commands.size() == 1; ++i) tick(2400 + i);
		LINUX_CHECK(commands.size() == 2 && commands.back() == longCommand);
		LINUX_CHECK(other.Start(path, longCommand + "x") == Result::Failed);
		LINUX_CHECK(other.Start(path, std::string("a\0b", 3)) == Result::Failed);
		// The unfinished command expired while the complete command drained.
		char byte;
		LINUX_CHECK(::recv(slow.value, &byte, 1, MSG_DONTWAIT) == 0);
		LINUX_CHECK(!Socket::Send(slow.value, "after-close")); // EPIPE must not terminate the process
		LINUX_CHECK(commands.size() == 2);

		{
			NativeFd small(openPeer());
			const int capacity = 4096;
			LINUX_CHECK(::setsockopt(small.value, SOL_SOCKET, SO_SNDBUF, &capacity, sizeof(capacity)) == 0);
			LINUX_CHECK(::connect(small.value, addr, sizeof(address)) == 0);
			LINUX_CHECK(!Socket::Send(small.value, longCommand));
		}
		for (int i = 0; i < 5; ++i) tick(2500 + i);
		LINUX_CHECK(commands.size() == 2);
		int sent = 0;
		while (sent < 16 && other.Start(path, "queued") == Result::Forwarded) ++sent;
		LINUX_CHECK(sent > 0 && sent < 16); // saturated backlog must not create another primary
		for (int i = 0; i < 5; ++i) tick(2600 + i);
		LINUX_CHECK(commands.size() == 2 + static_cast<size_t>(sent));

		// Simulate a replacement primary after the original pathname was removed.
		LINUX_CHECK(::unlink(path.c_str()) == 0 && other.Listen(path));
		primary.Close();
		LINUX_CHECK(primary.Start(path, "replacement") == Result::Forwarded);
		other.Poll(2700, [&](const std::string& cmd) { commands.push_back(cmd); });
		LINUX_CHECK(commands.size() == 3 + static_cast<size_t>(sent) && commands.back() == "replacement");
		other.Close();
		LINUX_CHECK(::access(path.c_str(), F_OK) < 0 && errno == ENOENT);
		NativeFd existing(::open(path.c_str(), O_CREAT | O_EXCL | O_WRONLY | O_CLOEXEC, 0600));
		LINUX_CHECK(other.Start(path, "keep-file") == Result::Failed && ::access(path.c_str(), F_OK) == 0);
	}
#undef LINUX_CHECK
}
#endif

namespace
{
	struct FakeClock : std::chrono::steady_clock
	{
		static int elapsedMs;
		static time_point now() { return time_point(std::chrono::milliseconds(elapsedMs)); }
	};
	int FakeClock::elapsedMs = 800;

	bool TestClipboardSelection()
	{
		using ParaEngine::ReplaceClipboardSelection;
		std::u16string text;
		if (ReplaceClipboardSelection(text, 0, 0, u"\u9e92\u9e9f") != 2 || text != u"\u9e92\u9e9f")
			return false;
		if (ReplaceClipboardSelection(text, 1, 1, u"A\u4e2d\U00020000") != 5 ||
			text != u"\u9e92A\u4e2d\U00020000\u9e9f")
			return false;
		const auto before = text;
		if (ReplaceClipboardSelection(text, 1, 5, u"") != -1 ||
			ReplaceClipboardSelection(text, 4, 4, u"x") != -1 ||
			ReplaceClipboardSelection(text, 1, 4, u"x") != -1 ||
			ReplaceClipboardSelection(text, 7, 0, u"x") != -1 ||
			ReplaceClipboardSelection(text, 0, -1, u"x") != -1 || text != before)
			return false;
		if (ReplaceClipboardSelection(text, 5, 1, u"\u6587") != 2 || text != u"\u9e92\u6587\u9e9f")
			return false;
		return ReplaceClipboardSelection(text, 0, 3, u"\U0001f600!") == 3 && text == u"\U0001f600!";
	}

	bool TestLinuxLifecycle()
	{
		bool notified = false;
		int prompts = 0;
		auto close = [&](bool allow) {
			return ParaEngine::LinuxCloseRequested(allow, notified, [&] { ++prompts; });
		};
		if (close(false) || close(false) || prompts != 1) return false;
		notified = false; // The script cancelled. A later request can prompt again.
		if (close(false) || prompts != 2) return false;
		notified = false;
		if (!close(true) || prompts != 2) return false;
		if (ParaEngine::MonotonicTimeUs<FakeClock>() != 0) return false;
		FakeClock::elapsedMs += 17;
		if (ParaEngine::MonotonicTimeUs<FakeClock>() != 17000) return false;

		struct Record { unsigned len; };
		std::string stream;
		for (auto name : {"gone", "saved"})
		{
			Record record{unsigned(std::strlen(name) + 1)};
			stream.append(reinterpret_cast<const char*>(&record), sizeof(record));
			stream.append(name, record.len);
		}
		stream.pop_back(); // The next read completes the second record.
		unsigned failures = 0, delivered = 0;
		auto visit = [&](Record, const char* name) {
			if (!std::strcmp(name, "gone")) throw std::runtime_error("removed during watch setup");
			if (!std::strcmp(name, "saved")) ++delivered;
		};
		auto error = [&](const char*) { ++failures; };
		ParaEngine::ReadDirectoryRecords<Record>(stream, visit, error);
		if (failures != 1 || delivered || stream.empty()) return false;
		stream.push_back(0);
		ParaEngine::ReadDirectoryRecords<Record>(stream, visit, error);
		if (failures != 1 || delivered != 1 || !stream.empty()) return false;

		using ParaEngine::LinuxDesktopArgument;
		if (LinuxDesktopArgument("/tmp/a b.p3d") != "world=\"/tmp/a b.p3d\"" ||
			LinuxDesktopArgument("./a b=1.p3d") != "world=\"./a b=1.p3d\"" ||
			LinuxDesktopArgument("world=/tmp/a,b;c.p3d") != "world=\"/tmp/a,b;c.p3d\"" ||
			LinuxDesktopArgument("paracraft://cmd/loadworld 530") != "\"paracraft://cmd/loadworld 530\"" ||
			LinuxDesktopArgument("world=https://example.org/a b") != "world=\"https://example.org/a b\"" ||
			LinuxDesktopArgument("note=one two") != "note=\"one two\"") return false;
		using Reader = ParaEngine::LinuxCommandReader;
		using Status = Reader::Status;
		Reader slow, good, big;
		int reads = 0;
		auto idle = [&](char*, size_t) { ++reads; return -1; };
		if (slow.Poll(0, idle) != Status::Pending || reads != 1) return false;
		std::string input = "paracraft://test";
		auto part = [&](char* p, size_t) {
			if (input.empty()) return 0;
			*p = input.front();
			input.erase(0, 1);
			return 1;
		};
		if (good.Poll(10, part) != Status::Pending || good.command.size() != Reader::MaxReads) return false;
		for (int i = 0; i < 3; ++i)
			if (good.Poll(20 + i, part) != Status::Pending) return false;
		if (good.Poll(3000, part) != Status::Complete || good.command != "paracraft://test") return false;
		if (slow.Poll(2000, idle) != Status::Rejected || reads != 2) return false;
		auto flood = [](char* p, size_t n) { std::memset(p, 'a', n); return int(n); };
		for (int i = 0; i < 4; ++i)
			if (big.Poll(i, flood) != Status::Pending) return false;
		if (big.Poll(100, flood) != Status::Rejected || big.command.size() != Reader::MaxBytes) return false;
		return Reader{}.Poll(0, [](char* p, size_t) { *p = 0; return 1; }) == Status::Rejected &&
			Reader{}.Poll(0, [](char*, size_t) { return -2; }) == Status::Rejected;
	}
}

int main()
{
#if defined(__linux__) && !defined(ANDROID) && !defined(__ANDROID__) && !defined(__EMSCRIPTEN__)
	try
	{
		DesktopTestDir dir;
		TestNativeClock();
		TestNativeMonitor(dir);
		TestMonitorRecovery(dir);
		TestConcurrentLaunch(dir);
		TestNativeIPC(dir);
		std::puts("Native Linux inotify and AF_UNIX checks passed");
	}
	catch (const std::exception& error)
	{
		std::fprintf(stderr, "Native Linux desktop test failed at %s (errno %d)\n", error.what(), errno);
		return 54;
	}
#endif
	if (!TestClipboardSelection())
	{
		std::fprintf(stderr, "Clipboard selection or UTF-16 caret regression\n");
		return 55;
	}
	if (!TestLinuxLifecycle())
	{
		std::fprintf(stderr, "Linux close, clock, monitor or IPC regression\n");
		return 53;
	}
	// Two bottom-up rows with an ID byte and a partially transparent pixel.
	unsigned char hand[] = {1,0,2,0,0,0,0,0,0,0,0,0,1,0,2,0,32,8,42,
		10,20,30,128, 40,50,60,255};
	std::vector<unsigned char> cursor;
	int width = 0, height = 0;
	if (!ParaEngine::DecodeCursorTga(hand, sizeof(hand), cursor, width, height) ||
		width != 1 || height != 2 || cursor != std::vector<unsigned char>({60,50,40,255,30,20,10,128}))
		return 46;
	hand[17] |= 32;
	if (!ParaEngine::DecodeCursorTga(hand, sizeof(hand), cursor, width, height) ||
		cursor[0] != 30 || cursor[3] != 128 ||
		ParaEngine::DecodeCursorTga(hand, sizeof(hand)-1, cursor, width, height))
		return 47;
	hand[13] = 255;
	if (ParaEngine::DecodeCursorTga(hand, sizeof(hand), cursor, width, height)) return 48;
#ifdef PARA_LINUX_ARM64_VERTEX_MATH
	struct Vertex { unsigned char bones[4], weights[4]; };
	Vertex vertices[] = {{{31, 255, 0, 0}, {255, 0, 0, 0}}, {{57, 3, 8, 12}, {100, 80, 40, 35}}};
	using ParaEngine::Arm64VertexMath::FitsSkinPalette;
	if (!FitsSkinPalette(vertices, 2, 58) || FitsSkinPalette(vertices, 2, 0)) return 43;
	for (int k = 0; k < 4; ++k)
	{
		const auto saved = vertices[1].bones[k];
		vertices[1].bones[k] = 58;
		if (FitsSkinPalette(vertices, 2, 58)) return 44;
		vertices[1].bones[k] = saved;
	}
	vertices[0].weights[0] = 0;
	vertices[0].bones[0] = 149;
	if (FitsSkinPalette(vertices, 2, 58)) return 45;
	// Affine points include translation, normals do not. Projective quads
	// still need the perspective divide even when written in-place.
	const float matrix[4][4] = {{1, 2, -3, 0}, {2, -1, 3, 0}, {3, 0, 1, 1}, {2, -1, 8, 1}};
	for (int i = -10; i <= 10; ++i)
	{
		float x = i * 0.375f, y = 0.25f - x, z = 1 + i * i;
		float point[4], normal[4], projected[4];
		vst1q_f32(point, ParaEngine::Arm64VertexMath::Point(matrix, x, y, z));
		vst1q_f32(normal, ParaEngine::Arm64VertexMath::Direction(matrix, x, y, z));
		vst1q_f32(projected, ParaEngine::Arm64VertexMath::Project(matrix, x, y, z));
		for (int k = 0; k < 3; ++k)
		{
			float n = matrix[0][k] * x + matrix[1][k] * y + matrix[2][k] * z;
			if (normal[k] != n || point[k] != n + matrix[3][k] ||
				!(std::fabs(projected[k] - point[k] / (z + 1)) < 1e-5f)) return 41;
		}
	}
	for (int i = 0; i < 16; ++i)
	{
		float depth[4][6] = {};
		for (auto& row : depth) row[4] = 1;
		depth[i / 4][i % 4] = 0.75f;
		if (ParaEngine::Arm64VertexMath::TileMax(&depth[0][0], 6) != 0.75f) return 42;
	}
#endif
	const struct { const char* release; const char* id; } cases[] = {
		{"NAME=Kylin\nID=kylin\nID_LIKE=debian\n", "kylin"},
		{"ID_LIKE=kylin\nID=\"openkylin\"\r\n", "openkylin"},
		{"ID='ubuntu'\n", "ubuntu"},
		{"VERSION_ID=10\nID_LIKE=debian\n", ""},
		{"ID=\n", ""},
		{"", ""},
	};
	for (const auto& test : cases)
	{
		std::istringstream input(test.release);
		if (ParaEngine::ReadDistributionID(input) != test.id)
		{
			std::fprintf(stderr, "Incorrect distribution ID for %s\n", test.release);
			return 1;
		}
	}

	const double foreground = 1.0 / 30.0;
	const double background = ParaEngine::LinuxFrameInterval(foreground, false, false);
	const double minimized = ParaEngine::LinuxFrameInterval(foreground, true, true);
	if (ParaEngine::LinuxFrameInterval(foreground, true, false) != foreground ||
		background != 1.0 / 15.0 || minimized != 1.0 / 5.0 ||
		ParaEngine::LinuxFrameInterval(0.5, false, true) != 0.5 ||
		ParaEngine::GetRemainingFrameDelayMs(background, 0.012) != 54 ||
		ParaEngine::GetRemainingFrameDelayMs(minimized, 0.012, true) != 0)
	{
		std::fprintf(stderr, "Incorrect Linux frame pacing\n");
		return 1;
	}
	ParaEngine::LinuxFramePacer pacer;
	double start = 0;
	for (int i = 0; i < 300; ++i)
	{
		const double end = start + 14;
		start = end + pacer.DelayMs(start, end, 1000.0 / 30) + 0.8;
	}
	if (start < 9999 || start > 10001 || pacer.DelayMs(11000, 11014, 1000.0 / 30) != 19 ||
		pacer.DelayMs(11034, 11050, 200) != 184 || pacer.DelayMs(11234, 11280, 33) != 0 ||
		pacer.DelayMs(11280, 11322, 33, false, false) != 1 ||
		pacer.DelayMs(11322, 11330, 33, true) != 0 || pacer.DelayMs(11330, 11340, 0) != 1)
	{
		std::fprintf(stderr, "Incorrect Linux deadline handling\n");
		return 1;
	}
	ParaEngine::LinuxSwapPacer presentation;
	double lastSwap = 100;
	presentation.Begin(1000.0 / 30, true, false);
	if (presentation.BeforeSwap(lastSwap) != 0 || !presentation.Swapped()) return 1;
	for (int i = 0; i < 120; ++i)
	{
		presentation.Begin(1000.0 / 30, true, false);
		const double ready = lastSwap + (i % 2 ? 31 : 12);
		const double swap = ready + presentation.BeforeSwap(ready);
		if (swap - lastSwap < 33.32 || swap - lastSwap > 33.34) return 1;
		lastSwap = swap;
	}
	presentation.Begin(33.33, true, false);
	if (presentation.BeforeSwap(5000) || presentation.BeforeSwap(5001)) return 1;
	presentation.ObserveSleep(15);
	if (presentation.YieldBudgetMs() != 0) return 49;
	presentation.ObserveSleep(12);
	if (presentation.YieldBudgetMs() != 8) return 50;
	for (int i = 0; i < 64; ++i) presentation.SkippedSleep();
	if (presentation.YieldBudgetMs() != 0) return 51;
	presentation.ObserveSleep(12);
	for (int i = 0; i < 16; ++i) presentation.ObserveSleep(0.2);
	if (presentation.YieldBudgetMs() != 0) return 52;
	presentation.ObserveSleep(8);
	presentation.ObserveSleep(8);
	presentation.Begin(33.33, false, false);
	if (presentation.Enabled() || presentation.BeforeSwap(5002) || presentation.YieldBudgetMs()) return 1;
	presentation.Begin(33.33, true, true);
	if (presentation.Enabled()) return 1;
	presentation.Begin(16.67, true, false);
	if (presentation.Enabled()) return 1;
	ParaEngine::LinuxFrameStats stats;
	ParaEngine::LinuxFrameStats::Report report;
	stats.Record(0, 0, 0, report);
	stats.Record(100, 0, 0, report);
	stats.Reset(); // Drop a partial window on focus loss.
	double now = 10000;
	if (stats.Record(now, 0, 0, report))
		return 1;
	for (int window = 0; window < 2; ++window)
	{
		for (int i = 0; i < 120; ++i)
		{
			// The first window contains seven slow frames. The second is steady.
			now += window == 0 && i < 7 ? 80 : 20;
			if (stats.Record(now, i, 1000, report) != (i == 119))
				return 1;
		}
		if (report.medianMs != 20 || report.p95Ms != (window == 0 ? 80 : 20) ||
			report.over40Ms != (window == 0 ? 7 : 0) ||
			report.draws != 59.5 || report.triangles != 1000 || (window == 1 && report.fps != 50))
		{
			std::fprintf(stderr, "Incorrect Linux frame statistics\n");
			return 1;
		}
	}
	return 0;
}
