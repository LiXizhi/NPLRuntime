// Vulkan ray queries for the Linux OpenGL renderer.
#include "VulkanBlockTracer.h"
#include "VulkanGLTransfer.h"
#include "Framework/Interface/Render/RHITypes.h"
#include <vulkan/vulkan_raii.hpp>
#include <glad/glad.h>
#include <algorithm>
#include <array>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <stdexcept>
#include "BlockSky.spv.h"
#include "BlockReflection.spv.h"
#include "RealWorldReflection.spv.h"

namespace ParaEngine
{
namespace
{
namespace R = vk::raii;
using Usage = vk::BufferUsageFlagBits;
using Stage = vk::PipelineStageFlagBits;
using Access = vk::AccessFlagBits;
using Type = vk::DescriptorType;
using Property = vk::MemoryPropertyFlagBits;
using ASType = vk::AccelerationStructureTypeKHR;
constexpr auto buildInput = Usage::eAccelerationStructureBuildInputReadOnlyKHR;
constexpr auto storage = Usage::eStorageBuffer;
constexpr auto compute = vk::ShaderStageFlagBits::eCompute;
constexpr auto shaderRead = vk::ImageLayout::eShaderReadOnlyOptimal;
constexpr unsigned skins = PlayerReflectionMesh::MaxTextures;
static_assert(skins == 16 && sizeof(ReflectionVertex) == 24 && sizeof(BlockReflectionView) == 128,
    "BlockReflection.hlsl layout mismatch");

GLuint textureName(IRHITexture* texture)
{
    return texture ? GLuint(reinterpret_cast<uintptr_t>(texture->GetNativeHandle())) : 0;
}

// Restore the actual binding without disturbing the renderer's texture cache.
struct PixelTransfer
{
    static constexpr GLenum fields[] = {
        GL_PACK_ALIGNMENT, GL_UNPACK_ALIGNMENT, GL_PACK_ROW_LENGTH, GL_UNPACK_ROW_LENGTH,
        GL_PACK_SKIP_ROWS, GL_UNPACK_SKIP_ROWS, GL_PACK_SKIP_PIXELS, GL_UNPACK_SKIP_PIXELS,
        GL_PACK_SWAP_BYTES, GL_UNPACK_SWAP_BYTES
    };
    GLint previous[sizeof(fields) / sizeof(*fields)], texture, pack, unpack;

    PixelTransfer()
    {
        glGetIntegerv(GL_TEXTURE_BINDING_2D, &texture);
        glGetIntegerv(GL_PIXEL_PACK_BUFFER_BINDING, &pack);
        glGetIntegerv(GL_PIXEL_UNPACK_BUFFER_BINDING, &unpack);
        if (pack) glBindBuffer(GL_PIXEL_PACK_BUFFER, 0);
        if (unpack) glBindBuffer(GL_PIXEL_UNPACK_BUFFER, 0);
        for (size_t i = 0; i < std::size(fields); ++i)
        {
            glGetIntegerv(fields[i], &previous[i]);
            glPixelStorei(fields[i], i < 2 ? 1 : 0);
        }
    }

    ~PixelTransfer()
    {
        glBindTexture(GL_TEXTURE_2D, texture);
        for (size_t i = 0; i < std::size(fields); ++i)
            glPixelStorei(fields[i], previous[i]);
        glBindBuffer(GL_PIXEL_PACK_BUFFER, pack);
        glBindBuffer(GL_PIXEL_UNPACK_BUFFER, unpack);
    }

    static void bind(IRHITexture* tex)
    {
        GLuint name = textureName(tex);
        if (!name || tex->IsCubeMap() || !glIsTexture(name))
            throw std::runtime_error("invalid GL texture");
        glBindTexture(GL_TEXTURE_2D, name);
        GLint w = 0, h = 0;
        glGetTexLevelParameteriv(GL_TEXTURE_2D, 0, GL_TEXTURE_WIDTH, &w);
        glGetTexLevelParameteriv(GL_TEXTURE_2D, 0, GL_TEXTURE_HEIGHT, &h);
        if (!w || !h || unsigned(w) != tex->GetWidth() || unsigned(h) != tex->GetHeight())
            throw std::runtime_error("GL texture size mismatch");
    }
};

struct Buffer
{
    R::DeviceMemory memory{nullptr};
    R::Buffer handle{nullptr};
    vk::DeviceAddress address = 0;
    vk::DeviceSize capacity = 0;
    void* mapped = nullptr;
    vk::DescriptorBufferInfo descriptor() const { return {*handle, 0, capacity}; }
};

struct Texture
{
    Buffer staging;
    vk::Format format = vk::Format::eUndefined;
    R::DeviceMemory memory{nullptr};
    R::Image image{nullptr};
    R::ImageView view{nullptr};
    uint32_t width = 0, height = 0;
    vk::DescriptorImageInfo descriptor() const { return {{}, *view, shaderRead}; }
};

struct Structure
{
    Buffer backing, scratch;
    R::AccelerationStructureKHR handle{nullptr};
};

struct Pass
{
    R::DescriptorSetLayout bindings{nullptr};
    R::PipelineLayout layout{nullptr};
    R::Pipeline pipeline{nullptr};
    R::DescriptorSet set{nullptr};
};
}

struct VulkanBlockTracer::State
{
    R::Context context;
    R::Instance instance{nullptr};
    R::Device device{nullptr};
    R::Queue queue{nullptr};
    R::CommandPool pool{nullptr};
    R::CommandBuffer cmd{nullptr};
    R::DescriptorPool descriptors{nullptr};
    R::Sampler sampler{nullptr};
    vk::PhysicalDeviceMemoryProperties memory;
    vk::DeviceSize scratchAlignment = 0;
    Pass sky, reflection;
    R::Pipeline detailReflection{nullptr};
    Buffer cubeVertices, cubeIndices, instances, atlas, result, constants;
    Buffer playerVertices, playerIndices, playerInstance;
    Structure cube, world, character, posed;
    struct Detail { Buffer vertices, surfaces; Structure geometry; };
    std::unique_ptr<Detail> detail;
    Texture frame[4], skin[skins];
    std::unique_ptr<VulkanGLTransfer> shared;
    R::Fence finished{nullptr};
    bool inFlight = false, useBC = false;
    vk::DeviceSize offset = 0;
    bool loggedSky = false;
    bool diagnostics = std::getenv("PARACRAFT_RT_STATS") != nullptr;
    unsigned frames = 0;
    using Clock = std::chrono::steady_clock;
    Clock::time_point lastSample{};
    double frameTime = 0;

