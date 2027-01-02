#pragma once
#include <memory>
#include "IO/WorldSaveTransaction.h"

#if defined(PE_HAS_WORLD_SAVE_TRANSACTION) && !defined(NPLRUNTIME_SERVER)
#define PE_HAS_ASYNC_WORLD_SAVE 1

namespace ParaEngine
{
	class CBlockWorld;
	struct RegionXmlRules;
	namespace AsyncWorldSave
	{
		// All calls belong to the world thread. Only detached snapshot bytes
		// are handed to the worker. Arm just before the synchronous save.
		bool Start(CBlockWorld* world);
		// Poll advances a bounded slice of main-thread serialization before
		// the worker takes over. Call it once per frame until ready.
		int Poll(); // -1 failed/inactive, 0..99 preparing, 100 ready
		bool IsCapturing();
		// The NPL binding arms before any object traversal. Older scripts
		// have no explicit snapshot calls, so retain this initial baseline.
		bool Arm(CBlockWorld* world, bool beforeNpl = false);
		void Release();

		// Serial work under the existing world journal. All arguments are
		// detached from the world before any worker can observe them.
		bool PrepareUndo();
		// Bracket NPL serialization. Pin the dirty set at the first call
		// and validate it on the second. -2 requires a fresh transaction.
		int SnapshotRegions(bool finish);
		// -2 edited, -1 failed, 0 resume the owner slice, 1 ready for Publish,
		// 2 collect PollWork before resuming. Never run while paused.
		int StepRegions();
		int QueueText(const std::string& filename, const std::string& bytes, bool compress);
		int QueuePrivateXml(const std::string& filename, const std::string& bytes);
		// Attach only to the last complete, public region XML. Query its
		// eight-byte signature after sealing and before releasing the save.
		bool QueueRegionCache(const std::string& xml, const std::string& data, const std::string& prefix);
		std::string RegionCacheSignature(const std::string& xml);
		// 1 accepted, 0 outside the async save, -1 rejected. Supply nonempty
		// parts in order, marking the last one before queuing another file.
		std::string EscapeXmlPart(const std::string& text, bool attribute);
		int BeginParts(const std::string& filename, bool compress, bool privateXml);
		bool AppendPart(const std::string& bytes, bool last);
		bool Publish(bool full);
		bool PublishChecked(bool full, std::shared_ptr<const RegionXmlRules> rules);
		double PublishedSize();
		bool Seal();

		// Counts for native diagnostics, valid until Release.
		int PreparedCount();
		int ConsumedCount();
	}
}
#endif
