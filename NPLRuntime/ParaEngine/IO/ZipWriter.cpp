//-----------------------------------------------------------------------------
// Class: ZipWriter
// Authors:	Li,Xizhi
// Emails:	LiXizhi@yeah.net
// Date:	2006.1.10
// Revised: 2016.4.24 removed dependency on ziplib
// Notes: 
//-----------------------------------------------------------------------------
#include "ParaEngine.h"
#ifdef _WIN32
#include "WindowsLongPath.h"
#endif
#include "ZipWriter.h"
#include "MemReadFile.h"
#include "FileUtils.h"
#include "ZipArchive.h"
#include "NPLCodec.h"
#include "util/StringHelper.h"
#include <boost/filesystem.hpp>
#include "zlib.h"
#include "AsyncWorldBackup.h"
#ifdef PE_HAS_ASYNC_WORLD_SAVE
#include "BlockEngine/BlockRegion.h"
#include "WorldFileList.h"
#include "util/ParaTime.h"
#include <atomic>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <thread>
#endif


using namespace ParaEngine;

namespace ParaEngine
{
	void dosdatetime2filetime(WORD dosdate, WORD dostime, time_t* ft)
	{
		tm st = {};
		st.tm_isdst = -1;
		st.tm_year = (WORD)((dosdate >> 9) + 1980 - 1900);
		st.tm_mon = (WORD)(((dosdate >> 5) & 0xf) - 1);
		st.tm_mday = (WORD)(dosdate & 0x1f);
		st.tm_hour = (WORD)(dostime >> 11);
		st.tm_min = (WORD)((dostime >> 5) & 0x3f);
		st.tm_sec = (WORD)((dostime & 0x1f) * 2);
		*ft = mktime(&st);
	}

#ifdef WIN32
	void standardtime2osfiletime(time_t t, LPFILETIME pft)
	{
		// This function comes from MSDN:
		// https://msdn.microsoft.com/zh-tw/library/windows/desktop/ms724228(v=vs.85).aspx
		// Note that LONGLONG is a 64-bit value
		LONGLONG ll;

		ll = Int32x32To64(t, 10000000) + 116444736000000000;
		pft->dwLowDateTime = (DWORD)ll;
		pft->dwHighDateTime = ll >> 32;
	}
#else
	void standardtime2osfiletime(time_t source_t, time_t* target_t)
	{
		if (target_t)
			*target_t = source_t;
	}
#endif

	void filetime2dosdatetime(const time_t& ft, WORD* dosdate, WORD* dostime)
	{
		// struct tm *st = gmtime(&ft); // convert to UTC time
#if defined(PE_HAS_ASYNC_WORLD_SAVE) && !defined(_WIN32)
		struct tm storage;
		struct tm* st = localtime_r(&ft, &storage);
#else
		struct tm* st = localtime(&ft);
#endif
		if (!st) return;

		*dosdate = (uint16_t)(((st->tm_year + 1900 - 1980) & 0x7f) << 9);
		*dosdate |= (uint16_t)(((st->tm_mon + 1) & 0xf) << 5);
		*dosdate |= (uint16_t)((st->tm_mday & 0x1f));
		*dostime = (uint16_t)((st->tm_hour & 0x1f) << 11);
		*dostime |= (uint16_t)((st->tm_min & 0x3f) << 5);
		*dostime |= (uint16_t)((st->tm_sec / 2) & 0x1f);
	}

	void GetFileTime(const std::string& filename, WORD* dosdate, WORD* dostime)
	{
		using namespace boost::filesystem;
		try
		{
#if defined(WIN32) && defined(DEFAULT_FILE_ENCODING)
			const WCHAR* pWide = StringHelper::MultiByteToWideChar(filename.c_str(), DEFAULT_FILE_ENCODING);
			boost::filesystem::path filePath(WindowsLongPath(pWide ? pWide : L""));
#else
			boost::filesystem::path filePath(filename);
#endif
			boost::system::error_code ec;
			if (!filePath.empty() && boost::filesystem::exists(filePath, ec) && !ec)
			{
				time_t lastWriteTime = boost::filesystem::last_write_time(filePath, ec);
				if (!ec && lastWriteTime != (time_t)(-1))
				{
					filetime2dosdatetime(lastWriteTime, dosdate, dostime);
				}
			}
		}
		catch (...)
		{
		}
	}

	static bool StoreUncompressed(const std::string& ext)
	{
		return ext == "pkg" || ext == "zip" || ext == "p3d" || ext == "ogg" || ext == "png" || ext == "jpg" || ext == "mp3";
	}

	/** a single file in zip archive to be written to disk */
	class ZipArchiveEntry : public CRefCounted
	{
	public:
		ZipArchiveEntry() : m_offsetOfCompressedData(0), m_offsetOfSerializedLocalFileHeader(0), m_pFile(nullptr)
		{
			memset(&m_localFileHeader, 0, sizeof(SZIPFileHeader));
			m_localFileHeader.Sig = ZIP_CONST_LOCALHEADERSIG;
			// set general bit flag to use utf8 filename
			m_localFileHeader.GeneralBitFlag = 0x800;
		}

		virtual ~ZipArchiveEntry()
		{
			if (m_pFile)
				delete m_pFile;
		}
	public:

		/**
		* @param destFilename: filename in zip file
		* @param filename: filename in system. if empty, it means destFilename is a directory.
		*/
		void Init(const char* destFilename, const char* filename = NULL)
		{
			m_destFilename = destFilename;
			if (filename) {
				m_filename = filename;
			}
			m_localFileHeader.FilenameLength = static_cast<uint16_t>(m_destFilename.length());
		}

