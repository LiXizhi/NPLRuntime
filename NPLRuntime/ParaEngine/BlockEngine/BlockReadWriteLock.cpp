//-----------------------------------------------------------------------------
// Class:	Block Manager
// Authors:	LiXizhi
// Emails:	LiXizhi@yeah.net
// Company: ParaEngine
// Date:	2014.10.27
//-----------------------------------------------------------------------------
#include "ParaEngine.h"
#include "os_calls.h"
#include "ParaTime.h"
#include "BlockReadWriteLock.h"
#include <vector>

using namespace ParaEngine;

// Only the world lock participates. All bookkeeping is protected by its
// existing mutex. Log after releasing both the mutex and the write lock.
struct BlockReadWriteLock::Trace
{
	struct Hold
	{
		size_t tid;
		const char* job;
		int64 begin;
	};
	std::vector<Hold> readers;
	Hold writer = {}, last = {};
	int64 released = 0, requested = 0;

	void EndReader(size_t tid)
	{
		for (size_t i = readers.size(); i > 0; --i)
		{
			if (readers[i-1].tid != tid) continue;
			last = readers[i-1];
			released = GetTimeUS();
			readers[i-1] = readers.back();
			readers.pop_back();
			break;
		}
	}
};

ParaEngine::BlockReadWriteLock::BlockReadWriteLock(bool worldLock)
	:m_nActiveReaders(0), m_nWaitingWriters(0), m_activeWriterId(0), m_nWaitingReaders(0), m_writelock_recursive_depth(0), m_readlock_recursive_depth(0)
{
#if defined(_WIN64)
	char flag[2] = {};
	if (worldLock && ::GetEnvironmentVariableA("PE_BLOCK_LOCK_TRACE", flag, sizeof(flag)) == 1 && flag[0] == '1')
	{
		m_trace = std::make_unique<Trace>();
		m_trace->readers.reserve(8);
	}
#endif
}

BlockReadWriteLock::~BlockReadWriteLock() = default;

void ParaEngine::BlockReadWriteLock::BeginRead(const char* job)
{
	std::unique_lock<std::mutex> Lock_(m_mutex);

	// check if we can read. 
	if (!StartReadFromNewReader()) 
	{
		// detect if BeginRead is called within BeginWrite
		if (m_activeWriterId != 0 && m_activeWriterId == GetCurrentThreadId())
		{
			--m_nWaitingReaders;
			++m_readlock_recursive_depth;
			return;
		}
			

		while (true) {
			// wait notification. 
			m_reader_signal.wait(Lock_);
			// check again if we can read
			// we will favor writer. when read must wait until all writers are released. 
			if (StartReadFromWaitingReader())
				break;
		}
	}
	if (m_trace)
		m_trace->readers.push_back({GetCurrentThreadId(), job, GetTimeUS()});
}

bool ParaEngine::BlockReadWriteLock::TryBeginRead(const char* job)
{
	std::unique_lock<std::mutex> guard(m_mutex, std::try_to_lock);
	if (!guard.owns_lock() || !StartRead())
		return false;
	if (m_trace)
		m_trace->readers.push_back({GetCurrentThreadId(), job, GetTimeUS()});
	return true;
}

void ParaEngine::BlockReadWriteLock::EndRead()
{
	std::unique_lock<std::mutex> Lock_(m_mutex);
	if (m_readlock_recursive_depth > 0)
	{
		--m_readlock_recursive_depth;
		// this is a read lock inside write lock. 
		return;
	}

	if (m_trace)
		m_trace->EndReader(GetCurrentThreadId());
	if (--m_nActiveReaders == 0 && m_nWaitingWriters > 0)
	{
		Lock_.unlock();
		m_writer_signal.notify_one();
	}
}


size_t ParaEngine::BlockReadWriteLock::GetCurrentThreadId()
{
	size_t nWriterId = ParaEngine::GetThisThreadID();
	return nWriterId;
}

void ParaEngine::BlockReadWriteLock::BeginWrite(size_t nWriterId, const char* job)
{
	if (nWriterId == 0)
	{
		nWriterId = GetCurrentThreadId();
	}

	std::unique_lock<std::mutex> Lock_(m_mutex);

	if (m_activeWriterId == nWriterId)
	{
		PE_ASSERT(m_writelock_recursive_depth > 0);
		m_writelock_recursive_depth++;
		return;
	}
	int64 requested = 0;
	if (!StartWriteFromNewWriter(nWriterId))
	{
		if (m_trace) requested = GetTimeUS();
		while (true)
		{
			m_writer_signal.wait(Lock_);
			if (StartWriteFromWaitingWriter(nWriterId))
			{
				break;
			}
		}
	}
	m_writelock_recursive_depth = 1;
	if (m_trace)
	{
		m_trace->writer = {GetCurrentThreadId(), job, GetTimeUS()};
		m_trace->requested = requested;
	}
}

