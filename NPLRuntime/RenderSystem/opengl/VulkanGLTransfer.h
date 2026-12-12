#pragma once

#include <vulkan/vulkan_raii.hpp>
#include <glad/glad.h>
#include <SDL_video.h>
#include <SDL_opengl_glext.h>
#include <cstring>
#include <stdexcept>

namespace ParaEngine
{
// One device-local allocation is both a GL pixel buffer and a Vulkan transfer
// and storage buffer. GL provides inputs and consumes reflections on the GPU.
// Ownership alternates at binary semaphores.
class VulkanGLTransfer
{
    static constexpr auto memoryFd = vk::ExternalMemoryHandleTypeFlagBits::eOpaqueFd;
    static constexpr auto semaphoreFd = vk::ExternalSemaphoreHandleTypeFlagBits::eOpaqueFd;
    static constexpr auto usage = vk::BufferUsageFlagBits::eTransferSrc | vk::BufferUsageFlagBits::eStorageBuffer;
    SDL_GLContext context = SDL_GL_GetCurrentContext();

    template<class T> static T load(const char* name)
    {
        return reinterpret_cast<T>(SDL_GL_GetProcAddress(name));
    }

    PFNGLCREATEMEMORYOBJECTSEXTPROC createMemory = load<decltype(createMemory)>("glCreateMemoryObjectsEXT");
    PFNGLDELETEMEMORYOBJECTSEXTPROC deleteMemory = load<decltype(deleteMemory)>("glDeleteMemoryObjectsEXT");
    PFNGLMEMORYOBJECTPARAMETERIVEXTPROC parameter = load<decltype(parameter)>("glMemoryObjectParameterivEXT");
    PFNGLIMPORTMEMORYFDEXTPROC importMemory = load<decltype(importMemory)>("glImportMemoryFdEXT");
    PFNGLBUFFERSTORAGEMEMEXTPROC storage = load<decltype(storage)>("glBufferStorageMemEXT");
    PFNGLGENSEMAPHORESEXTPROC createSync = load<decltype(createSync)>("glGenSemaphoresEXT");
    PFNGLDELETESEMAPHORESEXTPROC deleteSync = load<decltype(deleteSync)>("glDeleteSemaphoresEXT");
    PFNGLIMPORTSEMAPHOREFDEXTPROC importSync = load<decltype(importSync)>("glImportSemaphoreFdEXT");
    PFNGLSIGNALSEMAPHOREEXTPROC signal = load<decltype(signal)>("glSignalSemaphoreEXT");
    PFNGLWAITSEMAPHOREEXTPROC wait = load<decltype(wait)>("glWaitSemaphoreEXT");

    vk::raii::DeviceMemory memory{nullptr};
    vk::raii::Buffer buffer{nullptr};
    vk::raii::Semaphore ready{nullptr}, done{nullptr};
    GLuint pbo = 0, object = 0, sync[2]{};
    vk::DeviceSize capacity = 0;
    uint32_t family = 0;
    vk::PhysicalDeviceMemoryProperties properties;

    static void check()
    {
        if (glGetError() != GL_NO_ERROR)
            throw std::runtime_error("GL external object import failed");
    }

    void release()
    {
        if (pbo) glDeleteBuffers(1, &pbo);
        if (object) deleteMemory(1, &object);
        pbo = object = 0;
        buffer.clear();
        memory.clear();
        capacity = 0;
    }

public:
    ~VulkanGLTransfer()
    {
        if (context && SDL_GL_GetCurrentContext() == context)
        {
            release();
            if (sync[0]) deleteSync(2, sync);
        }
    }

    bool supported(const vk::raii::PhysicalDevice& gpu) const
    {
        if (!context || !createMemory || !deleteMemory || !parameter || !importMemory || !storage ||
            !createSync || !deleteSync || !importSync || !signal || !wait ||
            !SDL_GL_ExtensionSupported("GL_EXT_memory_object_fd") || !SDL_GL_ExtensionSupported("GL_EXT_semaphore_fd"))
            return false;
        auto uuid = load<PFNGLGETUNSIGNEDBYTEI_VEXTPROC>("glGetUnsignedBytei_vEXT");
        auto driver = load<PFNGLGETUNSIGNEDBYTEVEXTPROC>("glGetUnsignedBytevEXT");
        if (!uuid || !driver) return false;
        auto props = gpu.getProperties2<vk::PhysicalDeviceProperties2, vk::PhysicalDeviceIDProperties>();
        const auto& id = props.get<vk::PhysicalDeviceIDProperties>();
        GLubyte deviceID[VK_UUID_SIZE]{}, driverID[VK_UUID_SIZE]{};
        uuid(GL_DEVICE_UUID_EXT, 0, deviceID);
        driver(GL_DRIVER_UUID_EXT, driverID);
        if (std::memcmp(deviceID, id.deviceUUID.data(), VK_UUID_SIZE) ||
            std::memcmp(driverID, id.driverUUID.data(), VK_UUID_SIZE)) return false;

        bool mem = false, sem = false;
        for (const auto& ext : gpu.enumerateDeviceExtensionProperties())
        {
            mem |= !std::strcmp(ext.extensionName.data(), VK_KHR_EXTERNAL_MEMORY_FD_EXTENSION_NAME);
            sem |= !std::strcmp(ext.extensionName.data(), VK_KHR_EXTERNAL_SEMAPHORE_FD_EXTENSION_NAME);
        }
        return mem && sem &&
            bool(gpu.getExternalBufferProperties({{}, usage, memoryFd}).externalMemoryProperties.externalMemoryFeatures &
                vk::ExternalMemoryFeatureFlagBits::eExportable) &&
            bool(gpu.getExternalSemaphoreProperties(vk::PhysicalDeviceExternalSemaphoreInfo(semaphoreFd)).externalSemaphoreFeatures &
                vk::ExternalSemaphoreFeatureFlagBits::eExportable);
    }

