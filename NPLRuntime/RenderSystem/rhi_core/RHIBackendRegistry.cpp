#include "RHIBackendRegistry.h"
#include "Framework/Interface/Render/IRenderDevice.h"
#include <algorithm>
#include <sstream>
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <string>

namespace ParaEngine
{
	// Always available from RenderSystemNull
	IRenderContext* CreateRenderContextNull();

	namespace
	{
		bool EqualsIgnoreCase(const std::string& a, const char* b)
		{
			if (!b) return false;
			size_t len = strlen(b);
			if (a.size() != len) return false;
			for (size_t i = 0; i < len; ++i)
			{
				if (tolower(static_cast<unsigned char>(a[i])) != tolower(static_cast<unsigned char>(b[i])))
					return false;
			}
			return true;
		}

		std::string ExtractRendererArg(const char* cmdLine)
		{
			if (!cmdLine || !cmdLine[0])
				return std::string();

			std::string s(cmdLine);
			const char* keys[] = { "--renderer=", "-renderer=", "renderer=" };
			for (const char* key : keys)
			{
				size_t pos = s.find(key);
				if (pos != std::string::npos)
				{
					size_t valStart = pos + strlen(key);
					if (valStart < s.size() && (s[valStart] == '"' || s[valStart] == '\''))
					{
						char quote = s[valStart++];
						size_t valEnd = s.find(quote, valStart);
						return (valEnd != std::string::npos) ? s.substr(valStart, valEnd - valStart) : s.substr(valStart);
					}
					size_t valEnd = valStart;
					while (valEnd < s.size() && !isspace(static_cast<unsigned char>(s[valEnd])))
						++valEnd;
					return s.substr(valStart, valEnd - valStart);
				}
			}
			return std::string();
		}

		/**
		 * Multi-backend delegating context that creates the context + device in priority order,
		 * automatically falling back to lower-priority backends (down to Null) if creation fails.
		 */
		class RHIDispatchRenderContext : public IRenderContext
		{
		public:
			explicit RHIDispatchRenderContext(ERHIBackend requested)
				: m_requested(requested)
				, m_activeBackend(ERHIBackend::Auto)
				, m_activeContext(nullptr)
			{
			}

			~RHIDispatchRenderContext() override
			{
				delete m_activeContext;
				m_activeContext = nullptr;
			}

			ERHIBackend GetBackendType() const override
			{
				return m_activeContext ? m_activeBackend : m_requested;
			}

			IRenderDevice* CreateDevice(const RenderConfiguration& cfg) override
			{
				auto& reg = RHIBackendRegistry::GetInstance();
				ERHIBackend target = (cfg.preferredBackend != ERHIBackend::Auto) ? cfg.preferredBackend : m_requested;
				if (target == ERHIBackend::Auto)
					target = reg.ResolvePreferredBackend(nullptr);

				const auto& entries = reg.GetEntries();
				const bool twoPass = cfg.adapterPolicy == ERHIAdapterPolicy::HardwareFirst;
				std::vector<const RHIBackendEntry*> unidentified;
				auto tryEntry = [&](const RHIBackendEntry& entry, ERHIAdapterPolicy pass, bool retry = false) -> IRenderDevice*
				{
					auto report = [&](const char* result) {
						if (cfg.reportBackendAttempt)
							cfg.reportBackendAttempt(entry.backend, pass, result);
					};
					report("begin");
					std::unique_ptr<IRenderContext> ctx(entry.factory ? entry.factory() : nullptr);
					if (!ctx)
					{
						report("context-failed");
						return nullptr;
					}
					RenderConfiguration attempt = cfg;
					attempt.adapterPolicy = pass;
					if (pass != ERHIAdapterPolicy::Default)
						attempt.allowSoftwareFallback = pass == ERHIAdapterPolicy::SoftwareOnly;
					std::unique_ptr<IRenderDevice> dev(ctx->CreateDevice(attempt));
					if (!dev)
					{
						report("device-failed");
						return nullptr;
					}
					// Drivers can still return a software adapter for a hardware request.
					// Release the device before destroying its context on rejection.
					if (pass != ERHIAdapterPolicy::Default &&
						dev->GetCaps().isSoftwareAdapter != (pass == ERHIAdapterPolicy::SoftwareOnly))
					{
						report("adapter-mismatch");
						return nullptr;
					}
					if (pass == ERHIAdapterPolicy::HardwareOnly && !retry)
					{
						// No identity is not proof of hardware acceleration. Drop the swap chain
						// before another backend touches this window. A recovery launch cannot
						// retry an unidentified device.
						const char* name = dev->GetCaps().adapterName;
						if (!name || !*name || !strcmp(name, "Unknown") ||
							(entry.backend == ERHIBackend::OpenGL && !strcmp(name, "OpenGL Adapter")))
						{
							report("unidentified");
							if (twoPass && cfg.allowSoftwareFallback)
								unidentified.push_back(&entry);
							return nullptr;
						}
					}
					if (cfg.verifyStartup && !cfg.verifyStartup(dev.get(), entry.backend))
					{
						report("probe-failed");
						return nullptr;
					}
					delete m_activeContext;
					m_activeContext = ctx.release();
					m_activeBackend = entry.backend;
					report("selected");
					return dev.release();
				};

				const bool legacy = cfg.adapterPolicy == ERHIAdapterPolicy::Default;
				const bool allowFallback = cfg.allowBackendFallback &&
					(!legacy || target == ERHIBackend::Auto || cfg.allowSoftwareFallback);
				std::vector<const RHIBackendEntry*> candidates;
				const RHIBackendEntry* nullEntry = nullptr;
				for (const auto& e : entries)
				{
					if (e.backend == ERHIBackend::Null)
						nullEntry = &e;
					else if (e.backend == target)
						candidates.insert(candidates.begin(), &e);
					else if (allowFallback && e.allowAutomaticSelection)
						candidates.push_back(&e);
				}
				if (target == ERHIBackend::Null)
					return nullEntry ? tryEntry(*nullEntry, ERHIAdapterPolicy::Default) : nullptr;

				const auto first = twoPass ? ERHIAdapterPolicy::HardwareOnly : cfg.adapterPolicy;
				for (const auto* e : candidates)
					if (IRenderDevice* dev = tryEntry(*e, first))
						return dev;

				for (const auto* e : unidentified)
					if (IRenderDevice* dev = tryEntry(*e, ERHIAdapterPolicy::HardwareOnly, true))
						return dev;

				// Only the two D3D contexts can explicitly request a known WARP device.
				// Never retry a rejected hardware adapter with relaxed requirements.
				if (twoPass && cfg.allowSoftwareFallback)
				{
					for (const auto* e : candidates)
					{
						if (e->backend != ERHIBackend::D3D11 && e->backend != ERHIBackend::D3D12)
							continue;
						if (IRenderDevice* dev = tryEntry(*e, ERHIAdapterPolicy::SoftwareOnly))
							return dev;
					}
				}
				return allowFallback && nullEntry && nullEntry->allowAutomaticSelection ?
					tryEntry(*nullEntry, ERHIAdapterPolicy::Default) : nullptr;
			}

