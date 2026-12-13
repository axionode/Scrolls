// Pictures: probe, PNG codec, base64, facsimile processing (ADR-0012). Portable.
#include "formats/image.h"

#include <algorithm>
#include <cmath>
#include <cstring>

#include "miniz.h"

namespace sc::img {

namespace {

uint32_t be32(const u8* p) { return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3]; }
uint16_t be16(const u8* p) { return (uint16_t)((p[0] << 8) | p[1]); }
uint16_t le16(const u8* p) { return (uint16_t)(p[0] | (p[1] << 8)); }
int32_t le32(const u8* p) { return (int32_t)((uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24)); }

int lum(const u8* p) { return (p[0] * 299 + p[1] * 587 + p[2] * 114) / 1000; }

bool probeJpeg(const Bytes& d, Info& o) {
    size_t i = 2, n = d.size();
    while (i + 4 <= n) {
        if (d[i] != 0xFF) { ++i; continue; }
        u8 m = d[i + 1];
        if (m == 0xFF) { ++i; continue; }
        if (m == 0xD8 || m == 0x01 || (m >= 0xD0 && m <= 0xD7)) { i += 2; continue; }
        if (m == 0xD9 || m == 0xDA) break;
        size_t len = be16(&d[i + 2]);
        if (len < 2 || i + 2 + len > n) break;
        const u8* s = &d[i + 4];
        if (m == 0xE0 && len >= 16 && memcmp(s, "JFIF", 5) == 0) {
            int units = s[7];
            double dx = be16(s + 8), dy = be16(s + 10);
            if (units == 1) { o.dpiX = dx; o.dpiY = dy; }
            else if (units == 2) { o.dpiX = dx * 2.54; o.dpiY = dy * 2.54; }
        } else if (m == 0xEE && len >= 14 && memcmp(s, "Adobe", 5) == 0) {
            o.adobeInverted = true;
        } else if ((m >= 0xC0 && m <= 0xCF) && m != 0xC4 && m != 0xC8 && m != 0xCC) {
            if (len >= 8) {
                o.h = be16(s + 1);
                o.w = be16(s + 3);
                o.components = s[5];
            }
        }
        i += 2 + len;
    }
    return o.w > 0 && o.h > 0;
}

}  // namespace

bool probe(const Bytes& d, Info& o) {
    o = {};
    if (d.size() >= 24 && memcmp(d.data(), "\x89PNG\r\n\x1a\n", 8) == 0) {
        o.mime = "image/png";
        o.w = (int)be32(&d[16]);
        o.h = (int)be32(&d[20]);
        // pHYs for the size in mm
        size_t i = 8;
        while (i + 12 <= d.size()) {
            uint32_t len = be32(&d[i]);
            if (i + 12 + (size_t)len > d.size()) break;
            if (memcmp(&d[i + 4], "pHYs", 4) == 0 && len >= 9 && d[i + 16] == 1) {
                o.dpiX = be32(&d[i + 8]) * 0.0254;
                o.dpiY = be32(&d[i + 12]) * 0.0254;
            }
            if (memcmp(&d[i + 4], "IDAT", 4) == 0) break;
            i += 12 + len;
        }
        return o.w > 0 && o.h > 0;
    }
    if (d.size() >= 4 && d[0] == 0xFF && d[1] == 0xD8 && d[2] == 0xFF) {
        o.mime = "image/jpeg";
        return probeJpeg(d, o);
    }
    if (d.size() >= 10 && memcmp(d.data(), "GIF8", 4) == 0) {
        o.mime = "image/gif";
        o.w = le16(&d[6]);
        o.h = le16(&d[8]);
        return true;
    }
    if (d.size() >= 26 && d[0] == 'B' && d[1] == 'M') {
        o.mime = "image/bmp";
        o.w = le32(&d[18]);
        o.h = std::abs(le32(&d[22]));
        return true;
    }
    if (d.size() >= 8 && ((d[0] == 'I' && d[1] == 'I' && d[2] == 42) || (d[0] == 'M' && d[1] == 'M' && d[3] == 42))) {
        o.mime = "image/tiff";
        return true;
    }
    if (d.size() >= 12 && memcmp(d.data(), "RIFF", 4) == 0 && memcmp(&d[8], "WEBP", 4) == 0) {
        o.mime = "image/webp";
        return true;
    }
    if (d.size() >= 12 && memcmp(&d[4], "ftyp", 4) == 0 && (memcmp(&d[8], "heic", 4) == 0 || memcmp(&d[8], "mif1", 4) == 0 || memcmp(&d[8], "heix", 4) == 0)) {
        o.mime = "image/heic";
        return true;
    }
    return false;
}

