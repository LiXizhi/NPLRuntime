#pragma once

#include "BlockEngine/BlockReadWriteLock.h"
#include "IO/DeviceWorkBudget.h"

namespace ParaEngine
{
class CParaFile;
namespace DownloadFileWork
{
	// Only CAISimulator's outer frame guard can be lent to a file operation.
	// Never drop a caller's recursive write, an inner read, or another thread's lock.
	using Guard = Scoped_WriteLock<BlockReadWriteLock>;
	struct Frame;
	inline Frame*& Current()
	{
		static thread_local Frame* frame = nullptr;
		return frame;
	}

	struct Frame
	{
		explicit Frame(Guard& guard) : guard(guard), previous(Current()) { Current() = this; }
		~Frame() { Current() = previous; }
		Frame(const Frame&) = delete;
		Frame& operator=(const Frame&) = delete;

		Guard& guard;
		Frame* previous;
		bool download = false;
		const CParaFile* fileTarget = nullptr;
		unsigned calls = 0, yields = 0;
		DeviceWork::Time fileUs = 0, unlockedUs = 0, relockUs = 0;
	};

	// A nested non-download message must not inherit the outer permission.
	class Message
	{
	public:
		explicit Message(bool download) : frame(Current()), previous(frame && frame->download)
		{
			if (frame) frame->download = download;
		}
		~Message() { if (frame) frame->download = previous; }
		Message(const Message&) = delete;
		Message& operator=(const Message&) = delete;
	private:
		Frame* frame;
		bool previous;
	};

	// OpenAssetFile may run manifest hooks or enter other engine code. Only
	// its final disk read or stream open on this specific ParaIO object can yield.
	class OpenTarget
	{
	public:
		explicit OpenTarget(const CParaFile* file) : frame(Current()), previous(frame ? frame->fileTarget : nullptr)
		{
			if (frame) frame->fileTarget = frame->download ? file : nullptr;
		}
		~OpenTarget() { if (frame) frame->fileTarget = previous; }
		OpenTarget(const OpenTarget&) = delete;
		OpenTarget& operator=(const OpenTarget&) = delete;
		static bool Matches(const CParaFile* file)
		{
			auto* current = Current();
			return current && current->download && file && current->fileTarget == file;
		}
	private:
		Frame* frame;
		const CParaFile* previous;
	};

	inline bool Enabled()
	{
#if defined(_WIN32) && !defined(NPLRUNTIME_SERVER)
		static const bool enabled = [] {
			const char* value = std::getenv("PE_DOWNLOAD_IO_UNLOCK");
			return !value || value[0] != '0';
		}();
		return enabled;
#else
		return false;
#endif
	}

	// Scope only a native disk operation. No NPL, manifest lookup, callback,
	// world access or device work between unlock and the matching lock.
	class DiskCall
	{
	public:
		explicit DiskCall(bool disk = true)
		{
			auto* current = Current();
			if (!disk || !current || !current->download || !current->guard.locked() ||
				!current->guard.mutex().CanYieldFrameWrite())
				return;
			frame = current;
			yielded = Enabled();
			if (yielded) frame->guard.unlock();
			if (DeviceWork::TraceEnabled()) start = DeviceWork::NowUs();
		}
		~DiskCall()
		{
			if (!frame) return;
			const auto end = start ? DeviceWork::NowUs() : 0;
			if (yielded) frame->guard.lock();
			if (!start) return;
			++frame->calls;
			frame->fileUs += end - start;
			if (yielded)
			{
				++frame->yields;
				frame->unlockedUs += end - start;
				frame->relockUs += DeviceWork::NowUs() - end;
			}
		}
		DiskCall(const DiskCall&) = delete;
		DiskCall& operator=(const DiskCall&) = delete;
	private:
		Frame* frame = nullptr;
		bool yielded = false;
		DeviceWork::Time start = 0;
	};
}
}