		/**
		* @param destFilename: filename in zip file
		* @param pFile: file data reader.
		*/
		void Init(const char* destFilename, CParaFile* pFile)
		{
			m_destFilename = destFilename;
			m_localFileHeader.FilenameLength = static_cast<uint16_t>(m_destFilename.length());
			m_filename = m_destFilename;
			m_pFile = pFile;
		}

		void SerializeLocalFileHeader(CParaFile& file)
		{
			// save offset of stream here
			m_offsetOfSerializedLocalFileHeader = file.getPos();

			m_localFileHeader.DataDescriptor.CompressedSize = 0;
			m_localFileHeader.DataDescriptor.UncompressedSize = 0;
			m_localFileHeader.DataDescriptor.CRC32 = 0;

			// serialize header
			file.write(&m_localFileHeader, sizeof(SZIPFileHeader));
			file.WriteString(m_destFilename);

			m_offsetOfCompressedData = file.getPos();
			// serialize body of compressed file
			if (!IsDirectory())
			{
				std::string sExt = CParaFile::GetFileExtension(m_destFilename);
				int CompressionLevel = -1;
				if (StoreUncompressed(sExt))
				{
					// no compression
					if (m_pFile)
					{
						m_localFileHeader.CompressionMethod = 0; // 8 for zip, 0 for no compression.
						m_localFileHeader.DataDescriptor.UncompressedSize = m_pFile->getSize();
						m_localFileHeader.DataDescriptor.CompressedSize = m_pFile->getSize();

						m_localFileHeader.LastModFileDate = m_localFileHeader.LastModFileTime = 0;

						uint32_t crc = 0;
						m_localFileHeader.DataDescriptor.CRC32 = crc32(crc, (const Bytef*)m_pFile->getBuffer(), m_pFile->getSize());
						file.WriteString((const char*)m_pFile->getBuffer(), m_pFile->getSize());

						// actualize local file header
						auto currentPos = file.getPos();
						file.seek(m_offsetOfSerializedLocalFileHeader);
						file.write(&m_localFileHeader, sizeof(SZIPFileHeader));
						file.seek(currentPos);
					}
					else
					{
						CMemReadFile input(m_filename.c_str());
						if (input.isOpen())
						{
							m_localFileHeader.CompressionMethod = 0; // 8 for zip, 0 for no compression.
							m_localFileHeader.DataDescriptor.UncompressedSize = input.getSize();
							m_localFileHeader.DataDescriptor.CompressedSize = input.getSize();

							m_localFileHeader.LastModFileDate = m_localFileHeader.LastModFileTime = 0;

							uint32_t crc = 0;
							m_localFileHeader.DataDescriptor.CRC32 = crc32(crc, (const Bytef*)input.getBuffer(), input.getSize());
							file.WriteString((const char*)input.getBuffer(), input.getSize());

							// actualize local file header
							auto currentPos = file.getPos();
							file.seek(m_offsetOfSerializedLocalFileHeader);
							file.write(&m_localFileHeader, sizeof(SZIPFileHeader));
							file.seek(currentPos);
						}
						else
						{
							OUTPUT_LOG("warning: failed to add file: %s to zip archive\n", m_filename.c_str());
						}
					}
					return;
				}

				if (m_pFile)
				{
					{
						std::string output;
						output.reserve(m_pFile->getSize());
						if (CZipWriter::Compress(output, (const char*)m_pFile->getBuffer(), m_pFile->getSize()) == 1)
						{
							m_localFileHeader.CompressionMethod = 8; // 8 for zip, 0 for no compression.
							m_localFileHeader.DataDescriptor.UncompressedSize = m_pFile->getSize();
							m_localFileHeader.DataDescriptor.CompressedSize = output.size();

							m_localFileHeader.LastModFileDate = m_localFileHeader.LastModFileTime = 0;

							uint32_t crc = 0;
							m_localFileHeader.DataDescriptor.CRC32 = crc32(crc, (const Bytef*)m_pFile->getBuffer(), m_pFile->getSize());
							file.WriteString(output);

							// actualize local file header
							auto currentPos = file.getPos();
							file.seek(m_offsetOfSerializedLocalFileHeader);
							file.write(&m_localFileHeader, sizeof(SZIPFileHeader));
							file.seek(currentPos);
						}
					}
				}
				else
				{
					CMemReadFile input(m_filename.c_str());
					if (input.isOpen())
					{
						std::string output;
						output.reserve(input.getSize());
						if (CZipWriter::Compress(output, (const char*)input.getBuffer(), input.getSize()) == 1)
						{
							m_localFileHeader.CompressionMethod = 8; // 8 for zip, 0 for no compression.
							m_localFileHeader.DataDescriptor.UncompressedSize = input.getSize();
							m_localFileHeader.DataDescriptor.CompressedSize = output.size();

							GetFileTime(m_filename, &m_localFileHeader.LastModFileDate, &m_localFileHeader.LastModFileTime);

							uint32_t crc = 0;
							m_localFileHeader.DataDescriptor.CRC32 = crc32(crc, input.getBuffer(), input.getSize());
							file.WriteString(output);

							// actualize local file header
							auto currentPos = file.getPos();
							file.seek(m_offsetOfSerializedLocalFileHeader);
							file.write(&m_localFileHeader, sizeof(SZIPFileHeader));
							file.seek(currentPos);
						}
					}
					else
					{
						OUTPUT_LOG("warning: failed to add file: %s to zip archive\n", m_filename.c_str());
					}
				}
			}
		};
		ZIP_CentralDirectory CentralHeader() const
		{
			ZIP_CentralDirectory _centralDirectoryFileHeader;
			memset(&_centralDirectoryFileHeader, 0, sizeof(ZIP_CentralDirectory));
			_centralDirectoryFileHeader.Sig = ZIP_CONST_CENSIG;
			_centralDirectoryFileHeader.Flags = m_localFileHeader.GeneralBitFlag;
			_centralDirectoryFileHeader.LastModFileTime = m_localFileHeader.LastModFileTime;
			_centralDirectoryFileHeader.LastModFileDate = m_localFileHeader.LastModFileDate;
			_centralDirectoryFileHeader.FileCRC = m_localFileHeader.DataDescriptor.CRC32;
			_centralDirectoryFileHeader.CompressionMethod = m_localFileHeader.CompressionMethod;
			_centralDirectoryFileHeader.PackSize = m_localFileHeader.DataDescriptor.CompressedSize;
			_centralDirectoryFileHeader.UnPackSize = m_localFileHeader.DataDescriptor.UncompressedSize;
			_centralDirectoryFileHeader.NameSize = m_localFileHeader.FilenameLength;

			_centralDirectoryFileHeader.LocalHeaderOffset = static_cast<int32_t>(m_offsetOfSerializedLocalFileHeader);

			return _centralDirectoryFileHeader;
		}

