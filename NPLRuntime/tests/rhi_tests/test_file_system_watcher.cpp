// Windows file watcher regression. Exercise the engine callback before NPL dispatch.
#include "ParaEngine.h"
#include "Core/ParaEngineAppBase.h"
#include "IO/FileSystemWatcher.h"
#include "NPL/NPLMessageQueue.h"
#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
#include <mutex>
#include <vector>
#include <thread>

namespace
{
	using namespace ParaEngine;
	namespace fs = std::filesystem;
	using Clock = std::chrono::steady_clock;
	using Event = CFileSystemWatcher::DirMonitorEvent;

	struct Sample
	{
		int owner;
		Clock::time_point start;
		bool received = false;
		Clock::time_point opened, arrived;
	};

	// Every created file has a unique name. Do not count repeated write
	// notifications as either successful delivery or missed creations.
	struct Probe
	{
		std::mutex lock;
		std::condition_variable ready;
		std::map<std::string, Sample> expected;
		std::vector<double> latency;
		int misrouted = 0;
		int duplicate = 0;

		void Receive(int owner, const Event& event)
		{
			if (event.type != Event::added) return;
			const auto now = Clock::now();
			std::lock_guard<std::mutex> guard(lock);
			auto it = expected.find(event.path.filename().string());
			if (it == expected.end() || it->second.owner != owner)
				++misrouted;
			else if (it->second.received)
				++duplicate;
			else
			{
				it->second.received = true;
				it->second.arrived = now;
				latency.push_back(std::chrono::duration<double, std::micro>(now - it->second.start).count());
			}
			ready.notify_one();
		}

		void Create(const fs::path& root, int owner, int sequence)
		{
			const auto name = std::to_string(owner) + "-" + std::to_string(sequence);
			const auto path = root / std::to_string(owner) / name;
			Sample* sample = nullptr;
			{
				std::lock_guard<std::mutex> guard(lock);
				sample = &expected.emplace(name, Sample{owner, Clock::now()}).first->second;
			}
			std::ofstream file(path, std::ios::binary);
			// The callback can arrive before open returns. Only the writer touches opened.
			sample->opened = Clock::now();
			if (!file) throw std::runtime_error("cannot create test file");
		}

		bool Wait()
		{
			std::unique_lock<std::mutex> guard(lock);
			return ready.wait_for(guard, std::chrono::seconds(2), [&] { return latency.size() == expected.size(); });
		}

		bool Report(const char* label)
		{
			std::sort(latency.begin(), latency.end());
			std::printf("%s received=%zu/%zu misrouted=%d duplicate=%d", label, latency.size(), expected.size(), misrouted, duplicate);
			if (!latency.empty())
			{
				auto percentile = [&](size_t p) { return latency[(latency.size() * p + 99) / 100 - 1]; };
				std::printf(" p50_us=%.1f p95_us=%.1f max_us=%.1f", percentile(50), percentile(95), latency.back());
			}
			std::puts("");
			return latency.size() == expected.size() && !misrouted && !duplicate;
		}
	};

