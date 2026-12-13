// PDF mode: object parser, cross-reference reading, page tree, clean rebuild and incremental update (ADR-0024).
#include "formats/pdfdoc.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <functional>
#include <set>

#include "formats/image.h"
#include "miniz.h"

namespace sc::pdf {

// ---------------------------------------------------------------- Obj

const Obj* Obj::get(const std::string& k) const {
    for (auto& [key, v] : d) if (key == k) return &v;
    return nullptr;
}
Obj* Obj::get(const std::string& k) {
    for (auto& [key, v] : d) if (key == k) return &v;
    return nullptr;
}
void Obj::set(const std::string& k, Obj v) {
    if (Obj* e = get(k)) { *e = std::move(v); return; }
    d.emplace_back(k, std::move(v));
}
void Obj::erase(const std::string& k) {
    d.erase(std::remove_if(d.begin(), d.end(), [&](auto& p) { return p.first == k; }), d.end());
}

bool inflate(const std::string& in, std::string& out) {
    size_t n = 0;
    void* p = tinfl_decompress_mem_to_heap(in.data(), in.size(), &n, TINFL_FLAG_PARSE_ZLIB_HEADER);
    if (!p) {
        p = tinfl_decompress_mem_to_heap(in.data(), in.size(), &n, 0);   // raw deflate, some writers omit the header
        if (!p) return false;
    }
    out.assign(static_cast<const char*>(p), n);
    mz_free(p);
    return true;
}

namespace {

bool isWs(int c) { return c == 0 || c == 9 || c == 10 || c == 12 || c == 13 || c == 32; }
bool isDelim(int c) { return c == '(' || c == ')' || c == '<' || c == '>' || c == '[' || c == ']' || c == '{' || c == '}' || c == '/' || c == '%'; }

class Parser {
public:
    Parser(const std::string& s, size_t pos = 0) : s_(s), p_(pos) {}
    size_t pos() const { return p_; }
    void seek(size_t p) { p_ = p; }
    void ws() {
        while (p_ < s_.size()) {
            if (isWs((unsigned char)s_[p_])) { ++p_; continue; }
            if (s_[p_] == '%') { while (p_ < s_.size() && s_[p_] != '\n' && s_[p_] != '\r') ++p_; continue; }
            break;
        }
    }
    std::string token() {
        ws();
        size_t a = p_;
        while (p_ < s_.size() && !isWs((unsigned char)s_[p_]) && !isDelim((unsigned char)s_[p_])) ++p_;
        return s_.substr(a, p_ - a);
    }
    bool keyword(const char* k) {
        ws();
        size_t n = strlen(k);
        if (s_.compare(p_, n, k) == 0 && (p_ + n >= s_.size() || isWs((unsigned char)s_[p_ + n]) || isDelim((unsigned char)s_[p_ + n]))) { p_ += n; return true; }
        return false;
    }

    bool value(Obj& o, int depth = 0) {
        if (depth > 200) return false;
        ws();
        if (p_ >= s_.size()) return false;
        char c = s_[p_];
        if (c == '/') {
            ++p_;
            o = Obj{};
            o.t = Obj::Name;
            while (p_ < s_.size() && !isWs((unsigned char)s_[p_]) && !isDelim((unsigned char)s_[p_])) {
                if (s_[p_] == '#' && p_ + 2 < s_.size() && isxdigit((unsigned char)s_[p_ + 1]) && isxdigit((unsigned char)s_[p_ + 2])) {
                    o.s += (char)strtol(s_.substr(p_ + 1, 2).c_str(), nullptr, 16);
                    p_ += 3;
                } else {
                    o.s += s_[p_++];
                }
            }
            return true;
        }
        if (c == '(') { o = Obj{}; o.t = Obj::Str; o.hex = false; return literal(o.s); }
        if (c == '<' && p_ + 1 < s_.size() && s_[p_ + 1] == '<') {
            p_ += 2;
            o = Obj::dict();
            while (true) {
                ws();
                if (p_ + 1 < s_.size() && s_[p_] == '>' && s_[p_ + 1] == '>') { p_ += 2; break; }
                Obj k;
                if (!value(k, depth + 1)) return false;
                if (k.t != Obj::Name) continue;
                Obj v;
                if (!value(v, depth + 1)) return false;
                o.d.emplace_back(k.s, std::move(v));
            }
            return true;
        }
        if (c == '<') {
            ++p_;
            o = Obj{};
            o.t = Obj::Str;
            o.hex = true;
            std::string hx;
            while (p_ < s_.size() && s_[p_] != '>') { if (isxdigit((unsigned char)s_[p_])) hx += s_[p_]; ++p_; }
            ++p_;
            if (hx.size() % 2) hx += '0';
            for (size_t k = 0; k < hx.size(); k += 2) o.s += (char)strtol(hx.substr(k, 2).c_str(), nullptr, 16);
            return true;
        }
        if (c == '[') {
            ++p_;
            o = Obj::array();
            while (true) {
                ws();
                if (p_ >= s_.size()) return false;
                if (s_[p_] == ']') { ++p_; break; }
                Obj v;
                if (!value(v, depth + 1)) return false;
                o.a.push_back(std::move(v));
            }
            return true;
        }
        if (c == '+' || c == '-' || c == '.' || isdigit((unsigned char)c)) {
            size_t a = p_;
            std::string t = token();
            bool real = t.find('.') != std::string::npos;
            if (!real) {
                // "n g R"
                size_t save = p_;
                std::string g = token();
                if (!g.empty() && std::all_of(g.begin(), g.end(), ::isdigit)) {
                    if (keyword("R")) { o = Obj::ref((uint32_t)atoll(t.c_str()), (uint32_t)atoll(g.c_str())); return true; }
                }
                p_ = save;
                o = Obj::integer(atoll(t.c_str()));
                return true;
            }
            (void)a;
            o = Obj::real(atof(t.c_str()));
            return true;
        }
        std::string t = token();
        if (t == "true" || t == "false") { o = Obj{}; o.t = Obj::Bool; o.b = t == "true"; return true; }
        if (t == "null") { o = Obj{}; return true; }
        if (t.empty()) { ++p_; return false; }
        o = Obj{};   // unknown keyword: treated as null
        return true;
    }

private:
    const std::string& s_;
    size_t p_;