    State()
    {
        vk::ApplicationInfo app("Paracraft block tracing", 1, "ParaEngine", 1, VK_API_VERSION_1_2);
        vk::InstanceCreateInfo createInfo({}, &app);
        const char* validation = "VK_LAYER_KHRONOS_validation";
        if (std::getenv("PARACRAFT_RT_VALIDATE"))
        {
            createInfo.setPEnabledLayerNames(validation);
            std::fprintf(stderr, "[BlockRT] Requesting validation for ray queries\n");
        }
        instance = R::Instance(context, createInfo);
        for (const auto& gpu : instance.enumeratePhysicalDevices())
        {
            if (gpu.getProperties().apiVersion < VK_API_VERSION_1_2) continue;
            auto features = gpu.getFeatures2<vk::PhysicalDeviceFeatures2, vk::PhysicalDeviceVulkan12Features,
                vk::PhysicalDeviceAccelerationStructureFeaturesKHR, vk::PhysicalDeviceRayQueryFeaturesKHR>();
            const auto& core = features.get<vk::PhysicalDeviceVulkan12Features>();
            if (!core.bufferDeviceAddress || !core.shaderSampledImageArrayNonUniformIndexing ||
                !features.get<vk::PhysicalDeviceAccelerationStructureFeaturesKHR>().accelerationStructure ||
                !features.get<vk::PhysicalDeviceRayQueryFeaturesKHR>().rayQuery) continue;
            const auto families = gpu.getQueueFamilyProperties();
            uint32_t family = 0;
            while (family < families.size() && !(families[family].queueFlags & vk::QueueFlagBits::eCompute)) ++family;
            if (family == families.size()) continue;

            vk::PhysicalDeviceRayQueryFeaturesKHR queries(true);
            vk::PhysicalDeviceAccelerationStructureFeaturesKHR acceleration;
            acceleration.setAccelerationStructure(true).setPNext(&queries);
            vk::PhysicalDeviceVulkan12Features enabled;
            enabled.setBufferDeviceAddress(true).setShaderSampledImageArrayNonUniformIndexing(true).setPNext(&acceleration);
            useBC = glGetCompressedTexImage && features.get<vk::PhysicalDeviceFeatures2>().features.textureCompressionBC;
            vk::PhysicalDeviceFeatures basic;
            basic.setTextureCompressionBC(useBC);
            std::vector<const char*> extensions = { "VK_KHR_acceleration_structure", "VK_KHR_ray_query", "VK_KHR_deferred_host_operations" };
            shared = std::make_unique<VulkanGLTransfer>();
            if (std::getenv("PARACRAFT_RT_STAGING") || !shared->supported(gpu)) shared.reset();
            if (shared)
            {
                extensions.push_back(VK_KHR_EXTERNAL_MEMORY_FD_EXTENSION_NAME);
                extensions.push_back(VK_KHR_EXTERNAL_SEMAPHORE_FD_EXTENSION_NAME);
            }
            float priority = 0.5f;
            vk::DeviceQueueCreateInfo qi({}, family, 1, &priority);
            vk::DeviceCreateInfo di;
            di.setPEnabledFeatures(&basic).setQueueCreateInfos(qi).setPEnabledExtensionNames(extensions).setPNext(&enabled);
            device = R::Device(gpu, di);
            memory = gpu.getMemoryProperties();
            auto props = gpu.getProperties2<vk::PhysicalDeviceProperties2, vk::PhysicalDeviceAccelerationStructurePropertiesKHR>();
            scratchAlignment = props.get<vk::PhysicalDeviceAccelerationStructurePropertiesKHR>().minAccelerationStructureScratchOffsetAlignment;
            queue = device.getQueue(family, 0);
            pool = R::CommandPool(device, vk::CommandPoolCreateInfo(vk::CommandPoolCreateFlagBits::eResetCommandBuffer, family));
            cmd = std::move(device.allocateCommandBuffers({*pool, vk::CommandBufferLevel::ePrimary, 1}).front());
            if (shared)
            {
                try
                {
                    finished = R::Fence(device, vk::FenceCreateInfo());
                    shared->initialize(device, family, memory);
                }
                catch (const std::exception& e) { fallback(e); }
            }
            createPasses();
            std::fprintf(stderr, "[BlockRT] Reflection transfer: %s, BC textures: %s\n",
                shared ? "shared GPU buffer" : "host staging", useBC ? "yes" : "no");
            std::fprintf(stderr, "[BlockRT] Vulkan ray query ready: %s\n", gpu.getProperties().deviceName.data());
            return;
        }
        throw std::runtime_error("no Vulkan 1.2 device with ray queries, acceleration structures and non-uniform textures");
    }