// ---------------------------------------------------------------- PNG

bool decodePng(const Bytes& d, Rgba& out) {
    out = {};
    if (d.size() < 33 || memcmp(d.data(), "\x89PNG\r\n\x1a\n", 8) != 0) return false;
    int w = 0, h = 0, depth = 0, ct = 0, interlace = 0;
    std::vector<u8> pal, trns, idat;
    size_t i = 8;
    while (i + 12 <= d.size()) {
        uint32_t len = be32(&d[i]);
        if (i + 12 + (size_t)len > d.size()) return false;
        const u8* c = &d[i + 8];
        if (memcmp(&d[i + 4], "IHDR", 4) == 0 && len >= 13) {
            w = (int)be32(c);
            h = (int)be32(c + 4);
            depth = c[8];
            ct = c[9];
            interlace = c[12];
        } else if (memcmp(&d[i + 4], "PLTE", 4) == 0) pal.assign(c, c + len);
        else if (memcmp(&d[i + 4], "tRNS", 4) == 0) trns.assign(c, c + len);
        else if (memcmp(&d[i + 4], "IDAT", 4) == 0) idat.insert(idat.end(), c, c + len);
        else if (memcmp(&d[i + 4], "IEND", 4) == 0) break;
        i += 12 + len;
    }
    if (w <= 0 || h <= 0 || w > 30000 || h > 30000 || idat.empty()) return false;
    int ch = ct == 0 ? 1 : ct == 2 ? 3 : ct == 3 ? 1 : ct == 4 ? 2 : ct == 6 ? 4 : 0;
    if (!ch || (depth != 1 && depth != 2 && depth != 4 && depth != 8 && depth != 16)) return false;
    size_t rawLen = 0;
    void* raw = tinfl_decompress_mem_to_heap(idat.data(), idat.size(), &rawLen, TINFL_FLAG_PARSE_ZLIB_HEADER);
    if (!raw) return false;
    const u8* src = static_cast<const u8*>(raw);
    size_t srcPos = 0;
    int bitsPP = ch * depth;
    int bpp = std::max(1, bitsPP / 8);
    out.w = w;
    out.h = h;
    out.px.assign((size_t)w * h * 4, 255);
    auto sample = [&](const u8* row, int x, int c) -> int {
        if (depth == 8) return row[x * ch + c];
        if (depth == 16) return row[(x * ch + c) * 2];   // high byte
        int bitPos = (x * ch + c) * depth;
        int v = (row[bitPos >> 3] >> (8 - depth - (bitPos & 7))) & ((1 << depth) - 1);
        if (ct == 3) return v;
        return v * 255 / ((1 << depth) - 1);
    };
    auto raw16 = [&](const u8* row, int x, int c) -> int { return depth == 16 ? be16(&row[(x * ch + c) * 2]) : -1; };
    auto pass = [&](int x0, int y0, int dx, int dy) -> bool {
        int pw = (w - x0 + dx - 1) / dx, ph = (h - y0 + dy - 1) / dy;
        if (pw <= 0 || ph <= 0) return true;
        size_t stride = ((size_t)pw * bitsPP + 7) / 8;
        std::vector<u8> prev(stride, 0), cur(stride);
        for (int y = 0; y < ph; ++y) {
            if (srcPos + 1 + stride > rawLen) return false;
            u8 f = src[srcPos++];
            memcpy(cur.data(), src + srcPos, stride);
            srcPos += stride;
            for (size_t k = 0; k < stride; ++k) {
                int a = k >= (size_t)bpp ? cur[k - bpp] : 0, b = prev[k], c = k >= (size_t)bpp ? prev[k - bpp] : 0;
                int v = cur[k];
                switch (f) {
                    case 1: v += a; break;
                    case 2: v += b; break;
                    case 3: v += (a + b) / 2; break;
                    case 4: {
                        int p = a + b - c, pa = std::abs(p - a), pb = std::abs(p - b), pc = std::abs(p - c);
                        v += (pa <= pb && pa <= pc) ? a : (pb <= pc ? b : c);
                        break;
                    }
                    default: break;
                }
                cur[k] = (u8)v;
            }
            for (int x = 0; x < pw; ++x) {
                u8* o = out.at(x0 + x * dx, y0 + y * dy);
                switch (ct) {
                    case 0: {
                        int g = sample(cur.data(), x, 0);
                        o[0] = o[1] = o[2] = (u8)g;
                        if (trns.size() >= 2) {
                            int t = be16(trns.data());
                            int rv = depth == 16 ? raw16(cur.data(), x, 0) : (depth == 8 ? g : (g * ((1 << depth) - 1) / 255));
                            if (rv == t) o[3] = 0;
                        }
                        break;
                    }
                    case 2:
                        for (int c = 0; c < 3; ++c) o[c] = (u8)sample(cur.data(), x, c);
                        if (trns.size() >= 6) {
                            bool eq = true;
                            for (int c = 0; c < 3; ++c) {
                                int rv = depth == 16 ? raw16(cur.data(), x, c) : o[c];
                                if (rv != be16(&trns[(size_t)c * 2])) eq = false;
                            }
                            if (eq) o[3] = 0;
                        }
                        break;
                    case 3: {
                        int k = sample(cur.data(), x, 0);
                        if ((size_t)k * 3 + 2 < pal.size()) { o[0] = pal[(size_t)k * 3]; o[1] = pal[(size_t)k * 3 + 1]; o[2] = pal[(size_t)k * 3 + 2]; }
                        if ((size_t)k < trns.size()) o[3] = trns[(size_t)k];
                        break;
                    }
                    case 4: {
                        int g = sample(cur.data(), x, 0);
                        o[0] = o[1] = o[2] = (u8)g;
                        o[3] = (u8)sample(cur.data(), x, 1);
                        break;
                    }
                    case 6:
                        for (int c = 0; c < 4; ++c) o[c] = (u8)sample(cur.data(), x, c);
                        break;
                }
            }
            std::swap(prev, cur);
        }
        return true;
    };
    bool ok;
    if (interlace) {
        static const int P[7][4] = {{0, 0, 8, 8}, {4, 0, 8, 8}, {0, 4, 4, 8}, {2, 0, 4, 4}, {0, 2, 2, 4}, {1, 0, 2, 2}, {0, 1, 1, 2}};
        ok = true;
        for (auto& p : P) if (!pass(p[0], p[1], p[2], p[3])) { ok = false; break; }
    } else {
        ok = pass(0, 0, 1, 1);
    }
    mz_free(raw);
    if (!ok) out = {};
    return ok;
}

