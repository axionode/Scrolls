#pragma once
// Pictures (ADR-0012): sizes, PNG decode and encode, base64, facsimile processing. Portable, no Windows headers.
// The media store keeps only PNG and JPEG; other formats are converted to PNG when they come in (WIC, app side).
#include <string>
#include <string_view>

#include "core/base.h"

namespace sc::img {

struct Rgba {
    int w = 0, h = 0;
    std::vector<u8> px;   // w*h*4, straight (not premultiplied) alpha
    bool empty() const { return w <= 0 || h <= 0 || px.size() < (size_t)w * h * 4; }
    u8* at(int x, int y) { return &px[((size_t)y * w + x) * 4]; }
    const u8* at(int x, int y) const { return &px[((size_t)y * w + x) * 4]; }
};

struct Info {
    std::string mime;        // image/png, image/jpeg, image/gif, image/bmp, image/tiff, image/webp, "" unknown
    int w = 0, h = 0;
    int components = 0;      // JPEG: 1 gray, 3 YCbCr/RGB, 4 CMYK
    bool adobeInverted = false;   // JPEG CMYK written by Photoshop (inverted values)
    double dpiX = 0, dpiY = 0;
};
bool probe(const Bytes& data, Info& out);
inline bool probe(const std::string& data, Info& out) { return probe(Bytes(data.begin(), data.end()), out); }

bool decodePng(const Bytes& png, Rgba& out);
Bytes encodePng(const Rgba& im);
bool hasTransparency(const Rgba& im);

std::string base64(const u8* p, size_t n);
inline std::string base64(const Bytes& b) { return base64(b.data(), b.size()); }
Bytes unbase64(std::string_view s);

std::string extOf(const std::string& mime);     // "png", "jpeg"
std::string mimeOfExt(std::string ext);         // "png" -> image/png

// ---- facsimile processing (ADR-0012)
// White (or near white) background to transparency: pixels lighter than threshold become transparent, a soft ramp of
// width softness keeps antialiased edges smooth. threshold and softness are 0..255.
void removeBackground(Rgba& im, int threshold, int softness);
// Crops fully transparent margins (and, when the picture has no transparency, near white ones). Keeps pad pixels.
void autoCrop(Rgba& im, int pad = 2);
// Repaints every visible pixel in ink, keeping its coverage: darker source = denser ink.
void recolor(Rgba& im, uint32_t ink);
// Downscales so that the longer side is at most maxSide (box filter). For huge scans.
void limitSize(Rgba& im, int maxSide);

}  // namespace sc::img

namespace sc::img {
// JPEG without EXIF, XMP, IPTC, comments and other application segments (privacy, ADR-0010); orientation from EXIF
// (1 = as stored) so the caller can rotate before the tag is gone.
Bytes stripJpeg(const Bytes& jpeg, int* orientation = nullptr);
}  // namespace sc::img