    void createPass(Pass& pass, std::initializer_list<vk::DescriptorSetLayoutBinding> bindings,
                    const unsigned char* bytes, size_t size)
    {
        pass.bindings = R::DescriptorSetLayout(device, vk::DescriptorSetLayoutCreateInfo({}, bindings));
        pass.set = std::move(device.allocateDescriptorSets({*descriptors, *pass.bindings}).front());
        pass.layout = R::PipelineLayout(device, vk::PipelineLayoutCreateInfo({}, *pass.bindings));
        pass.pipeline = makePipeline(pass, bytes, size);
    }

    R::Pipeline makePipeline(const Pass& pass, const unsigned char* bytes, size_t size)
    {
        std::vector<uint32_t> words(size / 4);
        std::memcpy(words.data(), bytes, size);
        R::ShaderModule shader(device, vk::ShaderModuleCreateInfo({}, size, words.data()));
        vk::PipelineShaderStageCreateInfo stage({}, compute, *shader, "main");
        return R::Pipeline(device, nullptr, vk::ComputePipelineCreateInfo({}, stage, *pass.layout));
    }

    void createPasses()
    {
        vk::DescriptorPoolSize sizes[] = {
            {Type::eAccelerationStructureKHR, 3}, {Type::eStorageBuffer, 5}, {Type::eUniformBuffer, 1},
            {Type::eSampledImage, 4 + skins}, {Type::eSampler, 1}
        };
        descriptors = R::DescriptorPool(device, vk::DescriptorPoolCreateInfo(vk::DescriptorPoolCreateFlagBits::eFreeDescriptorSet, 2, sizes));
        sampler = R::Sampler(device, vk::SamplerCreateInfo({}, vk::Filter::eLinear, vk::Filter::eLinear));
        createPass(sky, {
            {0, Type::eAccelerationStructureKHR, 1, compute}, {1, Type::eStorageBuffer, 1, compute}
        }, BlockSkySpirv, sizeof(BlockSkySpirv));
        createPass(reflection, {
            {0, Type::eAccelerationStructureKHR, 1, compute},
            {1, Type::eSampledImage, 1, compute}, {2, Type::eSampledImage, 1, compute},
            {3, Type::eSampledImage, 1, compute}, {4, Type::eSampledImage, 1, compute},
            {5, Type::eAccelerationStructureKHR, 1, compute},
            {6, Type::eStorageBuffer, 1, compute}, {7, Type::eStorageBuffer, 1, compute},
            {8, Type::eSampledImage, skins, compute}, {24, Type::eSampler, 1, compute},
            {25, Type::eStorageBuffer, 1, compute}, {26, Type::eUniformBuffer, 1, compute},
            {27, Type::eStorageBuffer, 1, compute}
        }, BlockReflectionSpirv, sizeof(BlockReflectionSpirv));
    }

    R::DeviceMemory allocate(vk::MemoryRequirements req, bool host, bool address)
    {
        vk::MemoryPropertyFlags flags = host ? Property::eHostVisible | Property::eHostCoherent : Property::eDeviceLocal;
        vk::MemoryAllocateFlagsInfo extra(vk::MemoryAllocateFlagBits::eDeviceAddress);
        // The GL driver also reads the mapped memory on the CPU. On discrete
        // GPUs the first coherent type is often uncached write-combined memory.
        for (int preferCached = host ? 1 : 0; preferCached >= 0; --preferCached)
        {
            auto required = preferCached ? flags | Property::eHostCached : flags;
            for (uint32_t i = 0; i < memory.memoryTypeCount; ++i)
            {
                if ((req.memoryTypeBits & (1u << i)) && (memory.memoryTypes[i].propertyFlags & required) == required)
                    return R::DeviceMemory(device, vk::MemoryAllocateInfo(req.size, i, address ? &extra : nullptr));
            }
        }
        throw std::runtime_error("no matching Vulkan memory type");
    }

    // Slots have fixed usage and grow only on resize or larger geometry.
    void ensure(Buffer& b, vk::DeviceSize size, vk::BufferUsageFlags usage, bool host = true)
    {
        if (size <= b.capacity) return;
        bool address = bool(usage & (buildInput | Usage::eShaderDeviceAddress));
        if (address) usage |= Usage::eShaderDeviceAddress;
        b.handle = R::Buffer(device, vk::BufferCreateInfo({}, size, usage));
        b.memory = allocate(b.handle.getMemoryRequirements(), host, address);
        b.handle.bindMemory(*b.memory, 0);
        if (address) b.address = device.getBufferAddress({*b.handle});
        if (host) b.mapped = b.memory.mapMemory(0, size);
        b.capacity = size;
    }