		void SerializeCentralDirectoryFileHeader(CParaFile& file)
		{
			auto header = CentralHeader();
			file.write(&header, sizeof(header));
			file.WriteString(m_destFilename);
		};

		bool IsDirectory() { return m_filename.empty(); };
	public:
		SZIPFileHeader m_localFileHeader;
		size_t m_offsetOfCompressedData;
		size_t m_offsetOfSerializedLocalFileHeader;

		std::string m_destFilename;
		std::string m_filename;
		CParaFile* m_pFile;
	};
}

/////////////////////////////////////////////
///
/// CZipWriter
///
/////////////////////////////////////////////

/** compress without zip header*/
int CZipWriter::Compress(std::string& outstring, const char* src, int nSrcSize, int compressionlevel)
{
	/**@def CHUNK is simply the buffer size for feeding data to and pulling data from the zlib routines.
	Larger buffer sizes would be more efficient, especially for inflate(). If the memory is available,
	buffers sizes on the order of 128K or 256K bytes should be used. */
	static const int NPL_ZLIB_CHUNK = 32768;

	z_stream zs;
	memset(&zs, 0, sizeof(z_stream));

	if (deflateInit2(&zs, compressionlevel, Z_DEFLATED, -MAX_WBITS, 8, Z_DEFAULT_STRATEGY) != Z_OK)
	{
		OUTPUT_LOG("warning: NPLCodec::Compress deflateInit failed while compressing.\n");
		return -1;
	}

	zs.next_in = (Bytef*)src;
	// set the z_stream's input
	zs.avail_in = nSrcSize;

	int ret;
	char outbuffer[NPL_ZLIB_CHUNK];
	// retrieve the compressed bytes blockwise
	do {
		zs.next_out = reinterpret_cast<Bytef*>(outbuffer);
		zs.avail_out = sizeof(outbuffer);

		ret = deflate(&zs, Z_FINISH);

		if (outstring.size() < zs.total_out) {
			// append the block to the output string
			outstring.append(outbuffer,
				zs.total_out - outstring.size());
		}
	} while (ret == Z_OK);

	deflateEnd(&zs);

	if (ret != Z_STREAM_END) {
		OUTPUT_LOG("warning: NPLCodec::Compress failed an error occurred that was not EOF.\n");
		return -1;
	}
	return 1;
}


CZipWriter::CZipWriter()
{

}

ParaEngine::CZipWriter::~CZipWriter()
{
	close();
}

CZipWriter* CZipWriter::CreateZip(const char* fn, const char* password)
{
	CZipWriter* zipWriter = new CZipWriter();
	zipWriter->InitNewZip(fn, password);
	return zipWriter;
}

bool CZipWriter::IsValid()
{
	return true;
}

DWORD CZipWriter::close()
{
	if (m_filename.empty()) return 0;
	auto nCount = SaveAndClose();
	m_filename.clear(); // the destructor must not re-open and truncate a closed ZIP
	return nCount;
}

bool CZipWriter::CloseVerified()
{
	// SaveAndClose releases its deferred entries. Keep only the paired names,
	// not the entire uncompressed world. The current writer uses classic ZIP.
	try
	{
		const std::string archivePath = m_filename;
		std::vector<std::pair<std::string, std::string>> sources;
		bool supported = !m_entries.empty() && m_entries.size() < UINT16_MAX;
		for (const auto* entry : m_entries)
		{
			if (entry->m_pFile || entry->m_filename.empty() || entry->m_destFilename.size() >= UINT16_MAX ||
				!CFileUtils::FileExist(entry->m_filename.c_str()))
				supported = false;
			sources.emplace_back(entry->m_destFilename, entry->m_filename);
		}
		if (!supported)
		{
			removeAllEntries();
			m_filename.clear();
			return false;
		}
		if (close() != sources.size() || CFileUtils::GetFileSize(archivePath.c_str()) <= 0) return false;
		// Open independently: a mounted archive or a loose file with the same
		// name must never mask a missing or unreadable member.
		CZipArchive archive(false);
		if (!archive.Open(archivePath, 0) || archive.GetFileCount() != (int)sources.size()) return false;
		std::vector<unsigned char> bytes;
		unsigned char chunk[32768];
		for (const auto& item : sources)
		{
			FileHandle member;
			if (!archive.OpenFile(item.first.c_str(), member)) return false;
			const auto size = archive.GetFileSize(member);
			if (size > INT_MAX || CFileUtils::GetFileSize(item.second.c_str()) != (int)size) return false;
			bytes.resize(size);
			DWORD count = 0;
			if (size && (!archive.ReadFile(member, bytes.data(), size, &count, nullptr) || count != size)) return false;
			archive.CloseFile(member);
			auto source = CFileUtils::OpenFile(item.second.c_str(), DiskFileMode::Read);
			if (!source.IsValid()) return false;
			bool same = true;
			for (size_t pos = 0; pos < size; )
			{
				const int amount = (int)(std::min<size_t>)(sizeof(chunk), size - pos);
				if (CFileUtils::ReadBytes(source, chunk, amount) != amount ||
					memcmp(chunk, bytes.data() + pos, amount) != 0)
				{
					same = false;
					break;
				}
				pos += amount;
			}
			if (same && CFileUtils::ReadBytes(source, chunk, 1) != 0) same = false;
			if (!CFileUtils::CloseFile(source) || !same) return false;
		}
		return true;
	}
	catch (...)
	{
		removeAllEntries();
		m_filename.clear();
		return false;
	}
}

