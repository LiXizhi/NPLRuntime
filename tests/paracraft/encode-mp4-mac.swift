// Zero-dependency macOS AVFoundation H.264 MP4 encoder & duration probe for QA frame sequences.
// Usage:
//   encode-mp4-mac encode <fps> <output.mp4> <frame1.jpg> [frame2.jpg ...]
//   encode-mp4-mac duration <input.mp4>
import AppKit
import AVFoundation
import CoreVideo
import Foundation

@main
struct EncodeMP4Mac {
    static func makePixelBuffer(from cgImage: CGImage, width: Int, height: Int) -> CVPixelBuffer? {
        var pixelBuffer: CVPixelBuffer?
        let attrs: [CFString: Any] = [
            kCVPixelBufferCGImageCompatibilityKey: true,
            kCVPixelBufferCGBitmapContextCompatibilityKey: true,
        ]
        let status = CVPixelBufferCreate(
            kCFAllocatorDefault,
            width,
            height,
            kCVPixelFormatType_32ARGB,
            attrs as CFDictionary,
            &pixelBuffer
        )
        guard status == kCVReturnSuccess, let pb = pixelBuffer else { return nil }

        CVPixelBufferLockBaseAddress(pb, [])
        defer { CVPixelBufferUnlockBaseAddress(pb, []) }
        guard let base = CVPixelBufferGetBaseAddress(pb) else { return nil }

        let colorSpace = CGColorSpaceCreateDeviceRGB()
        guard let ctx = CGContext(
            data: base,
            width: width,
            height: height,
            bitsPerComponent: 8,
            bytesPerRow: CVPixelBufferGetBytesPerRow(pb),
            space: colorSpace,
            bitmapInfo: CGImageAlphaInfo.noneSkipFirst.rawValue
        ) else { return nil }

        ctx.interpolationQuality = .high
        ctx.draw(cgImage, in: CGRect(x: 0, y: 0, width: width, height: height))
        return pb
    }

    static func main() async throws {
        let args = Array(CommandLine.arguments.dropFirst())
        guard let sub = args.first else {
            fputs("Usage: encode-mp4-mac <encode|duration> ...\n", stderr)
            exit(2)
        }

        if sub == "duration" {
            guard args.count >= 2 else { exit(2) }
            let asset = AVURLAsset(url: URL(fileURLWithPath: args[1]))
            let dur = try await asset.load(.duration)
            print(String(format: "%.4f", dur.seconds.isFinite ? dur.seconds : 0.0))
            return
        }

        if sub == "concat" {
            guard args.count >= 3 else { exit(2) }
            let outURL = URL(fileURLWithPath: args[1])
            try? FileManager.default.removeItem(at: outURL)
            let comp = AVMutableComposition()
            guard let vTrack = comp.addMutableTrack(withMediaType: .video, preferredTrackID: kCMPersistentTrackID_Invalid) else {
                exit(4)
            }
            var cursor = CMTime.zero
            var durations: [Double] = []
            for p in args.dropFirst(2) {
                let asset = AVURLAsset(url: URL(fileURLWithPath: p))
                if let src = try await asset.loadTracks(withMediaType: .video).first {
                    let range = try await src.load(.timeRange)
                    try vTrack.insertTimeRange(range, of: src, at: cursor)
                    durations.append(range.duration.seconds)
                    cursor = cursor + range.duration
                }
            }
            guard let exporter = AVAssetExportSession(asset: comp, presetName: AVAssetExportPresetHighestQuality) else {
                exit(5)
            }
            exporter.shouldOptimizeForNetworkUse = true
            try await exporter.export(to: outURL, as: .mp4)
            let outData = try JSONSerialization.data(withJSONObject: durations)
            FileHandle.standardOutput.write(outData)
            return
        }

        guard sub == "encode", args.count >= 4, let fps = Int32(args[1]), fps > 0 else {
            fputs("Usage: encode-mp4-mac encode <fps> <output.mp4> <frame1> [frame2 ...]\n", stderr)
            exit(2)
        }

        let outURL = URL(fileURLWithPath: args[2])
        let framePaths = Array(args.dropFirst(3))

        var cgFrames: [CGImage] = []
        for p in framePaths {
            let url = URL(fileURLWithPath: p)
            if let src = CGImageSourceCreateWithURL(url as CFURL, nil),
               let img = CGImageSourceCreateImageAtIndex(src, 0, nil) {
                cgFrames.append(img)
            }
        }
        guard let first = cgFrames.first else {
            fputs("No readable input frames\n", stderr)
            exit(3)
        }

        let width = max(2, first.width - (first.width % 2))
        let height = max(2, first.height - (first.height % 2))

        try? FileManager.default.removeItem(at: outURL)
        try FileManager.default.createDirectory(
            at: outURL.deletingLastPathComponent(),
            withIntermediateDirectories: true
        )

        let writer = try AVAssetWriter(outputURL: outURL, fileType: .mp4)
        writer.shouldOptimizeForNetworkUse = true

        let videoSettings: [String: Any] = [
            AVVideoCodecKey: AVVideoCodecType.h264,
            AVVideoWidthKey: width,
            AVVideoHeightKey: height,
            AVVideoCompressionPropertiesKey: [
                AVVideoAverageBitRateKey: max(600_000, width * height * 3),
                AVVideoProfileLevelKey: AVVideoProfileLevelH264BaselineAutoLevel,
            ],
        ]
        let input = AVAssetWriterInput(mediaType: .video, outputSettings: videoSettings)
        input.expectsMediaDataInRealTime = false
        let adaptor = AVAssetWriterInputPixelBufferAdaptor(
            assetWriterInput: input,
            sourcePixelBufferAttributes: [
                kCVPixelBufferPixelFormatTypeKey as String: Int(kCVPixelFormatType_32ARGB),
                kCVPixelBufferWidthKey as String: width,
                kCVPixelBufferHeightKey as String: height,
            ]
        )

        guard writer.canAdd(input) else {
            fputs("Cannot add H.264 input to AVAssetWriter\n", stderr)
            exit(4)
        }
        writer.add(input)
        guard writer.startWriting() else {
            fputs("AVAssetWriter startWriting failed: \(String(describing: writer.error))\n", stderr)
            exit(5)
        }
        writer.startSession(atSourceTime: .zero)

        for (idx, cg) in cgFrames.enumerated() {
            while !input.isReadyForMoreMediaData {
                try await Task.sleep(nanoseconds: 5_000_000)
            }
            guard let pb = makePixelBuffer(from: cg, width: width, height: height) else {
                fputs("Failed creating pixel buffer for frame \(idx)\n", stderr)
                exit(6)
            }
            let pts = CMTime(value: Int64(idx), timescale: fps)
            if !adaptor.append(pb, withPresentationTime: pts) {
                fputs("Failed appending frame \(idx): \(String(describing: writer.error))\n", stderr)
                exit(7)
            }
        }
        // Hold final frame for 1 extra tick so short clips have clean tail duration
        if let lastCG = cgFrames.last, let pb = makePixelBuffer(from: lastCG, width: width, height: height) {
            while !input.isReadyForMoreMediaData {
                try await Task.sleep(nanoseconds: 5_000_000)
            }
            _ = adaptor.append(pb, withPresentationTime: CMTime(value: Int64(cgFrames.count), timescale: fps))
        }

        input.markAsFinished()
        await writer.finishWriting()
        if writer.status != .completed {
            fputs("AVAssetWriter finish failed: \(String(describing: writer.error))\n", stderr)
            exit(8)
        }
    }
}
