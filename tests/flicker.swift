// Flicker under camera motion. Records runs with a steadily moving camera and
// measures how unevenly each pixel changes: |next - 2 * this + previous| of its
// brightness, after turning is undone exactly for the turning run. Smooth motion
// scores near zero; crawling, sparkling and popping score high.
// Usage: swiftc -O tests/flicker.swift -o /tmp/flicker && /tmp/flicker build-mac/King outdir [quality]
import Foundation
import CoreGraphics
import ImageIO

let args = CommandLine.arguments
guard args.count >= 3 else { print("usage: flicker KING outdir [quality]"); exit(2) }
let king = args[1], out = args[2], quality = args.count > 3 ? args[3] : "high"
let W = 960, H = 540, frames = 90

func load(_ path: String) -> [Float] {
    let src = CGImageSourceCreateWithURL(URL(fileURLWithPath: path) as CFURL, nil)!
    let image = CGImageSourceCreateImageAtIndex(src, 0, nil)!
    var grey = [UInt8](repeating: 0, count: W * H)
    let context = CGContext(data: &grey, width: W, height: H, bitsPerComponent: 8, bytesPerRow: W,
                            space: CGColorSpaceCreateDeviceGray(), bitmapInfo: CGImageAlphaInfo.none.rawValue)!
    context.draw(image, in: CGRect(x: 0, y: 0, width: W, height: H))
    return grey.map { Float($0) }
}

func save(_ rgb: [UInt8], _ w: Int, _ h: Int, _ path: String) {
    var data = rgb
    let context = CGContext(data: &data, width: w, height: h, bitsPerComponent: 8, bytesPerRow: w * 4,
                            space: CGColorSpaceCreateDeviceRGB(), bitmapInfo: CGImageAlphaInfo.noneSkipLast.rawValue)!
    let dest = CGImageDestinationCreateWithURL(URL(fileURLWithPath: path) as CFURL, "public.png" as CFString, 1, nil)!
    CGImageDestinationAddImage(dest, context.makeImage()!, nil)
    CGImageDestinationFinalize(dest)
}

// The 60 degree vertical view, to undo a turn of `yaw` radians about the eye.
let focal = Float(H) / 2 / tan(Float.pi / 6)
func turned(_ image: [Float], _ yaw: Float) -> [Float] {
    var result = [Float](repeating: -1, count: W * H)
    let c = cos(yaw), s = sin(yaw)
    for y in 0..<H {
        for x in 0..<W {
            let dx = (Float(x) + 0.5 - Float(W) / 2) / focal, dy = (Float(y) + 0.5 - Float(H) / 2) / focal
            let z = c - s * dx
            let u = (s + c * dx) / z * focal + Float(W) / 2 - 0.5, v = dy / z * focal + Float(H) / 2 - 0.5
            if u < 0 || v < 0 || u >= Float(W - 1) || v >= Float(H - 1) { continue }
            let iu = Int(u), iv = Int(v), fu = u - Float(iu), fv = v - Float(iv), i = iv * W + iu
            result[y * W + x] = (image[i] * (1 - fu) + image[i + 1] * fu) * (1 - fv) + (image[i + W] * (1 - fu) + image[i + W + 1] * fu) * fv
        }
    }
    return result
}

struct Run { let name: String; let drift: (Float, Float, Float) }
let runs = [Run(name: "walk", drift: (0, 0.012, 0)), Run(name: "strafe", drift: (0.012, 0, 0)), Run(name: "turn", drift: (0, 0, 0.08))]
try? FileManager.default.createDirectory(atPath: out, withIntermediateDirectories: true)

for (hour, time) in [("15.8", "day"), ("21.5", "night")] {
    for run in runs {
        let dir = "\(out)/\(time)_\(run.name)"
        try? FileManager.default.removeItem(atPath: dir)
        let p = Process()
        p.executableURL = URL(fileURLWithPath: king)
        p.arguments = ["--scene", "campus", "--size", "\(W)x\(H)", "--quality", quality, "--camera", "0,1.7,-18.9,0,0",
                       "--drift", "\(run.drift.0),\(run.drift.1),\(run.drift.2)", "--record", dir, "--frames", "\(frames)"]
        var env = ProcessInfo.processInfo.environment
        env["KING_CAMPUS_HOUR"] = hour
        p.environment = env
        p.standardOutput = FileHandle.nullDevice
        try p.run()
        p.waitUntilExit()

        var heat = [Float](repeating: 0, count: W * H)
        var images = (0..<frames).map { load(String(format: "%@/frame_%05d.png", dir, $0)) }
        let yaw = run.drift.2 * Float.pi / 180
        for k in 1..<(frames - 1) {
            let a = yaw == 0 ? images[k - 1] : turned(images[k - 1], yaw)
            let c = yaw == 0 ? images[k + 1] : turned(images[k + 1], -yaw)
            for i in 0..<W * H where a[i] >= 0 && c[i] >= 0 {
                let d = abs(a[i] - 2 * images[k][i] + c[i])
                if d > 16 { heat[i] += 1 } // a visible jump
            }
        }
        // Share of pixel frames that jump, by horizontal third of the picture.
        var line = "\(time) \(run.name):"
        for (band, y0, y1) in [("top", 0, 180), ("middle", 180, 360), ("bottom", 360, 540)] {
            var sum: Float = 0
            for i in (y0 * W)..<(y1 * W) { sum += heat[i] }
            line += String(format: "  %@ %.3f%%", band, 100 * sum / Float((y1 - y0) * W * (frames - 2)))
        }
        print(line)
        // Where it happens: the last frame, dimmed, with jumping pixels in red.
        var sheet = [UInt8](repeating: 255, count: W * H * 4)
        let last = images[frames - 1]
        for i in 0..<W * H {
            let hot = min(1, heat[i] / 8)
            let base = last[i] * 0.55
            sheet[i * 4] = UInt8(base * (1 - hot) + 255 * hot)
            sheet[i * 4 + 1] = UInt8(base * (1 - hot))
            sheet[i * 4 + 2] = UInt8(base * (1 - hot))
        }
        save(sheet, W, H, "\(out)/\(time)_\(run.name)_heat.png")
        images = []
    }
}