	// Keep the first 12 creates comparable with the original single test.
	// Repeat with a restarted service, continuous batches and an idle writer.
	// Print the raw observations only after stopping the watcher.
	bool MeasureSingle(const char* phase, int trial, int batches, int size, bool paced = false)
	{
		const auto root = fs::current_path() / ("watch-single-" + std::to_string(GetCurrentProcessId()));
		if (!fs::create_directory(root)) return false;
		Probe probe;
		auto* service = CFileSystemWatcherService::GetInstance();
		bool ok = true;
		Clock::time_point begin, registered;
		try
		{
			fs::create_directory(root / "0");
			begin = Clock::now();
			auto watcher = service->GetDirWatcher("0");
			if (!watcher || !watcher->add_directory((root / "0").string()))
				throw std::runtime_error("cannot register single watcher");
			watcher->AddEventCallback([&](const Event& ev) { probe.Receive(0, ev); });
			registered = Clock::now();
			for (int i = 0; i < batches && ok; ++i)
			{
				if (paced) std::this_thread::sleep_for(std::chrono::milliseconds(4));
				for (int j = 0; j < size; ++j)
					probe.Create(root, 0, i * size + j);
				ok = probe.Wait();
			}
		}
		catch (const std::exception& e)
		{
			std::fprintf(stderr, "%s failed: %s\n", phase, e.what());
			ok = false;
		}
		service->Clear();
		fs::remove_all(root);
		if (!ok || probe.misrouted || probe.duplicate || probe.latency.size() != size_t(size * batches))
		{
			probe.Report(phase);
			return false;
		}
		auto us = [](Clock::duration d) { return std::chrono::duration<double, std::micro>(d).count(); };
		for (int i = 0; i < size * batches; ++i)
		{
			const auto& s = probe.expected.at("0-" + std::to_string(i));
			std::printf("%s,%d,%d,%d,%.3f,%.3f,%.3f\n", phase, trial, i / size, i % size,
				us(registered - begin), us(s.opened - s.start), us(s.arrived - s.start));
		}
		return true;
	}

	bool BenchmarkSingle()
	{
		std::puts("phase,trial,batch,index,register_us,open_us,callback_us");
		if (!MeasureSingle("first", 0, 1, 12)) return false;
		for (int i = 0; i < 8; ++i)
			if (!MeasureSingle("restart", i, 1, 12)) return false;
		return MeasureSingle("burst", 0, 16, 32) && MeasureSingle("paced", 0, 16, 1, true);
	}

	// Keep a non-ASCII subdirectory and a supplementary Unicode character
	// in the notification. Names in one native buffer are counted, not terminated.
	bool CheckNativeNames()
	{
		const auto root = fs::current_path() / ("watch-names-" + std::to_string(GetCurrentProcessId()));
		if (!fs::create_directory(root)) return false;
		const auto child = root / L"\u5b50\u76ee\u5f55";
		fs::create_directory(child);
		std::vector<fs::path> expected;
		for (int i = 0; i < 64; ++i)
			expected.push_back(child / (L"\u4e16\u754c-\U0001f30d-" + std::to_wstring(i) + L".txt"));
		std::vector<std::wstring> observed;
		std::mutex mutex;
		std::condition_variable ready;
		auto* service = CFileSystemWatcherService::GetInstance();
		auto watcher = service->GetDirWatcher("names");
		bool ok = watcher && watcher->add_directory(root.string());
		if (ok)
		{
			watcher->AddEventCallback([&](const Event& event) {
				if (event.type != Event::added) return;
				std::lock_guard<std::mutex> guard(mutex);
				observed.push_back(event.path.native());
				ready.notify_one();
			});
			for (const auto& path : expected)
				if (!std::ofstream(path, std::ios::binary)) ok = false;
			std::unique_lock<std::mutex> guard(mutex);
			ok = ok && ready.wait_for(guard, std::chrono::seconds(2), [&] { return observed.size() >= expected.size(); });
		}
		watcher.reset();
		service->Clear();
		fs::remove_all(root);
		ok = ok && observed.size() == expected.size();
		for (size_t i = 0; ok && i < expected.size(); ++i)
			ok = observed[i] == expected[i].native();
		std::printf("native_names received=%zu/%zu names_and_order=%d\n", observed.size(), expected.size(), ok);
		return ok;
	}

