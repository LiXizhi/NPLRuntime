#include "ParaEngine.h"
#include "Core/ParaEngineAppBase.h"
#include "IO/FileManager.h"
#include "IO/ZipArchive.h"
#include "IO/ZipWriter.h"
#include <boost/filesystem.hpp>
#include <cstdio>

using namespace ParaEngine;

static void AddEntry(CZipWriter& zip, const char* name, char value)
{
	zip.ZipAdd(name, new CParaFile(&value, 1, true));
}

static bool Reads(CFileManager& files, const char* path, char expected)
{
	FileHandle handle;
	if (!files.OpenFile(path, handle))
		return false;
	char byte = 0;
	DWORD size = 0;
	const bool read = files.ReadFile(handle, &byte, 1, &size, nullptr);
	files.CloseFile(handle);
	return read && size == 1 && byte == expected;
}

int main()
{
	CParaEngineAppBase application;
	const std::string prefix = boost::filesystem::unique_path("archive_lookup_%%%%-%%%%").string();
	const std::string firstName = prefix + "_first.zip";
	const std::string secondName = prefix + "_second.zip";
	{
		CZipWriter zip;
		zip.InitNewZip(firstName.c_str());
		AddEntry(zip, "Models/Body.png", 'a');
		// Distinct strings with the same 32-bit folded FNV-1a hash.
		AddEntry(zip, "m/19g9pl3ha.png", 'x');
		AddEntry(zip, "m/jw92n0n5c.png", 'y');
	}
	{
		CZipWriter zip;
		zip.InitNewZip(secondName.c_str());
		AddEntry(zip, "Models/Body.png", 'b');
		AddEntry(zip, "Models/Head.png", 'h');
	}

	bool ok = false;
	{
		CFileManager files;
		ok = files.OpenArchive(firstName) && files.OpenArchive(secondName)
			&& Reads(files, "MODELS\\Body.PNG", 'a') && Reads(files, "models/HEAD.png", 'h')
			&& Reads(files, "M/19G9PL3HA.PNG", 'x') && Reads(files, "M/JW92N0N5C.PNG", 'y')
			&& !files.DoesFileExist("models/absent.png");
		files.CloseArchive(firstName);
		ok = ok && Reads(files, "models/body.png", 'b');
		auto* second = static_cast<CZipArchive*>(files.GetArchive(secondName));
		if (second)
		{
			second->SetRootDirectory("Mount/");
			second->AddAlias("alias/head.png", "models/head.png");
			ok = ok && Reads(files, "MOUNT/models/head.png", 'h')
				&& Reads(files, "mount/Alias/HEAD.PNG", 'h')
				&& !files.DoesFileExist("other/models/head.png");
		}
		else
			ok = false;
	}
	{
		CZipArchive sensitive(false);
		ok = ok && sensitive.Open(secondName, 0)
			&& sensitive.DoesFileExist("Models/Head.png")
			&& !sensitive.DoesFileExist("models/head.png");
	}
	std::remove(firstName.c_str());
	std::remove(secondName.c_str());
	if (!ok)
		std::fprintf(stderr, "Archive lookup returned unexpected data or mount precedence\n");
	return ok ? 0 : 1;
}