			bool ResetDevice(IRenderDevice* device, const RenderConfiguration& cfg) override
			{
				return m_activeContext ? m_activeContext->ResetDevice(device, cfg) : true;
			}

		private:
			ERHIBackend m_requested;
			ERHIBackend m_activeBackend;
			IRenderContext* m_activeContext;
		};
	}

	RHIBackendRegistry& RHIBackendRegistry::GetInstance()
	{
		static RHIBackendRegistry s_instance;
		return s_instance;
	}

	RHIBackendRegistry::RHIBackendRegistry()
		: m_preferredBackend(ERHIBackend::Auto)
	{
		RegisterBackend(ERHIBackend::Null, "Null", &CreateRenderContextNull, -100);
	}

	void RHIBackendRegistry::RegisterBackend(ERHIBackend backend, const char* name, RHIBackendFactoryFn factory, int priority, bool allowAutomaticSelection)
	{
		if (!factory)
			return;

		for (auto& e : m_entries)
		{
			if (e.backend == backend)
			{
				e.name = name;
				e.factory = factory;
				e.priority = priority;
				e.allowAutomaticSelection = allowAutomaticSelection;
				std::sort(m_entries.begin(), m_entries.end(),
					[](const RHIBackendEntry& a, const RHIBackendEntry& b) { return a.priority > b.priority; });
				return;
			}
		}

		RHIBackendEntry entry;
		entry.backend = backend;
		entry.name = name;
		entry.factory = factory;
		entry.priority = priority;
		entry.allowAutomaticSelection = allowAutomaticSelection;
		m_entries.push_back(entry);

		std::sort(m_entries.begin(), m_entries.end(),
			[](const RHIBackendEntry& a, const RHIBackendEntry& b) { return a.priority > b.priority; });
	}

	bool RHIBackendRegistry::HasBackend(ERHIBackend backend, bool automaticOnly) const
	{
		for (const auto& e : m_entries)
		{
			if (e.backend == backend && e.factory && (!automaticOnly || e.allowAutomaticSelection))
				return true;
		}
		return false;
	}

