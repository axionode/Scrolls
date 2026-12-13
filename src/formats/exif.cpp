// EXIF reader for JPEG images inside documents: GPS position, camera, date taken. Portable, no allocations beyond strings.
#include "formats/formats.h"

namespace sc::fmt {

namespace {

struct Tiff {
    const unsigned char* p = nullptr;
    size_t n = 0;
    bool le = true;
    bool ok(size_t off, size_t len) const { return off <= n && len <= n - off; }
    uint16_t u16(size_t o) const { return ok(o, 2) ? (uint16_t)(le ? p[o] | (p[o + 1] << 8) : (p[o] << 8) | p[o + 1]) : 0; }
    uint32_t u32(size_t o) const {
        if (!ok(o, 4)) return 0;
        return le ? (uint32_t)p[o] | ((uint32_t)p[o + 1] << 8) | ((uint32_t)p[o + 2] << 16) | ((uint32_t)p[o + 3] << 24)
                  : ((uint32_t)p[o] << 24) | ((uint32_t)p[o + 1] << 16) | ((uint32_t)p[o + 2] << 8) | p[o + 3];
    }
    std::string ascii(size_t entry) const {
        uint32_t count = u32(entry + 4);
        size_t off = count <= 4 ? entry + 8 : u32(entry + 8);
        if (!ok(off, count)) return {};
        std::string s((const char*)p + off, count);
        while (!s.empty() && (s.back() == 0 || s.back() == ' ')) s.pop_back();
        return s;
    }
    double rational(size_t off) const {
        uint32_t a = u32(off), b = u32(off + 4);
        return b ? (double)a / b : 0;
    }
};

}  // namespace

bool readExif(const std::string& d, ExifInfo& e) {
    const unsigned char* b = (const unsigned char*)d.data();
    if (d.size() < 4 || b[0] != 0xFF || b[1] != 0xD8) return false;
    size_t p = 2;
    while (p + 4 <= d.size()) {
        if (b[p] != 0xFF) return false;
        unsigned char m = b[p + 1];
        size_t len = ((size_t)b[p + 2] << 8) | b[p + 3];
        if (m == 0xDA || m == 0xD9 || len < 2) return false;
        if (m == 0xE1 && p + 4 + len - 2 <= d.size() && len > 8 && d.compare(p + 4, 6, std::string("Exif\0\0", 6)) == 0) {
            Tiff t{b + p + 10, len - 8, true};
            if (t.n < 8) return false;
            t.le = t.p[0] == 'I';
            uint32_t ifd0 = t.u32(4);
            uint32_t exifIfd = 0, gpsIfd = 0;
            uint16_t cnt = t.u16(ifd0);
            for (uint16_t i = 0; i < cnt && i < 512; ++i) {
                size_t en = ifd0 + 2 + 12u * i;
                uint16_t tag = t.u16(en);
                if (tag == 0x010F) e.make = t.ascii(en);
                else if (tag == 0x0110) e.model = t.ascii(en);
                else if (tag == 0x8769) exifIfd = t.u32(en + 8);
                else if (tag == 0x8825) gpsIfd = t.u32(en + 8);
                else if (tag == 0x0132 && e.date.empty()) e.date = t.ascii(en);
            }
            if (exifIfd) {
                uint16_t c2 = t.u16(exifIfd);
                for (uint16_t i = 0; i < c2 && i < 512; ++i) {
                    size_t en = exifIfd + 2 + 12u * i;
                    if (t.u16(en) == 0x9003) e.date = t.ascii(en);
                }
            }
            if (gpsIfd) {
                char latRef = 0, lonRef = 0;
                double lat = -1, lon = -1;
                uint16_t c3 = t.u16(gpsIfd);
                for (uint16_t i = 0; i < c3 && i < 64; ++i) {
                    size_t en = gpsIfd + 2 + 12u * i;
                    uint16_t tag = t.u16(en);
                    if (tag == 1) latRef = (char)t.p[en + 8];
                    else if (tag == 3) lonRef = (char)t.p[en + 8];
                    else if (tag == 2 || tag == 4) {
                        size_t o = t.u32(en + 8);
                        double v = t.rational(o) + t.rational(o + 8) / 60.0 + t.rational(o + 16) / 3600.0;
                        (tag == 2 ? lat : lon) = v;
                    }
                }
                if (lat >= 0 && lon >= 0 && (lat != 0 || lon != 0)) {
                    e.gps = true;
                    e.lat = latRef == 'S' ? -lat : lat;
                    e.lon = lonRef == 'W' ? -lon : lon;
                }
            }
            return true;
        }
        p += 2 + len;
    }
    return false;
}

}  // namespace sc::fmt
