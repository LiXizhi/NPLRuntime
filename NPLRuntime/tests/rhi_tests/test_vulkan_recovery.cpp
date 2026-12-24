#include "ParaEngine.h"
#include "vulkan/RenderContextVulkan.h"
#include "vulkan/RenderDeviceVulkan.h"
#include "test_vulkan_window.h"
#include <cstdio>
#include <memory>

using namespace ParaEngine;

namespace
{
	// Patch only this test device. Preserve real semaphore consumption for
	// present faults and avoid ever waiting on a deliberately unsignaled fence.
	enum class Fault { None, OutdatedAcquire, OutdatedPresent, SuboptimalAcquire,
		SuboptimalPresent, Rebuild, AcquireLost, PresentLost, End, Reset, Submit,
		SyncSubmit, WaitLost, WaitTimeout, IdleLost, AcquireTimeout, ResetSameSize,
		Minimized, OutdatedRebuild, ImageListLost, MapLost, MapFailed };
	VulkanDispatch driver;
	Fault fault;
	unsigned submits, waits, resets, presents, acquisitions, rebuilds;
	bool failedSubmit;

	VkResult VKAPI_CALL Acquire(VkDevice device, VkSwapchainKHR swapchain, uint64_t timeout,
		VkSemaphore sem, VkFence fence, uint32_t* index)
	{
		++acquisitions;
		if (fault == Fault::AcquireLost) return VK_ERROR_DEVICE_LOST;
		if (fault == Fault::AcquireTimeout) return VK_TIMEOUT;
		if ((fault == Fault::OutdatedAcquire || fault == Fault::Rebuild || fault == Fault::Minimized ||
			fault == Fault::OutdatedRebuild || fault == Fault::ImageListLost) && acquisitions == 1)
			return VK_ERROR_OUT_OF_DATE_KHR;
		const auto result = driver.vkAcquireNextImageKHR(device, swapchain, timeout, sem, fence, index);
		return result == VK_SUCCESS && fault == Fault::SuboptimalAcquire ? VK_SUBOPTIMAL_KHR : result;
	}

	VkResult VKAPI_CALL Recreate(VkDevice device, const VkSwapchainCreateInfoKHR* info,
		const void* alloc, VkSwapchainKHR* chain)
	{
		++rebuilds;
		if (fault == Fault::Rebuild) return VK_ERROR_DEVICE_LOST;
		if (fault == Fault::OutdatedRebuild) return VK_ERROR_OUT_OF_DATE_KHR;
		return driver.vkCreateSwapchainKHR(device, info, alloc, chain);
	}

	VkResult VKAPI_CALL Capabilities(VkPhysicalDevice gpu, VkSurfaceKHR surface, VkSurfaceCapabilitiesKHR* caps)
	{
		const auto result = driver.vkGetPhysicalDeviceSurfaceCapabilitiesKHR(gpu, surface, caps);
		if (result == VK_SUCCESS && fault == Fault::Minimized)
			caps->currentExtent = {0, 0};
		return result;
	}

	VkResult VKAPI_CALL Images(VkDevice device, VkSwapchainKHR chain, uint32_t* count, VkImage* images)
	{
		if (fault == Fault::ImageListLost && images) return VK_ERROR_DEVICE_LOST;
		return driver.vkGetSwapchainImagesKHR(device, chain, count, images);
	}

	VkResult VKAPI_CALL Map(VkDevice device, VkDeviceMemory memory, VkDeviceSize offset, VkDeviceSize size,
		VkFlags flags, void** result)
	{
		if (fault == Fault::MapLost) return VK_ERROR_DEVICE_LOST;
		if (fault == Fault::MapFailed) return VK_ERROR_MEMORY_MAP_FAILED;
		return driver.vkMapMemory(device, memory, offset, size, flags, result);
	}

	VkResult VKAPI_CALL Submit(VkQueue queue, uint32_t count, const VkSubmitInfo* info, VkFence fence)
	{
		++submits;
		if (fault == Fault::Submit || fault == Fault::SyncSubmit)
		{
			failedSubmit = true;
			return fault == Fault::Submit ? VK_ERROR_DEVICE_LOST : VK_ERROR_OUT_OF_DEVICE_MEMORY;
		}
		return driver.vkQueueSubmit(queue, count, info, fence);
	}

	VkResult VKAPI_CALL Wait(VkDevice device, uint32_t count, const VkFence* fences, VkBool32 all, uint64_t timeout)
	{
		++waits;
		if (failedSubmit || fault == Fault::WaitLost) return VK_ERROR_DEVICE_LOST;
		if (timeout == UINT64_MAX || fault == Fault::WaitTimeout) return VK_TIMEOUT;
		return driver.vkWaitForFences(device, count, fences, all, timeout);
	}

	VkResult VKAPI_CALL End(VkCommandBuffer cmd)
	{
		return fault == Fault::End ? VK_ERROR_DEVICE_LOST : driver.vkEndCommandBuffer(cmd);
	}

