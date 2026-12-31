#include "ParaEngine.h"
#include "Core/ParaImage.h"
#include "Core/TextureEntity.h"
#include "Core/ImageEntity.h"
#include "Core/ContentLoaderTexture.h"
#include "Core/ParaEngineAppBase.h"
#include "Core/TexturePreparation.h"
#include "Core/UrlLoaders.h"
#include "IO/AsyncLoader.h"
#include "IO/AssetManifest.h"
#include "util/MD5.h"
#include "IO/DeviceWorkBudget.h"
#include "OpenGLWrapper/GLTexture2D.h"
#include "renderer/EffectManager.h"
#include "RenderDeviceNull.h"
#include "RHIStateTracker.h"
#include "RHISoftwareS3TC.h"
#include <cstdio>
#include <cstdlib>
#include <vector>
#include <thread>
#include <atomic>
#include <algorithm>
#include <cstring>
#include <zlib.h>
#include <jpeglib.h>
#ifdef _MSC_VER
#include <malloc.h>
#endif

using namespace ParaEngine;

static void Check(bool ok, const char* message)
{
	if (!ok) { std::fprintf(stderr, "%s\n", message); std::exit(1); }
	std::printf("PASS: %s\n", message);
	std::fflush(stdout);
}

// Exercise the actual image/texture path without requiring a graphics context.
class RecordingDevice : public RenderDeviceNull
{
	struct UpdateProbe : IRHITexture
	{
		bool& fail;
		uint32_t width, height;
		UpdateProbe(bool& fail, uint32_t w, uint32_t h) : fail(fail), width(w), height(h) {}
		uint32_t GetWidth() const override { return width; }
		uint32_t GetHeight() const override { return height; }
		bool UpdateSubresource(uint32_t, uint32_t, int, int, uint32_t, uint32_t, const void*, uint32_t) override { return !fail; }
	};
public:
	RecordingDevice() { m_caps.supportsBCCompression = true; }
	ERHIBackend GetBackendType() const override { return ERHIBackend::D3D11; }
	void SetBC(bool enabled) { m_caps.supportsBCCompression = enabled; }
	bool failUpload = false;
	bool probeUpdates = false;
	unsigned uploads = 0;
	DeviceWork::Time firstUpload = 0, lastUpload = 0;
	const std::thread::id renderThread = std::this_thread::get_id();
	PixelFormat uploadedFormat = PixelFormat::Unknown;
	std::vector<std::vector<uint8_t>> uploadedMips;
	IRHITexture* CreateTexture(uint32_t w, uint32_t h, PixelFormat fmt, uint32_t levels, ERHITextureUsage usage,
		const RHIMipData* mips, uint32_t count) override
	{
		if (std::this_thread::get_id() != renderThread) Check(false, "upload ran on a worker");
		++uploads;
		uploadedFormat = fmt;
		uploadedMips.clear();
		for (uint32_t i = 0; i < count; ++i)
		{
			const auto* bytes = static_cast<const uint8_t*>(mips[i].data);
			uploadedMips.emplace_back(bytes, bytes + mips[i].dataSize);
		}
		auto* result = failUpload ? nullptr : probeUpdates ? new UpdateProbe(failUpload, w, h) :
			RenderDeviceNull::CreateTexture(w, h, fmt, levels, usage, mips, count);
		lastUpload = DeviceWork::NowUs();
		if (!firstUpload) firstUpload = lastUpload;
		return result;
	}
};

static void TestDynamicUploads()
{
	RecordingDevice device;
	device.probeUpdates = true;
	auto* previous = CGlobals::GetRenderDevice();
	CGlobals::SetRenderDevice(&device);
	for (int channels : { 3, 4, 1 })
	{
		TextureEntityOpenGL texture;
		uint8_t pixels[8] = { 41, 52, 63, 74 };
		auto upload = [&](int width) { return texture.LoadUint8Buffer(pixels, width, 1, width * channels, channels); };
		auto matches = [&](uint8_t expected) {
			void* data = nullptr;
			int size, w, h, bpp;
			if (!texture.GetImageDataOriginal(&data, &size, &w, &h, &bpp)) return false;
			auto* bytes = static_cast<uint8_t*>(data);
			bool ok = w == 1 && h == 1 && size == 4 && bytes[channels == 1 ? 3 : 0] == expected;
			delete[] bytes;
			return ok;
		};
		device.failUpload = true;
		const auto before = device.uploads;
		Check(!upload(1) && !texture.IsValid() && !texture.IsInitialized() && texture.GetWidth() == -1 &&
			texture.GetState() == AssetEntity::ASSET_STATE_FAILED_TO_LOAD &&
			device.uploads - before == (channels == 1 ? 2u : 1u), "failed dynamic creation leaves no empty wrapper");
		device.failUpload = false;
		Check(upload(1) && texture.IsValid() && texture.IsInitialized() && matches(41) &&
			(channels != 1 || device.uploadedFormat == PixelFormat::A8), "dynamic creation retries original format");
		auto* prior = texture.GetTexture();
		pixels[0] = 92;
		device.failUpload = true;
		Check(!upload(1) && !upload(2) && texture.GetTexture() == prior && texture.IsValid() && matches(41),
			"failed dynamic update and resize keep the old texture, dimensions and shadow");
		device.failUpload = false;
		Check(upload(1) && matches(92) && upload(2) && texture.GetWidth() == 2, "dynamic update and resize retry");
	}
	CGlobals::SetRenderDevice(previous);
}