bool hasTransparency(const Rgba& im) {
    for (size_t i = 3; i < im.px.size(); i += 4) if (im.px[i] < 255) return true;
    return false;
}

Bytes encodePng(const Rgba& im) {
    if (im.empty()) return {};
    bool alpha = hasTransparency(im);
    std::vector<u8> buf;
    const void* src = im.px.data();
    if (!alpha) {
        buf.resize((size_t)im.w * im.h * 3);
        for (size_t i = 0, j = 0; i < im.px.size(); i += 4, j += 3) { buf[j] = im.px[i]; buf[j + 1] = im.px[i + 1]; buf[j + 2] = im.px[i + 2]; }
        src = buf.data();
    }
    size_t len = 0;
    void* p = tdefl_write_image_to_png_file_in_memory_ex(src, im.w, im.h, alpha ? 4 : 3, &len, 6, MZ_FALSE);
    if (!p) return {};
    Bytes out(static_cast<u8*>(p), static_cast<u8*>(p) + len);
    mz_free(p);
    return out;
}

// ---------------------------------------------------------------- base64

std::string base64(const u8* p, size_t n) {
    static const char* T = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string s;
    s.reserve((n + 2) / 3 * 4);
    size_t i = 0;
    for (; i + 2 < n; i += 3) {
        uint32_t v = ((uint32_t)p[i] << 16) | ((uint32_t)p[i + 1] << 8) | p[i + 2];
        s += T[v >> 18];
        s += T[(v >> 12) & 63];
        s += T[(v >> 6) & 63];
        s += T[v & 63];
    }
    if (i < n) {
        uint32_t v = (uint32_t)p[i] << 16;
        if (i + 1 < n) v |= (uint32_t)p[i + 1] << 8;
        s += T[v >> 18];
        s += T[(v >> 12) & 63];
        s += i + 1 < n ? T[(v >> 6) & 63] : '=';
        s += '=';
    }
    return s;
}

Bytes unbase64(std::string_view s) {
    Bytes out;
    out.reserve(s.size() * 3 / 4);
    uint32_t v = 0;
    int bits = 0;
    for (char c : s) {
        int d;
        if (c >= 'A' && c <= 'Z') d = c - 'A';
        else if (c >= 'a' && c <= 'z') d = c - 'a' + 26;
        else if (c >= '0' && c <= '9') d = c - '0' + 52;
        else if (c == '+' || c == '-') d = 62;
        else if (c == '/' || c == '_') d = 63;
        else if (c == '=') break;
        else continue;
        v = (v << 6) | (uint32_t)d;
        bits += 6;
        if (bits >= 8) {
            bits -= 8;
            out.push_back((u8)((v >> bits) & 0xFF));
        }
    }
    return out;
}