bool ParaEngine::BlockReadWriteLock::TryBeginWrite(const char* job)
{
	std::unique_lock<std::mutex> guard(m_mutex, std::try_to_lock);
	if (!guard.owns_lock() || m_nWaitingWriters != 0 || !StartWrite(GetCurrentThreadId()))
		return false;
	m_writelock_recursive_depth = 1;
	if (m_trace)
	{
		m_trace->writer = {GetCurrentThreadId(), job, GetTimeUS()};
		m_trace->requested = 0;
	}
	return true;
}

void ParaEngine::BlockReadWriteLock::EndWrite()
{
	std::unique_lock<std::mutex> Lock_(m_mutex);
	--m_writelock_recursive_depth;
	if (m_writelock_recursive_depth>0)
	{
		return;
	}

	// The last holder can be another writer, or the last of several
	// concurrent readers. Do not attribute post-release scheduling to it.
	Trace::Hold holder, waiter;
	int64 requested = 0, released = 0;
	if (m_trace)
	{
		if (m_trace->requested && m_trace->writer.begin - m_trace->requested >= 1000)
		{
			waiter = m_trace->writer;
			holder = m_trace->last;
			requested = m_trace->requested;
			released = m_trace->released;
		}
		m_trace->last = m_trace->writer;
		m_trace->released = GetTimeUS();
	}
	m_activeWriterId = 0;
	if (m_nWaitingReaders > 0 && AllowReader())
	{
		Lock_.unlock();
		// notify all readers
		m_reader_signal.notify_all();
	}
	else if (m_nWaitingWriters > 0)
	{
		Lock_.unlock();
		// notify one writer
		m_writer_signal.notify_one();
	}
	if (requested)
	{
		if (Lock_.owns_lock()) Lock_.unlock();
		OUTPUT_LOG("BlockLockWait lock=%p tid=%zu job=%s requestUS=%lld acquireUS=%lld waitUS=%lld "
			"lastTid=%zu lastJob=%s heldFromUS=%lld releaseUS=%lld resumeUS=%lld\n",
			this, waiter.tid, waiter.job, (long long)requested, (long long)waiter.begin,
			(long long)(waiter.begin - requested), holder.tid, holder.job, (long long)holder.begin,
			(long long)released, (long long)(waiter.begin - released));
	}
}

bool ParaEngine::BlockReadWriteLock::StartReadFromNewReader()
{
	bool pass = StartRead();
	if (!pass)
		++m_nWaitingReaders;
	return pass;
}

bool ParaEngine::BlockReadWriteLock::StartReadFromWaitingReader()
{
	bool pass = StartRead();
	if (pass)
		--m_nWaitingReaders;
	return pass;
}

bool ParaEngine::BlockReadWriteLock::StartRead()
{
	bool bAllowRead = AllowReader();
	if (bAllowRead)
		++m_nActiveReaders;
	return bAllowRead;
}

bool ParaEngine::BlockReadWriteLock::AllowReader()
{
	// only allow reader when there is no active writer or waiting writers. 
	return m_activeWriterId == 0 && m_nWaitingWriters == 0;
}

bool ParaEngine::BlockReadWriteLock::StartWriteFromNewWriter(size_t nWriterId)
{
	bool pass = StartWrite(nWriterId);
	if (!pass)
		++m_nWaitingWriters;
	return pass;
}

bool ParaEngine::BlockReadWriteLock::StartWrite(size_t nWriterId)
{
	bool allowWrite = (m_activeWriterId == 0 && m_nActiveReaders == 0);
	if (allowWrite)
	{
		m_activeWriterId = nWriterId;
	}
	return allowWrite;
}

bool ParaEngine::BlockReadWriteLock::StartWriteFromWaitingWriter(size_t nWriterId)
{
	bool pass = StartWrite(nWriterId);
	if (pass)
		--m_nWaitingWriters;
	return pass;
}

bool ParaEngine::BlockReadWriteLock::HasWaitingWriters()
{
	return m_nWaitingWriters.load(std::memory_order_relaxed) != 0;
}

bool ParaEngine::BlockReadWriteLock::HasWriterLock()
{
	return m_activeWriterId != 0;
}

bool ParaEngine::BlockReadWriteLock::HasWaitingWritersAndSingleReader()
{
	if (!HasWaitingWriters()) return false;
	std::lock_guard<std::mutex> lock(m_mutex);
	return m_nWaitingWriters != 0 && m_nActiveReaders==1;
}

bool ParaEngine::BlockReadWriteLock::IsCurrentThreadHasWriterLock()
{
	return m_activeWriterId != 0 && m_activeWriterId == GetCurrentThreadId();
}

uint32 ParaEngine::BlockReadWriteLock::GetWritelockRecursiveDepth() const
{
	return m_writelock_recursive_depth;
}