static void TestJpegSize()
{
	jpeg_compress_struct encoder = {};
	jpeg_error_mgr errors = {};
	encoder.err = jpeg_std_error(&errors);
	jpeg_create_compress(&encoder);
	unsigned char* encoded = nullptr;
	unsigned long length = 0;
	jpeg_mem_dest(&encoder, &encoded, &length);
	encoder.image_width = encoder.image_height = 1;
	encoder.input_components = 3;
	encoder.in_color_space = JCS_RGB;
	jpeg_set_defaults(&encoder);
	jpeg_start_compress(&encoder, TRUE);
	JSAMPLE pixel[] = { 30, 60, 90 };
	JSAMPROW row = pixel;
	jpeg_write_scanlines(&encoder, &row, 1);
	jpeg_finish_compress(&encoder);
	jpeg_destroy_compress(&encoder);
	std::vector<unsigned char> jpeg(encoded, encoded + length);
	std::free(encoded);
	ParaImage valid;
	Check(valid.initWithImageData(jpeg.data(), jpeg.size()) && valid.getDataLen() == 3 &&
		valid.getWidth() == 1 && valid.getHeight() == 1, "RGB JPEG decodes normally");

#if defined(_MSC_VER) && !defined(__SANITIZE_ADDRESS__)
	// The legacy signed byte count becomes -4. The Windows CRT rejects this
	// size before allocating or writing pixels, even with the old decoder.
	constexpr unsigned width = 32767, height = 43692;
	static_assert(uint64_t(width) * height * 3 == 0xfffffffcULL);
	static_assert(static_cast<size_t>(-4) > _HEAP_MAXREQ);
	const unsigned char sof[] = { 0xff, 0xc0, 0, 17, 8, 0, 1, 0, 1, 3 };
	auto frame = std::search(jpeg.begin(), jpeg.end(), std::begin(sof), std::end(sof));
	Check(frame != jpeg.end(), "found baseline JPEG frame");
	frame[5] = height >> 8;
	frame[6] = height & 255;
	frame[7] = width >> 8;
	frame[8] = width & 255;
	ParaImage oversized;
	Check(!oversized.initWithImageData(jpeg.data(), jpeg.size()) && !oversized.getData() &&
		oversized.getDataLen() == 0, "reject oversized JPEG before assigning a signed size");
#endif
}

static std::vector<uint8_t> MakeDDS()
{
	std::vector<uint8_t> file(128, 0);
	const auto put = [&](size_t offset, uint32_t value) {
		for (int i = 0; i < 4; ++i) file[offset + i] = static_cast<uint8_t>(value >> (i * 8));
	};
	put(0, 0x20534444); put(4, 124); put(12, 8); put(16, 8); put(28, 4);
	put(76, 32); put(80, 4); put(84, 0x35545844); // DXT5, 8x8 -> 1x1
	for (uint32_t size : { 8u, 4u, 2u, 1u })
	{
		std::vector<uint8_t> rgba(size * size * 4, 255), blocks;
		Check(RHISoftwareS3TC::EncodeFromPixels(PixelFormat::DXT5, PixelFormat::A8R8G8B8, rgba.data(), rgba.size(), size, size, blocks), "DDS fixture encode");
		file.insert(file.end(), blocks.begin(), blocks.end());
	}
	return file;
}

// Produce deterministic, in-memory RGBA PNGs without depending on asset packs.
static std::vector<uint8_t> MakePng(unsigned w, unsigned h, bool alpha)
{
	std::vector<uint8_t> result{ 137, 80, 78, 71, 13, 10, 26, 10 };
	auto append32 = [](std::vector<uint8_t>& bytes, uint32_t value) {
		for (int shift = 24; shift >= 0; shift -= 8)
			bytes.push_back(static_cast<uint8_t>(value >> shift));
	};
	auto chunk = [&](const char* tag, const std::vector<uint8_t>& data) {
		append32(result, static_cast<uint32_t>(data.size()));
		const auto offset = result.size();
		result.insert(result.end(), tag, tag + 4);
		result.insert(result.end(), data.begin(), data.end());
		append32(result, crc32(0, result.data() + offset, static_cast<uInt>(4 + data.size())));
	};
	std::vector<uint8_t> header;
	append32(header, w);
	append32(header, h);
	header.insert(header.end(), { 8, 6, 0, 0, 0 });
	chunk("IHDR", header);
	std::vector<uint8_t> pixels((1 + 4 * w) * h, 255);
	for (unsigned y = 0; y < h; ++y)
	{
		auto* row = pixels.data() + y * (1 + 4 * w);
		row[0] = 0;
		for (unsigned x = 0; x < w; ++x)
		{
			row[1 + 4 * x] = static_cast<uint8_t>(x);
			row[2 + 4 * x] = static_cast<uint8_t>(y);
		}
	}
	if (alpha) pixels.back() = 80;
	uLongf bytes = compressBound(static_cast<uLong>(pixels.size()));
	std::vector<uint8_t> compressed(bytes);
	Check(compress2(compressed.data(), &bytes, pixels.data(), static_cast<uLong>(pixels.size()), 1) == Z_OK, "PNG fixture");
	compressed.resize(bytes);
	chunk("IDAT", compressed);
	chunk("IEND", {});
	return result;
}

static void CompareUploads(RecordingDevice& device, unsigned width, unsigned height, bool alpha, bool bc, const char* name, PixelFormat expected)
{
	auto png = MakePng(width, height, alpha);
	device.SetBC(bc);
	TextureEntityOpenGL reference(name);
	const auto begin = DeviceWork::NowUs();
	Check(reference.LoadFromMemory(reinterpret_cast<const char*>(png.data()), static_cast<DWORD>(png.size()), 0) == S_OK &&
		device.uploadedFormat == expected, "serial PNG path");
	const auto serialUs = DeviceWork::NowUs() - begin;
	const auto mips = device.uploadedMips;
	const auto uploads = device.uploads;
	asset_ptr<TextureEntity> texture(new TextureEntityOpenGL(name));
	CTextureProcessor request(texture);
	const auto workerStart = DeviceWork::NowUs();
	std::thread worker([&] { request.Process(png.data(), static_cast<int>(png.size())); });
	worker.join();
	const auto preparedUs = DeviceWork::NowUs() - workerStart;
	const bool prepare = TexturePreparation::Enabled() && width * height >= TexturePreparation::MinPixels;
	Check(device.uploads == uploads && (TexturePreparation::Reservation::PendingBytes() > 0) == prepare, "worker eligibility and thread ownership");
	if (prepare && (expected == PixelFormat::DXT1 || expected == PixelFormat::DXT5))
		Check(TexturePreparation::Reservation::PendingBytes() == width * height * 4u + mips.front().size(),
			"prepared PNG retains only decoded and compressed bytes in the budget");
	if (prepare)
		std::fill(png.begin(), png.end(), 0); // upload must use the worker-owned result
	const auto uploadStart = DeviceWork::NowUs();
	Check(request.LockDeviceObject() == S_OK && request.CopyToResource() == S_OK &&
		request.UnLockDeviceObject() == S_OK, "async PNG upload");
	const auto uploadUs = DeviceWork::NowUs() - uploadStart;
	Check(device.uploadedFormat == expected && device.uploadedMips == mips && device.uploads == uploads + 1,
		"async upload matches serial bytes and format");
	request.Destroy();
	Check(!TexturePreparation::Reservation::PendingBytes() && !texture->IsLocked(), "upload releases reservation and lock");
	std::printf("AsyncTextureTest size=%ux%u alpha=%d bc=%d serialUs=%lld workerUs=%lld uploadUs=%lld\n",
		width, height, int(alpha), int(bc), static_cast<long long>(serialUs), static_cast<long long>(preparedUs),
		static_cast<long long>(uploadUs));
}