    bool literal(std::string& out) {
        ++p_;
        int depth = 1;
        while (p_ < s_.size()) {
            char c = s_[p_++];
            if (c == '\\') {
                if (p_ >= s_.size()) break;
                char e = s_[p_++];
                switch (e) {
                    case 'n': out += '\n'; break;
                    case 'r': out += '\r'; break;
                    case 't': out += '\t'; break;
                    case 'b': out += '\b'; break;
                    case 'f': out += '\f'; break;
                    case '\r': if (p_ < s_.size() && s_[p_] == '\n') ++p_; break;
                    case '\n': break;
                    default:
                        if (e >= '0' && e <= '7') {
                            int v = e - '0';
                            for (int k = 0; k < 2 && p_ < s_.size() && s_[p_] >= '0' && s_[p_] <= '7'; ++k) v = v * 8 + (s_[p_++] - '0');
                            out += (char)v;
                        } else {
                            out += e;
                        }
                }
                continue;
            }
            if (c == '(') ++depth;
            if (c == ')' && --depth == 0) return true;
            out += c;
        }
        return false;
    }
};

std::string num(double v) {
    if (std::fabs(v - std::lround(v)) < 1e-6) return std::to_string((long long)std::lround(v));
    char b[32];
    snprintf(b, sizeof(b), "%.4f", v);
    std::string s = b;
    while (!s.empty() && s.back() == '0') s.pop_back();
    if (!s.empty() && s.back() == '.') s.pop_back();
    return s;
}

void write(const Obj& o, std::string& out) {
    switch (o.t) {
        case Obj::Null: out += "null"; break;
        case Obj::Bool: out += o.b ? "true" : "false"; break;
        case Obj::Int: out += std::to_string(o.i); break;
        case Obj::Real: out += num(o.r); break;
        case Obj::Str: {
            static const char* H = "0123456789ABCDEF";
            out += '<';
            for (unsigned char c : o.s) { out += H[c >> 4]; out += H[c & 15]; }
            out += '>';
            break;
        }
        case Obj::Name: {
            out += '/';
            for (unsigned char c : o.s) {
                if (c < 0x21 || c > 0x7E || c == '#' || isDelim(c)) { char b[4]; snprintf(b, sizeof(b), "#%02X", c); out += b; }
                else out += (char)c;
            }
            break;
        }
        case Obj::Arr:
            out += '[';
            for (size_t k = 0; k < o.a.size(); ++k) { if (k) out += ' '; write(o.a[k], out); }
            out += ']';
            break;
        case Obj::Dic:
        case Obj::Stream:
            out += "<<";
            for (auto& [k, v] : o.d) {
                if (o.t == Obj::Stream && k == "Length") continue;
                out += '/' + k + ' ';
                write(v, out);
                out += ' ';
            }
            if (o.t == Obj::Stream) out += "/Length " + std::to_string(o.data.size());
            out += ">>";
            if (o.t == Obj::Stream) { out += "\nstream\n"; out += o.data; out += "\nendstream"; }
            break;
        case Obj::Ref: out += std::to_string(o.num) + " " + std::to_string(o.gen) + " R"; break;
    }
}

// PNG predictors of xref and object streams
bool unpredict(std::string& data, int predictor, int columns, int colors = 1, int bpc = 8) {
    if (predictor < 10) return true;
    int bpp = std::max(1, colors * bpc / 8);
    size_t row = (size_t)(columns * colors * bpc + 7) / 8;
    std::string out;
    std::vector<unsigned char> prev(row, 0), cur(row);
    size_t p = 0;
    while (p + 1 + row <= data.size()) {
        unsigned char f = (unsigned char)data[p++];
        memcpy(cur.data(), data.data() + p, row);
        p += row;
        for (size_t k = 0; k < row; ++k) {
            int a = k >= (size_t)bpp ? cur[k - bpp] : 0, b = prev[k], c = k >= (size_t)bpp ? prev[k - bpp] : 0;
            int v = cur[k];
            switch (f) {
                case 1: v += a; break;
                case 2: v += b; break;
                case 3: v += (a + b) / 2; break;
                case 4: { int pp = a + b - c, pa = std::abs(pp - a), pb = std::abs(pp - b), pc = std::abs(pp - c); v += (pa <= pb && pa <= pc) ? a : (pb <= pc ? b : c); break; }
                default: break;
            }
            cur[k] = (unsigned char)v;
        }
        out.append(reinterpret_cast<const char*>(cur.data()), row);
        std::swap(prev, cur);
    }
    data = std::move(out);
    return true;
}

bool asciiHex(const std::string& in, std::string& out) {
    out.clear();
    int hi = -1;
    for (char c : in) {
        if (c == '>') break;
        int v = isdigit((unsigned char)c) ? c - '0' : (c >= 'a' && c <= 'f') ? c - 'a' + 10 : (c >= 'A' && c <= 'F') ? c - 'A' + 10 : -1;
        if (v < 0) continue;
        if (hi < 0) hi = v; else { out += (char)(hi * 16 + v); hi = -1; }
    }
    if (hi >= 0) out += (char)(hi * 16);
    return true;
}

bool ascii85(const std::string& in, std::string& out) {
    out.clear();
    uint32_t tuple = 0;
    int n = 0;
    size_t p = 0;
    if (in.compare(0, 2, "<~") == 0) p = 2;
    for (; p < in.size(); ++p) {
        char c = in[p];
        if (c == '~') break;
        if (isWs((unsigned char)c)) continue;
        if (c == 'z' && n == 0) { out.append(4, '\0'); continue; }
        if (c < '!' || c > 'u') return false;
        tuple = tuple * 85 + (uint32_t)(c - '!');
        if (++n == 5) {
            for (int k = 3; k >= 0; --k) out += (char)((tuple >> (k * 8)) & 0xFF);
            tuple = 0;
            n = 0;
        }
    }
    if (n > 1) {
        for (int k = n; k < 5; ++k) tuple = tuple * 85 + 84;
        for (int k = 0; k < n - 1; ++k) out += (char)((tuple >> ((3 - k) * 8)) & 0xFF);
    }
    return true;
}

bool lzw(const std::string& in, std::string& out, bool early) {
    out.clear();
    std::vector<std::string> table;
    auto reset = [&] {
        table.clear();
        for (int k = 0; k < 256; ++k) table.emplace_back(1, (char)k);
        table.emplace_back();
        table.emplace_back();
    };
    reset();
    int bits = 9;
    uint32_t buf = 0;
    int have = 0;
    std::string prev;
    bool first = true;
    size_t p = 0;
    while (true) {
        while (have < bits && p < in.size()) { buf = (buf << 8) | (unsigned char)in[p++]; have += 8; }
        if (have < bits) break;
        uint32_t code = (buf >> (have - bits)) & ((1u << bits) - 1);
        have -= bits;
        if (code == 256) { reset(); bits = 9; first = true; prev.clear(); continue; }
        if (code == 257) break;
        std::string entry;
        if (code < table.size() && code != 256 && code != 257) entry = table[code];
        else if (code == table.size() && !first) entry = prev + prev[0];
        else return !out.empty();
        out += entry;
        if (!first && table.size() < 4096) table.push_back(prev + entry[0]);
        prev = entry;
        first = false;
        size_t limit = table.size() + (early ? 1 : 0);
        bits = limit >= 2048 ? 12 : limit >= 1024 ? 11 : limit >= 512 ? 10 : 9;
        if (out.size() > (256u << 20)) return false;
    }
    return true;
}

bool runLength(const std::string& in, std::string& out) {
    out.clear();
    for (size_t p = 0; p < in.size();) {
        int len = (unsigned char)in[p++];
        if (len == 128) break;
        if (len < 128) {
            size_t n = std::min((size_t)len + 1, in.size() - p);
            out.append(in, p, n);
            p += n;
        } else if (p < in.size()) {
            out.append((size_t)(257 - len), in[p++]);
        }
    }
    return true;
}

// Every filter up to the first image codec (DCT, JPX, CCITT, JBIG2), which is left encoded and named in image.
bool decodeStreamEx(const Obj& s, std::string& out, std::string* image) {
    out = s.data;
    if (image) image->clear();
    const Obj* f = s.get("Filter");
    std::vector<std::string> filters;
    if (f && f->t == Obj::Name) filters.push_back(f->s);
    else if (f && f->t == Obj::Arr) for (auto& x : f->a) if (x.t == Obj::Name) filters.push_back(x.s);
    const Obj* dp = s.get("DecodeParms");
    if (!dp) dp = s.get("DP");
    for (size_t k = 0; k < filters.size(); ++k) {
        const std::string& fl = filters[k];
        const Obj* parms = dp && dp->t == Obj::Arr ? (k < dp->a.size() ? &dp->a[k] : nullptr) : dp;
        std::string tmp;
        if (fl == "FlateDecode" || fl == "Fl") {
            if (!inflate(out, tmp)) return false;
        } else if (fl == "LZWDecode" || fl == "LZW") {
            const Obj* ec = parms && parms->isDict() ? parms->get("EarlyChange") : nullptr;
            if (!lzw(out, tmp, !ec || ec->i != 0)) return false;
        } else if (fl == "ASCIIHexDecode" || fl == "AHx") {
            asciiHex(out, tmp);
        } else if (fl == "ASCII85Decode" || fl == "A85") {
            if (!ascii85(out, tmp)) return false;
        } else if (fl == "RunLengthDecode" || fl == "RL") {
            runLength(out, tmp);
        } else if (fl == "Crypt") {
            continue;
        } else {
            if (!image) return false;
            *image = fl == "DCT" ? "DCTDecode" : fl;
            return true;
        }
        out = std::move(tmp);
        if (parms && parms->isDict()) {
            const Obj* pr = parms->get("Predictor");
            const Obj* co = parms->get("Columns");
            const Obj* cl = parms->get("Colors");
            const Obj* bp = parms->get("BitsPerComponent");
            if (pr && pr->t == Obj::Int && pr->i >= 10)
                unpredict(out, (int)pr->i, co ? (int)co->number() : 1, cl ? (int)cl->number() : 1, bp ? (int)bp->number() : 8);
        }
    }
    return true;
}

bool decodeStream(const Obj& s, std::string& out) { return decodeStreamEx(s, out, nullptr); }

}  // namespace

// ---------------------------------------------------------------- text and dates

std::string decodeText(const std::string& s) {
    Text t;
    if (s.size() >= 2 && (unsigned char)s[0] == 0xFE && (unsigned char)s[1] == 0xFF) {
        for (size_t k = 2; k + 1 < s.size(); k += 2) t += (char16_t)(((unsigned char)s[k] << 8) | (unsigned char)s[k + 1]);
    } else if (s.size() >= 3 && (unsigned char)s[0] == 0xEF && (unsigned char)s[1] == 0xBB && (unsigned char)s[2] == 0xBF) {
        return s.substr(3);
    } else {
        // PDFDocEncoding: Latin-1 with a few typographic characters in 0x80-0x9F
        static const char16_t hi[32] = {0x2022, 0x2020, 0x2021, 0x2026, 0x2014, 0x2013, 0x0192, 0x2044, 0x2039, 0x203A, 0x2212, 0x2030, 0x201E, 0x201C, 0x201D, 0x2018,
                                        0x2019, 0x201A, 0x2122, 0xFB01, 0xFB02, 0x0141, 0x0152, 0x0160, 0x0178, 0x017D, 0x0131, 0x0142, 0x0153, 0x0161, 0x017E, 0xFFFD};
        for (unsigned char c : s) t += c >= 0x80 && c < 0xA0 ? hi[c - 0x80] : (char16_t)c;
    }
    std::string u = utf8Of(t);
    while (!u.empty() && u.back() == 0) u.pop_back();
    return u;
}

std::string isoDate(const std::string& s) {
    std::string d = s;
    if (d.rfind("D:", 0) == 0) d = d.substr(2);
    int Y = 0, M = 1, D = 1, h = 0, m = 0, sec = 0;
    auto take = [&](size_t at, size_t n, int def) { return d.size() >= at + n ? atoi(d.substr(at, n).c_str()) : def; };
    Y = take(0, 4, 0);
    if (Y < 1900) return {};
    M = take(4, 2, 1);
    D = take(6, 2, 1);
    h = take(8, 2, 0);
    m = take(10, 2, 0);
    sec = take(12, 2, 0);
    int off = 0;
    if (d.size() > 14 && (d[14] == '+' || d[14] == '-')) {
        int oh = take(15, 2, 0), om = d.size() >= 20 ? atoi(d.substr(18, 2).c_str()) : 0;
        off = (oh * 60 + om) * (d[14] == '-' ? -1 : 1);
    }
    // to UTC
    long long mins = (long long)h * 60 + m - off;
    int dayShift = 0;
    while (mins < 0) { mins += 1440; --dayShift; }
    while (mins >= 1440) { mins -= 1440; ++dayShift; }
    static const int mdays[] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    D += dayShift;
    auto dim = [&](int y, int mo) { return mo == 2 && ((y % 4 == 0 && y % 100) || y % 400 == 0) ? 29 : mdays[mo - 1]; };
    if (D < 1) { if (--M < 1) { M = 12; --Y; } D = dim(Y, M); }
    if (D > dim(Y, M)) { D = 1; if (++M > 12) { M = 1; ++Y; } }
    char b[32];
    snprintf(b, sizeof(b), "%04d-%02d-%02dT%02d:%02d:%02dZ", Y, M, D, (int)(mins / 60), (int)(mins % 60), sec);
    return b;
}

// ---------------------------------------------------------------- loading

static std::string strOf(const Bytes& b) { return std::string(b.begin(), b.end()); }

bool Document::load(const Bytes& data, std::string& error) {
    bytes_ = data;
    data_ = &bytes_;
    str_ = strOf(bytes_);
    cache_.clear();
    const std::string& s = str_;
    if (s.compare(0, 5, "%PDF-") != 0 && s.find("%PDF-") > 1024) { error = "corrupt"; return false; }
    size_t sx = s.rfind("startxref");
    bool ok = false;
    if (sx != std::string::npos) {
        Parser p(s, sx + 9);
        std::string t = p.token();
        uint64_t off = (uint64_t)atoll(t.c_str());
        lastXref_ = off;
        ok = readXref(off, 0);
    }
    if (!ok || !trailer_.get("Root")) {
        xref_.clear();
        trailer_ = Obj::dict();
        if (!scanObjects()) { error = "corrupt"; return false; }
    }
    if (trailer_.get("Encrypt")) { error = "encrypted"; return false; }
    if (const Obj* id = trailer_.get("ID"); id && id->t == Obj::Arr && !id->a.empty() && id->a[0].t == Obj::Str) idFirst_ = id->a[0].s;
    Obj root = resolve(*trailer_.get("Root"));
    if (!root.isDict()) { error = "corrupt"; return false; }
    if (const Obj* pg = root.get("Pages")) collectPages(resolve(*pg), Obj::dict(), nullptr, nullptr, 0, 0);
    if (pages_.empty()) { error = "corrupt"; return false; }
    // a signature: SigFlags or a signature field with a value
    if (const Obj* af = root.get("AcroForm")) {
        Obj form = resolve(*af);
        if (const Obj* sf = form.get("SigFlags"); sf && sf->t == Obj::Int && (sf->i & 1)) signed_ = true;
        if (const Obj* fields = form.get("Fields")) {
            Obj arr = resolve(*fields);
            for (auto& f : arr.a) {
                Obj fd = resolve(f);
                const Obj* ft = fd.get("FT");
                if (ft && ft->t == Obj::Name && ft->s == "Sig" && fd.get("V")) signed_ = true;
            }
        }
    }
    readInfo();
    if (root.get("Metadata")) info_["xmp"] = "1";
    return true;
}

bool Document::readXref(uint64_t off, int depth) {
    if (depth > 64 || off >= bytes_.size()) return false;
    const std::string& s = str_;
    Parser p(s, (size_t)off);
    Obj trailer;
    if (p.keyword("xref")) {
        while (true) {
            size_t save = p.pos();
            std::string a = p.token();
            if (a == "trailer" || a.empty()) { if (a != "trailer") return false; break; }
            std::string b = p.token();
            if (!std::all_of(a.begin(), a.end(), ::isdigit) || !std::all_of(b.begin(), b.end(), ::isdigit)) { p.seek(save); return false; }
            uint32_t start = (uint32_t)atoll(a.c_str()), count = (uint32_t)atoll(b.c_str());
            p.ws();
            for (uint32_t k = 0; k < count; ++k) {
                std::string o = p.token(), g = p.token(), t = p.token();
                uint32_t n = start + k;
                if (xref_.count(n)) continue;
                XEntry e;
                e.type = t == "n" ? 1 : 0;
                e.off = (uint64_t)atoll(o.c_str());
                e.gen = (uint32_t)atoll(g.c_str());
                if (e.type == 1 && e.off == 0) e.type = 0;
                xref_[n] = e;
            }
        }
        if (!p.value(trailer) || !trailer.isDict()) return false;
        // hybrid files: an xref stream adds objects hidden from old readers
        if (const Obj* xs = trailer.get("XRefStm"); xs && xs->t == Obj::Int) readXref((uint64_t)xs->i, depth + 1);
    } else {
        // cross-reference stream: "n g obj << /Type /XRef ... >> stream"
        std::string n = p.token(), g = p.token();
        if (!p.keyword("obj")) return false;
        Obj dict;
        if (!p.value(dict) || !dict.isDict()) return false;
        if (!p.keyword("stream")) return false;
        size_t ds = p.pos();
        if (ds < s.size() && s[ds] == '\r') ++ds;
        if (ds < s.size() && s[ds] == '\n') ++ds;
        const Obj* len = dict.get("Length");
        size_t l = len && len->t == Obj::Int ? (size_t)len->i : 0;
        if (!l || ds + l > s.size()) { size_t e = s.find("endstream", ds); if (e == std::string::npos) return false; l = e - ds; }
        dict.t = Obj::Stream;
        dict.data = s.substr(ds, l);
        std::string dec;
        if (!decodeStream(dict, dec)) return false;
        const Obj* w = dict.get("W");
        if (!w || w->t != Obj::Arr || w->a.size() < 3) return false;
        int w0 = (int)w->a[0].i, w1 = (int)w->a[1].i, w2 = (int)w->a[2].i;
        int rowLen = w0 + w1 + w2;
        if (rowLen <= 0) return false;
        std::vector<std::pair<uint32_t, uint32_t>> ranges;
        const Obj* idx = dict.get("Index");
        const Obj* size = dict.get("Size");
        if (idx && idx->t == Obj::Arr) for (size_t k = 0; k + 1 < idx->a.size(); k += 2) ranges.push_back({(uint32_t)idx->a[k].i, (uint32_t)idx->a[k + 1].i});
        else ranges.push_back({0, size ? (uint32_t)size->i : 0});
        size_t q = 0;
        auto field = [&](int width, uint64_t def) -> uint64_t {
            if (!width) return def;
            uint64_t v = 0;
            for (int k = 0; k < width && q < dec.size(); ++k) v = (v << 8) | (unsigned char)dec[q++];
            return v;
        };
        for (auto [start, count] : ranges)
            for (uint32_t k = 0; k < count && q + (size_t)rowLen <= dec.size(); ++k) {
                uint64_t t = field(w0, 1), f2 = field(w1, 0), f3 = field(w2, 0);
                uint32_t num = start + k;
                if (xref_.count(num)) continue;
                XEntry e;
                if (t == 1) { e.type = 1; e.off = f2; e.gen = (uint32_t)f3; }
                else if (t == 2) { e.type = 2; e.stm = (uint32_t)f2; e.idx = (uint32_t)f3; }
                xref_[num] = e;
            }
        xrefStream_ = true;
        trailer = dict;
        trailer.t = Obj::Dic;
        trailer.data.clear();
    }
    if (depth == 0) trailer_ = trailer;
    else for (auto& [k, v] : trailer.d) if (!trailer_.get(k) && k != "Prev" && k != "XRefStm") trailer_.set(k, v);
    if (const Obj* prev = trailer.get("Prev"); prev && prev->t == Obj::Int) {
        ++updates_;
        readXref((uint64_t)prev->i, depth + 1);
    }
    return true;
}

bool Document::scanObjects() {
    // damaged cross-reference: find "n g obj" headers in the file
    const std::string& s = str_;
    size_t p = 0;
    while ((p = s.find(" obj", p)) != std::string::npos) {
        size_t e = p;
        size_t a = e;
        while (a > 0 && isWs((unsigned char)s[a - 1])) --a;
        size_t g1 = a;
        while (g1 > 0 && isdigit((unsigned char)s[g1 - 1])) --g1;
        size_t sp = g1;
        while (sp > 0 && isWs((unsigned char)s[sp - 1])) --sp;
        size_t n1 = sp;
        while (n1 > 0 && isdigit((unsigned char)s[n1 - 1])) --n1;
        if (n1 < sp && g1 < a) {
            XEntry x;
            x.type = 1;
            x.off = n1;
            x.gen = (uint32_t)atoll(s.substr(g1, a - g1).c_str());
            xref_[(uint32_t)atoll(s.substr(n1, sp - n1).c_str())] = x;
        }
        p += 4;
    }
    for (auto& [n, x] : xref_) {
        const Obj& o = object(n);
        const Obj* t = o.isDict() ? o.get("Type") : nullptr;
        if (t && t->t == Obj::Name && t->s == "Catalog") trailer_.set("Root", Obj::ref(n, x.gen));
    }
    size_t tr = s.rfind("trailer");
    if (tr != std::string::npos) {
        Parser pp(s, tr + 7);
        Obj t;
        if (pp.value(t) && t.isDict()) for (auto& [k, v] : t.d) if (!trailer_.get(k)) trailer_.set(k, v);
    }
    return trailer_.get("Root") != nullptr;
}

const Obj& Document::object(uint32_t num) {
    static const Obj null;
    auto c = cache_.find(num);
    if (c != cache_.end()) return c->second;
    auto it = xref_.find(num);
    if (it == xref_.end()) return null;
    Obj o;
    if (it->second.type == 1) {
        const std::string& s = str_;
        Parser p(s, (size_t)it->second.off);
        p.token();
        p.token();
        if (p.keyword("obj") && p.value(o)) {
            if (o.isDict() && p.keyword("stream")) {
                size_t ds = p.pos();
                if (ds < s.size() && s[ds] == '\r') ++ds;
                if (ds < s.size() && s[ds] == '\n') ++ds;
                size_t l = 0;
                if (const Obj* len = o.get("Length")) {
                    if (len->t == Obj::Int) l = (size_t)len->i;
                    else if (len->t == Obj::Ref && len->num != num) { const Obj& lo = object(len->num); if (lo.t == Obj::Int) l = (size_t)lo.i; }
                }
                // trust the length only when "endstream" follows it
                bool good = l && ds + l <= s.size();
                if (good) {
                    size_t e = ds + l;
                    while (e < s.size() && isWs((unsigned char)s[e])) ++e;
                    good = s.compare(e, 9, "endstream") == 0;
                }
                if (!good) {
                    size_t e = s.find("endstream", ds);
                    if (e == std::string::npos) e = s.size();
                    l = e - ds;
                    while (l > 0 && (s[ds + l - 1] == '\n' || s[ds + l - 1] == '\r')) --l;
                }
                o.t = Obj::Stream;
                o.data = s.substr(ds, l);
            }
        }
    } else if (it->second.type == 2) {
        const Obj& stm = object(it->second.stm);
        std::string dec;
        if (stm.t == Obj::Stream && decodeStream(stm, dec)) {
            const Obj* n = stm.get("N");
            const Obj* first = stm.get("First");
            if (n && first) {
                Parser hp(dec);
                std::vector<std::pair<uint32_t, size_t>> offs;
                for (int64_t k = 0; k < n->i; ++k) {
                    std::string a = hp.token(), b = hp.token();
                    offs.push_back({(uint32_t)atoll(a.c_str()), (size_t)atoll(b.c_str())});
                }
                if (it->second.idx < offs.size()) {
                    Parser vp(dec, (size_t)first->i + offs[it->second.idx].second);
                    vp.value(o);
                }
            }
        }
    }
    return cache_.emplace(num, std::move(o)).first->second;
}

bool Document::streamData(const Obj& s, std::string& out, std::string* imageFilter) {
    if (s.t != Obj::Stream) return false;
    return decodeStreamEx(s, out, imageFilter);
}

Obj Document::resolve(const Obj& o) {
    if (o.t != Obj::Ref) return o;
    Obj cur = object(o.num);
    for (int k = 0; k < 16 && cur.t == Obj::Ref; ++k) cur = object(cur.num);
    return cur;
}

void Document::collectPages(const Obj& node, Obj resources, const Obj* media, const Obj* crop, int rotate, int depth) {
    if (depth > 64 || !node.isDict() || pages_.size() > 100000) return;
    const Obj* type = node.get("Type");
    if (const Obj* r = node.get("Resources")) resources = *r;
    if (const Obj* m = node.get("MediaBox")) media = m;
    if (const Obj* c = node.get("CropBox")) crop = c;
    if (const Obj* ro = node.get("Rotate")) rotate = (int)resolve(*ro).number();
    const Obj* kids = node.get("Kids");
    bool isPages = (type && type->t == Obj::Name && type->s == "Pages") || (kids && !node.get("Contents"));
    if (isPages && kids) {
        Obj ka = resolve(*kids);
        for (auto& k : ka.a) {
            if (k.t != Obj::Ref) continue;
            Obj kid = resolve(k);
            size_t before = pages_.size();
            Obj mediaCopy, cropCopy;
            const Obj* mp = media ? (mediaCopy = resolve(*media), &mediaCopy) : nullptr;
            const Obj* cp = crop ? (cropCopy = resolve(*crop), &cropCopy) : nullptr;
            collectPages(kid, resources, mp, cp, rotate, depth + 1);
            if (pages_.size() == before + 1 && !pages_.back().num) { pages_.back().num = k.num; pages_.back().gen = k.gen; }
        }
        return;
    }
    PageInfo pi;
    pi.resources = resolve(resources);
    Obj box = crop ? resolve(*crop) : (media ? resolve(*media) : Obj{});
    if (box.t == Obj::Arr && box.a.size() == 4) {
        double v[4];
        for (int k = 0; k < 4; ++k) v[k] = resolve(box.a[(size_t)k]).number();
        pi.box[0] = std::min(v[0], v[2]);
        pi.box[1] = std::min(v[1], v[3]);
        pi.box[2] = std::max(v[0], v[2]);
        pi.box[3] = std::max(v[1], v[3]);
    }
    pi.rotate = ((rotate % 360) + 360) % 360;
    if (pi.rotate % 90) pi.rotate = 0;
    pages_.push_back(pi);
}

void Document::readInfo() {
    const Obj* inf = trailer_.get("Info");
    if (!inf) return;
    Obj d = resolve(*inf);
    for (auto& [k, v] : d.d) {
        Obj val = resolve(v);
        if (val.t != Obj::Str) continue;
        std::string key = k;
        std::string text = decodeText(val.s);
        if (k == "CreationDate" || k == "ModDate") text = isoDate(val.s);
        if (!text.empty()) info_[key] = text;
    }
}

std::vector<std::string> Document::traces() const {
    std::vector<std::string> t;
    if (updates_) t.push_back("pdf_updates:" + std::to_string(updates_));
    if (info_.count("xmp")) t.push_back("pdf_xmp:1");
    if (!idFirst_.empty()) {
        static const char* H = "0123456789abcdef";
        std::string h;
        for (unsigned char c : idFirst_) { h += H[c >> 4]; h += H[c & 15]; }
        t.push_back("pdf_id:" + h);
    }
    if (signed_) t.push_back("pdf_signed:1");
    return t;
}

// ---------------------------------------------------------------- saving

namespace {

// view rectangle (points from the top-left of the page as shown) -> matrix that maps the unit square
std::string placement(const PageInfo& pg, double x, double y, double w, double h) {
    double x0 = pg.box[0], y0 = pg.box[1], x1 = pg.box[2], y1 = pg.box[3];
    double pw = x1 - x0, ph = y1 - y0;
    auto T = [&](double u, double v) -> std::pair<double, double> {
        switch (pg.rotate) {
            case 90: return {x0 + v, y0 + u};
            case 180: return {x1 - u, y0 + v};
            case 270: return {x1 - v, y1 - u};
            default: return {x0 + u, y1 - v};
        }
    };
    (void)pw;
    (void)ph;
    auto [ex, ey] = T(x, y + h);
    auto [ax, ay] = T(x + w, y + h);
    auto [cx, cy] = T(x, y);
    return num(ax - ex) + " " + num(ay - ey) + " " + num(cx - ex) + " " + num(cy - ey) + " " + num(ex) + " " + num(ey) + " cm";
}

std::string pdfDateOf(const std::string& iso) {
    std::string dd;
    for (char c : iso) if (isdigit((unsigned char)c)) dd += c;
    if (dd.size() < 8) return {};
    while (dd.size() < 14) dd += '0';
    return "D:" + dd.substr(0, 14) + "Z";
}

std::string utf16be(const std::string& utf8) {
    Text t = textOf(utf8);
    std::string o = "\xFE\xFF";
    for (char16_t c : t) { o += (char)(c >> 8); o += (char)(c & 0xFF); }
    return o;
}

std::string xmpOf(const doc::Meta& m) {
    auto esc = [](std::string s) {
        std::string o;
        for (char c : s) { if (c == '<') o += "&lt;"; else if (c == '>') o += "&gt;"; else if (c == '&') o += "&amp;"; else o += c; }
        return o;
    };
    std::string body;
    if (!m.get("title").empty()) body += "<dc:title><rdf:Alt><rdf:li xml:lang=\"x-default\">" + esc(m.get("title")) + "</rdf:li></rdf:Alt></dc:title>";
    if (!m.get("author").empty()) body += "<dc:creator><rdf:Seq><rdf:li>" + esc(m.get("author")) + "</rdf:li></rdf:Seq></dc:creator>";
    if (!m.get("subject").empty()) body += "<dc:description><rdf:Alt><rdf:li xml:lang=\"x-default\">" + esc(m.get("subject")) + "</rdf:li></rdf:Alt></dc:description>";
    if (!m.get("keywords").empty()) body += "<pdf:Keywords>" + esc(m.get("keywords")) + "</pdf:Keywords>";
    if (!m.get("created").empty()) body += "<xmp:CreateDate>" + esc(m.get("created")) + "</xmp:CreateDate>";
    if (!m.get("modified").empty()) body += "<xmp:ModifyDate>" + esc(m.get("modified")) + "</xmp:ModifyDate>";
    if (!m.get("producer").empty()) body += "<pdf:Producer>" + esc(m.get("producer")) + "</pdf:Producer>";
    if (!m.get("application").empty()) body += "<xmp:CreatorTool>" + esc(m.get("application")) + "</xmp:CreatorTool>";
    if (body.empty()) return {};
    return "<?xpacket begin=\"\xEF\xBB\xBF\" id=\"W5M0MpCehiHzreSzNTczkc9d\"?><x:xmpmeta xmlns:x=\"adobe:ns:meta/\"><rdf:RDF xmlns:rdf=\"http://www.w3.org/1999/02/22-rdf-syntax-ns#\">"
           "<rdf:Description rdf:about=\"\" xmlns:dc=\"http://purl.org/dc/elements/1.1/\" xmlns:xmp=\"http://ns.adobe.com/xap/1.0/\" xmlns:pdf=\"http://ns.adobe.com/pdf/1.3/\">" +
           body + "</rdf:Description></rdf:RDF></x:xmpmeta><?xpacket end=\"w\"?>";
}

Obj infoOf(const doc::Meta& m) {
    Obj info = Obj::dict();
    auto s = [&](const char* key, const char* field) {
        std::string v = m.get(field);
        if (!v.empty()) info.set(key, Obj::str(utf16be(v)));
    };
    s("Title", "title");
    s("Author", "author");
    s("Subject", "subject");
    s("Keywords", "keywords");
    s("Creator", "application");
    s("Producer", "producer");
    s("Company", "company");
    if (!pdfDateOf(m.get("created")).empty()) info.set("CreationDate", Obj::str(pdfDateOf(m.get("created")), false));
    if (!pdfDateOf(m.get("modified")).empty()) info.set("ModDate", Obj::str(pdfDateOf(m.get("modified")), false));
    for (auto& c : m.custom) {
        std::string key;
        for (char ch : c.name) if (isalnum((unsigned char)ch)) key += ch;
        if (!key.empty()) info.set(key, Obj::str(utf16be(c.value)));
    }
    return info;
}

std::string deflate(const std::string& in) {
    size_t n = 0;
    void* p = tdefl_compress_mem_to_heap(in.data(), in.size(), &n, TDEFL_WRITE_ZLIB_HEADER | 128);
    std::string out(static_cast<const char*>(p), n);
    mz_free(p);
    return out;
}

// image XObjects (and their soft masks) for one picture
std::vector<Obj> imageObjects(const doc::Media& m) {
    std::vector<Obj> out;
    img::Info info;
    img::probe(m.data, info);
    if (info.mime == "image/jpeg" && info.components > 0) {
        Obj o = Obj::dict();
        o.t = Obj::Stream;
        o.set("Type", Obj::name("XObject"));
        o.set("Subtype", Obj::name("Image"));
        o.set("Width", Obj::integer(info.w));
        o.set("Height", Obj::integer(info.h));
        o.set("ColorSpace", Obj::name(info.components == 1 ? "DeviceGray" : info.components == 4 ? "DeviceCMYK" : "DeviceRGB"));
        o.set("BitsPerComponent", Obj::integer(8));
        o.set("Filter", Obj::name("DCTDecode"));
        if (info.components == 4 && info.adobeInverted) {
            Obj dec = Obj::array();
            for (int k = 0; k < 4; ++k) { dec.a.push_back(Obj::integer(1)); dec.a.push_back(Obj::integer(0)); }
            o.set("Decode", dec);
        }
        o.data.assign(m.data.begin(), m.data.end());
        out.push_back(std::move(o));
        return out;
    }
    img::Rgba im;
    if (!img::decodePng(m.data, im)) return out;
    std::string rgb((size_t)im.w * im.h * 3, '\0'), alpha((size_t)im.w * im.h, '\0');
    for (size_t i = 0, j = 0; i < im.px.size(); i += 4, ++j) {
        rgb[j * 3] = (char)im.px[i];
        rgb[j * 3 + 1] = (char)im.px[i + 1];
        rgb[j * 3 + 2] = (char)im.px[i + 2];
        alpha[j] = (char)im.px[i + 3];
    }
    Obj o = Obj::dict();
    o.t = Obj::Stream;
    o.set("Type", Obj::name("XObject"));
    o.set("Subtype", Obj::name("Image"));
    o.set("Width", Obj::integer(im.w));
    o.set("Height", Obj::integer(im.h));
    o.set("ColorSpace", Obj::name("DeviceRGB"));
    o.set("BitsPerComponent", Obj::integer(8));
    o.set("Filter", Obj::name("FlateDecode"));
    o.data = deflate(rgb);
    out.push_back(std::move(o));
    if (img::hasTransparency(im)) {
        Obj sm = Obj::dict();
        sm.t = Obj::Stream;
        sm.set("Type", Obj::name("XObject"));
        sm.set("Subtype", Obj::name("Image"));
        sm.set("Width", Obj::integer(im.w));
        sm.set("Height", Obj::integer(im.h));
        sm.set("ColorSpace", Obj::name("DeviceGray"));
        sm.set("BitsPerComponent", Obj::integer(8));
        sm.set("Filter", Obj::name("FlateDecode"));
        sm.data = deflate(alpha);
        out.push_back(std::move(sm));
    }
    return out;
}

std::string newIdPart(const Bytes& data, const std::string& salt) {
    // a fresh second /ID part: a hash of the content and the moment, not the machine
    uint64_t h1 = 1469598103934665603ULL, h2 = 0x9E3779B97F4A7C15ULL;
    for (char c : salt) { h1 = (h1 ^ (unsigned char)c) * 1099511628211ULL; h2 = (h2 ^ (unsigned char)c) * 0x100000001B3ULL + 7; }
    for (size_t i = 0; i < data.size(); i += 97) { h1 = (h1 ^ data[i]) * 1099511628211ULL; h2 = (h2 ^ data[i]) * 0x100000001B3ULL + 7; }
    std::string o;
    for (int k = 0; k < 8; ++k) o += (char)((h1 >> (k * 8)) & 0xFF);
    for (int k = 0; k < 8; ++k) o += (char)((h2 >> (k * 8)) & 0xFF);
    return o;
}

}  // namespace

Bytes Document::save(const std::vector<Stamp>& stamps, const doc::Meta& meta, const std::map<uint64_t, doc::Media>& media, bool incremental) {
    // pictures used, each once
    std::vector<uint64_t> used;
    for (auto& s : stamps) if (media.count(s.media) && std::find(used.begin(), used.end(), s.media) == used.end()) used.push_back(s.media);
    std::map<int, std::vector<const Stamp*>> byPage;
    for (auto& s : stamps) if (s.page >= 0 && s.page < (int)pages_.size() && media.count(s.media)) byPage[s.page].push_back(&s);

    std::string salt = meta.get("modified") + std::to_string(stamps.size()) + std::to_string(bytes_.size());
    std::string id1 = meta.get("identifier").empty() ? (idFirst_.empty() ? newIdPart(bytes_, "first") : idFirst_) : meta.get("identifier");
    std::string id2 = newIdPart(bytes_, salt);
    Obj idArr = Obj::array();
    idArr.a.push_back(Obj::str(id1));
    idArr.a.push_back(Obj::str(id2));
    Obj infoDict = infoOf(meta);
    std::string xmp = xmpOf(meta);

    if (incremental) {
        // the original bytes stay; changed and new objects follow, with their own cross-reference section
        uint32_t next = 1;
        for (auto& [n, e] : xref_) next = std::max(next, n + 1);
        if (const Obj* sz = trailer_.get("Size"); sz && sz->t == Obj::Int) next = std::max<uint32_t>(next, (uint32_t)sz->i);
        std::vector<std::pair<uint32_t, Obj>> objs;   // number -> object (gen kept for changed ones in the xref)
        std::map<uint32_t, uint32_t> gens;
        std::map<uint64_t, uint32_t> imgNum;
        for (uint64_t mid : used) {
            std::vector<Obj> io = imageObjects(media.at(mid));
            if (io.empty()) continue;
            uint32_t main = next++;
            if (io.size() > 1) { uint32_t sm = next++; io[0].set("SMask", Obj::ref(sm)); objs.push_back({sm, io[1]}); }
            objs.push_back({main, io[0]});
            imgNum[mid] = main;
        }
        for (auto& [pi, list] : byPage) {
            const PageInfo& pg = pages_[(size_t)pi];
            Obj page = object(pg.num);
            if (!page.isDict()) continue;
            Obj res = page.get("Resources") ? resolve(*page.get("Resources")) : Obj::dict();
            if (!res.isDict()) res = Obj::dict();
            // inherited resources: walk up the tree
            if (!page.get("Resources")) {
                Obj parent = page.get("Parent") ? resolve(*page.get("Parent")) : Obj{};
                for (int k = 0; k < 64 && parent.isDict(); ++k) {
                    if (const Obj* r = parent.get("Resources")) { res = resolve(*r); break; }
                    parent = parent.get("Parent") ? resolve(*parent.get("Parent")) : Obj{};
                }
            }
            Obj xo = res.get("XObject") ? resolve(*res.get("XObject")) : Obj::dict();
            if (!xo.isDict()) xo = Obj::dict();
            std::string draw = "Q\nq\n";
            int k = 0;
            for (const Stamp* s : list) {
                auto it = imgNum.find(s->media);
                if (it == imgNum.end()) continue;
                std::string nm = "ScFax" + std::to_string(++k);
                xo.set(nm, Obj::ref(it->second));
                draw += "q " + placement(pg, s->x, s->y, s->w, s->h) + " /" + nm + " Do Q\n";
            }
            draw += "Q\n";
            res.t = Obj::Dic;
            res.set("XObject", xo);
            Obj q = Obj::dict();
            q.t = Obj::Stream;
            q.data = "q\n";
            Obj tail = Obj::dict();
            tail.t = Obj::Stream;
            tail.data = draw;
            uint32_t qn = next++, tn = next++;
            objs.push_back({qn, q});
            objs.push_back({tn, tail});
            Obj contents = Obj::array();
            contents.a.push_back(Obj::ref(qn));
            if (const Obj* c = page.get("Contents")) {
                if (c->t == Obj::Arr) for (auto& x : c->a) contents.a.push_back(x);
                else contents.a.push_back(*c);
            }
            contents.a.push_back(Obj::ref(tn));
            page.set("Contents", contents);
            page.set("Resources", res);
            objs.push_back({pg.num, page});
            gens[pg.num] = pg.gen;
        }
        uint32_t infoNum = 0;
        if (!infoDict.d.empty()) { infoNum = next++; objs.push_back({infoNum, infoDict}); }
        std::string out(bytes_.begin(), bytes_.end());
        if (out.empty() || out.back() != '\n') out += '\n';
        std::map<uint32_t, uint64_t> offs;
        for (auto& [n, o] : objs) {
            offs[n] = out.size();
            out += std::to_string(n) + " " + std::to_string(gens.count(n) ? gens[n] : 0) + " obj\n";
            write(o, out);
            out += "\nendobj\n";
        }
        Obj tr = Obj::dict();
        tr.set("Size", Obj::integer(next));
        tr.set("Root", *trailer_.get("Root"));
        if (infoNum) tr.set("Info", Obj::ref(infoNum));
        else if (const Obj* inf = trailer_.get("Info")) tr.set("Info", *inf);
        tr.set("ID", idArr);
        tr.set("Prev", Obj::integer((int64_t)lastXref_));
        uint64_t xrefAt = out.size();
        if (xrefStream_) {
            // the original uses cross-reference streams: the update does too
            uint32_t xn = next++;
            offs[xn] = xrefAt;
            tr.set("Size", Obj::integer(next));
            std::string rows;
            Obj index = Obj::array();
            for (auto& [n, off] : offs) {
                index.a.push_back(Obj::integer(n));
                index.a.push_back(Obj::integer(1));
                rows += (char)1;
                for (int b = 3; b >= 0; --b) rows += (char)((off >> (b * 8)) & 0xFF);
                uint32_t g = gens.count(n) ? gens[n] : 0;
                rows += (char)((g >> 8) & 0xFF);
                rows += (char)(g & 0xFF);
            }
            Obj xs = tr;
            xs.t = Obj::Stream;
            xs.set("Type", Obj::name("XRef"));
            Obj w = Obj::array();
            w.a = {Obj::integer(1), Obj::integer(4), Obj::integer(2)};
            xs.set("W", w);
            xs.set("Index", index);
            xs.data = rows;
            out += std::to_string(xn) + " 0 obj\n";
            write(xs, out);
            out += "\nendobj\n";
        } else {
            out += "xref\n";
            for (auto& [n, off] : offs) {
                char b[64];
                snprintf(b, sizeof(b), "%u 1\n%010llu %05u n \n", n, (unsigned long long)off, gens.count(n) ? gens[n] : 0);
                out += b;
            }
            out += "trailer\n";
            write(tr, out);
            out += "\n";
        }
        out += "startxref\n" + std::to_string(xrefAt) + "\n%%EOF\n";
        return Bytes(out.begin(), out.end());
    }

    // ---- clean rebuild: only what the current version reaches, renumbered, old metadata and history gone
    std::map<uint32_t, uint32_t> renum;
    std::vector<uint32_t> order;
    std::function<void(const Obj&)> walk = [&](const Obj& o) {
        if (o.t == Obj::Ref) {
            if (renum.count(o.num) || !xref_.count(o.num)) return;
            renum[o.num] = (uint32_t)order.size() + 1;
            order.push_back(o.num);
            walk(object(o.num));
            return;
        }
        for (auto& x : o.a) walk(x);
        // old XMP packets and application private data are not carried over (ADR-0010, ADR-0024)
        for (auto& [k, v] : o.d) if (k != "Metadata" && k != "PieceInfo") walk(v);
    };
    Obj root = resolve(*trailer_.get("Root"));
    uint32_t rootOld = trailer_.get("Root")->num;
    root.erase("Metadata");   // the old XMP packet goes; a new one is written from the fields
    root.erase("PieceInfo");
    renum[rootOld] = 1;
    order.push_back(rootOld);
    walk(root);
    // renumbered copies, pages changed where pictures go
    std::function<void(Obj&)> fix = [&](Obj& o) {
        if (o.t == Obj::Ref) {
            auto it = renum.find(o.num);
            if (it == renum.end()) o = Obj{};
            else { o.num = it->second; o.gen = 0; }
            return;
        }
        for (auto& x : o.a) fix(x);
        for (auto& [k, v] : o.d) fix(v);
    };
    std::vector<Obj> out(order.size());
    for (size_t k = 0; k < order.size(); ++k) {
        out[k] = order[k] == rootOld ? root : object(order[k]);
        if (out[k].isDict()) {
            const Obj* t = out[k].get("Type");
            if (t && t->t == Obj::Name && t->s == "Page") { out[k].erase("PieceInfo"); out[k].erase("LastModified"); out[k].erase("Metadata"); }
        }
    }
    auto add = [&](Obj o) { out.push_back(std::move(o)); return (uint32_t)out.size(); };
    std::map<uint64_t, uint32_t> imgNum;
    for (uint64_t mid : used) {
        std::vector<Obj> io = imageObjects(media.at(mid));
        if (io.empty()) continue;
        if (io.size() > 1) { uint32_t sm = add(io[1]); io[0].set("SMask", Obj::ref(sm)); }
        imgNum[mid] = add(io[0]);
    }
    for (auto& [pi, list] : byPage) {
        const PageInfo& pg = pages_[(size_t)pi];
        auto it = renum.find(pg.num);
        if (it == renum.end()) continue;
        Obj& page = out[it->second - 1];
        // resources in old numbering, made direct on the page so other pages are not affected
        Obj res;
        if (const Obj* r = page.get("Resources")) res = r->t == Obj::Ref ? object(r->num) : *r;
        else {
            Obj parent = page.get("Parent") ? resolve(*page.get("Parent")) : Obj{};
            for (int k = 0; k < 64 && parent.isDict(); ++k) {
                if (const Obj* r = parent.get("Resources")) { res = r->t == Obj::Ref ? object(r->num) : *r; break; }
                parent = parent.get("Parent") ? resolve(*parent.get("Parent")) : Obj{};
            }
        }
        if (!res.isDict()) res = Obj::dict();
        res.t = Obj::Dic;
        Obj xo;
        if (const Obj* x = res.get("XObject")) xo = x->t == Obj::Ref ? object(x->num) : *x;
        if (!xo.isDict()) xo = Obj::dict();
        xo.t = Obj::Dic;
        res.erase("XObject");
        fix(res);
        fix(xo);
        std::string draw = "Q\nq\n";
        int k = 0;
        for (const Stamp* s : list) {
            auto im = imgNum.find(s->media);
            if (im == imgNum.end()) continue;
            std::string nm = "ScFax" + std::to_string(++k);
            xo.set(nm, Obj::ref(im->second));
            draw += "q " + placement(pg, s->x, s->y, s->w, s->h) + " /" + nm + " Do Q\n";
        }
        draw += "Q\n";
        res.set("XObject", xo);
        Obj q = Obj::dict();
        q.t = Obj::Stream;
        q.data = "q\n";
        Obj tail = Obj::dict();
        tail.t = Obj::Stream;
        tail.data = draw;
        Obj contents = Obj::array();
        Obj pageCopy = page;
        uint32_t qn = add(q), tn = add(tail);
        Obj& pageRef = out[it->second - 1];
        contents.a.push_back(Obj::ref(qn));
        if (const Obj* c = pageCopy.get("Contents")) {
            if (c->t == Obj::Arr) for (auto& x : c->a) contents.a.push_back(x);
            else contents.a.push_back(*c);
        }
        contents.a.push_back(Obj::ref(tn));
        // the Contents entries are still in old numbering: mark them so the final pass knows
        pageRef.set("Contents", contents);
        pageRef.set("Resources", res);
        pageRef.set("ScNewRefs", Obj::integer(1));
    }
    // final renumbering of the copied objects (new objects already use new numbers)
    for (size_t k = 0; k < order.size(); ++k) {
        Obj& o = out[k];
        if (o.isDict() && o.get("ScNewRefs")) {
            Obj contents = *o.get("Contents");
            Obj res = *o.get("Resources");
            o.erase("Contents");
            o.erase("Resources");
            o.erase("ScNewRefs");
            fix(o);
            // contents: first and last are ours, the middle ones are old references
            for (size_t c = 1; c + 1 < contents.a.size(); ++c) fix(contents.a[c]);
            o.set("Contents", contents);
            o.set("Resources", res);
        } else {
            fix(o);
        }
    }
    uint32_t infoNum = infoDict.d.empty() ? 0 : add(infoDict);
    if (!xmp.empty()) {
        Obj md = Obj::dict();
        md.t = Obj::Stream;
        md.set("Type", Obj::name("Metadata"));
        md.set("Subtype", Obj::name("XML"));
        md.data = xmp;
        uint32_t mn = add(md);
        out[0].set("Metadata", Obj::ref(mn));
    }
    std::string ver = "1.7";
    std::string f = "%PDF-" + ver + "\n%\xE2\xE3\xCF\xD3\n";
    std::vector<uint64_t> offs;
    for (size_t k = 0; k < out.size(); ++k) {
        offs.push_back(f.size());
        f += std::to_string(k + 1) + " 0 obj\n";
        if (out[k].t == Obj::Stream && out[k].get("Type") && out[k].get("Type")->t == Obj::Name &&
            (out[k].get("Type")->s == "XRef" || out[k].get("Type")->s == "ObjStm")) {
            f += "null";   // structural streams of the old file are not needed: everything is written plainly
        } else {
            write(out[k], f);
        }
        f += "\nendobj\n";
    }
    uint64_t xrefAt = f.size();
    f += "xref\n0 " + std::to_string(out.size() + 1) + "\n0000000000 65535 f \n";
    char b[32];
    for (uint64_t o : offs) { snprintf(b, sizeof(b), "%010llu 00000 n \n", (unsigned long long)o); f += b; }
    Obj tr = Obj::dict();
    tr.set("Size", Obj::integer((int64_t)out.size() + 1));
    tr.set("Root", Obj::ref(1));
    if (infoNum) tr.set("Info", Obj::ref(infoNum));
    tr.set("ID", idArr);
    f += "trailer\n";
    write(tr, f);
    f += "\nstartxref\n" + std::to_string(xrefAt) + "\n%%EOF\n";
    return Bytes(f.begin(), f.end());
}

}  // namespace sc::pdf