std::string extOf(const std::string& mime) {
    if (mime == "image/jpeg") return "jpeg";
    if (mime == "image/gif") return "gif";
    if (mime == "image/bmp") return "bmp";
    if (mime == "image/tiff") return "tiff";
    return "png";
}

std::string mimeOfExt(std::string e) {
    for (auto& c : e) c = (char)tolower((unsigned char)c);
    if (!e.empty() && e[0] == '.') e.erase(0, 1);
    if (e == "jpg" || e == "jpeg" || e == "jpe") return "image/jpeg";
    if (e == "png") return "image/png";
    if (e == "gif") return "image/gif";
    if (e == "bmp" || e == "dib") return "image/bmp";
    if (e == "tif" || e == "tiff") return "image/tiff";
    if (e == "webp") return "image/webp";
    if (e == "emf") return "image/x-emf";
    if (e == "wmf") return "image/x-wmf";
    return {};
}

// ---------------------------------------------------------------- facsimile processing

void removeBackground(Rgba& im, int threshold, int softness) {
    threshold = std::clamp(threshold, 1, 255);
    softness = std::clamp(softness, 1, 255);
    int lo = threshold - softness;
    for (int y = 0; y < im.h; ++y)
        for (int x = 0; x < im.w; ++x) {
            u8* p = im.at(x, y);
            int L = lum(p);
            float keep;
            if (L >= threshold) keep = 0;
            else if (L <= lo) keep = 1;
            else keep = (float)(threshold - L) / (float)softness;
            float a = p[3] / 255.0f * keep;
            if (a <= 0.003f) { p[0] = p[1] = p[2] = 255; p[3] = 0; continue; }
            if (keep < 1) {
                // take the white of the paper out of the edge colour, otherwise a light halo stays around the strokes
                for (int c = 0; c < 3; ++c) {
                    float v = (p[c] - (1 - keep) * 255.0f) / keep;
                    p[c] = (u8)std::clamp((int)std::lround(v), 0, 255);
                }
            }
            p[3] = (u8)std::clamp((int)std::lround(a * 255), 0, 255);
        }
}

void autoCrop(Rgba& im, int pad) {
    if (im.empty()) return;
    bool alpha = hasTransparency(im);
    int x0 = im.w, y0 = im.h, x1 = -1, y1 = -1;
    for (int y = 0; y < im.h; ++y)
        for (int x = 0; x < im.w; ++x) {
            const u8* p = im.at(x, y);
            bool ink = alpha ? p[3] > 10 : lum(p) < 235;
            if (!ink) continue;
            x0 = std::min(x0, x);
            y0 = std::min(y0, y);
            x1 = std::max(x1, x);
            y1 = std::max(y1, y);
        }
    if (x1 < 0) return;
    x0 = std::max(0, x0 - pad);
    y0 = std::max(0, y0 - pad);
    x1 = std::min(im.w - 1, x1 + pad);
    y1 = std::min(im.h - 1, y1 + pad);
    if (x0 == 0 && y0 == 0 && x1 == im.w - 1 && y1 == im.h - 1) return;
    Rgba o;
    o.w = x1 - x0 + 1;
    o.h = y1 - y0 + 1;
    o.px.resize((size_t)o.w * o.h * 4);
    for (int y = 0; y < o.h; ++y) memcpy(o.at(0, y), im.at(x0, y0 + y), (size_t)o.w * 4);
    im = std::move(o);
}

void recolor(Rgba& im, uint32_t ink) {
    u8 r = (u8)(ink >> 16), g = (u8)(ink >> 8), b = (u8)ink;
    float maxCov = 0;
    std::vector<float> cov((size_t)im.w * im.h);
    for (int y = 0; y < im.h; ++y)
        for (int x = 0; x < im.w; ++x) {
            const u8* p = im.at(x, y);
            float c = p[3] / 255.0f * (1.0f - lum(p) / 255.0f);
            cov[(size_t)y * im.w + x] = c;
            maxCov = std::max(maxCov, c);
        }
    if (maxCov <= 0.01f) return;
    // the darkest stroke becomes full ink; a little gamma keeps thin strokes visible
    for (int y = 0; y < im.h; ++y)
        for (int x = 0; x < im.w; ++x) {
            u8* p = im.at(x, y);
            float c = std::pow(cov[(size_t)y * im.w + x] / maxCov, 0.8f);
            p[0] = r;
            p[1] = g;
            p[2] = b;
            p[3] = (u8)std::clamp((int)std::lround(c * 255), 0, 255);
        }
}