	// Keep a callback in flight while its name is deleted and registered
	// again. The old queue must not call into the replacement subscription.
	bool ReplaceDuringCallback()
	{
		const auto root = fs::current_path() / ("watch-replace-" + std::to_string(GetCurrentProcessId()));
		if (!fs::create_directory(root)) return false;
		auto* service = CFileSystemWatcherService::GetInstance();
		std::mutex lock;
		std::condition_variable ready;
		bool entered = false, released = false, timedOut = false;
		int obsolete = 0, fresh = 0, stale = 0;
		auto first = service->GetDirWatcher("replace");
		first->AddEventCallback([&](const Event& event) {
			if (event.type != Event::added) return;
			std::unique_lock<std::mutex> guard(lock);
			++obsolete;
			entered = true;
			ready.notify_all();
			if (!ready.wait_for(guard, std::chrono::seconds(2), [&] { return released; }))
				timedOut = true;
		});
		bool ok = first->add_directory(root.string());
		first.reset();
		std::ofstream(root / "before").close();
		{
			std::unique_lock<std::mutex> guard(lock);
			ok = ok && ready.wait_for(guard, std::chrono::seconds(2), [&] { return entered; });
		}
		std::ofstream(root / "queued").close();
		service->DeleteDirWatcher("replace");
		auto next = service->GetDirWatcher("replace");
		next->AddEventCallback([&](const Event& event) {
			if (event.type != Event::added) return;
			std::lock_guard<std::mutex> guard(lock);
			if (event.path.filename().string() == "after") ++fresh;
			else ++stale;
			ready.notify_all();
		});
		ok = ok && next->add_directory(root.string());
		next.reset();
		std::ofstream(root / "after").close();
		{
			std::unique_lock<std::mutex> guard(lock);
			released = true;
			ready.notify_all();
			ok = ok && ready.wait_for(guard, std::chrono::seconds(2), [&] { return fresh > 0; });
		}
		service->Clear();
		fs::remove_all(root);
		std::printf("replace_during_callback old=%d new=%d stale=%d timeout=%d\n", obsolete, fresh, stale, timedOut);
		return ok && !timedOut && obsolete == 1 && fresh == 1 && stale == 0;
	}

	// A queued main-thread notification must survive a mode change. Removing
	// the watcher inside that callback must also cancel the rest of its batch.
	bool UnsubscribeOnMain()
	{
		const auto root = fs::current_path() / ("watch-main-" + std::to_string(GetCurrentProcessId()));
		if (!fs::create_directory(root)) return false;
		auto* service = CFileSystemWatcherService::GetInstance();
		auto old = service->GetDirWatcher("main");
		old->SetDispatchInMainThread(true);
		int delivered = 0;
		const auto mainThread = std::this_thread::get_id();
		bool rightThread = true;
		old->AddEventCallback([&](const Event&) {
			rightThread = std::this_thread::get_id() == mainThread;
			++delivered;
			service->DeleteDirWatcher("main");
		});
		bool ok = old->add_directory(root.string());
		std::ofstream(root / "first").close();
		std::ofstream(root / "second").close();
		const auto deadline = Clock::now() + std::chrono::seconds(2);
		while (!old->HasPendingEvents() && Clock::now() < deadline)
			std::this_thread::sleep_for(std::chrono::milliseconds(1));
		ok = ok && old->HasPendingEvents();
		old->SetDispatchInMainThread(false);
		service->DispatchEvents();
		ok = ok && service->GetDirWatcher("main") != old && !old->add_directory(root.string());
		old.reset();
		service->Clear();
		fs::remove_all(root);
		std::printf("unsubscribe_on_main delivered=%d right_thread=%d\n", delivered, rightThread);
		return ok && delivered == 1 && rightThread;
	}

