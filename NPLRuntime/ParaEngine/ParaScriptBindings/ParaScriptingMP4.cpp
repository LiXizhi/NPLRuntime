// Desktop, synchronous, silent H.264 export. Simulation ticks belong to NPL.
// Uses the same pre-presentation readback as ParaMovie.RenderAndCapture.
#include "ParaEngine.h"
#include "ParaScriptingMovie.h"

#ifdef NPLRUNTIME_MP4
#include "ParaEngineAppBase.h"
#include "ParaFile.h"
#include <cerrno>
#include <cstdint>
#include <cstring>
#include <memory>
#include <vector>
extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/opt.h>
#include <libswscale/swscale.h>
}
#if LIBAVCODEC_VERSION_MAJOR < 59 || LIBAVFORMAT_VERSION_MAJOR < 59
#error "NPLRUNTIME_MP4 requires FFmpeg 5 or later"
#endif
#endif

using namespace ParaEngine;
using ParaScripting::ParaMovie;

#ifdef NPLRUNTIME_MP4
namespace
{
	thread_local std::string lastError;

	bool Fail(const std::string& what, int code = 0)
	{
		lastError = what;
		if (code < 0)
		{
			char reason[AV_ERROR_MAX_STRING_SIZE] = {};
			av_strerror(code, reason, sizeof(reason));
			lastError += std::string(": ") + reason;
		}
		return false;
	}

	const AVCodec* Encoder()
	{
		const auto* encoder = avcodec_find_encoder_by_name("libx264");
		return encoder ? encoder : avcodec_find_encoder_by_name("libopenh264");
	}

	// Route muxer I/O through ParaEngine. CParaFile::SetFilePointer uses a
	// signed 32-bit offset. Reject oversized recordings instead of wrapping.
	struct Movie
	{
		CParaFile file;
		std::string path, temporary;
		int64_t cursor = 0, size = 0, frames = 0;
		int sourceWidth = 0, sourceHeight = 0;
		bool rgbSource = false;
		std::vector<uint32_t> pixels;
		AVFormatContext* format = nullptr;
		AVIOContext* io = nullptr;
		AVCodecContext* codec = nullptr;
		AVStream* stream = nullptr;
		AVFrame* frame = nullptr;
		AVPacket* packet = nullptr;
		SwsContext* scaler = nullptr;
		bool rendering = false;

		~Movie()
		{
			if (io)
			{
				av_freep(&io->buffer);
				avio_context_free(&io);
			}
			avformat_free_context(format);
			avcodec_free_context(&codec);
			av_packet_free(&packet);
			av_frame_free(&frame);
			sws_freeContext(scaler);
			file.close();
			if (!temporary.empty())
				CParaFile::DeleteFile(temporary);
		}

#if LIBAVFORMAT_VERSION_MAJOR >= 61
		static int Write(void* opaque, const uint8_t* data, int bytes)
#else
		static int Write(void* opaque, uint8_t* data, int bytes)
#endif
		{
			auto& self = *static_cast<Movie*>(opaque);
			if (self.cursor + bytes > INT32_MAX)
				return AVERROR(EFBIG);
			if (self.file.write(data, bytes) != bytes)
				return AVERROR(EIO);
			self.cursor += bytes;
			if (self.cursor > self.size)
				self.size = self.cursor;
			return bytes;
		}

		static int64_t Seek(void* opaque, int64_t offset, int origin)
		{
			auto& self = *static_cast<Movie*>(opaque);
			origin &= ~AVSEEK_FORCE;
			if (origin == AVSEEK_SIZE)
				return self.size;
			if (origin == SEEK_CUR)
				offset += self.cursor;
			else if (origin == SEEK_END)
				offset += self.size;
			else if (origin != SEEK_SET)
				return AVERROR(EINVAL);
			if (offset < 0 || offset > INT32_MAX)
				return AVERROR(EINVAL);
			self.file.SetFilePointer(static_cast<int>(offset), FILE_BEGIN);
			self.cursor = offset;
			return offset;
		}

