#pragma once

#include "WebGPULoader.h"
#if defined(__EMSCRIPTEN__)
#include <unordered_map>
#endif

namespace ParaEngine
{
	// A browser promise can settle after the wait ends, even after WebGL fallback.
	// Give it an opaque ID, never a stack address. Registration and callbacks run
	// on the same browser thread, including while Asyncify suspends the caller.
	template<class State>
	class WebGPURequest final : public State
	{
	public:
		WebGPURequest()
		{
#if defined(__EMSCRIPTEN__)
			static uintptr_t nextId = 0;
			do { m_id = ++nextId; } while (!m_id || !Pending().emplace(m_id, this).second);
#endif
		}
		WebGPURequest(const WebGPURequest&) = delete;
		WebGPURequest& operator=(const WebGPURequest&) = delete;
		~WebGPURequest() { Unregister(); }

		void* UserData()
		{
#if defined(__EMSCRIPTEN__)
			return reinterpret_cast<void*>(m_id);
#else
			return static_cast<State*>(this);
#endif
		}

		static State* Resolve(void* data)
		{
#if defined(__EMSCRIPTEN__)
			auto& pending = Pending();
			auto it = pending.find(reinterpret_cast<uintptr_t>(data));
			return it == pending.end() ? nullptr : it->second;
#else
			return static_cast<State*>(data);
#endif
		}

		void Wait(const WebGPUDispatch& gpu, WGPUInstance instance, WGPUDevice device, int limit)
		{
#if defined(__EMSCRIPTEN__)
			// Browsers clamp nested timers, so count elapsed milliseconds, not yields.
			const double deadline = emscripten_get_now() + limit;
			while (!this->done && emscripten_get_now() < deadline)
				gpu.WaitAsync(instance, device);
			Unregister(); // Cleanup can itself trigger a cancellation callback.
#else
			for (int spin = 0; !this->done && spin < limit; ++spin)
				gpu.WaitAsync(instance, device);
#endif
		}

	private:
		void Unregister()
		{
#if defined(__EMSCRIPTEN__)
			if (m_id)
			{
				Pending().erase(m_id);
				m_id = 0;
			}
#endif
		}
#if defined(__EMSCRIPTEN__)
		static std::unordered_map<uintptr_t, State*>& Pending()
		{
			static std::unordered_map<uintptr_t, State*> pending;
			return pending;
		}
		uintptr_t m_id = 0;
#endif
	};
}