	ERHIBackend RHIBackendRegistry::ParseBackendName(const char* name)
	{
		if (!name || !name[0])
			return ERHIBackend::Auto;
		std::string s(name);
		if (EqualsIgnoreCase(s, "auto"))
			return ERHIBackend::Auto;
		if (EqualsIgnoreCase(s, "d3d11") || EqualsIgnoreCase(s, "dx11") || EqualsIgnoreCase(s, "directx11") || EqualsIgnoreCase(s, "directx"))
			return ERHIBackend::D3D11;
		if (EqualsIgnoreCase(s, "d3d12") || EqualsIgnoreCase(s, "dx12") || EqualsIgnoreCase(s, "directx12"))
			return ERHIBackend::D3D12;
		if (EqualsIgnoreCase(s, "vulkan") || EqualsIgnoreCase(s, "vk"))
			return ERHIBackend::Vulkan;
		if (EqualsIgnoreCase(s, "metal") || EqualsIgnoreCase(s, "mtl"))
			return ERHIBackend::Metal;
		if (EqualsIgnoreCase(s, "opengl") || EqualsIgnoreCase(s, "gl") || EqualsIgnoreCase(s, "gles") ||
			EqualsIgnoreCase(s, "webgl") || EqualsIgnoreCase(s, "webgl2"))
			return ERHIBackend::OpenGL;
		if (EqualsIgnoreCase(s, "webgpu") || EqualsIgnoreCase(s, "wgpu"))
			return ERHIBackend::WebGPU;
		if (EqualsIgnoreCase(s, "null") || EqualsIgnoreCase(s, "headless") || EqualsIgnoreCase(s, "none"))
			return ERHIBackend::Null;
		return ERHIBackend::Auto;
	}

	const char* RHIBackendRegistry::GetBackendName(ERHIBackend backend)
	{
		switch (backend)
		{
		case ERHIBackend::Auto:   return "Auto";
		case ERHIBackend::D3D11:  return "D3D11";
		case ERHIBackend::D3D12:  return "D3D12";
		case ERHIBackend::Vulkan: return "Vulkan";
		case ERHIBackend::Metal:  return "Metal";
		case ERHIBackend::OpenGL: return "OpenGL";
		case ERHIBackend::WebGPU: return "WebGPU";
		case ERHIBackend::Null:   return "Null";
		default:                  return "Unknown";
		}
	}

	ERHIBackend RHIBackendRegistry::ResolvePreferredBackend(const char* commandLine) const
	{
		if (commandLine && commandLine[0])
		{
			std::string arg = ExtractRendererArg(commandLine);
			if (!arg.empty())
			{
				ERHIBackend parsed = ParseBackendName(arg.c_str());
				if (parsed != ERHIBackend::Auto)
					return parsed;
			}
		}

		if (m_preferredBackend != ERHIBackend::Auto)
			return m_preferredBackend;

		const char* envVal = getenv("PARA_RENDERER");
		if (envVal && envVal[0])
		{
			ERHIBackend parsed = ParseBackendName(envVal);
			if (parsed != ERHIBackend::Auto)
				return parsed;
		}

#ifdef _WIN32
		// The Windows host checks for an automatic launch before consulting
		// saved driver recovery. A standalone WARP flag is an explicit choice
		// even without --renderer. Actual recovery restarts still lock D3D11.
		if (commandLine && *commandLine)
		{
			RenderConfiguration requested;
			ConfigureWindowsSelection(requested, commandLine, false);
			if (requested.adapterPolicy == ERHIAdapterPolicy::SoftwareOnly)
				return requested.preferredBackend;
		}
#endif
		return ERHIBackend::Auto;
	}

	void RHIBackendRegistry::ConfigureWindowsSelection(RenderConfiguration& cfg, const char* commandLine, bool recovery)
	{
		if (cfg.preferredBackend == ERHIBackend::Null)
		{
			cfg.allowBackendFallback = false;
			return;
		}
		if (recovery)
		{
			cfg.preferredBackend = ERHIBackend::D3D11;
			cfg.allowBackendFallback = false;
			cfg.allowSoftwareFallback = false;
			cfg.adapterPolicy = ERHIAdapterPolicy::HardwareOnly;
			return;
		}
		cfg.adapterPolicy = ERHIAdapterPolicy::HardwareFirst;
		std::istringstream args(commandLine ? commandLine : "");
		for (std::string flag; args >> flag;)
		{
			ERHIBackend warp;
			if (flag == "--d3d11-warp" || flag == "-d3d11-warp")
				warp = ERHIBackend::D3D11;
			else if (flag == "--d3d12-warp" || flag == "-d3d12-warp")
				warp = ERHIBackend::D3D12;
			else
				continue;
			if (cfg.preferredBackend == ERHIBackend::Auto || cfg.preferredBackend == warp)
			{
				cfg.preferredBackend = warp;
				cfg.allowBackendFallback = false;
				cfg.adapterPolicy = ERHIAdapterPolicy::SoftwareOnly;
				break;
			}
		}
	}

	IRenderContext* RHIBackendRegistry::CreateBackendContext(ERHIBackend backend)
	{
		return new RHIDispatchRenderContext(backend);
	}

#ifdef PARA_RHI_MULTI_BACKEND
	IRenderContext* IRenderContext::Create()
	{
		return RHIBackendRegistry::GetInstance().CreateBackendContext(ERHIBackend::Auto);
	}

	IRenderContext* IRenderContext::Create(ERHIBackend backend)
	{
		return RHIBackendRegistry::GetInstance().CreateBackendContext(backend);
	}
#endif
}
