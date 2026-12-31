#include "ParaEngine.h"
#include "Core/ParaEngineAppBase.h"
#include "Core/ContentLoaderTexture.h"
#include "IO/AssetManifest.h"
#include <cstdio>
#include <string>

static int TestPendingTextureLifetime()
{
	auto& manifest = ParaEngine::CAssetManifest::GetSingleton();
	const char* name = "manifest_test/models/tile.png";
	manifest.AddEntry("Manifest_Test\\Models\\Tile.PNG.P,abc,32");
	auto* original = manifest.GetFile(name, false);
	if (!original)
	{
		std::fprintf(stderr, "Missing original texture entry\n");
		return 1;
	}
	// Force the pending path regardless of any files in the local cache.
	original->SetStatus(ParaEngine::AssetFileEntry::AssetFileStatus_Downloading);
	auto previous = original->weak_from_this();
	ParaEngine::ref_ptr<ParaEngine::TextureEntity> texture(new ParaEngine::TextureEntity());
	{
		ParaEngine::CTextureLoader loader(texture, name);
		if (loader.Load() != E_PENDING || loader.m_pAssetFileEntry.get() != original)
		{
			std::fprintf(stderr, "Pending texture did not retain its manifest entry\n");
			return 1;
		}

		manifest.AddEntry("MANIFEST_TEST/MODELS/TILE.PNG.Z,def,64");
		auto* replacement = manifest.GetFile(name, false);
		if (previous.expired() || !replacement || replacement == original ||
			!replacement->m_bIsZipFile || replacement->m_nFileSize != 64 ||
			loader.m_pAssetFileEntry->m_nFileSize != 32 || loader.m_pAssetFileEntry->m_bIsZipFile)
		{
			std::fprintf(stderr, "Manifest replacement changed a pending texture revision\n");
			return 1;
		}
		auto current = replacement->weak_from_this();
		manifest.CleanUp();
		if (!current.expired() || previous.expired())
		{
			std::fprintf(stderr, "Manifest cleanup must release only the unreferenced revision\n");
			return 1;
		}
	}
	if (!previous.expired())
	{
		std::fprintf(stderr, "Original manifest entry outlived the texture loader\n");
		return 1;
	}
	return 0;
}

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
	return TestPendingTextureLifetime();
}