	VkResult VKAPI_CALL Reset(VkDevice device, uint32_t count, const VkFence* fences)
	{
		++resets;
		return fault == Fault::Reset ? VK_ERROR_DEVICE_LOST : driver.vkResetFences(device, count, fences);
	}

	VkResult VKAPI_CALL Present(VkQueue queue, const VkPresentInfoKHR* info)
	{
		++presents;
		const auto result = driver.vkQueuePresentKHR(queue, info);
		if (result != VK_SUCCESS) return result;
		if (fault == Fault::OutdatedPresent) return VK_ERROR_OUT_OF_DATE_KHR;
		if (fault == Fault::SuboptimalPresent) return VK_SUBOPTIMAL_KHR;
		if (fault == Fault::PresentLost) return VK_ERROR_DEVICE_LOST;
		return result;
	}

	VkResult VKAPI_CALL Idle(VkQueue queue)
	{
		return fault == Fault::IdleLost ? VK_ERROR_DEVICE_LOST : driver.vkQueueWaitIdle(queue);
	}

	bool ClearFrame(RenderDeviceVulkan& device)
	{
		return device.BeginScene() && device.SetClearColor(Color4f(0, 1, 0, 1)) &&
			device.Clear(true, true, false) && device.EndScene();
	}

	bool Test(RenderDeviceVulkan& device, Fault scenario)
	{
		auto& vk = const_cast<VulkanDispatch&>(device.GetVK());
		driver = vk;
		submits = waits = resets = presents = acquisitions = rebuilds = 0;
		failedSubmit = false;
		fault = scenario;
		vk.vkAcquireNextImageKHR = Acquire;
		vk.vkCreateSwapchainKHR = Recreate;
		vk.vkQueueSubmit = Submit;
		vk.vkWaitForFences = Wait;
		vk.vkEndCommandBuffer = End;
		vk.vkResetFences = Reset;
		vk.vkQueuePresentKHR = Present;
		vk.vkQueueWaitIdle = Idle;
		vk.vkGetPhysicalDeviceSurfaceCapabilitiesKHR = Capabilities;
		vk.vkGetSwapchainImagesKHR = Images;
		vk.vkMapMemory = Map;

		const uint32_t width = device.GetBackBufferWidth(), height = device.GetBackBufferHeight();
		const auto serial = device.GetRecordingSerial();
		if (!device.ResizeSwapChain(width, height, true) || rebuilds != 0) return false;
		unsigned char pixel[4] = { 7, 7, 7, 7 };
		if (scenario == Fault::ResetSameSize)
		{
			// Invalid bounds leave the acquired semaphore pending with no copy.
			if (device.ReadPixels(int(width), 0, 1, 1, pixel) || acquisitions != 1 || submits) return false;
			RenderContextVulkan context;
			RenderConfiguration cfg;
			cfg.screenWidth = width;
			cfg.screenHeight = height;
			return context.ResetDevice(&device, cfg) && rebuilds == 1 && submits == 1 &&
				ClearFrame(device) && device.Present();
		}
		if (scenario == Fault::AcquireTimeout || scenario == Fault::Minimized || scenario == Fault::OutdatedRebuild)
		{
			if (device.Present() || !device.CheckDeviceError() || acquisitions != 1 || submits) return false;
			if (rebuilds != (scenario == Fault::OutdatedRebuild ? 1u : 0u)) return false;
			fault = Fault::None;
			return ClearFrame(device) && device.Present();
		}
		if (scenario == Fault::IdleLost)
		{
			if (device.ExecuteAndSyncGPU()) return false;
		}
		else if (scenario == Fault::AcquireLost || scenario == Fault::Rebuild || scenario == Fault::ImageListLost)
		{
			if (device.Present() || submits || rebuilds != (scenario == Fault::AcquireLost ? 0u : 1u)) return false;
		}
		else
		{
			// Simulate pre-draw uploads. An out-of-date acquire must not end
			// their command buffer and silently invalidate the upload pages.
			if (!device.EnsureRecording() || !ClearFrame(device) || device.GetRecordingSerial() != serial)
				return false;
			if (scenario == Fault::MapLost || scenario == Fault::MapFailed)
			{
				if (device.ReadPixels(0, 0, 1, 1, pixel) || pixel[0] != 7 || submits != 1 || waits != 1) return false;
				if (scenario == Fault::MapFailed)
				{
					fault = Fault::None;
					return device.CheckDeviceError() && device.Present() && ClearFrame(device) && device.Present();
				}
			}
			else if (scenario == Fault::SyncSubmit || scenario == Fault::WaitLost || scenario == Fault::WaitTimeout)
			{
				if (device.ReadPixels(0, 0, 1, 1, pixel) || pixel[0] != 7 || submits != 1 || presents ||
					waits != (scenario == Fault::SyncSubmit ? 0u : 1u)) return false;
			}
			else if (scenario == Fault::Submit || scenario == Fault::End || scenario == Fault::Reset || scenario == Fault::PresentLost)
			{
				if (device.Present() || waits || resets != (scenario == Fault::End ? 0u : 1u) ||
					submits != (scenario == Fault::Submit || scenario == Fault::PresentLost ? 1u : 0u) ||
					presents != (scenario == Fault::PresentLost ? 1u : 0u)) return false;
			}
			else
			{
				if (!device.Present() || rebuilds != 1 || acquisitions != (scenario == Fault::OutdatedAcquire ? 2u : 1u) ||
					device.GetBackBufferWidth() != width || device.GetBackBufferHeight() != height) return false;
				fault = Fault::None;
				return ClearFrame(device) && device.ReadPixels(0, 0, 1, 1, pixel) &&
					pixel[0] == 0 && pixel[1] == 255 && pixel[2] == 0 && pixel[3] == 255 &&
					device.Present() && device.CheckDeviceError() && rebuilds == 1;
			}
		}

		// No waiting, retry or serial advance on an unsubmitted command buffer,
		// even if subsequent driver entry points would now work.
		if ((!submits || failedSubmit) && device.GetRecordingSerial() != serial) return false;
		const unsigned calls = submits + waits + acquisitions + presents;
		fault = Fault::None;
		device.Flush();
		return !device.CheckDeviceError() && !device.BeginScene() && !device.EnsureRecording() &&
			!device.SetShaderConstants(pixel, sizeof(pixel), nullptr, 0) &&
			!device.Present() && !device.ResizeSwapChain(width, height, true) &&
			calls == submits + waits + acquisitions + presents;
	}
}

