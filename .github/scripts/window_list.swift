// Lists the on-screen windows of one process: number, name, x, y, width, height, layer.
import CoreGraphics
import Foundation

let pid = Int(CommandLine.arguments[2]) ?? 0
let windows = CGWindowListCopyWindowInfo([.optionOnScreenOnly], kCGNullWindowID) as? [[String: Any]] ?? []
for window in windows where window[kCGWindowOwnerPID as String] as? Int == pid {
    let bounds = window[kCGWindowBounds as String] as? [String: Double] ?? [:]
    let fields: [Any] = [window[kCGWindowNumber as String] ?? 0, window[kCGWindowName as String] ?? "",
                         Int(bounds["X"] ?? 0), Int(bounds["Y"] ?? 0), Int(bounds["Width"] ?? 0),
                         Int(bounds["Height"] ?? 0), window[kCGWindowLayer as String] ?? 0]
    print(fields.map { "\($0)" }.joined(separator: "\t"))
}
