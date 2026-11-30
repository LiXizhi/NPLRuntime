// Drive the foreground QA window in logical window points.
import Cocoa
import CoreGraphics
let args = Array(CommandLine.arguments.dropFirst())
guard args.count >= 2, let pid = Int32(args[0]),
      let app = NSRunningApplication(processIdentifier: pid),
      app.bundleIdentifier?.hasPrefix("io.paracraft.qa.") == true,
      let windows = CGWindowListCopyWindowInfo([.optionOnScreenOnly], 0) as? [[String: Any]],
      let window = windows.first(where: { ($0[kCGWindowOwnerPID as String] as? Int32) == pid && ($0[kCGWindowLayer as String] as? Int) == 0 && ($0[kCGWindowBounds as String] as? [String: CGFloat])?["Width"] == 1280 }),
      let bounds = window[kCGWindowBounds as String] as? [String: CGFloat],
      bounds["Width"] == 1280, bounds["Height"] == 752 else { exit(2) }
if args[1] != "info" {
    app.activate(options: [])
    for _ in 0..<20 where !app.isActive { Thread.sleep(forTimeInterval: 0.1) }
    guard app.isActive else {
        FileHandle.standardError.write(Data("Bring the isolated Paracraft QA window to the foreground.\n".utf8))
        exit(3)
    }
}
let source = CGEventSource(stateID: .hidSystemState)
for token in args.dropFirst() {
    let a = token.split(separator: ",").map(String.init)
    if a[0] == "info" { print(window[kCGWindowNumber as String]!, window[kCGWindowName as String] ?? ""); continue }
    if a[0] == "wait", a.count == 2, let t = Double(a[1]), t.isFinite, t >= 0 { Thread.sleep(forTimeInterval:t); continue }
    if a[0] == "key", a.count == 2, let code = UInt16(a[1]) {
        for down in [true,false] { CGEvent(keyboardEventSource:source,virtualKey:code,keyDown:down)?.post(tap:.cghidEventTap); usleep(80000) }
    } else if a[0] == "slide", a.count == 5 {
        guard let x = Double(a[1]), let y = Double(a[2]), let u = Double(a[3]), let v = Double(a[4]) else { exit(4) }
        for i in -1...17 {
            let t = Double(min(max(i,0),16))/16
            let pt = CGPoint(x:bounds["X"]!+x+(u-x)*t, y:bounds["Y"]!+y+(v-y)*t)
            let kind: CGEventType = i == -1 ? .mouseMoved : i == 0 ? .leftMouseDown : i == 17 ? .leftMouseUp : .leftMouseDragged
            CGEvent(mouseEventSource:source,mouseType:kind,mouseCursorPosition:pt,mouseButton:.left)?.post(tap:.cghidEventTap)
            usleep(45000)
        }
    } else if ["click","right","move"].contains(a[0]), a.count == 3, let x = Double(a[1]), let y = Double(a[2]) {
        let pos = CGPoint(x:bounds["X"]! + x, y:bounds["Y"]! + y)
        let right = a[0] == "right"
        for kind: CGEventType in (a[0] == "move" ? [.mouseMoved] : [.mouseMoved,right ? .rightMouseDown : .leftMouseDown,right ? .rightMouseUp : .leftMouseUp]) {
            CGEvent(mouseEventSource:source, mouseType:kind, mouseCursorPosition:pos, mouseButton:right ? .right : .left)?.post(tap:.cghidEventTap)
            usleep(100000)
        }
    } else { exit(4) }
    usleep(220000)
}
