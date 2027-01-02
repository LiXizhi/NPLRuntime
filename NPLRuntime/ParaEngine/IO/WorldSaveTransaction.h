#pragma once
#include <functional>
#include <string>

#if defined(_WIN32) || (defined(__linux__) && !defined(__ANDROID__) && !defined(__EMSCRIPTEN__)) || defined(__APPLE__)
#define PE_HAS_WORLD_SAVE_TRANSACTION 1
#endif

namespace ParaEngine
{
	// A journal has one writer at a time. Keep its OS lock throughout
	// preparation, worker handoff, publication and recovery.
	class WorldSaveTransaction
	{
	public:
		static bool Recover(const std::string& worldDir);
		static bool Begin(const std::string& worldDir);
		// Reserve the directory before dispatching lock acquisition, recovery
		// and journal creation. Only PollBegin on the owner can accept it.
		static bool StartBegin(const std::string& worldDir);
		// 0 pending, 1 ready with the lock held, -1 failed (no Finish needed).
		static int PollBegin(bool wait);
		// Optional, one-shot revision text from the recovered journal's world.
		// Empty means use the ordinary reader. Never use this for commit.
		static std::string TakeOpenedRevision(const std::string& worldDir);
		static bool Finish(bool commit);
		static bool Active();
		// A reservation spans opening, handoffs and final collection, including
		// journals held on other NPL states in this process.
		static bool HasReservations();
		static bool IsReserved(const std::string& worldDir);
		static bool Owns(const std::string& worldDir);
		static void OnRollback(std::function<void()> action);
		static bool Protect(const std::string& filename);

		// While paused or handed off, reject writes under this world on
		// the calling thread. Unrelated file operations remain available.
		static bool Pause(bool paused);
		// Optional seal completion runs on the worker under the world lock,
		// after the transaction outcome is final. It cannot change that outcome.
		static bool StartWork(std::function<bool()> action, bool seal, std::function<void(bool)> afterSeal = {});
		// Can also be started after failed work. The worker replays the
		// journal. PollWork runs memory callbacks on the original thread.
		static bool StartRollback();
		static bool WorkPending();
		// 0 pending, 1 success, -1 failure. Poll on the original thread.
		// Failed writes still require StartRollback() or Finish(false).
		// PollWork(false) also returns 0 between batches of rollback
		// callbacks. The lock stays held until the last callback runs.
		// PollWork(true) finishes all remaining callbacks before returning.
		// A failed rollback leaves its journal for the next recovery.
		static int PollWork(bool wait);
	};
}