    ~State()
    {
        // Do not destroy a pending command buffer during shutdown or error recovery.
        if (inFlight)
        {
            try { queue.waitIdle(); } catch (const vk::SystemError&) {}
        }
    }

    void fallback(const std::exception& e)
    {
        std::fprintf(stderr, "[BlockRT] Using host staging: %s\n", e.what());
        shared.reset();
        glBindBuffer(GL_PIXEL_PACK_BUFFER, 0);
    }

    void begin()
    {
        // Do not overwrite the command buffer, descriptors or player pose
        // while an earlier asynchronous reflection dispatch is using them.
        if (inFlight)
        {
            if (device.waitForFences(*finished, true, UINT64_MAX) != vk::Result::eSuccess)
                throw std::runtime_error("ray query submission timed out");
            device.resetFences(*finished);
            inFlight = false;
        }
        cmd.reset();
        cmd.begin(vk::CommandBufferBeginInfo(vk::CommandBufferUsageFlagBits::eOneTimeSubmit));
    }

    void dispatch(const Pass& pass, unsigned x, unsigned y, unsigned z)
    {
        const bool useDetail = &pass == &reflection && detail;
        cmd.bindPipeline(vk::PipelineBindPoint::eCompute, useDetail ? *detailReflection : *pass.pipeline);
        cmd.bindDescriptorSets(vk::PipelineBindPoint::eCompute, *pass.layout, 0, *pass.set, {});
        cmd.dispatch(x, y, z);
        const bool external = shared && &pass == &reflection;
        if (external) shared->barrier(cmd, false);
        else cmd.pipelineBarrier(Stage::eComputeShader, Stage::eHost, {},
            vk::MemoryBarrier(Access::eShaderWrite, Access::eHostRead), {}, {});
        cmd.end();
        vk::SubmitInfo submission;
        submission.setCommandBuffers(*cmd);
        if (external)
        {
            shared->submit(queue, submission, *finished);
            inFlight = true;
        }
        else
        {
            queue.submit(submission);
            queue.waitIdle();
        }
    }

    vk::DeviceAddress build(Structure& dst, ASType type, const vk::AccelerationStructureGeometryKHR& geometry, uint32_t count)
    {
        vk::AccelerationStructureBuildGeometryInfoKHR info;
        info.setType(type).setGeometries(geometry);
        auto sizes = device.getAccelerationStructureBuildSizesKHR(vk::AccelerationStructureBuildTypeKHR::eDevice, info, count);
        if (sizes.accelerationStructureSize > dst.backing.capacity)
        {
            dst.handle.clear();
            ensure(dst.backing, sizes.accelerationStructureSize, Usage::eAccelerationStructureStorageKHR, false);
            dst.handle = R::AccelerationStructureKHR(device,
                vk::AccelerationStructureCreateInfoKHR({}, *dst.backing.handle, 0, dst.backing.capacity, type));
        }
        ensure(dst.scratch, sizes.buildScratchSize + scratchAlignment, storage | Usage::eShaderDeviceAddress, false);
        info.dstAccelerationStructure = *dst.handle;
        info.scratchData.deviceAddress = (dst.scratch.address + scratchAlignment - 1) & ~(scratchAlignment - 1);
        vk::AccelerationStructureBuildRangeInfoKHR range(count);
        const auto* pRange = &range;
        cmd.buildAccelerationStructuresKHR(info, pRange);
        cmd.pipelineBarrier(Stage::eAccelerationStructureBuildKHR, Stage::eAccelerationStructureBuildKHR | Stage::eComputeShader,
            {}, vk::MemoryBarrier(Access::eAccelerationStructureWriteKHR, Access::eAccelerationStructureReadKHR), {}, {});
        return device.getAccelerationStructureAddressKHR({*dst.handle});
    }

    vk::DeviceAddress triangles(Structure& dst, Buffer& vertices, const Buffer* indices, uint32_t stride,
                                uint32_t vertexCount, uint32_t triangleCount, bool opaque)
    {
        vk::AccelerationStructureGeometryTrianglesDataKHR tri;
        tri.vertexFormat = vk::Format::eR32G32B32Sfloat;
        tri.vertexData.deviceAddress = vertices.address;
        tri.vertexStride = stride;
        tri.maxVertex = vertexCount - 1;
        tri.indexType = indices ? vk::IndexType::eUint32 : vk::IndexType::eNoneKHR;
        tri.indexData.deviceAddress = indices ? indices->address : 0;
        vk::AccelerationStructureGeometryKHR geometry;
        geometry.geometryType = vk::GeometryTypeKHR::eTriangles;
        geometry.geometry.triangles = tri;
        if (opaque) geometry.flags = vk::GeometryFlagBitsKHR::eOpaque;
        return build(dst, ASType::eBottomLevel, geometry, triangleCount);
    }

