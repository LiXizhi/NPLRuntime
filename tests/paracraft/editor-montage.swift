// Append complete QA clips and extract their stills and timeline offsets.
import AppKit
import AVFoundation

struct Chapter: Encodable {
    let start: Double
    let end: Double
    let image: String
}

@main struct Montage {
    static func main() async throws {
        let urls = CommandLine.arguments.dropFirst().map { URL(fileURLWithPath: $0) }
        guard urls.count >= 3 else { throw CocoaError(.fileReadInvalidFileName) }
        let output = urls[0]
        let images = urls[1]
        let composition = AVMutableComposition()
        let video = composition.addMutableTrack(withMediaType: .video, preferredTrackID: kCMPersistentTrackID_Invalid)!
        let audio = composition.addMutableTrack(withMediaType: .audio, preferredTrackID: kCMPersistentTrackID_Invalid)!
        var cursor = CMTime.zero
        var chapters = [Chapter]()
        for source in urls.dropFirst(2) {
            let asset = AVURLAsset(url: source)
            guard let sourceVideo = try await asset.loadTracks(withMediaType: .video).first else {
                throw CocoaError(.fileReadCorruptFile, userInfo: [NSURLErrorKey: source])
            }
            let range = try await sourceVideo.load(.timeRange)
            try video.insertTimeRange(range, of: sourceVideo, at: cursor)
            if let sourceAudio = try await asset.loadTracks(withMediaType: .audio).first {
                let audioRange = try await sourceAudio.load(.timeRange).intersection(range)
                if audioRange.duration > .zero {
                    try audio.insertTimeRange(audioRange, of: sourceAudio,
                                              at: cursor + audioRange.start - range.start)
                }
            }

            let generator = AVAssetImageGenerator(asset: asset)
            generator.appliesPreferredTrackTransform = true
            generator.maximumSize = CGSize(width: 1000, height: 650)
            let still = try await generator.image(at: range.start + CMTimeMultiplyByFloat64(range.duration, multiplier: 0.82)).image
            let name = String(format: "%02d", chapters.count + 1) + "-" + source.deletingPathExtension().lastPathComponent + ".jpg"
            guard let jpeg = NSBitmapImageRep(cgImage: still).representation(using: .jpeg, properties: [.compressionFactor: 0.87]) else {
                throw CocoaError(.fileWriteUnknown)
            }
            try jpeg.write(to: images.appendingPathComponent(name))
            chapters.append(Chapter(start: cursor.seconds, end: (cursor + range.duration).seconds, image: name))
            cursor = cursor + range.duration
        }

        guard let exporter = AVAssetExportSession(asset: composition, presetName: AVAssetExportPresetHighestQuality) else {
            throw CocoaError(.fileWriteUnknown)
        }
        exporter.shouldOptimizeForNetworkUse = true
        try await exporter.export(to: output, as: .mp4)
        FileHandle.standardOutput.write(try JSONEncoder().encode(chapters))
    }
}