void ParaEngine::CZipWriter::InitNewZip(const char* filename, const char* password)
{
	m_filename = filename;
	m_password = password ? password : "";
}


DWORD CZipWriter::ZipAdd(const char* destFilename, CParaFile* pFile)
{
	auto* pEntry = new ZipArchiveEntry();
	pEntry->Init(destFilename, pFile);
	m_entries.push_back(pEntry);
	return 0;
}

DWORD CZipWriter::ZipAdd(const char* destFilename, const char* filename)
{
	auto* pEntry = new ZipArchiveEntry();
	pEntry->Init(destFilename, filename);
	m_entries.push_back(pEntry);
	return 0;
}

DWORD CZipWriter::ZipAddFolder(const char* destFilename)
{
	auto* pEntry = new ZipArchiveEntry();
	pEntry->Init(destFilename);
	m_entries.push_back(pEntry);
	return 0;
}

DWORD CZipWriter::AddDirectory(const char* dstzn, const char* filepattern, int nSubLevel)
{
	string sDestFolder = dstzn;
	if (sDestFolder.size() > 0)
	{
		char lastChar = sDestFolder[sDestFolder.size() - 1];
		if (lastChar != '\\' && lastChar != '/')
		{
			sDestFolder += "/";
		}
	}

	string rootpath = CParaFile::GetParentDirectoryFromPath(filepattern);

	//////////////////////////////////////////////////////////////////////////
	// add the dstzn folder itself
	if (ZipAddFolder((sDestFolder).c_str()) != ZIP_OK)
	{
		OUTPUT_LOG("warning: unable to add folder %s to zip. \n", (sDestFolder).c_str());
	}

	CSearchResult* result = CFileManager::GetInstance()->SearchFiles(rootpath, CParaFile::GetFileName(filepattern), "", nSubLevel, 10000000, 0);
	if (result != 0)
	{
		int nNum = result->GetNumOfResult();
		for (int i = 0; i < nNum; ++i)
		{
			auto itemData = result->GetItemData(i);
			const string& item = itemData->m_sFileName;

			if (!itemData->IsDirectory())
			{
				DWORD result = ZipAdd((sDestFolder + item).c_str(), (rootpath + item).c_str());

				if (result == ZIP_NOFILE)
				{
					// ZipAdd internally uses synchronous IO, however some database files may be opened with asynchronous flag,
					// please see CreateFile(..., FILE_FLAG_OVERLAPPED,...). In such situations, I will :
					// - copy the file using asynchronous IO to a temp location
					// - add zip from the temp location with synchronous IO
					// - delete the temp zip at the temp location. 
					string diskfile = (rootpath + item).c_str();
					string tempfile = diskfile + ".temp";

					if (CFileUtils::CopyFile(diskfile.c_str(), tempfile.c_str(), false))
					{
						result = ZipAdd((sDestFolder + item).c_str(), tempfile.c_str());
						if (!CFileUtils::DeleteFile(tempfile.c_str()))
						{
							OUTPUT_LOG("warning: unable to delete temp file %s during zipping \n", tempfile.c_str());
						}
					}
					else
					{
						OUTPUT_LOG("warning: unable to add file %s to zip. It may be used by another application.\n", diskfile.c_str());
					}
				}

				if (result != ZIP_OK)
				{
					OUTPUT_LOG("warning: unable to add file %s to zip. \n", (rootpath + item).c_str());
				}
			}
			else
			{
				if (!item.empty())
				{
					auto path = sDestFolder + item;
					if (item[item.size() - 1] != '/')
						path += "/";

					if (ZipAddFolder(path.c_str()) != ZIP_OK)
					{
						OUTPUT_LOG("warning: unable to add folder %s to zip. \n", path.c_str());
					}
				}
			}
		}
		SAFE_RELEASE(result);
	}
	return 0;
}

void ParaEngine::CZipWriter::removeAllEntries()
{
	for (ZipArchiveEntry* entry : m_entries) {
		SAFE_DELETE(entry);
	}
	m_entries.clear();
}