    void topLevel(Structure& dst, Buffer& input, uint32_t count)
    {
        vk::AccelerationStructureGeometryInstancesDataKHR data;
        data.data.deviceAddress = input.address;
        vk::AccelerationStructureGeometryKHR geometry;
        geometry.geometryType = vk::GeometryTypeKHR::eInstances;
        geometry.geometry.instances = data;
        build(dst, ASType::eTopLevel, geometry, count);
    }

    void traceSky(const std::vector<BlockSkySpan>& spans, IRHITexture* target, const std::vector<BlockRayQuad>& quads)
    {
        PixelTransfer transfer;
        PixelTransfer::bind(target);
        begin();
        if (!*cube.handle)
        {
            // Match the primitive pairs used to select faceNormals in BlockReflection.
            static constexpr float vertices[][3] = {
                {0,0,0},{1,0,0},{0,1,0},{1,1,0},{0,0,1},{1,0,1},{0,1,1},{1,1,1}
            };
            static constexpr uint32_t indices[] = {
                0,2,1,1,2,3, 4,5,6,5,7,6, 0,4,2,2,4,6,
                1,3,5,3,7,5, 0,1,4,1,5,4, 2,6,3,3,6,7
            };
            ensure(cubeVertices, sizeof(vertices), buildInput);
            ensure(cubeIndices, sizeof(indices), buildInput);
            std::memcpy(cubeVertices.mapped, vertices, sizeof(vertices));
            std::memcpy(cubeIndices.mapped, indices, sizeof(indices));
            triangles(cube, cubeVertices, &cubeIndices, sizeof(vertices[0]), 8, 12, true);
        }
        auto cubeAddress = device.getAccelerationStructureAddressKHR({*cube.handle});
        const uint32_t extra = quads.empty() ? 0 : 1;
        uint32_t count = std::max(1u, uint32_t(spans.size()) + extra);
        using Instance = vk::AccelerationStructureInstanceKHR;
        ensure(instances, count * sizeof(Instance), buildInput);
        std::vector<Instance> records(count);
        if (quads.empty())
            detail.reset();
        else
        {
            if (!*detailReflection)
                detailReflection = makePipeline(reflection, RealWorldReflectionSpirv, sizeof(RealWorldReflectionSpirv));
            if (!detail) detail = std::make_unique<Detail>();
            // Grouping by material produced overlapping acceleration structures
            // and a barrier per material. One triangle list keeps the input
            // order for the hit shader, including when the atlas moves.
            const auto n = uint32_t(quads.size()) * BlockRayQuad::VertexCount;
            ensure(detail->vertices, quads.size() * BlockRayQuad::VertexBytes, buildInput);
            ensure(detail->surfaces, quads.size() * sizeof(uint32_t), storage);
            BlockRayQuad::WriteTriangles(quads, detail->vertices.mapped, detail->surfaces.mapped);
            auto& item = records.back();
            auto& m = item.transform.matrix;
            m[0][0] = m[1][1] = m[2][2] = 1;
            item.instanceShaderBindingTableRecordOffset = BlockRayQuad::InstanceTag;
            item.mask = 255;
            item.accelerationStructureReference = triangles(detail->geometry, detail->vertices, nullptr,
                3 * sizeof(float), n, n / 3, true);
        }
        for (unsigned i = 0; i < count - extra; ++i)
        {
            auto& item = records[i];
            auto span = spans.empty() ? BlockSkySpan{0, 0, 0, 1, 0} : spans[i];
            auto& matrix = item.transform.matrix;
            matrix[0][0] = float(span.length);
            matrix[1][1] = matrix[2][2] = 1;
            matrix[0][3] = float(span.x);
            matrix[1][3] = float(span.y);
            matrix[2][3] = float(span.z);
            item.instanceCustomIndex = span.material & 0xffffff;
            item.instanceShaderBindingTableRecordOffset = span.material >> 24;
            item.mask = spans.empty() ? 0 : 255;
            item.accelerationStructureReference = cubeAddress;
        }
        std::memcpy(instances.mapped, records.data(), count * sizeof(Instance));
        topLevel(world, instances, count);
        ensure(atlas, AtlasWidth * AtlasHeight * sizeof(float), storage);
        vk::WriteDescriptorSetAccelerationStructureKHR scene(*world.handle);
        auto out = atlas.descriptor();
        auto surfaces = detail ? detail->surfaces.descriptor() : out;
        vk::WriteDescriptorSet writes[] = {
            {*sky.set, 0, 0, 1, Type::eAccelerationStructureKHR, nullptr, nullptr, nullptr, &scene},
            {*sky.set, 1, 0, 1, Type::eStorageBuffer, nullptr, &out},
            {*reflection.set, 27, 0, 1, Type::eStorageBuffer, nullptr, &surfaces}
        };
        device.updateDescriptorSets(writes, {});
        dispatch(sky, Side / 4, Side / 4, Side / 4);
        glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, AtlasWidth, AtlasHeight, GL_RED, GL_FLOAT, atlas.mapped);
        if (diagnostics && !loggedSky)
        {
            const float* data = static_cast<const float*>(atlas.mapped);
            auto range = std::minmax_element(data, data + AtlasWidth * AtlasHeight);
            std::fprintf(stderr, "[BlockRT] Sky: %u spans, %u probes, visibility %.4f..%.4f\n",
                unsigned(spans.size()), AtlasWidth * AtlasHeight, *range.first, *range.second);
            loggedSky = true;
        }
    }

