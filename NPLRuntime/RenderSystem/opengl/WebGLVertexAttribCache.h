#pragma once

#include <cstdint>

namespace ParaEngine
{
	struct WebGLVertexAttribKey
	{
		uint32_t buffer, components, type, normalized, stride;
		uintptr_t offset;

		bool operator==(const WebGLVertexAttribKey& other) const
		{
			return buffer == other.buffer && components == other.components &&
				type == other.type && normalized == other.normalized &&
				stride == other.stride && offset == other.offset;
		}
	};

	class WebGLVertexAttribCache
	{
	public:
		bool NeedsSubmission(unsigned slot, const WebGLVertexAttribKey& key)
		{
			if (slot >= 16)
				return true;
			if (key.buffer != 0 && m_slots[slot] == key)
				return false;
			m_slots[slot] = key;
			return true;
		}

		void ForgetBuffer(uint32_t buffer)
		{
			for (auto& slot : m_slots)
			{
				if (slot.buffer == buffer)
					slot.buffer = 0;
			}
		}

		void Invalidate()
		{
			for (auto& slot : m_slots)
				slot.buffer = 0;
		}

	private:
		WebGLVertexAttribKey m_slots[16] = {};
	};
}