int ParaEngine::CZipWriter::SaveAndClose()
{
	CParaFile file;
	int nCount = 0;
	if (file.CreateNewFile(m_filename.c_str(), false))
	{
		auto startPosition = file.getPos();

		for (auto* entry : m_entries)
		{
			entry->SerializeLocalFileHeader(file);
			// The file bindings use signed offsets. Reject a failed write or
			// seek before a wrapped central directory can be emitted.
			const uint64_t end = static_cast<uint64_t>(entry->m_offsetOfCompressedData) +
				entry->m_localFileHeader.DataDescriptor.CompressedSize;
			if (end > INT_MAX || file.getPos() != end)
			{
				removeAllEntries();
				return 0;
			}
		}

		auto offsetOfStartOfCDFH = file.getPos() - startPosition;
		for (auto* entry : m_entries)
		{
			entry->SerializeCentralDirectoryFileHeader(file);
			if (file.getPos() > INT_MAX)
			{
				removeAllEntries();
				return 0;
			}
		}

		ZIP_EndOfCentralDirectoryBlock _endOfCentralDirectoryBlock;
		_endOfCentralDirectoryBlock.sig = ZIP_CONST_ENDSIG;
		_endOfCentralDirectoryBlock.thisDiskNumber = 0;
		_endOfCentralDirectoryBlock.startCentralDirDisk = 0;

		_endOfCentralDirectoryBlock.entriesForThisDisk = static_cast<uint16_t>(m_entries.size());
		_endOfCentralDirectoryBlock.entriesForWholeCentralDir = static_cast<uint16_t>(m_entries.size());

		_endOfCentralDirectoryBlock.centralDirSize = static_cast<uint32_t>(file.getPos() - offsetOfStartOfCDFH);
		_endOfCentralDirectoryBlock.offsetOfCentralDir = static_cast<uint32_t>(offsetOfStartOfCDFH);
		_endOfCentralDirectoryBlock.commentSize = 0;
		file.write(&_endOfCentralDirectoryBlock, sizeof(ZIP_EndOfCentralDirectoryBlock));

		if (file.CloseChecked())
			nCount = m_entries.size();
	}

	removeAllEntries();
	return nCount;
}

#ifdef PE_HAS_ASYNC_WORLD_SAVE
namespace ParaEngine
{
namespace AsyncWorldBackup
{
	namespace
	{
		namespace fs = std::filesystem;

		bool EndsWith(const std::string& name, const std::string& suffix)
		{
			return name.size() >= suffix.size() && name.compare(name.size() - suffix.size(), suffix.size(), suffix) == 0;
		}

		bool CodeBlockSource(const std::string& name)
		{
			constexpr char folder[] = ".codeblock/";
			constexpr auto n = sizeof(folder) - 1;
			return name.size() > n && name.compare(0, n, folder) == 0 && name[n] != '.' &&
				name.find('/', n) == name.npos && (EndsWith(name, ".lua") || EndsWith(name, ".npl") ||
					EndsWith(name, ".js") || EndsWith(name, ".py"));
		}

		fs::path DiskPath(const std::string& path)
		{
#if defined(_WIN32) && defined(DEFAULT_FILE_ENCODING)
			return fs::path(StringHelper::MultiByteToWideChar(path.c_str(), DEFAULT_FILE_ENCODING));
#else
			return fs::path(path);
#endif
		}

		// Keep each region together so only one XML and RAW need to be held
		// while checking the exact bytes that will go into the archive.
		enum class MemberKind { RegionXml, RegionRaw, RegionCache, Other };

		int RegionKey(const std::string& leaf, MemberKind& kind)
		{
			if (leaf.find('/') != leaf.npos) return -1;
			const bool raw = EndsWith(leaf, ".raw");
			const bool xml = EndsWith(leaf, ".region.xml");
			if (!raw && !xml && !EndsWith(leaf, ".region.imp")) return -1;
			size_t offset = 0;
			if (raw)
			{
				const auto split = leaf.rfind('_');
				if (split == leaf.npos || !split) return -1;
				const auto prefix = leaf.rfind('_', split - 1);
				if (prefix != leaf.npos) offset = prefix + 1;
			}
			unsigned x, z;
			if (std::sscanf(leaf.c_str() + offset, "%2u_%2u", &x, &z) != 2 || x >= 64 || z >= 64) return -1;
			const auto suffix = raw ? ".raw" : xml ? ".region.xml" : ".region.imp";
			if (leaf.substr(offset) != std::to_string(x) + "_" + std::to_string(z) + suffix) return -1;
			kind = raw ? MemberKind::RegionRaw : xml ? MemberKind::RegionXml : MemberKind::RegionCache;
			return static_cast<int>(x + z * 64);
		}

		struct BackupEntry : ZipArchiveEntry
		{
			MemberKind kind = MemberKind::Other;
			std::string published;
			DWORD publishedSize = 0;

			DWORD Size() const { return m_localFileHeader.DataDescriptor.UncompressedSize; }
			bool Staged() const { return m_filename != published; }

			void UsePublished()
			{
				m_filename = published;
				m_localFileHeader.DataDescriptor.UncompressedSize = publishedSize;
			}
		};

		struct BackupRegion
		{
			BackupEntry *xml = nullptr, *raw = nullptr, *publishedRaw = nullptr;
			bool ambiguous = false, fallback = false;
			std::string xmlBytes, rawBytes;

			void Add(BackupEntry& file)
			{
				if (file.kind == MemberKind::RegionXml)
				{
					if (xml) ambiguous = true;
					xml = &file;
				}
				else if (file.kind == MemberKind::RegionRaw)
				{
					// Prefixes can change between generations. Do not guess
					// between two different names within one generation.
					if (file.Staged())
					{
						if (raw) ambiguous = true;
						raw = &file;
					}
					if (!file.published.empty())
					{
						if (publishedRaw) ambiguous = true;
						publishedRaw = &file;
					}
				}
			}