    bool buildPlayer(const PlayerReflectionMesh* mesh, BlockReflectionView& view)
    {
        if (!mesh || mesh->vertices.empty() || mesh->indices.empty() || mesh->indices.size() != mesh->materials.size() * 3)
            return false;
        const size_t vb = mesh->vertices.size() * sizeof(ReflectionVertex);
        const size_t ib = mesh->indices.size() * sizeof(uint32_t);
        const size_t mb = mesh->materials.size() * sizeof(uint32_t);
        if (vb + ib + mb > UINT32_MAX) return false;
        ensure(playerVertices, vb, buildInput | storage);
        ensure(playerIndices, ib + mb, buildInput | storage);
        std::memcpy(playerVertices.mapped, mesh->vertices.data(), vb);
        std::memcpy(playerIndices.mapped, mesh->indices.data(), ib);
        std::memcpy(static_cast<char*>(playerIndices.mapped) + ib, mesh->materials.data(), mb);
        vk::AccelerationStructureInstanceKHR pose{};
        pose.accelerationStructureReference = triangles(character, playerVertices, &playerIndices, sizeof(ReflectionVertex),
            uint32_t(mesh->vertices.size()), uint32_t(mesh->materials.size()), false);
        pose.mask = 255;
        for (int i = 0; i < 3; ++i)
        {
            pose.transform.matrix[i][i] = view.volume[3];
            pose.transform.matrix[i][3] = -view.volume[i] * view.volume[3];
        }
        ensure(playerInstance, sizeof(pose), buildInput);
        std::memcpy(playerInstance.mapped, &pose, sizeof(pose));
        topLevel(posed, playerInstance, 1);
        view.materialByteOffset = uint32_t(ib);
        return true;
    }

    void upload(Texture& tex, IRHITexture* source, vk::Format format, GLenum channels, GLenum type, unsigned bpp)
    {
        PixelTransfer::bind(source);
        const uint32_t w = source->GetWidth(), h = source->GetHeight();
        GLint internal = 0;
        glGetTexLevelParameteriv(GL_TEXTURE_2D, 0, GL_TEXTURE_INTERNAL_FORMAT, &internal);
        if (type == GL_HALF_FLOAT && internal == GL_RGBA8)
        {
            format = vk::Format::eR8G8B8A8Unorm;
            type = GL_UNSIGNED_BYTE;
            bpp = 4;
        }
        // Preserve compressed player skins without decompressing on the CPU.
        const bool compressed = useBC && (internal == GL_COMPRESSED_RGBA_S3TC_DXT1_EXT ||
                                    internal == GL_COMPRESSED_RGBA_S3TC_DXT5_EXT);
        vk::DeviceSize size = vk::DeviceSize(w) * h * bpp;
        if (compressed)
        {
            const bool bc1 = internal == GL_COMPRESSED_RGBA_S3TC_DXT1_EXT;
            format = bc1 ? vk::Format::eBc1RgbaUnormBlock : vk::Format::eBc3UnormBlock;
            size = vk::DeviceSize((w + 3) / 4) * ((h + 3) / 4) * (bc1 ? 8 : 16);
        }
        if (!shared) ensure(tex.staging, size, Usage::eTransferSrc);
        void* dst = shared ? reinterpret_cast<void*>(offset) : tex.staging.mapped;
        if (compressed) glGetCompressedTexImage(GL_TEXTURE_2D, 0, dst);
        else glGetTexImage(GL_TEXTURE_2D, 0, channels, type, dst);
        const vk::ImageSubresourceRange range(vk::ImageAspectFlagBits::eColor, 0, 1, 0, 1);
        if (w != tex.width || h != tex.height || format != tex.format)
        {
            tex.view.clear();
            vk::ImageCreateInfo image;
            image.setImageType(vk::ImageType::e2D).setExtent(vk::Extent3D(w,h,1)).setFormat(format)
                .setMipLevels(1).setArrayLayers(1).setUsage(vk::ImageUsageFlagBits::eTransferDst | vk::ImageUsageFlagBits::eSampled);
            tex.image = R::Image(device, image);
            tex.memory = allocate(tex.image.getMemoryRequirements(), false, false);
            tex.image.bindMemory(*tex.memory, 0);
            tex.view = R::ImageView(device, vk::ImageViewCreateInfo({}, *tex.image, vk::ImageViewType::e2D, format, {}, range));
            tex.format = format;
            tex.width = w;
            tex.height = h;
        }
        // Each previous dispatch is complete. Discard the old contents even on reuse.
        vk::ImageMemoryBarrier barrier({}, Access::eTransferWrite, vk::ImageLayout::eUndefined,
            vk::ImageLayout::eTransferDstOptimal, VK_QUEUE_FAMILY_IGNORED, VK_QUEUE_FAMILY_IGNORED, *tex.image, range);
        cmd.pipelineBarrier(Stage::eTopOfPipe, Stage::eTransfer, {}, {}, {}, barrier);
        vk::BufferImageCopy region;
        region.imageSubresource = vk::ImageSubresourceLayers(vk::ImageAspectFlagBits::eColor, 0, 0, 1);
        region.imageExtent = vk::Extent3D(w,h,1);
        if (shared)
        {
            region.bufferOffset = offset;
            offset += (size + 255) & ~vk::DeviceSize(255);
        }
        cmd.copyBufferToImage(shared ? shared->handle() : *tex.staging.handle, *tex.image, barrier.newLayout, region);
        barrier.setOldLayout(barrier.newLayout).setNewLayout(shaderRead)
            .setSrcAccessMask(Access::eTransferWrite).setDstAccessMask(Access::eShaderRead);
        cmd.pipelineBarrier(Stage::eTransfer, Stage::eComputeShader, {}, {}, {}, barrier);
    }