// Replace only network I/O. Keep CUrlProcessor's normal dispatch and completion.
struct LocalCompletion : CUrlProcessor
{
	HRESULT Process(void*, int) override { return S_OK; }
};

struct QueueCounts : CUrlProcessorUserData
{
	std::atomic<int> processed{0}, callbacks{0};
	std::atomic<DeviceWork::Time> callbackUs{0};
	int locked = 0;
	int unlocked = 0;
};

static void QueueCompletion(CAsyncLoader& loader, QueueCounts& counts)
{
	auto* completion = new LocalCompletion();
	completion->SetCallBack([](int, CUrlProcessor*, CUrlProcessorUserData* data) -> DWORD {
		auto* counts = static_cast<QueueCounts*>(data);
		counts->callbackUs = DeviceWork::NowUs();
		++counts->callbacks;
		return 0;
	}, &counts, false);
	loader.AddWorkItem(new CUrlLoader("local"), completion, nullptr, nullptr, ResourceRequestID_Web);
}

struct SlowDeviceWork : IDataProcessor
{
	explicit SlowDeviceWork(QueueCounts& counts) : counts(counts) {}
	QueueCounts& counts;
	HRESULT Process(void*, int) override { ++counts.processed; return S_OK; }
	HRESULT LockDeviceObject() override
	{
		++counts.locked;
		std::this_thread::sleep_for(std::chrono::milliseconds(12));
		return S_OK;
	}
	HRESULT CopyToResource() override { return S_OK; }
	HRESULT UnLockDeviceObject() override { ++counts.unlocked; return S_OK; }
	HRESULT Destroy() override { return S_OK; }
	void SetResourceError() override { Check(false, "unexpected queue failure"); }
};

struct MemoryPng : CTextureLoader
{
	MemoryPng(asset_ptr<TextureEntity>& texture, std::vector<uint8_t>& data)
		: CTextureLoader(texture, "stream.png"), data(data) {}
	std::vector<uint8_t>& data;
	int GetEstimatedSizeInBytes() override { return static_cast<int>(data.size()); }
	HRESULT Load() override { return S_OK; }
	HRESULT Decompress(void** out, int* size) override
	{
		*out = data.data();
		*size = static_cast<int>(data.size());
		return S_OK;
	}
};

// Bound the test by wall time, not by nominal frame count. Report observed
// times instead of asserting machine-specific performance thresholds.
static void TestStream(CAsyncLoader& loader, RecordingDevice& device)
{
	device.SetBC(true);
	auto png = MakePng(512, 512, true);
	const auto initialUploads = device.uploads;
	device.firstUpload = device.lastUpload = 0;
	const unsigned jobs = 12;
	std::vector<asset_ptr<TextureEntity>> textures;
	QueueCounts counts;
	const auto start = DeviceWork::NowUs();
	for (unsigned i = 0; i < jobs; ++i)
	{
		textures.emplace_back(new TextureEntityOpenGL("stream.png"));
		(new MemoryPng(textures.back(), png))->Enqueue(loader, nullptr, false);
	}
	QueueCompletion(loader, counts);
	unsigned frames = 0;
	DeviceWork::Time peak = 0;
	while (loader.GetItemsLeft() && DeviceWork::NowUs() - start < 10000000)
	{
		std::this_thread::sleep_for(std::chrono::milliseconds(16));
		const auto before = DeviceWork::NowUs();
		loader.ProcessFrameDeviceWork();
		++frames;
		const auto now = DeviceWork::NowUs();
		peak = (std::max)(peak, now - before);
	}
	const auto first = device.firstUpload - start, last = device.lastUpload - start;
	Check(first > 0 && last >= first && device.uploads == initialUploads + jobs && !loader.GetItemsLeft() && counts.callbacks == 1 &&
		!TexturePreparation::Reservation::PendingBytes(), "continuous frame pump finishes all textures and URL work");
	std::printf("AsyncStream prepare=%d budgetMs=%d frames=%u peakDeviceUs=%lld firstUs=%lld lastUs=%lld urlUs=%lld\n",
		int(TexturePreparation::Enabled()), DeviceWork::FrameBudgetMs(), frames, static_cast<long long>(peak),
		static_cast<long long>(first), static_cast<long long>(last), static_cast<long long>(counts.callbackUs - start));
}

// Measure submission through the final upload using the actual IO, CPU and
// device queues. Record completion IDs to detect lost or duplicate requests.
struct StreamSamples
{
	std::size_t reserved = 0;
	unsigned completed = 0;
	std::vector<unsigned> order;
	void SampleMemory()
	{
		reserved = (std::max)(reserved, TexturePreparation::Reservation::PendingBytes());
	}
};

struct PerfPng final : MemoryPng
{
	PerfPng(asset_ptr<TextureEntity>& texture, std::vector<uint8_t>& data, RecordingDevice& device,
		StreamSamples& samples, unsigned id)
		: MemoryPng(texture, data), device(device), samples(samples), id(id) {}
	RecordingDevice& device;
	StreamSamples& samples;
	unsigned id;
	HRESULT Destroy() override
	{
		samples.SampleMemory(); // The processor still owns its reservation here.
		if (samples.completed & (1u << id) ||
			device.uploadedFormat != ((id & 1) ? PixelFormat::DXT5 : PixelFormat::DXT1))
			Check(false, "unexpected duplicate or wrong upload format");
		samples.completed |= 1u << id;
		samples.order.push_back(id);
		return MemoryPng::Destroy();
	}
};