		bool Open(const std::string& filename, int width, int height, int fps, bool fromRGB)
		{
			rgbSource = fromRGB;
			const AVCodec* encoder = Encoder();
			if (!encoder)
				return Fail("MP4 requires a CPU H.264 encoder");
			if (filename.size() < 5 || filename.substr(filename.size()-4) != ".mp4"
				|| filename.find_first_of("*?") != std::string::npos
				|| filename.find("://") != std::string::npos
				|| filename.find("..") != std::string::npos || filename.find('\0') != std::string::npos)
				return Fail("Expected a local .mp4 path");
			path = CParaFile::IsAbsolutePath(filename) ? filename : CParaFile::GetWritablePath() + filename;
			if (!CParaFile::IsWritablePath(path) || CParaFile::DoesFileExist(path.c_str(), false)
				|| CParaFile::DoesFileExist((path+".part").c_str(), false))
				return Fail("MP4 path is not writable or already exists");
			if (rgbSource)
			{
				sourceWidth = width;
				sourceHeight = height;
			}
			else
			{
				auto* device = CGlobals::GetRenderDevice();
				if (!device)
					return Fail("MP4 screen recording requires a render device");
				sourceWidth = static_cast<int>(device->GetBackBufferWidth());
				sourceHeight = static_cast<int>(device->GetBackBufferHeight());
				if (width == 0 && height == 0)
				{
					width = sourceWidth & ~1;
					height = sourceHeight & ~1;
				}
			}
			if (sourceWidth < 2 || sourceHeight < 2 || sourceWidth > 8192 || sourceHeight > 8192
				|| width < 2 || height < 2 || width > 8192 || height > 8192
				|| ((width | height) & 1) || fps < 1 || fps > 240)
				return Fail("MP4 requires even dimensions 2..8192 and fps 1..240");
			int rc = avformat_alloc_output_context2(&format, nullptr, "mp4", nullptr);
			if (rc < 0 || !format)
				return Fail("MP4 muxer unavailable", rc);
			stream = avformat_new_stream(format, nullptr);
			codec = avcodec_alloc_context3(encoder);
			frame = av_frame_alloc();
			packet = av_packet_alloc();
			if (!stream || !codec || !frame || !packet)
				return Fail("MP4 allocation failed");
			codec->width = width;
			codec->height = height;
			codec->time_base = AVRational{1, fps};
			codec->framerate = AVRational{fps, 1};
			codec->pix_fmt = AV_PIX_FMT_YUV420P;
			codec->thread_count = 2;
			codec->gop_size = fps * 2;
			codec->max_b_frames = 0;
			if (format->oformat->flags & AVFMT_GLOBALHEADER)
				codec->flags |= AV_CODEC_FLAG_GLOBAL_HEADER;
			if (std::string(encoder->name) == "libx264")
			{
				av_opt_set(codec->priv_data, "preset", "veryfast", 0);
				av_opt_set(codec->priv_data, "crf", "17", 0);
			}
			else
				codec->bit_rate = int64_t(width)*height*fps/5;
			if ((rc = avcodec_open2(codec, encoder, nullptr)) < 0 ||
				(rc = avcodec_parameters_from_context(stream->codecpar, codec)) < 0)
				return Fail("H.264 initialization failed", rc);
			stream->time_base = codec->time_base;
			stream->avg_frame_rate = codec->framerate;
			frame->format = codec->pix_fmt;
			frame->width = width;
			frame->height = height;
			if ((rc = av_frame_get_buffer(frame, 32)) < 0)
				return Fail("MP4 frame allocation failed", rc);
			const auto inputFormat = rgbSource ? AV_PIX_FMT_RGB24 : AV_PIX_FMT_RGBA;
			scaler = sws_getContext(sourceWidth, sourceHeight, inputFormat, width, height,
				codec->pix_fmt, SWS_BICUBIC, nullptr, nullptr, nullptr);
			if (!scaler)
				return Fail("MP4 pixel conversion unavailable");
			// Keep SIMD padding after the last row. The caller's NPL string may
			// end at a page boundary and must never be read past its length.
			const size_t bytes = size_t(sourceWidth) * sourceHeight * (rgbSource ? 3 : 4);
			pixels.resize((bytes + AV_INPUT_BUFFER_PADDING_SIZE + 3) / 4);
			constexpr int capacity = 65536;
			auto* buffer = static_cast<uint8_t*>(av_malloc(capacity));
			if (buffer)
				io = avio_alloc_context(buffer, capacity, 1, this, nullptr, Write, Seek);
			if (!io)
			{
				av_free(buffer);
				return Fail("MP4 output buffer unavailable");
			}
			if (!file.CreateNewFile((path+".part").c_str()))
				return Fail("Cannot open MP4 output");
			temporary = path + ".part";
			format->flags |= AVFMT_FLAG_CUSTOM_IO;
			format->pb = io;
			rc = avformat_write_header(format, nullptr);
			return rc >= 0 || Fail("MP4 header failed", rc);
		}

		bool Encode(AVFrame* input)
		{
			int rc = avcodec_send_frame(codec, input);
			if (rc < 0)
				return Fail("H.264 input failed", rc);
			while ((rc = avcodec_receive_packet(codec, packet)) == 0)
			{
				packet->stream_index = stream->index;
				packet->duration = 1;
				av_packet_rescale_ts(packet, codec->time_base, stream->time_base);
				const int written = av_interleaved_write_frame(format, packet);
				av_packet_unref(packet);
				if (written < 0 || io->error < 0)
					return Fail("MP4 packet write failed", written < 0 ? written : io->error);
			}
			return rc == (input ? AVERROR(EAGAIN) : AVERROR_EOF) || Fail("H.264 output failed", rc);
		}