    void traceFrame(BlockReflectionView view, IRHITexture* depth, IRHITexture* normal, IRHITexture* material,
                    IRHITexture* color, IRHITexture* target, const PlayerReflectionMesh* player)
    {
        PixelTransfer transfer;
        const auto start = diagnostics ? Clock::now() : Clock::time_point{};
        const uint32_t w = depth->GetWidth(), h = depth->GetHeight();
        const uint32_t pitch = (w + 63u) & ~63u; // BlockReflection.hlsl writes 256-byte aligned rows.
        begin();
        const vk::DeviceSize outputSize = vk::DeviceSize(pitch) * h * 4;
        bool freshBuffer = false;
        offset = outputSize;
        if (shared)
        {
            // Upper bound for depth, normals, material and color at 4/8/4/8
            // bytes per pixel plus alignment. Uploads use the actual GL format.
            vk::DeviceSize required = outputSize + vk::DeviceSize(w) * h * 24 + 4 * 255;
            if (player)
            {
                for (size_t i = 0; i < std::min<size_t>(skins, player->textures.size()); ++i)
                    if (auto* tex = player->textures[i])
                        required += vk::DeviceSize(tex->GetWidth()) * tex->GetHeight() * 4 + 255;
            }
            try { freshBuffer = shared->prepare(device, required); }
            catch (const std::exception& e) { fallback(e); }
            if (freshBuffer)
            {
                // Zink can return zeros for the first pack into imported memory.
                // Prime the copy in the output region (overwritten by dispatch)
                // and complete it once before packing any live input textures.
                PixelTransfer::bind(material);
                glGetTexImage(GL_TEXTURE_2D, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
                GLubyte sample;
                glGetBufferSubData(GL_PIXEL_PACK_BUFFER, 0, 1, &sample);
            }
            if (shared) shared->barrier(cmd, true);
        }
        upload(frame[0], depth, vk::Format::eR32Sfloat, GL_RED, GL_FLOAT, 4);
        upload(frame[1], normal, vk::Format::eR16G16B16A16Sfloat, GL_RGBA, GL_HALF_FLOAT, 8);
        const auto materialOffset = offset;
        upload(frame[2], material, vk::Format::eR8G8B8A8Unorm, GL_RGBA, GL_UNSIGNED_BYTE, 4);
        upload(frame[3], color, vk::Format::eR16G16B16A16Sfloat, GL_RGBA, GL_HALF_FLOAT, 8);

        // GL transfers are bottom-up. Reflect the camera's up axis in both
        // unprojection and hit reprojection, leaving the world normals intact.
        for (int i = 4; i < 7; ++i) view.inverseView[i] = -view.inverseView[i];
        view.viewport[3] = 1.f - view.viewport[1] - view.viewport[3];
        bool hasPlayer = buildPlayer(player, view);
        view.hasPlayer = hasPlayer ? 1.f : 0.f;
        ensure(constants, sizeof(view), Usage::eUniformBuffer);
        std::memcpy(constants.mapped, &view, sizeof(view));
        if (!shared) ensure(result, outputSize, storage);

        // All slots must have valid descriptors even when the player is absent.
        vk::DescriptorImageInfo textures[skins];
        for (unsigned i = 0; i < skins; ++i)
        {
            if (hasPlayer && i < player->textures.size() && textureName(player->textures[i]))
            {
                upload(skin[i], player->textures[i], vk::Format::eR8G8B8A8Unorm, GL_RGBA, GL_UNSIGNED_BYTE, 4);
                textures[i] = skin[i].descriptor();
            }
            else textures[i] = frame[3].descriptor();
        }
        vk::DescriptorImageInfo images[] = {frame[0].descriptor(), frame[1].descriptor(), frame[2].descriptor(), frame[3].descriptor()};
        vk::DescriptorImageInfo sample(*sampler);
        vk::WriteDescriptorSetAccelerationStructureKHR scene(*world.handle);
        vk::WriteDescriptorSetAccelerationStructureKHR actor(hasPlayer ? *posed.handle : *world.handle);
        auto vertices = (hasPlayer ? playerVertices : atlas).descriptor();
        auto indices = (hasPlayer ? playerIndices : atlas).descriptor();
        auto output = shared ? vk::DescriptorBufferInfo(shared->handle(), 0, outputSize) : result.descriptor();
        auto camera = constants.descriptor();
        auto set = *reflection.set;
        vk::WriteDescriptorSet writes[] = {
            {set, 0, 0, 1, Type::eAccelerationStructureKHR, nullptr, nullptr, nullptr, &scene},
            {set, 1, 0, 1, Type::eSampledImage, &images[0]},
            {set, 2, 0, 1, Type::eSampledImage, &images[1]},
            {set, 3, 0, 1, Type::eSampledImage, &images[2]},
            {set, 4, 0, 1, Type::eSampledImage, &images[3]},
            {set, 5, 0, 1, Type::eAccelerationStructureKHR, nullptr, nullptr, nullptr, &actor},
            {set, 6, 0, 1, Type::eStorageBuffer, nullptr, &vertices},
            {set, 7, 0, 1, Type::eStorageBuffer, nullptr, &indices},
            {set, 8, 0, skins, Type::eSampledImage, textures},
            {set, 24, 0, 1, Type::eSampler, &sample},
            {set, 25, 0, 1, Type::eStorageBuffer, nullptr, &output},
            {set, 26, 0, 1, Type::eUniformBuffer, nullptr, &camera}
        };
        device.updateDescriptorSets(writes, {});
        PixelTransfer::bind(target);
        dispatch(reflection, (w+7)/8, (h+7)/8, 1);
        glPixelStorei(GL_UNPACK_ROW_LENGTH, pitch);
        glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, w, h, GL_RGBA, GL_UNSIGNED_BYTE, shared ? nullptr : result.mapped);
        if (!diagnostics) return;
        const auto end = Clock::now();
        frameTime += std::chrono::duration<double, std::milli>(end - start).count();
        if (++frames % 120 == 0)
        {
            if (frames > 120)
                std::fprintf(stderr, "[BlockRT] 120 frames: %.1f fps, reflection CPU %.2f ms/frame\n",
                    120.0 / std::chrono::duration<double>(end - lastSample).count(), frameTime / 120);
            frameTime = 0;
            lastSample = end;
        }
        if (frames <= 3 || frames % 120 == 1 || freshBuffer)
        {
            // Sample only when diagnostics are requested. Normal play never maps the shared buffer.
            if (shared)
            {
                const vk::DeviceSize bytes = vk::DeviceSize(w) * h * 4;
                ensure(frame[2].staging, bytes, Usage::eTransferSrc);
                ensure(result, outputSize, storage);
                glGetBufferSubData(GL_PIXEL_PACK_BUFFER, materialOffset, bytes, frame[2].staging.mapped);
                glGetBufferSubData(GL_PIXEL_PACK_BUFFER, 0, outputSize, result.mapped);
            }
            unsigned water = 0, metal = 0, other = 0;
            const auto* categories = static_cast<uint8_t*>(frame[2].staging.mapped);
            const auto* pixels = static_cast<uint32_t*>(result.mapped);
            for (unsigned y = 0; y < h; ++y)
                for (unsigned x = 0; x < w; ++x)
                    if (pixels[y * pitch + x] >> 24)
                    {
                        unsigned id = categories[4 * (y * w + x)];
                        if (id == 8 || id == 9) ++water;
                        else if (id == 50) ++metal;
                        else ++other;
                    }
            std::fprintf(stderr, "[BlockRT] Frame %u %ux%u: water=%u metal=%u other=%u player triangles=%zu\n",
                frames, w, h, water, metal, other, hasPlayer ? player->materials.size() : 0);
        }
    }
};