static void MeasureTextureStream(CAsyncLoader& loader, RecordingDevice& device, unsigned side, unsigned jobs)
{
	auto opaque = MakePng(side, side, false);
	auto transparent = MakePng(side, side, true);
	std::vector<asset_ptr<TextureEntity>> textures;
	textures.reserve(jobs);
	for (unsigned i = 0; i < jobs; ++i)
		textures.emplace_back(new TextureEntityOpenGL("stream.png"));
	StreamSamples samples;
	samples.order.reserve(jobs);
	std::vector<DeviceWork::Time> frames;
	frames.reserve(2048);
	QueueCounts counts;
	const auto uploads = device.uploads;
	device.firstUpload = device.lastUpload = 0;
	const auto start = DeviceWork::NowUs();
	for (unsigned i = 0; i < jobs; ++i)
		(new PerfPng(textures[i], i & 1 ? transparent : opaque, device, samples, i))->Enqueue(loader, nullptr, false);
	const auto callbackStart = DeviceWork::NowUs();
	QueueCompletion(loader, counts);
	auto next = start + 16000;
	DeviceWork::Time mainUs = 0;
	int outstanding = 0, local = 0;
	while (loader.GetItemsLeft() && DeviceWork::NowUs() - start < 30000000)
	{
		outstanding = (std::max)(outstanding, loader.GetItemsLeft());
		local = (std::max)(local, loader.GetItemsLeft(ResourceRequestID_Local));
		const auto wait = next - DeviceWork::NowUs();
		if (wait > 0) std::this_thread::sleep_for(std::chrono::microseconds(wait));
		samples.SampleMemory();
		const auto before = DeviceWork::NowUs();
		loader.ProcessFrameDeviceWork();
		const auto elapsed = DeviceWork::NowUs() - before;
		frames.push_back(elapsed);
		mainUs += elapsed;
		next = before + 16000;
	}
	const auto total = DeviceWork::NowUs() - start;
	const auto first = device.firstUpload - start, last = device.lastUpload - start;
	const auto callback = counts.callbackUs.load() - callbackStart;
	Check(!frames.empty() && first > 0 && first <= last && last <= total && counts.callbacks == 1 &&
		callback >= 0 && device.uploads == uploads + jobs && samples.completed == (1u << jobs) - 1 &&
		!loader.GetItemsLeft() && !loader.GetEstimatedSizeInBytes() &&
		(samples.reserved > 0) == TexturePreparation::Enabled() &&
		samples.reserved <= TexturePreparation::ConcurrentBytes && !TexturePreparation::Reservation::PendingBytes(),
		"texture stream completes every job, callback and reservation");
	std::sort(frames.begin(), frames.end());
	auto percentile = [&](unsigned p) { return static_cast<long long>(frames[(frames.size() * p + 99) / 100 - 1]); };
	std::printf("TEXTURE_PERF side=%u jobs=%u prepare=%d budgetMs=%d frames=%u firstUs=%lld lastUs=%lld totalUs=%lld "
		"mainUs=%lld peakUs=%lld p95Us=%lld p99Us=%lld peakOutstanding=%d peakLocal=%d peakReserved=%u callbackUs=%lld order=",
		side, jobs, int(TexturePreparation::Enabled()), DeviceWork::FrameBudgetMs(), unsigned(frames.size()),
		static_cast<long long>(first), static_cast<long long>(last), static_cast<long long>(total),
		static_cast<long long>(mainUs), percentile(100), percentile(95), percentile(99), outstanding, local,
		unsigned(samples.reserved), static_cast<long long>(callback));
	for (unsigned i = 0; i < jobs; ++i) std::printf("%s%u", i ? "," : "", samples.order[i]);
	std::puts("");
	std::fflush(stdout);
}

static void TestManifestRetry(CAsyncLoader& loader)
{
	{
		asset_ptr<TextureEntity> texture(new TextureEntityOpenGL("exhausted.png"));
		CTextureLoader request(texture);
		request.m_pAssetFileEntry.reset(new AssetFileEntry());
		request.m_pAssetFileEntry->SetStatus(AssetFileEntry::AssetFileStatus_Failed);
		request.m_pAssetFileEntry->m_nDownloadCount = 10000;
		const auto refs = texture->GetRefCount();
		Check(request.Destroy() == E_FAIL && texture->GetState() == AssetEntity::ASSET_STATE_FAILED_TO_LOAD &&
			texture->GetRefCount() == refs, "exhausted manifest retry fails without callback or retained references");
	}
	for (int mode : { 0, 1, 2 })
	{
		asset_ptr<TextureEntity> texture(new TextureEntityOpenGL("retry.png"));
		CTextureLoader first(texture);
		CTextureProcessor pending(texture);
		void* output = &mode;
		first.m_ppTexture = &output;
		first.m_pAssetFileEntry.reset(new AssetFileEntry());
		first.m_pAssetFileEntry->m_sync_callback = new AssetFileEntry::SyncFile_Callback_t();
		pending.SetResourceError();
		first.Destroy();
		pending.Destroy();
		Check(std::strcmp(first.GetFileName(), "retry.png") == 0 &&
			texture->GetState() == AssetEntity::ASSET_STATE_SYNC_START, "key-only texture path survives manifest sync");
		if (mode == 0) texture->DeleteDeviceObjects();
		if (mode == 1) static_cast<TextureEntityOpenGL*>(texture.get())->RendererRecreated();
		const auto refs = texture->GetRefCount();
		std::thread completion([&] { first.m_pAssetFileEntry->SignalComplete(mode == 2 ? -1 : 0); });
		completion.join();
		Check(texture->GetRefCount() == refs, "URL thread transfers existing request without changing asset references");
		loader.WaitForAllItems();
		Check(!loader.GetItemsLeft() && output == &mode && !texture->IsLocked(), "manifest callback leaves sequence slot untouched");
		if (mode != 2)
			Check(texture->GetState() == AssetEntity::ASSET_STATE_NORMAL && texture->IsValid() &&
				texture->GetLocalFileName() == "retry.png", "cancelled manifest can reload key after late callback");
		else
			Check(texture->GetState() == AssetEntity::ASSET_STATE_FAILED_TO_LOAD && !texture->IsValid(), "manifest failure is terminal");
	}
}

