#pragma once
// Native, resumable HTTP downloads. Only a complete response can replace the
// requested file. A partial prefix belongs to one URL and one strong ETag.
#include "FileUtils.h"
#include "ParaFile.h"
#include "util/HttpUtility.h"
#include <curl/curl.h>
#include <charconv>
#include <climits>
#include <mutex>
#include <set>
#include <string_view>

namespace ParaEngine
{
	class HttpDownload
	{
	public:
		HttpDownload(const std::string& url, const std::string& destination)
			: m_target(CFileUtils::GetWritableFullPathForFilename(destination)),
			  m_part(m_target + ".npl-part"), m_meta(m_part + ".meta"),
			  m_key(CHttpUtility::HashStringMD5(url.c_str()))
		{
			std::lock_guard<std::mutex> lock(s_mutex);
			m_owned = CParaFile::IsWritablePath(m_target) && s_active.insert(m_target).second;
		}

		~HttpDownload()
		{
			if (m_owned)
			{
				m_file.close();
				std::lock_guard<std::mutex> lock(s_mutex);
				s_active.erase(m_target);
			}
		}

		bool Ready() const { return m_owned; }
		static bool IsHttp(std::string_view url)
		{
			return Same(url.substr(0, 7), "http://") || Same(url.substr(0, 8), "https://");
		}

		// A missing or stale sidecar is never permission to append, including
		// when upgrading from an engine which left the prefix at the target.
		void LoadPrefix()
		{
			if (!CFileUtils::FileExistRaw(m_meta.c_str()) || !CFileUtils::FileExistRaw(m_part.c_str()))
				return;
			const int bytes = CFileUtils::GetFileSize(m_meta.c_str());
			if (bytes <= 0 || bytes > 2048) return;
			CParaFile meta;
			if (!meta.OpenFile(m_meta.c_str(), true, nullptr, false, FILE_ON_DISK) ||
				!meta.getBuffer() || meta.getSize() != size_t(bytes)) return;
			std::string_view value(meta.getBuffer(), bytes);
			if (Take(value, '\n') != m_key) return;
			const int total = Number(Take(value, '\n'));
			const int size = Number(Take(value, '\n'));
			if (size <= 0 || total <= size || !StrongTag(value) || CFileUtils::GetFileSize(m_part.c_str()) != size)
				return;
			m_offset = size;
			m_expected = total;
			m_validator.assign(value);
		}

		// Keep the user-supplied header list intact across a bounded retry.
		bool Configure(CURL* handle, curl_slist* headers)
		{
			if (curl_easy_setopt(handle, CURLOPT_ACCEPT_ENCODING, "identity") != CURLE_OK) return false;
			if (!m_offset) return true;
			m_range = std::to_string(m_offset) + "-";
			m_condition = "If-Range: " + m_validator;
			m_ifRange.data = &m_condition[0];
			m_ifRange.next = headers;
			return curl_easy_setopt(handle, CURLOPT_RANGE, m_range.c_str()) == CURLE_OK &&
				curl_easy_setopt(handle, CURLOPT_HTTPHEADER, &m_ifRange) == CURLE_OK;
		}

		void Header(std::string_view line)
		{
			if (m_open) return; // trailers must not redefine the selected representation
			if (line.substr(0, 5) == "HTTP/")
			{
				Take(line, ' ');
				m_status = Number(line.substr(0, 3));
				m_length = -1;
				m_etag.clear();
				m_contentRange.clear();
				m_badHeaders = false;
				return;
			}
			auto name = Take(line, ':');
			if (name.empty()) return;
			while (!line.empty() && (line.front() == ' ' || line.front() == '\t')) line.remove_prefix(1);
			while (!line.empty() && (line.back() == '\r' || line.back() == '\n' || line.back() == ' ' || line.back() == '\t'))
				line.remove_suffix(1);
			if (Same(name, "etag"))
			{
				if (!m_etag.empty()) m_badHeaders = true;
				m_etag.assign(line);
			}
			else if (Same(name, "content-length"))
			{
				const int length = Number(line);
				if (length < 0 || (m_length >= 0 && m_length != length)) m_badHeaders = true;
				m_length = length;
			}
			else if (Same(name, "content-range"))
			{
				if (!m_contentRange.empty()) m_badHeaders = true;
				m_contentRange.assign(line);
			}
			else if (Same(name, "content-encoding") && !Same(line, "identity"))
				m_badHeaders = true;
		}

		bool Write(const void* buffer, int bytes)
		{
			if (!m_open && !OpenResponse()) return false;
			if (bytes > INT_MAX - m_written || (m_expected >= 0 && bytes > m_expected - m_written) ||
				m_file.write(buffer, bytes) != bytes)
			{
				m_writeError = true;
				return false;
			}
			m_written += bytes;
			return true;
		}