    void initialize(const vk::raii::Device& device, uint32_t queueFamily, vk::PhysicalDeviceMemoryProperties types)
    {
        family = queueFamily;
        properties = types;
        vk::ExportSemaphoreCreateInfo share(semaphoreFd);
        vk::SemaphoreCreateInfo info({}, &share);
        ready = vk::raii::Semaphore(device, info);
        done = vk::raii::Semaphore(device, info);
        createSync(2, sync);
        check();
        importSync(sync[0], GL_HANDLE_TYPE_OPAQUE_FD_EXT, device.getSemaphoreFdKHR({*ready, semaphoreFd}));
        check();
        importSync(sync[1], GL_HANDLE_TYPE_OPAQUE_FD_EXT, device.getSemaphoreFdKHR({*done, semaphoreFd}));
        check();
    }

    // Return true only when a fresh allocation needs to be primed.
    bool prepare(const vk::raii::Device& device, vk::DeviceSize size)
    {
        if (size > capacity)
        {
            release();
            vk::ExternalMemoryBufferCreateInfo external(memoryFd);
            vk::BufferCreateInfo info({}, size, usage);
            buffer = vk::raii::Buffer(device, info.setPNext(&external));
            const auto req = buffer.getMemoryRequirements();
            uint32_t index = 0;
            for (; index < properties.memoryTypeCount; ++index)
                if ((req.memoryTypeBits & (1u << index)) &&
                    (properties.memoryTypes[index].propertyFlags & vk::MemoryPropertyFlagBits::eDeviceLocal)) break;
            if (index == properties.memoryTypeCount) throw std::runtime_error("no exportable device memory");
            vk::MemoryDedicatedAllocateInfo dedicated({}, *buffer);
            vk::ExportMemoryAllocateInfo share(memoryFd, &dedicated);
            memory = vk::raii::DeviceMemory(device, vk::MemoryAllocateInfo(req.size, index, &share));
            buffer.bindMemory(*memory, 0);
            createMemory(1, &object);
            const GLint yes = GL_TRUE;
            parameter(object, GL_DEDICATED_MEMORY_OBJECT_EXT, &yes);
            check();
            importMemory(object, req.size, GL_HANDLE_TYPE_OPAQUE_FD_EXT, device.getMemoryFdKHR({*memory, memoryFd}));
            check();
            glGenBuffers(1, &pbo);
            glBindBuffer(GL_PIXEL_PACK_BUFFER, pbo);
            storage(GL_PIXEL_PACK_BUFFER, size, object, 0);
            check();
            capacity = size;
            return true;
        }
        glBindBuffer(GL_PIXEL_PACK_BUFFER, pbo);
        return false;
    }

    vk::Buffer handle() const { return *buffer; }

    void barrier(const vk::raii::CommandBuffer& cmd, bool acquire)
    {
        using Stage = vk::PipelineStageFlagBits;
        const auto access = vk::AccessFlagBits::eTransferRead | vk::AccessFlagBits::eShaderWrite;
        vk::BufferMemoryBarrier b({}, {}, VK_QUEUE_FAMILY_EXTERNAL, family, *buffer, 0, VK_WHOLE_SIZE);
        if (acquire) b.dstAccessMask = access;
        else b.setSrcAccessMask(access).setSrcQueueFamilyIndex(family).setDstQueueFamilyIndex(VK_QUEUE_FAMILY_EXTERNAL);
        cmd.pipelineBarrier(Stage::eAllCommands, Stage::eAllCommands, {}, {}, b, {});
    }

    void submit(const vk::raii::Queue& queue, vk::SubmitInfo& submission, vk::Fence fence)
    {
        signal(sync[0], 1, &pbo, 0, nullptr, nullptr);
        glFlush();
        const vk::PipelineStageFlags stages = vk::PipelineStageFlagBits::eAllCommands;
        submission.setWaitSemaphores(*ready).setWaitDstStageMask(stages).setSignalSemaphores(*done);
        queue.submit(submission, fence);
        wait(sync[1], 1, &pbo, 0, nullptr, nullptr);
        glBindBuffer(GL_PIXEL_UNPACK_BUFFER, pbo);
    }
};
}