static int RunScenarios()
{
	const struct { Fault fault; const char* name; } scenarios[] = {
		{Fault::OutdatedAcquire, "same-size acquire"}, {Fault::OutdatedPresent, "same-size present"},
		{Fault::SuboptimalAcquire, "suboptimal acquire"}, {Fault::SuboptimalPresent, "suboptimal present"},
		{Fault::AcquireTimeout, "acquire timeout"}, {Fault::Rebuild, "failed rebuild"},
		{Fault::ResetSameSize, "explicit same-size reset"}, {Fault::Minimized, "minimize and restore"},
		{Fault::OutdatedRebuild, "outdated during rebuild"}, {Fault::ImageListLost, "image list device lost"},
		{Fault::MapLost, "map device lost"}, {Fault::MapFailed, "recoverable map error"},
		{Fault::End, "end command buffer"}, {Fault::Reset, "reset fence"},
		{Fault::Submit, "submit device lost"}, {Fault::SyncSubmit, "readback submit out of memory"},
		{Fault::WaitLost, "wait device lost"}, {Fault::WaitTimeout, "wait timeout"},
		{Fault::AcquireLost, "acquire device lost"}, {Fault::PresentLost, "present device lost"},
		{Fault::IdleLost, "idle device lost"}
	};
	for (const auto& test : scenarios)
	{
		std::printf("BEGIN Vulkan %s\n", test.name);
		VulkanTestWindow window;
		if (!window.hwnd) return 1;
		RenderConfiguration cfg;
		cfg.renderWindow = &window;
		cfg.screenWidth = window.width;
		cfg.screenHeight = window.height;
		cfg.adapterPolicy = ERHIAdapterPolicy::HardwareOnly;
		cfg.allowSoftwareFallback = cfg.allowBackendFallback = false;
		RenderContextVulkan context;
		std::unique_ptr<IRenderDevice> base(context.CreateDevice(cfg));
		if (!base || base->GetBackendType() != ERHIBackend::Vulkan || base->GetCaps().isSoftwareAdapter) return 1;
		auto& device = static_cast<RenderDeviceVulkan&>(*base);
		const bool ok = Test(device, test.fault);
		const_cast<VulkanDispatch&>(device.GetVK()) = driver;
		base.reset();
		std::printf("%s Vulkan %s (acquire=%u submit=%u wait=%u present=%u rebuild=%u)\n",
			ok ? "PASS" : "FAIL", test.name, acquisitions, submits, waits, presents, rebuilds);
		if (!ok) return 1;
	}
	return 0;
}

int main()
{
	std::setvbuf(stdout, nullptr, _IONBF, 0);
	VulkanDispatch runtime;
	if (!runtime.LoadGlobal()) return 77;

	// Keep the ICD loaded between cases. Repeated last-instance teardown
	// raced a driver worker thread on Windows. Each case still creates and
	// destroys its own engine instance, surface, device and swapchain.
	VkInstanceCreateInfo info = {};
	info.sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO;
	VkInstance lifetime = VK_NULL_HANDLE;
	if (runtime.vkCreateInstance(&info, nullptr, &lifetime) != VK_SUCCESS || !lifetime) return 1;
	const auto destroy = reinterpret_cast<decltype(runtime.vkDestroyInstance)>(
		runtime.vkGetInstanceProcAddr(lifetime, "vkDestroyInstance"));
	if (!destroy) return 1;
	const int result = RunScenarios();
	destroy(lifetime, nullptr);
	return result;
}