		int Offset() const { return m_offset; }
		int Written() const { return m_open ? m_written : m_offset; }
		int Expected() const { return m_expected; }
		bool HasBody() const { return m_open; }

		bool RetryFull(long status)
		{
			if (!m_offset || m_writeError || m_open || !(status == 416 || (status == 206 && !ValidRange())))
				return false;
			m_offset = 0;
			m_expected = -1;
			m_status = 0;
			m_validator.clear();
			return true;
		}

		CURLcode Finish(CURLcode code, long status)
		{
			if (status != 200 && status != 206)
				return code == CURLE_OK ? CURLE_HTTP_RETURNED_ERROR : code;
			if (!m_open && code == CURLE_OK && !OpenResponse())
				return m_writeError ? CURLE_WRITE_ERROR : CURLE_RANGE_ERROR;
			if (!m_open) return code;
			if (!m_file.CloseChecked() || m_writeError || CFileUtils::GetFileSize(m_part.c_str()) != m_written)
			{
				CFileUtils::DeleteFile(m_part.c_str());
				return CURLE_WRITE_ERROR;
			}
			if (code == CURLE_OK && (m_expected < 0 || m_expected == m_written))
				return CFileUtils::MoveFile(m_part.c_str(), m_target.c_str()) ? CURLE_OK : CURLE_WRITE_ERROR;

			if (m_written > 0 && m_expected > m_written && StrongTag(m_etag))
			{
				const std::string value = m_key + "\n" + std::to_string(m_expected) + "\n" +
					std::to_string(m_written) + "\n" + m_etag;
				CParaFile meta;
				if (!meta.CreateNewFile(m_meta.c_str()) || meta.WriteString(value) != int(value.size()) || !meta.CloseChecked())
				{
					meta.close();
					CFileUtils::DeleteFile(m_meta.c_str());
					return CURLE_WRITE_ERROR;
				}
			}
			else
				CFileUtils::DeleteFile(m_part.c_str());
			return code == CURLE_OK ? CURLE_PARTIAL_FILE : code;
		}

	private:
		static bool Same(std::string_view value, const char* lower)
		{
			for (char c : value)
			{
				if (!*lower || (c >= 'A' && c <= 'Z' ? c + 32 : c) != *lower++) return false;
			}
			return !*lower;
		}

		static bool StrongTag(std::string_view value)
		{
			if (value.size() < 2 || value.size() > 1024 || value.front() != '"' || value.back() != '"') return false;
			for (unsigned char c : value.substr(1, value.size() - 2))
				if (c < 0x21 || c == 0x7f || c == '"') return false;
			return true;
		}

		static std::string_view Take(std::string_view& value, char separator)
		{
			const auto pos = value.find(separator);
			if (pos == std::string_view::npos) return {};
			auto head = value.substr(0, pos);
			value.remove_prefix(pos + 1);
			return head;
		}

		static int Number(std::string_view text)
		{
			if (text.empty() || text[0] < '0' || text[0] > '9') return -1;
			int value;
			const auto end = text.data() + text.size();
			auto parsed = std::from_chars(text.data(), end, value);
			return parsed.ec == std::errc() && parsed.ptr == end ? value : -1;
		}

		bool ValidRange() const
		{
			std::string_view range(m_contentRange);
			return !m_badHeaders && m_offset > 0 && m_etag == m_validator &&
				Same(Take(range, ' '), "bytes") && Number(Take(range, '-')) == m_offset &&
				Number(Take(range, '/')) == m_expected - 1 && Number(range) == m_expected &&
				(m_length < 0 || m_length == m_expected - m_offset);
		}

		bool OpenResponse()
		{
			if (m_status == 206)
			{
				if (!ValidRange()) return false;
			}
			else if (m_status == 200 && !m_badHeaders && m_contentRange.empty())
			{
				// The object changed or Range was ignored. This body is complete.
				m_offset = 0;
				m_expected = m_length;
			}
			else return false;
			// Invalidate stale metadata before changing even a single byte.
			if (CFileUtils::FileExistRaw(m_meta.c_str()) && !CFileUtils::DeleteFile(m_meta.c_str()))
				m_writeError = true;
			else if (m_offset)
				m_writeError = !m_file.OpenAppendFile(m_part.c_str()) || m_file.getPos() != size_t(m_offset);
			else
				m_writeError = !m_file.CreateNewFile(m_part.c_str());
			m_written = m_offset;
			m_open = !m_writeError;
			return m_open;
		}

		inline static std::mutex s_mutex;
		inline static std::set<std::string> s_active;
		const std::string m_target, m_part, m_meta, m_key;
		CParaFile m_file;
		bool m_owned = false, m_open = false, m_writeError = false, m_badHeaders = false;
		int m_status = 0, m_length = -1, m_expected = -1, m_offset = 0, m_written = 0;
		std::string m_etag, m_contentRange, m_validator, m_range, m_condition;
		curl_slist m_ifRange{};
	};
}