	// A late watcher pass can consume only the contiguous prefix of watcher messages.
	bool CheckWatcherQueue()
	{
		using namespace NPL;
		CNPLMessageQueue queue(3);
		NPLMessage_ptr out;
		auto push = [&](NPLMessageType type, const char* name) {
			NPLMessage_ptr msg(new NPLMessage());
			msg->m_type = type;
			msg->m_filename = name;
			return queue.try_push(msg);
		};
		if (queue.try_pop_file_watcher(out)) return false;
		for (auto barrier : { MSG_TYPE_FILE_ACTIVATION, MSG_TYPE_TICK, MSG_TYPE_RESET })
		{
			if (push(barrier, "") != CNPLMessageQueue::BufferFirst ||
				push(MSG_TYPE_FILE_WATCHER, "first") != CNPLMessageQueue::BufferNormal ||
				push(MSG_TYPE_FILE_WATCHER, "second") != CNPLMessageQueue::BufferFull ||
				push(MSG_TYPE_FILE_WATCHER, "overflow") != CNPLMessageQueue::BufferOverFlow)
				return false;
			if (queue.try_pop_file_watcher(out) || !queue.try_pop(out) || !out || out->m_type != barrier)
				return false;
			for (const char* name : { "first", "second" })
				if (!queue.try_pop_file_watcher(out) || !out || out->m_type != MSG_TYPE_FILE_WATCHER || out->m_filename != name)
					return false;
			if (!queue.empty() || queue.try_pop_file_watcher(out)) return false;
		}
		NPLMessage_ptr nullHead;
		queue.try_push(nullHead);
		push(MSG_TYPE_FILE_WATCHER, "last");
		return !queue.try_pop_file_watcher(out) && queue.try_pop(out) && !out &&
			queue.try_pop_file_watcher(out) && out && out->m_filename == "last" && queue.empty();
	}

	bool Run(const char* label, int count, int firstActive, bool recycle)
	{
		const auto root = fs::current_path() / ("watch-" + std::to_string(GetCurrentProcessId()) + "-" + label);
		if (!fs::create_directory(root)) return false;
		Probe probe;
		auto* service = CFileSystemWatcherService::GetInstance();
		bool ok = false;
		try
		{
			auto add = [&](int index) {
				const auto name = std::to_string(index);
				const auto directory = root / name;
				fs::create_directory(directory);
				auto watcher = service->GetDirWatcher(name);
				if (!watcher || service->GetDirWatcher(name) != watcher || !watcher->add_directory(directory.string()))
					throw std::runtime_error("cannot register watcher");
				watcher->AddEventCallback([&, index](const Event& event) { probe.Receive(index, event); });
			};
			for (int i = 0; i < count; ++i) add(i);

			// The first registered watcher can stay idle for the whole test.
			// Vary the order in which the remaining directories receive bursts.
			for (int round = 0; round < 12; ++round)
				for (int i = firstActive; i < count; ++i)
					probe.Create(root, (round % 2) ? firstActive + count - 1 - i : i, round);
			ok = probe.Wait();
			if (ok && recycle)
			{
				const auto start = Clock::now();
				service->DeleteDirWatcher("0");
				service->DeleteDirWatcher("1");
				const auto elapsed = std::chrono::duration<double, std::milli>(Clock::now() - start);
				std::printf("delete_idle_and_active_ms=%.2f\n", elapsed.count());
				add(1);
				probe.Create(root, 1, 12);
				probe.Create(root, 2, 12);
				ok = probe.Wait();
			}
		}
		catch (const std::exception& e)
		{
			std::fprintf(stderr, "%s failed: %s\n", label, e.what());
			ok = false;
		}
		service->Stop();
		const bool stopped = !service->IsStarted() && !service->Start() && !service->GetDirWatcher("blocked");
		service->Clear();
		fs::remove_all(root);
		return probe.Report(label) && stopped && ok;
	}
}

int main(int argc, char** argv)
{
	ParaEngine::CParaEngineAppBase application;
	if (argc == 2 && std::strcmp(argv[1], "--bench-single") == 0)
		return BenchmarkSingle() ? 0 : 1;
	bool passed = Run("single", 1, 0, false);
	passed &= Run("interleaved", 8, 0, false);
	passed &= Run("idle_first", 9, 1, false);
	passed &= Run("recreate", 3, 1, true);
	passed &= Run("restart", 1, 0, false);
	passed &= ReplaceDuringCallback();
	passed &= UnsubscribeOnMain();
	passed &= CheckNativeNames();
	const bool queueOk = CheckWatcherQueue();
	std::printf("watcher_queue fifo_and_barriers=%d\n", queueOk);
	passed &= queueOk;
	return passed ? 0 : 1;
}