			bool Read(int key, const RegionXmlRules* rules)
			{
				if (ambiguous) return false;
				if (!raw) raw = publishedRaw;
				// Only a cache or unrelated files can bypass validation.
				// Terrain-only regions have no entity document.
				if (!xml && !raw) return true;
				auto valid = [&](bool published, const RegionXmlRules* check) {
					const auto* terrain = published ? publishedRaw : raw;
					return BlockRegion::ReadRegionPair(xml ? (published ? xml->published : xml->m_filename) : "",
						xml ? (published ? xml->publishedSize : xml->Size()) : 0,
						terrain ? (published ? terrain->published : terrain->m_filename) : "",
						terrain ? (published ? terrain->publishedSize : terrain->Size()) : 0,
						key, check, xmlBytes, rawBytes);
				};
				if (valid(false, rules)) return true;
				// Never combine staged entities with fallback terrain. Ignore
				// the display cache when replacing a damaged generation.
				const bool havePublished = publishedRaw && (!xml || !xml->published.empty()) &&
					(raw->Staged() || (xml && xml->Staged()));
				if (!havePublished || !valid(true, rules))
				{
					// Only an archive may preserve an unrecognized plugin or
					// orphaned entity verbatim. Still enforce ownership and
					// structurally validate XML, rails, voxels and the whole RAW.
					if (!rules || !xml) return false;
					RegionXmlRules structure;
					structure.privateKey = rules->privateKey;
					structure.offline = true;
					if (!raw) structure.regional = rules->regional;
					const bool staged = valid(false, &structure);
					if (!staged && (!havePublished || !valid(true, &structure))) return false;
					OUTPUT_LOG("warning: backing up region (%d,%d) with unresolved entities verbatim\n", key % 64, key / 64);
					if (staged) return true;
				}
				fallback = true;
				if (xml) xml->UsePublished();
				raw = publishedRaw;
				raw->UsePublished();
				return true;
			}
		};

		// The regular ZIP reader can search the live asset manager and loaded
		// archives. This job uses only physical streams, even on a missing file.
		// Reuse the existing ZIP layout and raw Deflate implementation.
		bool WriteMember(std::ofstream& out, ZipArchiveEntry& entry, std::string bytes)
		{
			auto& header = entry.m_localFileHeader;
			auto& data = header.DataDescriptor;
			if (bytes.empty())
			{
				std::ifstream source(DiskPath(entry.m_filename), std::ios::binary);
				bytes.resize(data.UncompressedSize);
				if (!source.read(bytes.data(), bytes.size()) || source.peek() != EOF || source.bad()) return false;
			}
			if (bytes.size() != data.UncompressedSize) return false;
			data.CRC32 = crc32(0, reinterpret_cast<const Bytef*>(bytes.data()), data.UncompressedSize);
			const auto ext = CParaFile::GetFileExtension(entry.m_destFilename);
			if (!bytes.empty() && !StoreUncompressed(ext))
			{
				std::string compressed;
				if (CZipWriter::Compress(compressed, bytes.data(), static_cast<int>(bytes.size())) != 1) return false;
				bytes.swap(compressed);
				header.CompressionMethod = 8;
				GetFileTime(entry.m_filename, &header.LastModFileDate, &header.LastModFileTime);
			}
			entry.m_offsetOfSerializedLocalFileHeader = static_cast<size_t>(out.tellp());
			if (entry.m_offsetOfSerializedLocalFileHeader > INT_MAX || bytes.size() > INT_MAX ||
				static_cast<uint64_t>(entry.m_offsetOfSerializedLocalFileHeader) + sizeof(header) + entry.m_destFilename.size() + bytes.size() > INT_MAX)
				return false;
			data.CompressedSize = static_cast<DWORD>(bytes.size());
			out.write(reinterpret_cast<const char*>(&header), sizeof(header));
			out.write(entry.m_destFilename.data(), entry.m_destFilename.size());
			return !!out.write(bytes.data(), bytes.size());
		}

		template<class Header>
		bool Match(std::ifstream& file, const Header& expected, const std::string& name)
		{
			Header header;
			std::string filename(name.size(), '\0');
			return file.read(reinterpret_cast<char*>(&header), sizeof(header)) && !memcmp(&header, &expected, sizeof(header))
				&& file.read(filename.data(), filename.size()) && filename == name;
		}

		bool InflateMember(std::string& bytes, const SZIPFileDataDescriptor& data)
		{
			std::string raw(data.UncompressedSize, '\0');
			z_stream stream{};
			stream.next_in = reinterpret_cast<Bytef*>(bytes.data());
			stream.avail_in = data.CompressedSize;
			stream.next_out = reinterpret_cast<Bytef*>(raw.data());
			stream.avail_out = data.UncompressedSize;
			if (inflateInit2(&stream, -MAX_WBITS) != Z_OK) return false;
			const int result = inflate(&stream, Z_FINISH);
			if (inflateEnd(&stream) != Z_OK || result != Z_STREAM_END || stream.avail_in || stream.avail_out) return false;
			bytes.swap(raw);
			return true;
		}