static void TestManifestRecovery(CAsyncLoader& loader)
{
	// Only the network is simulated. Use the normal file, callback, device
	// queue and texture paths, including the case where a resync wins the race.
	auto& manifest = CAssetManifest::GetSingleton();
	const auto png = MakePng(64, 32, true);
	MD5 digest;
	digest.feed(png.data(), int(png.size()));
	const std::string checksum = digest.hex();
	for (bool early : {false, true})
	{
		const std::string name = early ? "test/early.png" : "test/late.png";
		const auto line = name + ".p," + checksum + "," + std::to_string(png.size());
		manifest.AddEntry(line.c_str());
		auto* entry = manifest.GetFile(name);
		Check(entry != nullptr, "recovery manifest entry");
		entry->SetStatus(AssetFileEntry::AssetFileStatus_Downloading);
		entry->m_sync_callback = new AssetFileEntry::SyncFile_Callback_t();
		asset_ptr<TextureEntity> texture(new TextureEntityOpenGL(name));
		asset_ptr<TextureEntity> cancelled(new TextureEntityOpenGL(name));
		asset_ptr<TextureEntity> retired(new TextureEntityOpenGL(name));
		texture->LoadAsset();
		cancelled->LoadAsset();
		retired->LoadAsset();
		loader.WaitForAllItems();
		Check(texture->GetState() == AssetEntity::ASSET_STATE_SYNC_START, "texture awaiting download");
		std::thread failure([entry] { entry->SignalComplete(-1); });
		failure.join();
		loader.WaitForAllItems();
		Check(texture->GetState() == AssetEntity::ASSET_STATE_FAILED_TO_LOAD && !texture->IsValid(),
			"transfer failure is visible before resync");
		// Cover both an explicit retry with a fresh record and a resync on
		// the original entry before the next frame.
		if (!early)
		{
			manifest.AddEntry(line.c_str());
			entry = manifest.GetFile(name);
		}
		const auto directory = "temp/recovery-" + std::to_string(DeviceWork::NowUs()) + "/";
		entry->m_localFileName = directory + entry->m_localFileName.substr(entry->m_localFileName.find_last_of('/') + 1);
		CParaFile::CreateDirectory(entry->m_localFileName.c_str());
		if (!early)
		{
			const unsigned revision = CAssetManifest::GetCacheRevision();
			Check(!entry->SaveToDisk("bad", 3) && revision == CAssetManifest::GetCacheRevision(),
				"failed integrity check does not publish a download");
			loader.ProcessFrameDeviceWork();
			Check(!loader.GetItemsLeft() && !texture->IsValid(), "failed asset stays idle until saved");
		}
		ParaEngine::weak_ptr<IObject, TextureEntity> original(retired.get());
		retired = asset_ptr<TextureEntity>();
		Check(!original.get(), "a failed download does not retain a released texture");
		asset_ptr<TextureEntity> replacement(new TextureEntityOpenGL(name));
		const auto replacementGeneration = replacement->GetLoadGeneration();
		cancelled->DeleteDeviceObjects();
		const auto generation = cancelled->GetLoadGeneration();
		std::thread success([&] {
			Check(entry->SaveToDisk(reinterpret_cast<const char*>(png.data()), int(png.size())), "verified resync");
		});
		success.join();
		Check(!texture->IsValid(), "download thread does not touch texture");
		loader.ProcessFrameDeviceWork();
		loader.WaitForAllItems();
		Check(texture->IsValid() && texture->IsLoaded() && texture->GetWidth() == 64 && texture->GetHeight() == 32,
			"same texture becomes usable after resync without manual refresh");
		Check(cancelled->GetLoadGeneration() == generation && !cancelled->IsInitialized(),
			"cancelled texture is not reloaded");
		Check(replacement->GetLoadGeneration() == replacementGeneration && !replacement->IsInitialized(),
			"resync cannot target a new object with the same name");
		Check(!CTextureLoader::RecoverDownloadedTextures(), "success only requeues once");
		CParaFile::DeleteFile(directory);
	}
}

static void TestDamagedPng(CAsyncLoader& loader, RecordingDevice& device)
{
	if (!TexturePreparation::Enabled()) return;
	const auto uploads = device.uploads;
	const auto png = MakePng(512, 512, true);
	for (auto length : { png.size() / 2, png.size() - 12 })
	{
		std::vector<uint8_t> truncated(png.begin(), png.begin() + length);
		asset_ptr<TextureEntity> texture(new TextureEntityOpenGL("broken.png"));
		(new MemoryPng(texture, truncated))->Enqueue(loader, nullptr, false);
		loader.WaitForAllItems();
		Check(texture->GetState() == AssetEntity::ASSET_STATE_FAILED_TO_LOAD && !texture->IsValid() &&
			!TexturePreparation::Reservation::PendingBytes() && device.uploads == uploads,
			"truncated IDAT or missing IEND releases reservation with terminal failure");
	}
}

static void TestTexturePressure(CAsyncLoader& loader, RecordingDevice& device)
{
	if (!TexturePreparation::Enabled()) return;
	using TexturePreparation::Reservation;
	auto large = MakePng(512, 512, true);
	auto small = MakePng(64, 64, false);
	const auto before = device.uploads;
	QueueCounts counts;
	asset_ptr<TextureEntity> blocked(new TextureEntityOpenGL("blocked.png"));
	asset_ptr<TextureEntity> other(new TextureEntityOpenGL("other.png"));
	asset_ptr<TextureEntity> icon(new TextureEntityOpenGL("icon.png"));
	{
		// Hold only the byte budget. A worker permit must still be available.
		Reservation held;
		Check(held.Begin(TexturePreparation::MaxBytes), "occupy the full texture budget");
		held.EndProcessing();
		(new MemoryPng(blocked, large))->Enqueue(loader, nullptr, false);
		(new MemoryPng(other, large))->Enqueue(loader, nullptr, false);
		(new MemoryPng(icon, small))->Enqueue(loader, nullptr, false);
		QueueCompletion(loader, counts);
		const auto deadline = DeviceWork::NowUs() + 5000000;
		while (DeviceWork::NowUs() < deadline &&
			(icon->GetWidth() != 64 || counts.callbacks != 1 || loader.GetItemsLeft() != 2))
		{
			loader.ProcessFrameDeviceWork();
			std::this_thread::sleep_for(std::chrono::milliseconds(1));
		}
		Check(icon->GetWidth() == 64 && counts.callbacks == 1 && device.uploads == before + 1 &&
			loader.GetItemsLeft() == 2 && Reservation::PendingBytes() == TexturePreparation::MaxBytes,
			"URL and small texture bypass saturated large textures without synchronous decoding");
		loader.Stop();
		Check(!loader.GetItemsLeft() && !loader.GetEstimatedSizeInBytes() && device.uploads == before + 1 &&
			!blocked->IsLocked() && !other->IsLocked() && Reservation::PendingBytes() == TexturePreparation::MaxBytes,
			"stop cancels texture waiters without borrowing external reservation");
	}
	Check(!Reservation::PendingBytes(), "pressure removal restores free budget");
	loader.Start();
	device.failUpload = true;
	(new MemoryPng(blocked, large))->Enqueue(loader, nullptr, false);
	loader.WaitForAllItems();
	device.failUpload = false;
	Check(device.uploads == before + 2 && !blocked->IsValid() && !blocked->IsLocked() &&
		blocked->GetState() == AssetEntity::ASSET_STATE_FAILED_TO_LOAD && !Reservation::PendingBytes(),
		"prepared upload failure is terminal and releases the reservation");
	(new MemoryPng(blocked, large))->Enqueue(loader, nullptr, true);
	(new MemoryPng(other, large))->Enqueue(loader, nullptr, false);
	loader.WaitForAllItems();
	Check(device.uploads == before + 4 && blocked->IsValid() && other->IsValid() &&
		blocked->GetWidth() == 512 && other->GetWidth() == 512 && blocked->GetState() == AssetEntity::ASSET_STATE_NORMAL &&
		!blocked->IsLocked() && !other->IsLocked() && !loader.GetItemsLeft() && !loader.GetEstimatedSizeInBytes() &&
		counts.callbacks == 1 && !Reservation::PendingBytes(),
		"after restart a retry and a fresh upload each finish once");
}