		bool Capture()
		{
			auto* app = dynamic_cast<CParaEngineAppBase*>(CGlobals::GetApp());
			auto* device = CGlobals::GetRenderDevice();
			if (!app || !device || !app->RenderForReadback())
				return Fail("MP4 render failed");
			if (static_cast<int>(device->GetBackBufferWidth()) != sourceWidth
				|| static_cast<int>(device->GetBackBufferHeight()) != sourceHeight)
				return Fail("Window resized during MP4 capture");
			if (!device->ReadPixels(0, 0, sourceWidth, sourceHeight, pixels.data()))
				return Fail("MP4 back-buffer read failed");
			const bool flip = !device->GetCaps().topLeftScreenOrigin;
			const auto* first = pixels.data() + (flip ? size_t(sourceHeight-1)*sourceWidth : 0);
			return Convert(reinterpret_cast<const uint8_t*>(first), sourceWidth * (flip ? -4 : 4));
		}

		bool Emit(const std::string& rgb)
		{
			if (rgb.size() != size_t(sourceWidth) * sourceHeight * 3)
				return Fail("MP4 expected exactly width * height * 3 RGB8 bytes");
			std::memcpy(pixels.data(), rgb.data(), rgb.size());
			return Convert(reinterpret_cast<const uint8_t*>(pixels.data()), sourceWidth * 3);
		}

		bool Convert(const uint8_t* first, int stride)
		{
			const uint8_t* planes[4] = {first};
			const int strides[4] = {stride};
			int rc = av_frame_make_writable(frame);
			if (rc < 0 || sws_scale(scaler, planes, strides, 0, sourceHeight, frame->data, frame->linesize) != codec->height)
				return Fail("MP4 frame conversion failed", rc);
			frame->pts = frames++;
			return Encode(frame);
		}

		bool Finish()
		{
			if (frames == 0)
				return Fail("No MP4 frames recorded");
			if (!Encode(nullptr))
				return false;
			const int rc = av_write_trailer(format);
			avio_flush(io);
			if (rc < 0 || io->error < 0)
				return Fail("MP4 trailer failed", rc < 0 ? rc : io->error);
			file.close();
			// The file abstraction closes buffered streams without returning a
			// flush status. Do not publish a truncated file on a full volume.
			if (size <= 0 || CParaFile::GetFileSize(temporary.c_str()) != size)
				return Fail("Incomplete MP4 output");
			if (CParaFile::DoesFileExist(path.c_str(), false) ||
				!CParaFile::MoveFile(temporary.c_str(), path.c_str()))
				return Fail("Cannot finalize MP4 output");
			temporary.clear();
			return true;
		}
	};
	thread_local std::unique_ptr<Movie> active;

	bool Begin(const std::string& path, int width, int height, int fps, bool rgb)
	{
		if (active)
			return Fail("An MP4 recording is already active");
		lastError.clear();
		auto movie = std::make_unique<Movie>();
		if (!movie->Open(path, width, height, fps, rgb))
			return false;
		active = std::move(movie);
		return true;
	}

	bool WriteFrame(const std::string* rgb)
	{
		if (!active || active->rendering)
			return Fail("No available MP4 session");
		if (active->rgbSource != (rgb != nullptr))
			return Fail("Frame type does not match the active MP4 session");
		lastError.clear();
		active->rendering = true;
		const bool ok = rgb ? active->Emit(*rgb) : active->Capture();
		active->rendering = false;
		if (!ok)
			active.reset();
		return ok;
	}
}

bool ParaMovie::IsMP4Supported()
{
	return Encoder() != nullptr && av_guess_format("mp4", nullptr, nullptr) != nullptr;
}
std::string ParaMovie::GetMP4Error() { return lastError; }

bool ParaMovie::BeginMP4(const std::string& filename, int width, int height, int fps)
{
	return Begin(filename, width, height, fps, false);
}

bool ParaMovie::BeginMP4RGB(const std::string& filename, int width, int height, int fps)
{
	return Begin(filename, width, height, fps, true);
}

bool ParaMovie::WriteMP4Frame() { return WriteFrame(nullptr); }
bool ParaMovie::WriteMP4RGBFrame(const std::string& rgb) { return WriteFrame(&rgb); }

bool ParaMovie::EndMP4()
{
	if (!active || active->rendering)
		return Fail("No available MP4 session");
	lastError.clear();
	const bool ok = active->Finish();
	active.reset();
	return ok;
}

void ParaMovie::CancelMP4()
{
	if (active && !active->rendering)
		active.reset();
}

#else
bool ParaMovie::IsMP4Supported() { return false; }
std::string ParaMovie::GetMP4Error() { return "Client built without NPLRUNTIME_MP4"; }
bool ParaMovie::BeginMP4(const std::string&, int, int, int) { return false; }
bool ParaMovie::WriteMP4Frame() { return false; }
bool ParaMovie::BeginMP4RGB(const std::string&, int, int, int) { return false; }
bool ParaMovie::WriteMP4RGBFrame(const std::string&) { return false; }
bool ParaMovie::EndMP4() { return false; }
void ParaMovie::CancelMP4() {}
#endif