		bool VerifyMember(std::ifstream& file, const ZipArchiveEntry& entry)
		{
			const auto& header = entry.m_localFileHeader;
			if (static_cast<size_t>(file.tellg()) != entry.m_offsetOfSerializedLocalFileHeader ||
				!Match(file, header, entry.m_destFilename)) return false;
			const auto& data = header.DataDescriptor;
			std::string bytes(data.CompressedSize, '\0');
			if (!file.read(bytes.data(), bytes.size())) return false;
			if (header.CompressionMethod == 8 && !InflateMember(bytes, data)) return false;
			if (crc32(0, reinterpret_cast<const Bytef*>(bytes.data()), data.UncompressedSize) != data.CRC32) return false;
			std::ifstream source(DiskPath(entry.m_filename), std::ios::binary);
			char buffer[32768];
			for (size_t pos = 0; pos < bytes.size(); )
			{
				const auto n = (std::min)(bytes.size() - pos, sizeof(buffer));
				if (!source.read(buffer, n) || memcmp(buffer, bytes.data() + pos, n)) return false;
				pos += n;
			}
			return source && source.peek() == EOF && !source.bad();
		}

		struct Job
		{
			std::string folder, name, target, temp;
			bool isPrivate = false;
			fs::path scratch;
			std::shared_ptr<const RegionXmlRules> rules;
			std::map<std::pair<int, std::string>, BackupEntry> entries;
			std::atomic<bool> cancelled{false};
			std::atomic<int> progress{0};
			std::thread worker;

			~Job()
			{
				cancelled.store(true);
				if (worker.joinable()) worker.join();
				if (!scratch.empty())
				{
					std::error_code ec;
					fs::remove(scratch / "backup.zip", ec);
					fs::remove(scratch, ec);
				}
			}

			bool Collect()
			{
				CSearchResult files;
				if (!ListWorldFiles(files, folder, true)) return false;
				for (int i = 0; i < files.GetNumOfResult(); ++i)
				{
					const auto* item = files.GetItemData(i);
					if (!item || cancelled.load()) return false;
					if (item->IsDirectory()) continue;
					const auto& relative = item->m_sFileName;
					std::string lower = relative;
					for (auto& c : lower) if (c >= 'A' && c <= 'Z') c += 'a' - 'A';
					// The distant terrain cache is regenerated independently and
					// can be replaced while reading back a verified ZIP.
					if (lower.empty() || (lower.front() == '.' && (isPrivate || !CodeBlockSource(lower))) || EndsWith(lower, ".writing") ||
						EndsWith(lower, ".raw.lod") || (isPrivate && EndsWith(lower, ".region.imp"))) continue;
					const bool staged = lower.find("blockworld.lastsave/") == 0;
					std::string member = relative;
					MemberKind kind = MemberKind::Other;
					int region = -1;
					if (staged || lower.find("blockworld/") == 0)
					{
						region = RegionKey(lower.substr(lower.find('/') + 1), kind);
						member = "blockWorld.lastsave/" + relative.substr(relative.find('/') + 1);
					}
					auto key = member;
#ifdef _WIN32
					for (auto& c : key) if (c >= 'A' && c <= 'Z') c += 'a' - 'A';
#endif
					auto& entry = entries[{region, key}];
					const auto dest = name + "/" + member;
					if (dest.size() >= UINT16_MAX || entries.size() >= UINT16_MAX) return false;
					const auto* physical = files.GetWorldSource(i);
					auto source = physical ? *physical : folder + relative;
					if (!CFileUtils::IsAbsolutePath(source)) source = CFileUtils::GetFullPathForFilename(source);
					if (source.empty()) return false;
					entry.kind = kind;
					if (!staged && (kind == MemberKind::RegionXml || kind == MemberKind::RegionRaw))
					{
						entry.published = source;
						entry.publishedSize = item->m_dwFileSize;
					}
					if (!staged && !entry.m_filename.empty()) continue;
					entry.Init(dest.c_str(), source.c_str());
					entry.m_localFileHeader.DataDescriptor.UncompressedSize = item->m_dwFileSize;
				}
				return !entries.empty();
			}

			bool Prepare()
			{
				if (entries.empty() && !Collect()) return false;
				progress.store(5);
				uint64_t required = 4096;
				for (const auto& row : entries)
				{
					const auto& entry = row.second;
					const auto n = (std::max)(entry.Size(), entry.publishedSize);
					required += compressBound(n) + 128 + 2 * entry.m_destFilename.size();
				}
				const auto free = WorldFreeBytes(target.substr(0, target.find_last_of("/\\") + 1));
				if (free >= 0 && free < required) return false;
				std::ofstream out(DiskPath(temp), std::ios::binary);
				if (!out) return false;
				size_t done = 0;
				for (auto it = entries.begin(); it != entries.end(); )
				{
					if (cancelled.load()) return false;
					const int key = it->first.first;
					auto end = it;
					BackupRegion region;
					do { region.Add(end->second); } while (++end != entries.end() && end->first.first == key);
					if (!region.Read(key, rules.get())) return false;
					while (it != end)
					{
						if (cancelled.load()) return false;
						auto& entry = it->second;
						if ((entry.kind == MemberKind::RegionRaw && &entry != region.raw) ||
							(region.fallback && entry.kind == MemberKind::RegionCache))
						{
							it = entries.erase(it);
							continue;
						}
						std::string bytes;
						if (&entry == region.xml) bytes = std::move(region.xmlBytes);
						else if (&entry == region.raw) bytes = std::move(region.rawBytes);
						if (!WriteMember(out, entry, std::move(bytes))) return false;
						++it;
						progress.store(static_cast<int>(5 + 65 * ++done / entries.size()));
					}
				}

				ZIP_EndOfCentralDirectoryBlock end{};
				end.sig = ZIP_CONST_ENDSIG;
				end.entriesForThisDisk = end.entriesForWholeCentralDir = static_cast<uint16_t>(entries.size());
				end.offsetOfCentralDir = static_cast<uint32_t>(out.tellp());
				for (const auto& row : entries)
				{
					const auto& entry = row.second;
					const auto central = entry.CentralHeader();
					out.write(reinterpret_cast<const char*>(&central), sizeof(central));
					out.write(entry.m_destFilename.data(), entry.m_destFilename.size());
					if (cancelled.load() || !out || out.tellp() > INT_MAX - static_cast<int>(sizeof(end))) return false;
				}
				end.centralDirSize = static_cast<uint32_t>(out.tellp()) - end.offsetOfCentralDir;
				out.write(reinterpret_cast<const char*>(&end), sizeof(end));
				out.close();
				if (!out) return false;

				std::ifstream archive(DiskPath(temp), std::ios::binary);
				done = 0;
				for (const auto& row : entries)
				{
					if (cancelled.load() || !VerifyMember(archive, row.second)) return false;
					progress.store(static_cast<int>(70 + 27 * ++done / entries.size()));
				}
				if (static_cast<uint32_t>(archive.tellg()) != end.offsetOfCentralDir) return false;
				for (const auto& row : entries)
					if (cancelled.load() || !Match(archive, row.second.CentralHeader(), row.second.m_destFilename)) return false;
				return Match(archive, end, "") && archive.peek() == EOF && !archive.bad();
			}