static void TestStopRestart(CAsyncLoader& loader, RecordingDevice& device)
{
	auto png = MakePng(512, 512, true);
	const auto uploads = device.uploads;
	asset_ptr<TextureEntity> texture(new TextureEntityOpenGL("stop.png"));
	(new MemoryPng(texture, png))->Enqueue(loader, nullptr, false);
	const auto deadline = DeviceWork::NowUs() + 5000000;
	while (TexturePreparation::Enabled() && !TexturePreparation::Reservation::PendingBytes() && DeviceWork::NowUs() < deadline)
		std::this_thread::sleep_for(std::chrono::milliseconds(1));
	Check(loader.GetItemsLeft() == 1 && loader.GetEstimatedSizeInBytes() > 0 &&
		(!TexturePreparation::Enabled() || TexturePreparation::Reservation::PendingBytes()), "stop before device upload");
	loader.Stop();
	Check(!loader.GetItemsLeft() && !loader.GetEstimatedSizeInBytes() && !TexturePreparation::Reservation::PendingBytes() &&
		device.uploads == uploads, "stop discards device work and clears counters");
	CTextureProcessor interrupted(texture);
	interrupted.Process(png.data(), static_cast<int>(png.size()));
	Check(!TexturePreparation::Reservation::PendingBytes(), "stopped loader skips optional processing");
	loader.Start();
	(new MemoryPng(texture, png))->Enqueue(loader, nullptr, false);
	loader.WaitForAllItems();
	Check(!loader.GetItemsLeft() && !loader.GetEstimatedSizeInBytes() && !TexturePreparation::Reservation::PendingBytes() &&
		device.uploads == uploads + 1, "restart only uploads fresh work");
}

#ifdef _WIN64
static void TestEmbeddedPng(CAsyncLoader& loader, RecordingDevice& device)
{
	const auto large = MakePng(512, 512, true);
	const auto replacement = MakePng(512, 1024, false);
	auto makeTexture = [](bool asyncLoad) {
		asset_ptr<TextureEntity> texture(new TextureEntityOpenGL("model.x/*3"));
		texture->SetSurfaceType(TextureEntity::StaticTexture);
		texture->SetAsyncLoad(asyncLoad);
		return texture;
	};
	auto setPng = [](TextureEntity* texture, const std::vector<uint8_t>& png) {
		auto* copy = new char[png.size()];
		std::memcpy(copy, png.data(), png.size());
		texture->SetRawData(copy, static_cast<int>(png.size()));
	};
	const bool bc = device.GetCaps().supportsBCCompression;
	device.SetBC(true);
	const auto initial = device.uploads;
	auto reference = makeTexture(false);
	setPng(reference.get(), large);
	Check(reference->GetTexture() && device.uploads == initial + 1 && !loader.GetItemsLeft(),
		"embedded PNG with async loading disabled is immediately available");
	const auto expectedMips = device.uploadedMips;
	const auto expectedFormat = device.uploadedFormat;
	auto icon = makeTexture(true);
	setPng(icon.get(), MakePng(64, 64, false));
	Check(icon->GetTexture() && icon->GetWidth() == 64 && device.uploads == initial + 2 && !loader.GetItemsLeft(),
		"small embedded PNG remains synchronous");
	auto owned = makeTexture(true);
	owned->SetEmbeddedTexture(true);
	setPng(owned.get(), large);
	Check(owned->GetTexture() && !loader.GetItemsLeft() && device.uploads == initial + 3,
		"model-owned FBX data stays synchronous for unload and reopen");

	auto texture = makeTexture(true);
	setPng(texture.get(), large);
	const auto before = device.uploads;
	if (!TexturePreparation::Enabled())
	{
		Check(texture->GetTexture() && device.uploads == before + 1 && !loader.GetItemsLeft(),
			"disabled preparation keeps embedded PNG loading synchronous");
		device.SetBC(bc);
		return;
	}
	Check(!texture->GetTexture() && !texture->GetTexture() && device.uploads == before && loader.GetItemsLeft() == 1,
		"repeated embedded PNG access schedules just one job without an inline upload");
	loader.WaitForAllItems();
	Check(texture->IsValid() && !texture->IsLocked() && texture->GetTexture() &&
		texture->GetWidth() == 512 && texture->GetHeight() == 512 && device.uploads == before + 1 &&
		device.uploadedFormat == expectedFormat && device.uploadedMips == expectedMips,
		"embedded PNG upload matches synchronous format, dimensions and bytes");

	auto changed = makeTexture(true);
	setPng(changed.get(), large);
	Check(!changed->GetTexture(), "embedded PNG queued before replacement");
	setPng(changed.get(), replacement);
	Check(!changed->GetTexture() && device.uploads == before + 1, "replacement also defers upload");
	loader.WaitForAllItems();
	Check(changed->IsValid() && !changed->IsLocked() && changed->GetWidth() == 512 && changed->GetHeight() == 1024 &&
		device.uploads == before + 2, "only the replacement generation uploads");

	auto retired = makeTexture(true);
	setPng(retired.get(), large);
	Check(!retired->GetTexture(), "embedded PNG queued before deletion");
	retired->DeleteDeviceObjects();
	loader.WaitForAllItems();
	Check(!retired->IsInitialized() && !retired->IsLocked() && device.uploads == before + 2 &&
		!TexturePreparation::Reservation::PendingBytes(), "deleted embedded PNG releases its reservation without upload");

	device.failUpload = true;
	Check(!retired->GetTexture(), "embedded PNG reload deferred after device deletion");
	loader.WaitForAllItems();
	device.failUpload = false;
	Check(!retired->IsValid() && !retired->IsLocked() && retired->GetState() == AssetEntity::ASSET_STATE_FAILED_TO_LOAD &&
		device.uploads == before + 3 && !TexturePreparation::Reservation::PendingBytes(),
		"failed embedded upload leaves no lock or pending reservation");
	// A parser may supply fresh data directly, without resetting the device.
	setPng(retired.get(), large);
	Check(!retired->GetTexture(), "embedded PNG retry queued");
	loader.WaitForAllItems();
	Check(retired->IsValid() && retired->GetTexture() && !retired->IsLocked() && device.uploads == before + 4 &&
		device.uploadedMips == expectedMips && !loader.GetItemsLeft() && !loader.GetEstimatedSizeInBytes() &&
		!TexturePreparation::Reservation::PendingBytes(), "embedded PNG retries and drains all work");
	Check(retired->GetWidth() == 512 && retired->GetHeight() == 512, "cache original embedded dimensions");
	setPng(retired.get(), replacement);
	Check(!retired->GetTexture(), "replace previously published texture");
	loader.WaitForAllItems();
	Check(retired->GetWidth() == 512 && retired->GetHeight() == 1024 && retired->IsValid() &&
		retired->GetState() == AssetEntity::ASSET_STATE_NORMAL, "replacement refreshes cached dimensions");
	device.SetBC(bc);
}
#endif

