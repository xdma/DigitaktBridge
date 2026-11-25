// text_masks.swift - renders text lines to 8-bit coverage masks with CoreText (macOS), for tools/raster.py.
//
// Usage: swift tools/text_masks.swift <jobs.json>
// jobs.json: [{"font": "<ttf path>", "size": 48.0, "text": "DT Track", "out": "<file>"}, ...]
// Each output file: u32 width, u32 height, u32 baseline (pixels from the top), u32 0, then width*height
// coverage bytes, row by row from the top. The image is the line's typographic box plus one pixel each side.
import CoreGraphics
import CoreText
import Foundation

struct Job: Decodable { let font: String; let size: Double; let text: String; let out: String }

let data = try Data(contentsOf: URL(fileURLWithPath: CommandLine.arguments[1]))
let jobs = try JSONDecoder().decode([Job].self, from: data)
var fonts: [String: CGFont] = [:]

for job in jobs {
    if fonts[job.font] == nil {
        guard let provider = CGDataProvider(filename: job.font), let cg = CGFont(provider) else {
            fatalError("cannot load font \(job.font)")
        }
        fonts[job.font] = cg
    }
    let font = CTFontCreateWithGraphicsFont(fonts[job.font]!, CGFloat(job.size), nil, nil)
    let attrs: [NSAttributedString.Key: Any] = [
        NSAttributedString.Key(kCTFontAttributeName as String): font,
        NSAttributedString.Key(kCTForegroundColorFromContextAttributeName as String): true,
    ]
    let line = CTLineCreateWithAttributedString(NSAttributedString(string: job.text, attributes: attrs))
    var ascent: CGFloat = 0, descent: CGFloat = 0, leading: CGFloat = 0
    let width = CTLineGetTypographicBounds(line, &ascent, &descent, &leading)
    let w = Int(ceil(width)) + 2, h = Int(ceil(ascent + descent)) + 2
    var buf = [UInt8](repeating: 0, count: w * h)
    let ctx = CGContext(data: &buf, width: w, height: h, bitsPerComponent: 8, bytesPerRow: w,
                        space: CGColorSpaceCreateDeviceGray(), bitmapInfo: CGImageAlphaInfo.none.rawValue)!
    ctx.setShouldAntialias(true)
    ctx.setShouldSmoothFonts(false)
    ctx.setFillColor(gray: 1, alpha: 1)
    ctx.textPosition = CGPoint(x: 1, y: 1 + ceil(descent))
    CTLineDraw(line, ctx)
    // (Row 0 of the context's memory is the top row of the picture.)
    var out = Data()
    for v in [UInt32(w), UInt32(h), UInt32(1 + Int(ceil(ascent))), 0] {
        var le = v.littleEndian
        out.append(Data(bytes: &le, count: 4))
    }
    out.append(contentsOf: buf)
    try out.write(to: URL(fileURLWithPath: job.out))
}