			void Run() noexcept
			{
				bool ok = false;
				try { ok = Prepare(); }
				catch (...) {}
				entries.clear();
				progress.store(ok ? 99 : -1);
			}
		};
		thread_local std::unique_ptr<Job> job;
	}

	bool EncodeXml(const std::string& xml, std::string& encoded)
	{
		if (xml.empty() || xml.size() > INT_MAX) return false;
		try
		{
			ZipArchiveEntry entry;
			entry.Init("data", "data");
			auto& header = entry.m_localFileHeader;
			auto& data = header.DataDescriptor;
			std::string compressed;
			if (CZipWriter::Compress(compressed, xml.data(), static_cast<int>(xml.size())) != 1 ||
				compressed.size() > INT_MAX - sizeof(header) - sizeof(ZIP_CentralDirectory) -
					sizeof(ZIP_EndOfCentralDirectoryBlock) - 2 * entry.m_destFilename.size()) return false;
			header.CompressionMethod = 8;
			data.UncompressedSize = static_cast<DWORD>(xml.size());
			data.CompressedSize = static_cast<DWORD>(compressed.size());
			data.CRC32 = crc32(0, reinterpret_cast<const Bytef*>(xml.data()), data.UncompressedSize);
			const auto central = entry.CentralHeader();
			ZIP_EndOfCentralDirectoryBlock end{};
			end.sig = ZIP_CONST_ENDSIG;
			end.entriesForThisDisk = end.entriesForWholeCentralDir = 1;
			end.centralDirSize = static_cast<uint32_t>(sizeof(central) + entry.m_destFilename.size());
			end.offsetOfCentralDir = static_cast<uint32_t>(sizeof(header) + entry.m_destFilename.size() + compressed.size());

			std::string archive;
			archive.reserve(end.offsetOfCentralDir + end.centralDirSize + sizeof(end));
			archive.append(reinterpret_cast<const char*>(&header), sizeof(header));
			archive.append(entry.m_destFilename).append(compressed);
			archive.append(reinterpret_cast<const char*>(&central), sizeof(central));
			archive.append(entry.m_destFilename);
			archive.append(reinterpret_cast<const char*>(&end), sizeof(end));
			if (!InflateMember(compressed, data) || compressed != xml) return false;
			encoded.swap(archive);
			return true;
		}
		catch (...) { return false; }
	}

	bool Start(const std::string& folder, const std::string& name, const std::string& filename, bool isPrivate)
	{
		return StartChecked(folder, name, filename, isPrivate, nullptr);
	}

	bool StartChecked(const std::string& folder, const std::string& name, const std::string& filename,
		bool isPrivate, std::shared_ptr<const RegionXmlRules> rules)
	{
		if (job || folder.empty() || !WorldSaveTransaction::Owns(folder) || name.empty() || name == "." || name == ".." ||
			name.find_first_of("/\\:") != std::string::npos || !EndsWith(filename, ".zip")) return false;
		try
		{
			auto next = std::make_unique<Job>();
			next->folder = folder;
			if (next->folder.back() != '/' && next->folder.back() != '\\') next->folder += '/';
			next->name = name;
			next->isPrivate = isPrivate;
			next->rules = std::move(rules);
			next->target = CFileUtils::GetWritableFullPathForFilename(filename);
			const auto parent = next->target.substr(0, next->target.find_last_of("/\\") + 1);
			if (parent.empty() || !CParaFile::IsWritablePath(next->target)) return false;
			// Relative paths can require a merged user/installation view.
			// Resolve that policy on the calling thread before dispatch.
			if (!CFileUtils::IsAbsolutePath(folder) && !next->Collect()) return false;
			const auto dir = parent + "." + GenerateUniqueIDByTime() + ".writing";
			auto scratch = DiskPath(dir);
			fs::create_directories(scratch.parent_path());
			if (!fs::create_directory(scratch)) return false;
			next->scratch = std::move(scratch);
			next->temp = dir + "/backup.zip";
			next->worker = std::thread(&Job::Run, next.get());
			job = std::move(next);
			return true;
		}
		catch (...) { return false; }
	}

	int Poll()
	{
		if (!job) return -1;
		const int value = job->progress.load();
		if (value != 99) return value;
		job->worker.join();
		const bool saved = CParaFile::MoveFile(job->temp.c_str(), job->target.c_str());
		job->progress.store(saved ? 100 : -1);
		return job->progress.load();
	}

	void Release() { job.reset(); }
}
}
#endif