static void TestLoader(RecordingDevice& device)
{
	auto& loader = CAsyncLoader::GetSingleton();
	loader.Start();
	QueueCounts counts;
	for (int i = 0; i < 5; ++i)
		loader.AddWorkItem(new CUrlLoader("device"), new SlowDeviceWork(counts), nullptr, nullptr);
	QueueCompletion(loader, counts);
	const auto deadline = DeviceWork::NowUs() + 5000000;
	while ((counts.processed != 5 || counts.callbacks != 1 || loader.GetItemsLeft() != 5) && DeviceWork::NowUs() < deadline)
		std::this_thread::sleep_for(std::chrono::milliseconds(1));
	Check(counts.processed == 5 && counts.callbacks == 1 && !counts.locked, "URL callback bypasses unserviced device queue");
	loader.ProcessFrameDeviceWork();
	Check(counts.locked == (DeviceWork::FrameBudgetMs() ? 1 : 5), "ordinary frame respects configured budget");
	loader.WaitForAllItems();
	Check(!loader.GetItemsLeft() && counts.locked == 5 && counts.unlocked == 5 && counts.callbacks == 1,
		"explicit wait drains all lock/unlock work and does not repeat URL callbacks");
#ifdef _WIN64
	TestEmbeddedPng(loader, device);
#endif
	TestManifestRetry(loader);
	TestManifestRecovery(loader);
	TestDamagedPng(loader, device);
	TestStream(loader, device);
	TestTexturePressure(loader, device);
	if (TexturePreparation::Enabled())
	{
		// A second queue must stop even while the singleton stays active.
		CAsyncLoader independent;
		independent.Start();
		TestTexturePressure(independent, device);
		independent.Stop();
		Check(!loader.interruption_requested(), "independent texture shutdown leaves singleton running");
	}
	TestStopRestart(loader, device);
	loader.Stop();
}

static void TestQueueGrowth()
{
	CResourceRequestQueue queue(1);
	std::thread writers[4];
	constexpr unsigned jobs = 6000;
	for (unsigned i = 0; i < 4; ++i)
		writers[i] = std::thread([&, i] {
			for (unsigned j = i; j < jobs; j += 4)
			{
				ResourceRequest_ptr request(new ResourceRequest());
				request->m_nProcessorQueueID = j;
				queue.try_push(request);
			}
		});
	for (auto& writer : writers)
		writer.join();
	queue.SetCapacity(1);
	Check(queue.size() == jobs && queue.GetCapacity() >= int(jobs), "concurrent growth and resize retain all pending work");
	std::vector<bool> seen(jobs);
	ResourceRequest_ptr request;
	while (queue.try_pop(request))
	{
		const unsigned id = request->m_nProcessorQueueID;
		if (id >= jobs || seen[id])
			Check(false, "unexpected or duplicate request");
		seen[id] = true;
	}
	queue.SetCapacity(1);
	Check(queue.GetCapacity() == 1, "idle queue can shrink");
}

static void TestAsyncTextures()
{
	CParaEngineAppBase application;
	TestQueueGrowth();
	CAsyncLoader::GetSingleton();
	RecordingDevice device;
	auto* previous = CGlobals::GetRenderDevice();
	CGlobals::SetRenderDevice(&device);
	for (unsigned size : { 256u, 512u, 1024u, 2048u })
	{
		CompareUploads(device, size, size, false, true, "opaque.png", PixelFormat::DXT1);
		CompareUploads(device, size, size, true, true, "alpha.png", PixelFormat::DXT5);
	}
	CompareUploads(device, 513, 512, true, true, "unaligned.png", PixelFormat::A8R8G8B8);
	CompareUploads(device, 512, 512, true, true, "test_32bits.png", PixelFormat::A8R8G8B8);
	CompareUploads(device, 512, 512, true, false, "no_bc.png", PixelFormat::A8R8G8B8);
	{
		auto png = MakePng(512, 512, true);
		asset_ptr<TextureEntity> texture(new TextureEntityOpenGL("cancel.png"));
		const auto uploads = device.uploads;
		for (int i = 0; i < 2; ++i)
		{
			CTextureProcessor stale(texture);
			stale.Process(png.data(), static_cast<int>(png.size()));
			stale.LockDeviceObject();
			if (i == 0) texture->DeleteDeviceObjects();
			else static_cast<TextureEntityOpenGL*>(texture.get())->RendererRecreated();
			texture->Lock();
			stale.UnLockDeviceObject();
			stale.Destroy();
			Check(device.uploads == uploads && texture->IsLocked() && !TexturePreparation::Reservation::PendingBytes(),
				"stale request releases bytes without touching new texture generation");
			texture->UnLock();
		}
	}
	TestLoader(device);
	CGlobals::SetRenderDevice(previous);
}

