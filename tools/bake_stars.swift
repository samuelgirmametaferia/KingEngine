// Bakes the night sky texture from NASA's Deep Star Maps 2020 (celestial
// coordinates, lat-long). Only stars that would show over a city are kept.
// Usage: swift tools/bake_stars.swift starmap_2020_4k.exr assets/campus/stars.png
import Foundation
import CoreGraphics
import ImageIO

let args = CommandLine.arguments
guard args.count == 3,
      let source = CGImageSourceCreateWithURL(URL(fileURLWithPath: args[1]) as CFURL, nil),
      let image = CGImageSourceCreateImageAtIndex(source, 0, nil) else { fatalError("usage: bake_stars.swift map.exr stars.png") }
let w = image.width, h = image.height
var pixels = [Float](repeating: 0, count: w * h * 4)
let info = CGBitmapInfo.floatComponents.rawValue | CGBitmapInfo.byteOrder32Little.rawValue | CGImageAlphaInfo.noneSkipLast.rawValue
pixels.withUnsafeMutableBytes { bytes in
    let context = CGContext(data: bytes.baseAddress, width: w, height: h, bitsPerComponent: 32, bytesPerRow: w * 16,
                            space: CGColorSpace(name: CGColorSpace.extendedLinearSRGB)!, bitmapInfo: info)!
    context.draw(image, in: CGRect(x: 0, y: 0, width: w, height: h))
}
var lum = [Float](repeating: 0, count: w * h)
for i in 0..<w * h { lum[i] = 0.2126 * pixels[i * 4] + 0.7152 * pixels[i * 4 + 1] + 0.0722 * pixels[i * 4 + 2] }
let sorted = lum.sorted()
for q in [0.5, 0.9, 0.99, 0.999, 0.9999, 1.0] { print(q, sorted[min(w * h - 1, Int(Double(w * h) * q))]) }
// The faint floor is what city glow drowns; full white is a bright star.
let floorValue = sorted[Int(Double(w * h) * 0.9985)]
let white = sorted[Int(Double(w * h) * 0.99995)]
var grey = [UInt8](repeating: 0, count: w * h)
for i in 0..<w * h {
    let v = max(0, min(1, (lum[i] - floorValue) / (white - floorValue)))
    grey[i] = UInt8(v.squareRoot() * 255 + 0.5) // stored as a square root for precision
}
print("lit texels", grey.filter { $0 > 0 }.count)
let out = CGContext(data: &grey, width: w, height: h, bitsPerComponent: 8, bytesPerRow: w,
                    space: CGColorSpaceCreateDeviceGray(), bitmapInfo: CGImageAlphaInfo.none.rawValue)!
let destination = CGImageDestinationCreateWithURL(URL(fileURLWithPath: args[2]) as CFURL, "public.png" as CFString, 1, nil)!
CGImageDestinationAddImage(destination, out.makeImage()!, nil)
CGImageDestinationFinalize(destination)
