#pragma once
#include "BlockEngine/AsyncWorldSave.h"

#ifdef PE_HAS_ASYNC_WORLD_SAVE
#include <memory>
namespace ParaEngine
{
	struct RegionXmlRules;
	namespace AsyncWorldBackup
	{
		// Encode the single "data" member used by public compressed XML.
		bool EncodeXml(const std::string& xml, std::string& encoded);
		// Use the same PKG v2 layout as ParaAsset.GeneratePkgFile.
		bool EncodePrivateXml(const std::string& xml, std::string& encoded);

		// The caller owns the world save lock through publication or cancellation.
		bool Start(const std::string& folder, const std::string& worldName, const std::string& filename, bool isPrivate);
		bool StartChecked(const std::string& folder, const std::string& worldName, const std::string& filename,
			bool isPrivate, std::shared_ptr<const RegionXmlRules> rules);
		int Poll(); // -1 failed/inactive, 0..99 preparing, 100 verified and published
		void Release();
	}
}
#endif