void limitSize(Rgba& im, int maxSide) {
    if (im.empty() || std::max(im.w, im.h) <= maxSide) return;
    double s = (double)maxSide / std::max(im.w, im.h);
    Rgba o;
    o.w = std::max(1, (int)std::lround(im.w * s));
    o.h = std::max(1, (int)std::lround(im.h * s));
    o.px.resize((size_t)o.w * o.h * 4);
    for (int y = 0; y < o.h; ++y) {
        int sy0 = (int)(y / s), sy1 = std::max(sy0 + 1, std::min(im.h, (int)((y + 1) / s)));
        for (int x = 0; x < o.w; ++x) {
            int sx0 = (int)(x / s), sx1 = std::max(sx0 + 1, std::min(im.w, (int)((x + 1) / s)));
            double acc[4] = {0, 0, 0, 0}, wsum = 0;
            for (int yy = sy0; yy < sy1; ++yy)
                for (int xx = sx0; xx < sx1; ++xx) {
                    const u8* p = im.at(xx, yy);
                    double a = p[3] / 255.0;
                    acc[0] += p[0] * a;
                    acc[1] += p[1] * a;
                    acc[2] += p[2] * a;
                    acc[3] += p[3];
                    wsum += a;
                }
            int n = (sy1 - sy0) * (sx1 - sx0);
            u8* q = o.at(x, y);
            for (int c = 0; c < 3; ++c) q[c] = wsum > 0 ? (u8)std::clamp((int)std::lround(acc[c] / wsum), 0, 255) : 255;
            q[3] = (u8)std::clamp((int)std::lround(acc[3] / n), 0, 255);
        }
    }
    im = std::move(o);
}

// ---------------------------------------------------------------- JPEG metadata

Bytes stripJpeg(const Bytes& d, int* orientation) {
    if (orientation) *orientation = 1;
    if (d.size() < 4 || d[0] != 0xFF || d[1] != 0xD8) return d;
    Bytes out{0xFF, 0xD8};
    size_t i = 2, n = d.size();
    while (i + 4 <= n) {
        if (d[i] != 0xFF) return d;   // not where a marker should be: leave the file alone
        u8 m = d[i + 1];
        if (m == 0xFF) { ++i; continue; }
        if (m == 0xDA) { out.insert(out.end(), d.begin() + (long)i, d.end()); return out; }   // scan data to the end
        if (m == 0xD9) { out.push_back(0xFF); out.push_back(0xD9); return out; }
        size_t len = be16(&d[i + 2]);
        if (len < 2 || i + 2 + len > n) return d;
        const u8* s = &d[i + 4];
        if (m == 0xE1 && len >= 16 && memcmp(s, "Exif\0\0", 6) == 0 && orientation) {
            // TIFF header, IFD0, tag 0x0112
            const u8* t = s + 6;
            size_t tl = len - 8;
            bool le = t[0] == 'I';
            auto r16 = [&](size_t o) -> unsigned { return o + 2 <= tl ? (le ? (t[o] | (t[o + 1] << 8)) : ((t[o] << 8) | t[o + 1])) : 0; };
            auto r32 = [&](size_t o) -> uint32_t {
                if (o + 4 > tl) return 0;
                return le ? (uint32_t)(t[o] | (t[o + 1] << 8) | (t[o + 2] << 16) | ((uint32_t)t[o + 3] << 24))
                          : (uint32_t)(((uint32_t)t[o] << 24) | (t[o + 1] << 16) | (t[o + 2] << 8) | t[o + 3]);
            };
            uint32_t ifd = r32(4);
            unsigned cnt = r16(ifd);
            for (unsigned k = 0; k < cnt && k < 200; ++k) {
                size_t e = ifd + 2 + (size_t)k * 12;
                if (r16(e) == 0x0112) { *orientation = (int)r16(e + 8); break; }
            }
        }
        bool keep = !(m >= 0xE1 && m <= 0xED) && m != 0xEF && m != 0xFE;   // APP0 (JFIF) and APP14 (Adobe colour) stay
        if (keep) out.insert(out.end(), d.begin() + (long)i, d.begin() + (long)(i + 2 + len));
        i += 2 + len;
    }
    return d;
}

}  // namespace sc::img
