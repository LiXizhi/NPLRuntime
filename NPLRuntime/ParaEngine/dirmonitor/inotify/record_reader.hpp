#pragma once
#include <cstring>
#include <exception>
#include <string>

namespace ParaEngine
{
	// Consume a complete record even if the directory disappears while the
	// callback installs its watch. A trailing partial record waits for more data.
	template<class Record, class Visit, class Error>
	void ReadDirectoryRecords(std::string& pending, Visit visit, Error error)
	{
		std::size_t offset = 0;
		while (pending.size() - offset >= sizeof(Record))
		{
			Record record;
			std::memcpy(&record, pending.data() + offset, sizeof(record));
			if (record.len > pending.size() - offset - sizeof(record))
				break;
			const char* name = pending.data() + offset + sizeof(record);
			offset += sizeof(record) + record.len;
			if (record.len && !std::memchr(name, 0, record.len))
				continue;
			try
			{
				visit(record, record.len ? name : "");
			}
			catch (const std::exception& ex)
			{
				error(ex.what());
			}
		}
		pending.erase(0, offset);
	}
}
