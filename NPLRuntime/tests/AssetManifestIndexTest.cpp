#include "ParaEngine.h"
#include "Core/ParaEngineAppBase.h"
#include "IO/AssetManifest.h"
#include <cstdio>
#include <string>

int main()
{
	ParaEngine::CParaEngineAppBase application;
	ParaEngine::CAssetManifest manifest;
	const char* name = "manifest_test/models/cube.x";
	manifest.AddEntry("Manifest_Test\\Models\\Cube.X.P,abc,32");
	auto* entry = manifest.GetFile(name, false);
	if (!entry || entry->m_bIsZipFile || entry->m_nFileSize != 32 ||
		!manifest.DoesFileExist(std::string("MANIFEST_TEST\\MODELS")) ||
		manifest.DoesFileExist("manifest_test/missing.x"))
	{
		std::fprintf(stderr, "Manifest path normalization or parent lookup failed\n");
		return 1;
	}

	for (int i = 0; i < 512; ++i)
	{
		std::string line = "manifest_test/models/item" + std::to_string(i) + ".x,abc,32";
		manifest.AddEntry(line.c_str());
	}
	if (manifest.GetFile(name, false) != entry)
	{
		std::fprintf(stderr, "Existing entry changed during index growth\n");
		return 1;
	}

	manifest.AddEntry("MANIFEST_TEST/MODELS/CUBE.X.Z,def,64");
	entry = manifest.GetFile(name, false);
	if (!entry || !entry->m_bIsZipFile || entry->m_nFileSize != 64)
	{
		std::fprintf(stderr, "Duplicate normalized path did not replace the entry\n");
		return 1;
	}
	manifest.EnableManifest(false);
	if (manifest.DoesFileExist(name) || manifest.GetFile(name, false))
		return 1;
	manifest.EnableManifest();
	if (manifest.GetFile(name, false) != entry)
		return 1;
	manifest.CleanUp();
	if (manifest.DoesFileExist(name) || manifest.DoesFileExist("manifest_test/models"))
		return 1;
	return 0;
}
