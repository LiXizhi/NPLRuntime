// Capture just the selected Paracraft window to H.264 MP4, until the stop file exists.
import Cocoa
import ScreenCaptureKit
import AVFoundation
import Foundation

@available(macOS 15.0, *)
final class Recorder: NSObject, SCRecordingOutputDelegate {
    private let lock = NSLock()
    private var completion: Result<Void, Error>?

    var result: Result<Void, Error>? {
        lock.withLock { completion }
    }

    func recordingOutputDidFinishRecording(_ output: SCRecordingOutput) {
        lock.withLock { completion = .success(()) }
    }

    func recordingOutput(_ output: SCRecordingOutput, didFailWithError error: Error) {
        lock.withLock { completion = .failure(error) }
    }
}
@main struct Main {
    static func main() async throws {
        guard #available(macOS 15.0, *), (4...5).contains(CommandLine.arguments.count) else { exit(2) }
        _ = NSApplication.shared
        let args = CommandLine.arguments
        let content = try await SCShareableContent.excludingDesktopWindows(true, onScreenWindowsOnly:false)
        guard let window = content.windows.first(where: { String($0.windowID) == args[1] && $0.owningApplication?.bundleIdentifier.hasPrefix("io.paracraft.qa.") == true }) else { exit(3) }
        let config = SCStreamConfiguration()
        config.width = Int(window.frame.width); config.height = Int(window.frame.height)
        config.ignoreShadowsSingleWindow = true
        config.capturesAudio = args.count == 5 && args[4] == "--audio"
        config.minimumFrameInterval = CMTime(value:1,timescale:24)
        let stream = SCStream(filter:SCContentFilter(desktopIndependentWindow:window),configuration:config,delegate:nil)
        let rc = SCRecordingOutputConfiguration()
        rc.outputURL = URL(fileURLWithPath:args[2]); rc.outputFileType = .mp4; rc.videoCodecType = .h264
        let observer = Recorder()
        let output = SCRecordingOutput(configuration:rc,delegate:observer)
        try stream.addRecordingOutput(output)
        try await stream.startCapture()
        try Data().write(to: URL(fileURLWithPath:args[3]+".ready"))
        while !FileManager.default.fileExists(atPath:args[3]) && observer.result == nil { try await Task.sleep(for:.milliseconds(120)) }
        if let result = observer.result { try result.get() }
        try await stream.stopCapture()
        for _ in 0..<100 where observer.result == nil { try await Task.sleep(for:.milliseconds(100)) }
        guard let result = observer.result else { exit(4) }
        try result.get()
    }
}