VulkanBlockTracer::VulkanBlockTracer() = default;
VulkanBlockTracer::~VulkanBlockTracer() = default;

bool VulkanBlockTracer::SupportsBlockSkyTracing()
{
    if (!attempted)
    {
        attempted = true;
        if (!glGetTexImage || !glGetTexLevelParameteriv || std::getenv("PARACRAFT_DISABLE_VULKAN_RT")) return false;
        try { state = std::make_unique<State>(); }
        catch (const std::exception& e) { std::fprintf(stderr, "[BlockRT] Unavailable: %s\n", e.what()); }
    }
    return bool(state);
}

bool VulkanBlockTracer::TraceBlockSky(const std::vector<BlockSkySpan>& spans, IRHITexture* atlas, const std::vector<BlockRayQuad>& quads)
{
    if (!state || !atlas || atlas->GetWidth() != AtlasWidth || atlas->GetHeight() != AtlasHeight) return false;
    try
    {
        state->traceSky(spans, atlas, quads);
        return true;
    }
    catch (const std::exception& e)
    {
        std::fprintf(stderr, "[BlockRT] Sky failed: %s\n", e.what());
        state.reset();
        return false;
    }
}

bool VulkanBlockTracer::TraceBlockReflections(const BlockReflectionView& view, IRHITexture* depth, IRHITexture* normal,
    IRHITexture* material, IRHITexture* sceneColor, IRHITexture* output, const PlayerReflectionMesh* player)
{
    if (!state || !*state->world.handle || !depth || !depth->GetWidth() || !depth->GetHeight()) return false;
    for (auto* tex : {normal, material, sceneColor, output})
        if (!tex || tex->GetWidth() != depth->GetWidth() || tex->GetHeight() != depth->GetHeight()) return false;
    try
    {
        state->traceFrame(view, depth, normal, material, sceneColor, output, player);
        return true;
    }
    catch (const std::exception& e)
    {
        std::fprintf(stderr, "[BlockRT] Reflections failed: %s\n", e.what());
        state.reset();
        return false;
    }
}
}
