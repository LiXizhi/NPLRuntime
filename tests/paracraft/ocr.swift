import Foundation
import Vision

for path in CommandLine.arguments.dropFirst() {
    let request = VNRecognizeTextRequest()
    request.recognitionLevel = .accurate
    request.recognitionLanguages = ["en-US", "zh-Hans", "zh-Hant"]
    try VNImageRequestHandler(url: URL(fileURLWithPath: path)).perform([request])
    let lines = (request.results ?? []).compactMap { $0.topCandidates(1).first?.string }
    let result = try JSONEncoder().encode(lines)
    print(String(decoding: result, as: UTF8.self))
}