int main(int argc, char** argv)
{
	if (argc == 2 && std::strcmp(argv[1], "--texture-perf") == 0)
	{
		CParaEngineAppBase application;
		auto& loader = CAsyncLoader::GetSingleton();
		RecordingDevice device;
		auto* previous = CGlobals::GetRenderDevice();
		CGlobals::SetRenderDevice(&device);
		loader.Start();
		MeasureTextureStream(loader, device, 1024, 12);
		MeasureTextureStream(loader, device, 2048, 6);
		loader.Stop();
		CGlobals::SetRenderDevice(previous);
		return 0;
	}
	if (argc == 2 && std::strcmp(argv[1], "--async") == 0)
	{
		TestAsyncTextures();
		return 0;
	}
	TestDynamicUploads();
	TestJpegSize();
	RecordingDevice device;
	auto* previous = CGlobals::GetRenderDevice();
	CGlobals::SetRenderDevice(&device);
	{
		EffectManager effects;
		const auto address = ESamplerStateType::ADDRESSU;
		effects.SetSamplerState(0, address, D3DTADDRESS_CLAMP);
		device.SetSamplerState(0, address, D3DTADDRESS_WRAP); // End of a terrain pass.
		DWORD saved = 0;
		effects.GetSamplerState(0, address, &saved);
		Check(saved == D3DTADDRESS_WRAP, "effects observe direct sampler changes");
		effects.SetSamplerState(0, address, D3DTADDRESS_CLAMP);
		uint32_t current = 0;
		device.GetSamplerState(0, address, &current);
		Check(current == D3DTADDRESS_CLAMP, "next terrain pass clamps its mask again");
	}
	{
		RHIStateTracker states;
		GLTexture2D artwork;
		artwork.setPointMagnification(true);
		states.ClearAllDirty();
		states.SetSamplerTexture(2, &artwork);
		Check(states.GetDirtySamplerMask() == (1u << 2), "binding artwork updates its sampler stage");
		Check(states.GetEffectiveSamplerState(2, ESamplerStateType::MAGFILTER) == D3DTEXF_POINT &&
			states.GetEffectiveSamplerState(2, ESamplerStateType::MINFILTER) == D3DTEXF_LINEAR,
			"artwork magnifies with nearest and minifies with linear");
		Check(states.GetSamplerState(2, ESamplerStateType::MAGFILTER) == D3DTEXF_LINEAR &&
			states.GetEffectiveSamplerState(0, ESamplerStateType::MAGFILTER) == D3DTEXF_LINEAR,
			"requested and unrelated sampler states stay independent");
		states.SetSamplerTexture(2, nullptr);
		Check(states.GetEffectiveSamplerState(2, ESamplerStateType::MAGFILTER) == D3DTEXF_LINEAR,
			"unbinding artwork restores normal magnification");
	}
	{
		std::vector<uint8_t> rgba(8 * 8 * 4, 255);
		ParaImage opaque;
		Check(opaque.initWithRawData(rgba.data(), rgba.size(), 8, 8, 32), "opaque image");
		GLTexture2D texture;
		Check(texture.initWithImage(&opaque), "default upload");
		Check(device.uploadedFormat == PixelFormat::DXT1 && device.uploadedMips[0].size() == 32, "opaque default must be DXT1");
		rgba[3] = 80;
		ParaImage alpha;
		Check(alpha.initWithRawData(rgba.data(), rgba.size(), 8, 8, 32), "alpha image");
		Check(texture.initWithImage(&alpha), "alpha upload");
		Check(device.uploadedFormat == PixelFormat::DXT5 && device.uploadedMips[0].size() == 64, "alpha default must be DXT5");
		Check(texture.initWithImage(&alpha, PixelFormat::DXT3) && device.uploadedFormat == PixelFormat::DXT3, "explicit DXT3 request");
		Check(texture.initWithImage(&alpha, PixelFormat::A8R8G8B8) && device.uploadedMips[0] == rgba, "explicit RGBA must remain lossless");
		ImageEntity composed;
		Check(composed.LoadFromRawData(rgba.data(), rgba.size(), 8, 8, 32), "composed image");
		TextureEntityOpenGL composedTexture("Texture/composed.png");
		Check(composedTexture.LoadFromImage(&composed, PixelFormat::DXT3) && device.uploadedFormat == PixelFormat::DXT3, "texture composer DXT3 upload");
		TextureEntityOpenGL named("Texture/test_32BITS.PNG");
		Check(named.LoadFromImage(&alpha, 0) && device.uploadedFormat == PixelFormat::A8R8G8B8, "32bits filename opt-out");
		TextureEntity::g_bEnable32bitsTexture = false;
		Check(named.LoadFromImage(&alpha, 0) && device.uploadedFormat == PixelFormat::DXT5, "32bits global override");
		TextureEntity::g_bEnable32bitsTexture = true;
		device.SetBC(false);
		Check(texture.initWithImage(&alpha) && device.uploadedFormat == PixelFormat::A8R8G8B8, "unsupported BC fallback");
		device.SetBC(true);
		ParaImage oddSize;
		std::vector<uint8_t> oddPixels(3 * 5 * 4, 255);
		Check(oddSize.initWithRawData(oddPixels.data(), oddPixels.size(), 3, 5, 32), "unaligned image");
		Check(texture.initWithImage(&oddSize) && device.uploadedFormat == PixelFormat::A8R8G8B8, "unaligned BC base upload must fall back");

		auto dds = MakeDDS();
		ParaImage gpuImage, cpuImage;
		Check(gpuImage.initWithImageData(dds.data(), dds.size(), true), "DDS preserve load");
		Check(gpuImage.isCompressed() && gpuImage.getNumberOfMipmaps() == 4, "DDS format/mips lost");
		Check(texture.initWithImage(&gpuImage), "DDS upload");
		Check(device.uploadedFormat == PixelFormat::DXT5 && device.uploadedMips.size() == 4, "DDS upload expanded");
		size_t offset = 128;
		for (const auto& mip : device.uploadedMips)
		{
			Check(std::equal(mip.begin(), mip.end(), dds.begin() + offset), "DDS block bytes changed");
			offset += mip.size();
		}
		Check(offset == dds.size(), "DDS mip tail lost");
		Check(cpuImage.initWithImageData(dds.data(), dds.size()) && !cpuImage.isCompressed(), "CPU consumers must still decode DDS");
		Check(named.LoadFromMemory(reinterpret_cast<const char*>(dds.data()), static_cast<DWORD>(dds.size()), 0) == S_OK &&
			device.uploadedFormat == PixelFormat::A8R8G8B8, "serial DDS 32bits opt-out");
		Check(texture.initWithImage(&gpuImage, PixelFormat::A8R8G8B8), "DDS explicit 32bits upload");
		Check(device.uploadedMips.size() == 4 && device.uploadedMips[0].size() == 256 && device.uploadedMips[3].size() == 4, "DDS decoded mip sizes");
		ParaImage truncated, tooManyMips;
		Check(!truncated.initWithImageData(dds.data(), dds.size() - 1, true), "truncated DDS accepted");
		dds[28] = 17;
		Check(!tooManyMips.initWithImageData(dds.data(), dds.size(), true), "invalid mip count accepted");
		device.failUpload = true;
		Check(!texture.initWithImage(&alpha), "upload failure hidden");
		Check(!named.LoadFromImage(&alpha, 0), "asset upload failure hidden");
	}
	CGlobals::SetRenderDevice(previous);
	std::puts("Texture upload and DDS tests passed");
}
