// PDF page contents to positioned glyphs (ADR-0025): content stream interpreter, fonts, encodings, pictures.
#include "formats/pdftext.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <map>
#include <memory>
#include <unordered_map>

#include "formats/image.h"

namespace sc::pdf {

// ---------------------------------------------------------------- glyph names

namespace {

struct NameCp { const char* n; char32_t c; };
const NameCp kNames[] = {
    {"space", 0x20}, {"exclam", 0x21}, {"quotedbl", 0x22}, {"numbersign", 0x23}, {"dollar", 0x24}, {"percent", 0x25},
    {"ampersand", 0x26}, {"quotesingle", 0x27}, {"parenleft", 0x28}, {"parenright", 0x29}, {"asterisk", 0x2A}, {"plus", 0x2B},
    {"comma", 0x2C}, {"hyphen", 0x2D}, {"period", 0x2E}, {"slash", 0x2F}, {"zero", 0x30}, {"one", 0x31}, {"two", 0x32},
    {"three", 0x33}, {"four", 0x34}, {"five", 0x35}, {"six", 0x36}, {"seven", 0x37}, {"eight", 0x38}, {"nine", 0x39},
    {"colon", 0x3A}, {"semicolon", 0x3B}, {"less", 0x3C}, {"equal", 0x3D}, {"greater", 0x3E}, {"question", 0x3F}, {"at", 0x40},
    {"bracketleft", 0x5B}, {"backslash", 0x5C}, {"bracketright", 0x5D}, {"asciicircum", 0x5E}, {"underscore", 0x5F},
    {"grave", 0x60}, {"braceleft", 0x7B}, {"bar", 0x7C}, {"braceright", 0x7D}, {"asciitilde", 0x7E},
    {"nbspace", 0xA0}, {"nonbreakingspace", 0xA0}, {"exclamdown", 0xA1}, {"cent", 0xA2}, {"sterling", 0xA3}, {"currency", 0xA4},
    {"yen", 0xA5}, {"brokenbar", 0xA6}, {"section", 0xA7}, {"dieresis", 0xA8}, {"copyright", 0xA9}, {"ordfeminine", 0xAA},
    {"guillemotleft", 0xAB}, {"logicalnot", 0xAC}, {"sfthyphen", 0xAD}, {"registered", 0xAE}, {"macron", 0xAF}, {"degree", 0xB0},
    {"plusminus", 0xB1}, {"twosuperior", 0xB2}, {"threesuperior", 0xB3}, {"acute", 0xB4}, {"mu", 0xB5}, {"paragraph", 0xB6},
    {"periodcentered", 0xB7}, {"cedilla", 0xB8}, {"onesuperior", 0xB9}, {"ordmasculine", 0xBA}, {"guillemotright", 0xBB},
    {"onequarter", 0xBC}, {"onehalf", 0xBD}, {"threequarters", 0xBE}, {"questiondown", 0xBF},
    {"quoteright", 0x2019}, {"quoteleft", 0x2018}, {"quotedblleft", 0x201C}, {"quotedblright", 0x201D}, {"quotesinglbase", 0x201A},
    {"quotedblbase", 0x201E}, {"endash", 0x2013}, {"emdash", 0x2014}, {"figuredash", 0x2012}, {"bullet", 0x2022},
    {"ellipsis", 0x2026}, {"fi", 0xFB01}, {"fl", 0xFB02}, {"ff", 0xFB00}, {"ffi", 0xFB03}, {"ffl", 0xFB04}, {"Euro", 0x20AC},
    {"trademark", 0x2122}, {"dagger", 0x2020}, {"daggerdbl", 0x2021}, {"perthousand", 0x2030}, {"guilsinglleft", 0x2039},
    {"guilsinglright", 0x203A}, {"florin", 0x192}, {"circumflex", 0x2C6}, {"tilde", 0x2DC}, {"OE", 0x152}, {"oe", 0x153},
    {"Scaron", 0x160}, {"scaron", 0x161}, {"Zcaron", 0x17D}, {"zcaron", 0x17E}, {"Ydieresis", 0x178}, {"dotlessi", 0x131},
    {"minus", 0x2212}, {"fraction", 0x2044}, {"Lslash", 0x141}, {"lslash", 0x142}, {"afii61352", 0x2116}, {"numero", 0x2116},
    {"Ccaron", 0x10C}, {"ccaron", 0x10D}, {"Dcaron", 0x10E}, {"dcaron", 0x10F}, {"Ecaron", 0x11A}, {"ecaron", 0x11B},
    {"Ncaron", 0x147}, {"ncaron", 0x148}, {"Rcaron", 0x158}, {"rcaron", 0x159}, {"Tcaron", 0x164}, {"tcaron", 0x165},
    {"Uring", 0x16E}, {"uring", 0x16F}, {"breve", 0x2D8}, {"dotaccent", 0x2D9}, {"ring", 0x2DA}, {"ogonek", 0x2DB},
    {"caron", 0x2C7}, {"hungarumlaut", 0x2DD}, {"multiply", 0xD7}, {"divide", 0xF7}, {"lozenge", 0x25CA},
    {"afii10050", 0x490}, {"afii10098", 0x491}, {"afii10053", 0x404}, {"afii10101", 0x454}, {"afii10055", 0x406},
    {"afii10103", 0x456}, {"afii10056", 0x407}, {"afii10104", 0x457}, {"afii10023", 0x401}, {"afii10071", 0x451},
};
const char* const kLatin1Hi[64] = {
    "Agrave", "Aacute", "Acircumflex", "Atilde", "Adieresis", "Aring", "AE", "Ccedilla", "Egrave", "Eacute", "Ecircumflex",
    "Edieresis", "Igrave", "Iacute", "Icircumflex", "Idieresis", "Eth", "Ntilde", "Ograve", "Oacute", "Ocircumflex", "Otilde",
    "Odieresis", "multiply", "Oslash", "Ugrave", "Uacute", "Ucircumflex", "Udieresis", "Yacute", "Thorn", "germandbls",
    "agrave", "aacute", "acircumflex", "atilde", "adieresis", "aring", "ae", "ccedilla", "egrave", "eacute", "ecircumflex",
    "edieresis", "igrave", "iacute", "icircumflex", "idieresis", "eth", "ntilde", "ograve", "oacute", "ocircumflex", "otilde",
    "odieresis", "divide", "oslash", "ugrave", "uacute", "ucircumflex", "udieresis", "yacute", "thorn", "ydieresis"};

const std::unordered_map<std::string, char32_t>& nameTable() {
    static const std::unordered_map<std::string, char32_t> t = [] {
        std::unordered_map<std::string, char32_t> m;
        for (auto& e : kNames) m.emplace(e.n, e.c);
        for (int k = 0; k < 64; ++k) m.emplace(kLatin1Hi[k], (char32_t)(0xC0 + k));
        for (char c = 'A'; c <= 'Z'; ++c) m.emplace(std::string(1, c), (char32_t)c);
        for (char c = 'a'; c <= 'z'; ++c) m.emplace(std::string(1, c), (char32_t)c);
        // afii Cyrillic: А-Е, Ё separately, Ж-Я; а-е, ё separately, ж-я
        for (int k = 0; k < 6; ++k) m.emplace("afii" + std::to_string(10017 + k), (char32_t)(0x410 + k));
        for (int k = 0; k < 26; ++k) m.emplace("afii" + std::to_string(10024 + k), (char32_t)(0x416 + k));
        for (int k = 0; k < 6; ++k) m.emplace("afii" + std::to_string(10065 + k), (char32_t)(0x430 + k));
        for (int k = 0; k < 26; ++k) m.emplace("afii" + std::to_string(10072 + k), (char32_t)(0x436 + k));
        return m;
    }();
    return t;
}

bool allHex(const std::string& s, size_t a, size_t n) {
    if (s.size() < a + n) return false;
    for (size_t k = a; k < a + n; ++k) if (!isxdigit((unsigned char)s[k])) return false;
    return true;
}

}  // namespace

char32_t glyphNameToUnicode(const std::string& full) {
    std::string name = full.substr(0, full.find('.'));   // "a.sc", "one.oldstyle"
    if (name.empty()) return 0;
    auto& t = nameTable();
    auto it = t.find(name);
    if (it != t.end()) return it->second;
    if (name.size() >= 7 && name.compare(0, 3, "uni") == 0 && allHex(name, 3, 4)) return (char32_t)strtoul(name.substr(3, 4).c_str(), nullptr, 16);
    if (name.size() >= 5 && name.size() <= 7 && name[0] == 'u' && allHex(name, 1, name.size() - 1))
        return (char32_t)strtoul(name.substr(1).c_str(), nullptr, 16);
    size_t us = name.find('_');   // ligature "f_i": first part only would lose text; spell it out
    if (us != std::string::npos) return 0;
    return 0;
}

namespace {

// ---------------------------------------------------------------- standard encodings

const char16_t kWin80[32] = {0x20AC, 0, 0x201A, 0x192, 0x201E, 0x2026, 0x2020, 0x2021, 0x2C6, 0x2030, 0x160, 0x2039, 0x152, 0, 0x17D, 0,
                             0, 0x2018, 0x2019, 0x201C, 0x201D, 0x2022, 0x2013, 0x2014, 0x2DC, 0x2122, 0x161, 0x203A, 0x153, 0, 0x17E, 0x178};
const char16_t kMac80[128] = {
    0xC4, 0xC5, 0xC7, 0xC9, 0xD1, 0xD6, 0xDC, 0xE1, 0xE0, 0xE2, 0xE4, 0xE3, 0xE5, 0xE7, 0xE9, 0xE8, 0xEA, 0xEB, 0xED, 0xEC, 0xEE, 0xEF,
    0xF1, 0xF3, 0xF2, 0xF4, 0xF6, 0xF5, 0xFA, 0xF9, 0xFB, 0xFC, 0x2020, 0xB0, 0xA2, 0xA3, 0xA7, 0x2022, 0xB6, 0xDF, 0xAE, 0xA9, 0x2122,
    0xB4, 0xA8, 0x2260, 0xC6, 0xD8, 0x221E, 0xB1, 0x2264, 0x2265, 0xA5, 0xB5, 0x2202, 0x2211, 0x220F, 0x3C0, 0x222B, 0xAA, 0xBA, 0x3A9,
    0xE6, 0xF8, 0xBF, 0xA1, 0xAC, 0x221A, 0x192, 0x2248, 0x2206, 0xAB, 0xBB, 0x2026, 0xA0, 0xC0, 0xC3, 0xD5, 0x152, 0x153, 0x2013,
    0x2014, 0x201C, 0x201D, 0x2018, 0x2019, 0xF7, 0x25CA, 0xFF, 0x178, 0x2044, 0x20AC, 0x2039, 0x203A, 0xFB01, 0xFB02, 0x2021, 0xB7,
    0x201A, 0x201E, 0x2030, 0xC2, 0xCA, 0xC1, 0xCB, 0xC8, 0xCD, 0xCE, 0xCF, 0xCC, 0xD3, 0xD4, 0xF8FF, 0xD2, 0xDA, 0xDB, 0xD9, 0x131,
    0x2C6, 0x2DC, 0xAF, 0x2D8, 0x2D9, 0x2DA, 0xB8, 0x2DD, 0x2DB, 0x2C7};
const std::pair<uint8_t, char16_t> kStdHi[] = {
    {0xA1, 0xA1}, {0xA2, 0xA2}, {0xA3, 0xA3}, {0xA4, 0x2044}, {0xA5, 0xA5}, {0xA6, 0x192}, {0xA7, 0xA7}, {0xA8, 0xA4}, {0xA9, 0x27},
    {0xAA, 0x201C}, {0xAB, 0xAB}, {0xAC, 0x2039}, {0xAD, 0x203A}, {0xAE, 0xFB01}, {0xAF, 0xFB02}, {0xB1, 0x2013}, {0xB2, 0x2020},
    {0xB3, 0x2021}, {0xB4, 0xB7}, {0xB6, 0xB6}, {0xB7, 0x2022}, {0xB8, 0x201A}, {0xB9, 0x201E}, {0xBA, 0x201D}, {0xBB, 0xBB},
    {0xBC, 0x2026}, {0xBD, 0x2030}, {0xBF, 0xBF}, {0xC1, 0x60}, {0xC2, 0xB4}, {0xC3, 0x2C6}, {0xC4, 0x2DC}, {0xC5, 0xAF},
    {0xC6, 0x2D8}, {0xC7, 0x2D9}, {0xC8, 0xA8}, {0xCA, 0x2DA}, {0xCB, 0xB8}, {0xCD, 0x2DD}, {0xCE, 0x2DB}, {0xCF, 0x2C7},
    {0xD0, 0x2014}, {0xE1, 0xC6}, {0xE3, 0xAA}, {0xE8, 0x141}, {0xE9, 0xD8}, {0xEA, 0x152}, {0xEB, 0xBA}, {0xF1, 0xE6},
    {0xF5, 0x131}, {0xF8, 0x142}, {0xF9, 0xF8}, {0xFA, 0x153}, {0xFB, 0xDF}};

enum class Enc { None, Win, Mac, Std };
void baseEncoding(Enc e, char32_t* t) {
    for (int c = 0; c < 256; ++c) t[c] = 0;
    if (e == Enc::None) return;
    for (int c = 0x20; c < 0x7F; ++c) t[c] = (char32_t)c;
    if (e == Enc::Win) {
        for (int c = 0; c < 32; ++c) t[0x80 + c] = kWin80[c];
        for (int c = 0xA0; c < 0x100; ++c) t[c] = (char32_t)c;
        t[0xAD] = 0x2D;
    } else if (e == Enc::Mac) {
        for (int c = 0; c < 128; ++c) t[0x80 + c] = kMac80[c];
    } else {
        t[0x27] = 0x2019;
        t[0x60] = 0x2018;
        for (auto& [c, u] : kStdHi) t[c] = u;
    }
}

// Private Use code points that Symbol and Wingdings put on bullets
char32_t pua(char32_t c) {
    if (c < 0xF000 || c > 0xF0FF) return c;
    switch (c & 0xFF) {
        case 0xB7: case 0x9F: case 0x6C: case 0xA1: return 0x2022;
        case 0xA7: case 0x6E: case 0xA8: return 0x25AA;
        case 0xD8: return 0x27A2;
        case 0xFC: return 0x2713;
        case 0x76: return 0x2756;
        case 0x71: return 0x2751;
        default: return c;
    }
}

// ---------------------------------------------------------------- content stream lexer

struct Tok {
    enum K { End, Num, Name, Str, ArrB, ArrE, DictB, DictE, Op } k = End;
    double n = 0;
    std::string s;
};

bool isWsC(int c) { return c == 0 || c == 9 || c == 10 || c == 12 || c == 13 || c == 32; }
bool isDelimC(int c) { return c == '(' || c == ')' || c == '<' || c == '>' || c == '[' || c == ']' || c == '{' || c == '}' || c == '/' || c == '%'; }

class Lexer {
public:
    explicit Lexer(const std::string& s) : s_(s) {}
    Tok next() {
        Tok t;
        ws();
        if (p_ >= s_.size()) return t;
        char c = s_[p_];
        if (c == '/') {
            ++p_;
            t.k = Tok::Name;
            while (p_ < s_.size() && !isWsC((unsigned char)s_[p_]) && !isDelimC((unsigned char)s_[p_])) {
                if (s_[p_] == '#' && p_ + 2 < s_.size() && isxdigit((unsigned char)s_[p_ + 1]) && isxdigit((unsigned char)s_[p_ + 2])) {
                    t.s += (char)strtol(s_.substr(p_ + 1, 2).c_str(), nullptr, 16);
                    p_ += 3;
                } else {
                    t.s += s_[p_++];
                }
            }
            return t;
        }
        if (c == '(') { t.k = Tok::Str; literal(t.s); return t; }
        if (c == '<' && p_ + 1 < s_.size() && s_[p_ + 1] == '<') { p_ += 2; t.k = Tok::DictB; return t; }
        if (c == '>' && p_ + 1 < s_.size() && s_[p_ + 1] == '>') { p_ += 2; t.k = Tok::DictE; return t; }
        if (c == '<') {
            ++p_;
            t.k = Tok::Str;
            int hi = -1;
            while (p_ < s_.size() && s_[p_] != '>') {
                int ch = (unsigned char)s_[p_++];
                int v = isdigit(ch) ? ch - '0' : (ch >= 'a' && ch <= 'f') ? ch - 'a' + 10 : (ch >= 'A' && ch <= 'F') ? ch - 'A' + 10 : -1;
                if (v < 0) continue;
                if (hi < 0) hi = v; else { t.s += (char)(hi * 16 + v); hi = -1; }
            }
            if (hi >= 0) t.s += (char)(hi * 16);
            ++p_;
            return t;
        }
        if (c == '[') { ++p_; t.k = Tok::ArrB; return t; }
        if (c == ']') { ++p_; t.k = Tok::ArrE; return t; }
        if (c == '{' || c == '}' || c == ')' || c == '>') { ++p_; return next(); }
        size_t a = p_;
        while (p_ < s_.size() && !isWsC((unsigned char)s_[p_]) && !isDelimC((unsigned char)s_[p_])) ++p_;
        std::string w = s_.substr(a, p_ - a);
        if (!w.empty() && (isdigit((unsigned char)w[0]) || w[0] == '-' || w[0] == '+' || w[0] == '.')) {
            t.k = Tok::Num;
            t.n = strtod(w.c_str(), nullptr);
            return t;
        }
        t.k = Tok::Op;
        t.s = w;
        return t;
    }
    // after "ID": raw image bytes up to whitespace "EI" whitespace
    void skipInlineImage() {
        if (p_ < s_.size()) ++p_;
        while (p_ + 2 < s_.size()) {
            if (s_[p_] == 'E' && s_[p_ + 1] == 'I' && isWsC((unsigned char)s_[p_ - 1]) && (p_ + 2 >= s_.size() || isWsC((unsigned char)s_[p_ + 2]))) {
                p_ += 2;
                return;
            }
            ++p_;
        }
        p_ = s_.size();
    }

private:
    const std::string& s_;
    size_t p_ = 0;
    void ws() {
        while (p_ < s_.size()) {
            if (isWsC((unsigned char)s_[p_])) { ++p_; continue; }
            if (s_[p_] == '%') { while (p_ < s_.size() && s_[p_] != '\n' && s_[p_] != '\r') ++p_; continue; }
            break;
        }
    }
    void literal(std::string& out) {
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
            if (c == ')' && --depth == 0) return;
            out += c;
        }
    }
};

uint32_t bytesToCode(const std::string& s) {
    uint32_t v = 0;
    for (unsigned char c : s) v = (v << 8) | c;
    return v;
}

Text utf16beText(const std::string& s) {
    Text t;
    for (size_t k = 0; k + 1 < s.size(); k += 2) t += (char16_t)(((unsigned char)s[k] << 8) | (unsigned char)s[k + 1]);
    if (s.size() == 1) t += (char16_t)(unsigned char)s[0];
    return t;
}

// ---------------------------------------------------------------- CMaps

struct Range { uint32_t lo = 0, hi = 0; int len = 0; };
struct CidRange { uint32_t lo = 0, hi = 0, cid = 0; int len = 0; };

struct CMap {
    std::vector<Range> space;                         // codespace ranges
    std::unordered_map<uint64_t, Text> uni;           // (len << 32 | code) -> text
    std::vector<CidRange> cid;
    bool any() const { return !uni.empty() || !cid.empty(); }
};

uint64_t ckey(uint32_t code, int len) { return ((uint64_t)len << 32) | code; }

void parseCMap(const std::string& data, CMap& m) {
    Lexer lx(data);
    std::vector<Tok> ops;
    size_t guard = 0;
    while (++guard < 4000000) {
        Tok t = lx.next();
        if (t.k == Tok::End) break;
        if (t.k != Tok::Op) { ops.push_back(t); if (ops.size() > 100000) ops.clear(); continue; }
        if (t.s == "begincodespacerange" || t.s == "beginbfchar" || t.s == "beginbfrange" || t.s == "begincidchar" || t.s == "begincidrange") {
            ops.clear();
            continue;
        }
        if (t.s == "endcodespacerange") {
            for (size_t k = 0; k + 1 < ops.size(); k += 2)
                if (ops[k].k == Tok::Str && ops[k + 1].k == Tok::Str && !ops[k].s.empty())
                    m.space.push_back({bytesToCode(ops[k].s), bytesToCode(ops[k + 1].s), (int)ops[k].s.size()});
        } else if (t.s == "endbfchar") {
            for (size_t k = 0; k + 1 < ops.size(); k += 2)
                if (ops[k].k == Tok::Str && (ops[k + 1].k == Tok::Str || ops[k + 1].k == Tok::Name)) {
                    Text v;
                    if (ops[k + 1].k == Tok::Str) v = utf16beText(ops[k + 1].s);
                    else if (char32_t c = glyphNameToUnicode(ops[k + 1].s)) appendCodePoint(v, c);
                    m.uni[ckey(bytesToCode(ops[k].s), (int)ops[k].s.size())] = v;
                }
        } else if (t.s == "endbfrange") {
            size_t k = 0;
            while (k + 2 < ops.size()) {
                if (ops[k].k != Tok::Str || ops[k + 1].k != Tok::Str) { ++k; continue; }
                uint32_t lo = bytesToCode(ops[k].s), hi = bytesToCode(ops[k + 1].s);
                int len = (int)ops[k].s.size();
                if (hi < lo || hi - lo > 65535) hi = lo;
                if (ops[k + 2].k == Tok::Str) {
                    Text base = utf16beText(ops[k + 2].s);
                    for (uint32_t c = lo; c <= hi; ++c) {
                        Text v = base;
                        if (!v.empty()) v.back() = (char16_t)(v.back() + (c - lo));
                        m.uni[ckey(c, len)] = v;
                    }
                    k += 3;
                } else if (ops[k + 2].k == Tok::ArrB) {
                    size_t j = k + 3;
                    uint32_t c = lo;
                    while (j < ops.size() && ops[j].k != Tok::ArrE) {
                        if (ops[j].k == Tok::Str && c <= hi) m.uni[ckey(c, len)] = utf16beText(ops[j].s);
                        ++c;
                        ++j;
                    }
                    k = j + 1;
                } else {
                    k += 3;
                }
            }
        } else if (t.s == "endcidchar") {
            for (size_t k = 0; k + 1 < ops.size(); k += 2)
                if (ops[k].k == Tok::Str && ops[k + 1].k == Tok::Num) {
                    uint32_t c = bytesToCode(ops[k].s);
                    m.cid.push_back({c, c, (uint32_t)ops[k + 1].n, (int)ops[k].s.size()});
                }
        } else if (t.s == "endcidrange") {
            for (size_t k = 0; k + 2 < ops.size(); k += 3)
                if (ops[k].k == Tok::Str && ops[k + 1].k == Tok::Str && ops[k + 2].k == Tok::Num)
                    m.cid.push_back({bytesToCode(ops[k].s), bytesToCode(ops[k + 1].s), (uint32_t)ops[k + 2].n, (int)ops[k].s.size()});
        }
        ops.clear();
    }
}

// ---------------------------------------------------------------- embedded TrueType: glyph -> character

uint32_t be16(const std::string& s, size_t p) { return p + 2 <= s.size() ? ((unsigned char)s[p] << 8) | (unsigned char)s[p + 1] : 0; }
uint32_t be32(const std::string& s, size_t p) { return p + 4 <= s.size() ? (be16(s, p) << 16) | be16(s, p + 2) : 0; }

void trueTypeGlyphs(const std::string& f, std::unordered_map<uint32_t, char32_t>& out) {
    if (f.size() < 12) return;
    uint32_t n = be16(f, 4);
    size_t cmap = 0;
    for (uint32_t k = 0; k < n && 12 + k * 16 + 16 <= f.size(); ++k) {
        size_t r = 12 + k * 16;
        if (f.compare(r, 4, "cmap") == 0) { cmap = be32(f, r + 8); break; }
    }
    if (!cmap || cmap + 4 > f.size()) return;
    uint32_t nt = be16(f, cmap + 2);
    size_t best = 0;
    int bestRank = 0;
    for (uint32_t k = 0; k < nt; ++k) {
        size_t r = cmap + 4 + k * 8;
        uint32_t pid = be16(f, r), eid = be16(f, r + 2), off = be32(f, r + 4);
        int rank = (pid == 3 && eid == 10) ? 4 : (pid == 3 && eid == 1) ? 3 : (pid == 0) ? 2 : 0;
        if (rank > bestRank && cmap + off < f.size()) { bestRank = rank; best = cmap + off; }
    }
    if (!best) return;
    uint32_t format = be16(f, best);
    if (format == 4) {
        uint32_t segX2 = be16(f, best + 6);
        size_t ends = best + 14, starts = ends + segX2 + 2, deltas = starts + segX2, ranges = deltas + segX2;
        for (uint32_t s = 0; s < segX2 / 2; ++s) {
            uint32_t e = be16(f, ends + s * 2), st = be16(f, starts + s * 2), dl = be16(f, deltas + s * 2), ro = be16(f, ranges + s * 2);
            if (e < st || e - st > 20000) continue;
            for (uint32_t c = st; c <= e && c != 0xFFFF; ++c) {
                uint32_t g;
                if (!ro) g = (c + dl) & 0xFFFF;
                else {
                    size_t gp = ranges + s * 2 + ro + (c - st) * 2;
                    g = be16(f, gp);
                    if (g) g = (g + dl) & 0xFFFF;
                }
                if (g) out.emplace(g, (char32_t)c);
            }
        }
    } else if (format == 12) {
        uint32_t groups = be32(f, best + 12);
        for (uint32_t k = 0; k < groups && k < 100000; ++k) {
            size_t r = best + 16 + k * 12;
            uint32_t st = be32(f, r), e = be32(f, r + 4), g = be32(f, r + 8);
            if (e < st || e - st > 20000) continue;
            for (uint32_t c = st; c <= e; ++c) out.emplace(g + (c - st), (char32_t)c);
        }
    }
}

// ---------------------------------------------------------------- fonts

std::string cleanFamily(std::string n) {
    size_t plus = n.find('+');
    if (plus == 6) n = n.substr(7);
    size_t cut = n.find_first_of(",-");
    if (cut != std::string::npos) n = n.substr(0, cut);
    static const std::pair<const char*, const char*> known[] = {
        {"TimesNewRoman", "Times New Roman"}, {"Times", "Times New Roman"}, {"Arial", "Arial"}, {"Helvetica", "Arial"},
        {"CourierNew", "Courier New"}, {"Courier", "Courier New"}, {"SegoeUI", "Segoe UI"}, {"Calibri", "Calibri"},
        {"Cambria", "Cambria"}, {"Georgia", "Georgia"}, {"Verdana", "Verdana"}, {"Tahoma", "Tahoma"}, {"Symbol", ""},
        {"Wingdings", ""}, {"ZapfDingbats", ""}, {"ArialNarrow", "Arial Narrow"}, {"BookAntiqua", "Book Antiqua"},
        {"Garamond", "Garamond"}, {"TrebuchetMS", "Trebuchet MS"}, {"CenturyGothic", "Century Gothic"},
        {"PTSans", "PT Sans"}, {"PTSerif", "PT Serif"}, {"OpenSans", "Open Sans"}, {"Roboto", "Roboto"}, {"Inter", "Inter"}};
    // a known family wins before any more is cut: "TimesNewRomanPSMT" is "TimesNewRoman", not "TimesNew"
    auto find = [&](const std::string& x) -> const char* {
        for (auto& [k, v] : known) if (x == k) return v;
        return nullptr;
    };
    if (const char* v = find(n)) return v;
    for (const char* suf : {"PSMT", "MT", "PS", "BoldItalic", "BoldOblique", "Bold", "Italic", "Oblique", "Regular", "Roman"}) {
        size_t l = strlen(suf);
        if (n.size() > l + 2 && n.compare(n.size() - l, l, suf) == 0) {
            n = n.substr(0, n.size() - l);
            if (const char* v = find(n)) return v;
        }
    }
    // CamelCase to words: "LiberationSerif" -> "Liberation Serif"
    std::string out;
    for (size_t k = 0; k < n.size(); ++k) {
        if (k && isupper((unsigned char)n[k]) && islower((unsigned char)n[k - 1])) out += ' ';
        out += n[k];
    }
    return out;
}

struct Font {
    bool type0 = false, type3 = false, symbolic = false;
    bool bold = false, italic = false, mono = false;
    std::string family;
    CMap toUni, enc;                 // enc: embedded CMap of a Type0 font (code -> CID)
    bool identity = true;            // Type0 with Identity-H/V (2-byte codes, CID = code)
    char32_t simple[256] = {};
    std::unordered_map<uint32_t, float> widths;   // code (simple) or CID (Type0), in 1/1000 of text space
    float dw = 1000, missing = 0;
    std::vector<uint16_t> cidToGid;  // empty = identity
    std::unordered_map<uint32_t, char32_t> gidUni;
    double fm[6] = {0.001, 0, 0, 0.001, 0, 0};

    // next character code in a string; len 1..4 bytes
    uint32_t nextCode(const std::string& s, size_t& p, int& len) const {
        if (!type0) { len = 1; return (unsigned char)s[p++]; }
        if (!enc.space.empty()) {
            for (int l = 1; l <= 4 && p + (size_t)l <= s.size(); ++l) {
                uint32_t c = bytesToCode(s.substr(p, (size_t)l));
                for (auto& r : enc.space) if (r.len == l && c >= r.lo && c <= r.hi) { p += (size_t)l; len = l; return c; }
            }
        }
        if (p + 2 <= s.size()) { len = 2; uint32_t c = bytesToCode(s.substr(p, 2)); p += 2; return c; }
        len = 1;
        return (unsigned char)s[p++];
    }
    uint32_t cidOf(uint32_t code, int len) const {
        if (!type0 || identity) return code;
        for (auto& r : enc.cid) if (r.len == len && code >= r.lo && code <= r.hi) return r.cid + (code - r.lo);
        return code;
    }
    // characters of a code; mapped = false when the font does not say which character it is
    Text text(uint32_t code, int len, bool& mapped) const {
        mapped = true;
        auto it = toUni.uni.find(ckey(code, len));
        if (it != toUni.uni.end() && !it->second.empty()) {
            Text t = it->second;
            for (auto& ch : t) {
                char32_t c = pua(ch);
                if (c < 0x10000) ch = (char16_t)c;
            }
            bool bad = false;
            for (auto ch : t) if (ch < 0x20 && ch != 9) bad = true;
            if (!bad) return t;
        }
        Text t;
        if (type0) {
            uint32_t cid = cidOf(code, len);
            uint32_t gid = cidToGid.empty() ? cid : (cid < cidToGid.size() ? cidToGid[cid] : 0);
            auto g = gidUni.find(gid);
            if (g != gidUni.end()) { appendCodePoint(t, pua(g->second)); return t; }
            mapped = false;
            return t;
        }
        char32_t c = simple[code & 0xFF];
        if (!c && symbolic && code >= 0x20) c = (char32_t)code;   // symbolic subset fonts usually keep ASCII codes
        if (!c) { mapped = false; return t; }
        appendCodePoint(t, pua(c));
        return t;
    }
    float width(uint32_t code, int len) const {
        uint32_t key = type0 ? cidOf(code, len) : code;
        auto it = widths.find(key);
        if (it != widths.end()) return it->second;
        if (type0) return dw;
        if (missing > 0) return missing;
        if (mono) return 600;
        return code == 32 ? 278 : 500;
    }
};

void styleFromName(Font& f, const std::string& base) {
    std::string n = base;
    for (auto& c : n) c = (char)tolower((unsigned char)c);
    if (n.find("bold") != std::string::npos || n.find("black") != std::string::npos || n.find("heavy") != std::string::npos ||
        n.find("semibold") != std::string::npos || n.find("demi") != std::string::npos)
        f.bold = true;
    if (n.find("italic") != std::string::npos || n.find("oblique") != std::string::npos || n.find("ital") != std::string::npos) f.italic = true;
    if (n.find("courier") != std::string::npos || n.find("mono") != std::string::npos || n.find("consol") != std::string::npos) f.mono = true;
}

class Reader {
public:
    Reader(Document& d, int index, const ExtractOptions& opt, PageText& out) : d_(d), opt_(opt), out_(out) {
        const PageInfo& pi = d.pages()[(size_t)index];
        for (int k = 0; k < 4; ++k) box_[k] = pi.box[k];
        rot_ = pi.rotate;
        out_.w = (float)pi.viewW();
        out_.h = (float)pi.viewH();
        page_ = d.page(index);
        res_ = pi.resources;
    }

    void run() {
        std::string content;
        if (const Obj* c = page_.get("Contents")) {
            Obj co = d_.get(*c);
            if (co.t == Obj::Arr) {
                for (auto& part : co.a) {
                    Obj s = d_.get(part);
                    std::string dec;
                    if (d_.streamData(s, dec)) { content += dec; content += '\n'; }
                }
            } else {
                d_.streamData(co, content);
            }
        }
        GState gs;
        exec(content, res_, gs, 0);
    }

private:
    using M = std::array<double, 6>;
    static M mul(const M& m, const M& n) {
        return {m[0] * n[0] + m[1] * n[2], m[0] * n[1] + m[1] * n[3], m[2] * n[0] + m[3] * n[2], m[2] * n[1] + m[3] * n[3],
                m[4] * n[0] + m[5] * n[2] + n[4], m[4] * n[1] + m[5] * n[3] + n[5]};
    }
    static void apply(const M& m, double x, double y, double& ox, double& oy) {
        ox = x * m[0] + y * m[2] + m[4];
        oy = x * m[1] + y * m[3] + m[5];
    }
    struct GState {
        M ctm{1, 0, 0, 1, 0, 0};
        uint32_t fill = 0;
        std::shared_ptr<Font> font;
        uint16_t fontIdx = 0;
        double fs = 0, tc = 0, tw = 0, th = 1, tl = 0, ts = 0;
        int mode = 0;
    };

    Document& d_;
    const ExtractOptions& opt_;
    PageText& out_;
    double box_[4] = {0, 0, 612, 792};
    int rot_ = 0;
    Obj page_, res_;
    std::map<uint32_t, std::shared_ptr<Font>> fonts_;
    std::map<std::string, uint16_t> familyIdx_;
    size_t ops_ = 0;
    size_t imageBytes_ = 0;

    void toShown(double x, double y, double& sx, double& sy) const {
        switch (rot_) {
            case 90: sx = y - box_[1]; sy = x - box_[0]; break;
            case 180: sx = box_[2] - x; sy = y - box_[1]; break;
            case 270: sx = box_[3] - y; sy = box_[2] - x; break;
            default: sx = x - box_[0]; sy = box_[3] - y; break;
        }
    }

    Obj lookup(const Obj& res, const char* cat, const std::string& name) {
        if (!res.isDict()) return {};
        const Obj* c = res.get(cat);
        if (!c) return {};
        Obj cd = d_.get(*c);
        const Obj* v = cd.get(name);
        return v ? *v : Obj{};
    }

    std::shared_ptr<Font> font(const Obj& ref) {
        if (ref.t == Obj::Ref) {
            auto it = fonts_.find(ref.num);
            if (it != fonts_.end()) return it->second;
        }
        Obj fd = d_.get(ref);
        auto f = std::make_shared<Font>();
        if (fd.isDict()) loadFont(*f, fd);
        if (ref.t == Obj::Ref) fonts_[ref.num] = f;
        return f;
    }

    std::string name(const Obj& o) { Obj r = d_.get(o); return r.t == Obj::Name ? r.s : std::string(); }

    void loadDescriptor(Font& f, const Obj& desc, bool wantGlyphs) {
        Obj ds = d_.get(desc);
        if (!ds.isDict()) return;
        int flags = 0;
        if (const Obj* fl = ds.get("Flags")) flags = (int)d_.get(*fl).number();
        if (flags & 1) f.mono = true;
        if (flags & 4) f.symbolic = true;
        if (flags & 64) f.italic = true;
        if (flags & 262144) f.bold = true;
        if (const Obj* fw = ds.get("FontWeight"); fw && d_.get(*fw).number() >= 600) f.bold = true;
        if (const Obj* ia = ds.get("ItalicAngle"); ia && std::fabs(d_.get(*ia).number()) > 4) f.italic = true;
        if (const Obj* mw = ds.get("MissingWidth")) f.missing = (float)d_.get(*mw).number();
        if (wantGlyphs) {
            if (const Obj* ff = ds.get("FontFile2")) {
                std::string data;
                if (d_.streamData(d_.get(*ff), data)) trueTypeGlyphs(data, f.gidUni);
            }
        }
    }

    void loadFont(Font& f, const Obj& fd) {
        std::string sub = name(fd.get("Subtype") ? *fd.get("Subtype") : Obj{});
        std::string base = name(fd.get("BaseFont") ? *fd.get("BaseFont") : Obj{});
        f.family = cleanFamily(base);
        styleFromName(f, base);
        f.type0 = sub == "Type0";
        f.type3 = sub == "Type3";
        if (const Obj* tu = fd.get("ToUnicode")) {
            Obj s = d_.get(*tu);
            std::string data;
            if (s.t == Obj::Stream && d_.streamData(s, data)) parseCMap(data, f.toUni);
        }
        if (f.type0) {
            if (const Obj* e = fd.get("Encoding")) {
                Obj eo = d_.get(*e);
                if (eo.t == Obj::Name) {
                    f.identity = eo.s == "Identity-H" || eo.s == "Identity-V";
                } else if (eo.t == Obj::Stream) {
                    std::string data;
                    if (d_.streamData(eo, data)) parseCMap(data, f.enc);
                    f.identity = f.enc.cid.empty();
                }
            }
            Obj desc;
            if (const Obj* df = fd.get("DescendantFonts")) {
                Obj arr = d_.get(*df);
                if (arr.t == Obj::Arr && !arr.a.empty()) desc = d_.get(arr.a[0]);
            }
            if (desc.isDict()) {
                std::string dbase = name(desc.get("BaseFont") ? *desc.get("BaseFont") : Obj{});
                if (f.family.empty()) f.family = cleanFamily(dbase);
                styleFromName(f, dbase);
                if (const Obj* dw = desc.get("DW")) f.dw = (float)d_.get(*dw).number();
                if (const Obj* w = desc.get("W")) {
                    Obj wa = d_.get(*w);
                    size_t k = 0;
                    while (k < wa.a.size() && f.widths.size() < 200000) {
                        Obj a0 = d_.get(wa.a[k]);
                        if (k + 1 < wa.a.size()) {
                            Obj a1 = d_.get(wa.a[k + 1]);
                            if (a1.t == Obj::Arr) {
                                uint32_t c = (uint32_t)a0.number();
                                for (auto& v : a1.a) f.widths[c++] = (float)d_.get(v).number();
                                k += 2;
                                continue;
                            }
                            if (k + 2 < wa.a.size()) {
                                uint32_t lo = (uint32_t)a0.number(), hi = (uint32_t)a1.number();
                                float v = (float)d_.get(wa.a[k + 2]).number();
                                for (uint32_t c = lo; c <= hi && c - lo < 65536; ++c) f.widths[c] = v;
                                k += 3;
                                continue;
                            }
                        }
                        break;
                    }
                }
                bool needGlyphs = f.toUni.uni.size() < 4;
                if (const Obj* fdsc = desc.get("FontDescriptor")) loadDescriptor(f, *fdsc, needGlyphs);
                if (needGlyphs) {
                    if (const Obj* cg = desc.get("CIDToGIDMap")) {
                        Obj cgo = d_.get(*cg);
                        std::string data;
                        if (cgo.t == Obj::Stream && d_.streamData(cgo, data)) {
                            f.cidToGid.resize(data.size() / 2);
                            for (size_t k = 0; k < f.cidToGid.size(); ++k) f.cidToGid[k] = (uint16_t)be16(data, k * 2);
                        }
                    }
                }
            }
            return;
        }
        // simple fonts
        Enc baseEnc = f.symbolic ? Enc::None : (sub == "TrueType" ? Enc::Win : Enc::Std);
        if (const Obj* fdsc = fd.get("FontDescriptor")) loadDescriptor(f, *fdsc, false);
        if (f.symbolic && f.family.empty()) baseEnc = Enc::None;
        if (base == "Symbol" || base == "ZapfDingbats") baseEnc = Enc::None;
        const Obj* e = fd.get("Encoding");
        Obj eo = e ? d_.get(*e) : Obj{};
        auto encOf = [&](const std::string& n, Enc def) {
            if (n == "WinAnsiEncoding") return Enc::Win;
            if (n == "MacRomanEncoding" || n == "MacExpertEncoding") return Enc::Mac;
            if (n == "StandardEncoding") return Enc::Std;
            return def;
        };
        if (eo.t == Obj::Name) baseEnc = encOf(eo.s, baseEnc);
        else if (eo.isDict()) {
            if (const Obj* be = eo.get("BaseEncoding")) baseEnc = encOf(name(*be), f.symbolic ? Enc::None : Enc::Std);
            else if (!f.symbolic) baseEnc = sub == "TrueType" ? Enc::Win : Enc::Std;
        }
        if (baseEnc == Enc::None && !f.symbolic) baseEnc = Enc::Std;
        baseEncoding(baseEnc, f.simple);
        if (eo.isDict()) {
            if (const Obj* df = eo.get("Differences")) {
                Obj da = d_.get(*df);
                int code = 0;
                for (auto& v : da.a) {
                    Obj x = d_.get(v);
                    if (x.t == Obj::Int || x.t == Obj::Real) code = (int)x.number();
                    else if (x.t == Obj::Name) {
                        if (code >= 0 && code < 256) {
                            char32_t c = glyphNameToUnicode(x.s);
                            f.simple[code] = c;
                        }
                        ++code;
                    }
                }
            }
        }
        if (const Obj* fc = fd.get("FirstChar")) {
            int first = (int)d_.get(*fc).number();
            if (const Obj* w = fd.get("Widths")) {
                Obj wa = d_.get(*w);
                for (size_t k = 0; k < wa.a.size() && k < 256; ++k) f.widths[(uint32_t)(first + (int)k)] = (float)d_.get(wa.a[k]).number();
            }
        }
        if (f.type3) {
            if (const Obj* m = fd.get("FontMatrix")) {
                Obj ma = d_.get(*m);
                if (ma.a.size() == 6) for (int k = 0; k < 6; ++k) f.fm[k] = d_.get(ma.a[(size_t)k]).number();
            }
        }
    }

    uint16_t familyIndex(const std::string& fam) {
        auto it = familyIdx_.find(fam);
        if (it != familyIdx_.end()) return it->second;
        if (out_.fonts.size() >= 60000) return 0;
        uint16_t idx = (uint16_t)out_.fonts.size();
        out_.fonts.push_back(fam);
        familyIdx_[fam] = idx;
        return idx;
    }

    void showText(const std::string& s, GState& gs, M& tm) {
        if (!gs.font) return;
        Font& f = *gs.font;
        double fs = gs.fs;
        size_t p = 0;
        while (p < s.size()) {
            int len = 1;
            uint32_t code = f.nextCode(s, p, len);
            float w = f.width(code, len);
            double w0 = f.type3 ? w * f.fm[0] : w / 1000.0;
            M trm = mul({fs * gs.th, 0, 0, fs, 0, gs.ts}, mul(tm, gs.ctm));
            double x0, y0, x1, y1, ux, uy;
            apply(trm, 0, 0, x0, y0);
            apply(trm, w0 > 0 ? w0 : 0.5, 0, x1, y1);
            double vy = f.type3 ? f.fm[3] * 1000 : 1;
            apply(trm, 0, vy, ux, uy);
            double sx0, sy0, sx1, sy1, sux, suy;
            toShown(x0, y0, sx0, sy0);
            toShown(x1, y1, sx1, sy1);
            toShown(ux, uy, sux, suy);
            double size = std::hypot(sux - sx0, suy - sy0);
            bool mapped = true;
            Text t = f.text(code, len, mapped);
            ++out_.glyphs;
            if (!mapped) ++out_.unmapped;
            double dx = sx1 - sx0, dy = sy1 - sy0;
            bool upright = dx > 0 && std::fabs(dy) <= 0.2 * dx;
            if (mapped && !t.empty() && upright && size >= 1 && size <= 400 && out_.chars.size() < 2000000) {
                TextChar c;
                c.x0 = (float)sx0;
                c.x1 = (float)(w0 > 0 ? sx1 : sx0);
                c.y = (float)sy0;
                c.size = (float)size;
                c.color = gs.fill;
                c.bold = f.bold || gs.mode == 2;
                c.italic = f.italic;
                c.mono = f.mono;
                c.font = gs.fontIdx;
                c.text = std::move(t);
                out_.chars.push_back(std::move(c));
            }
            double tx = (w0 * fs + gs.tc + ((len == 1 && code == 32) ? gs.tw : 0)) * gs.th;
            tm = mul({1, 0, 0, 1, tx, 0}, tm);
        }
    }

    static uint32_t rgb(double r, double g, double b) {
        auto c = [](double v) { return (uint32_t)std::clamp((int)std::lround(v * 255), 0, 255); };
        return (c(r) << 16) | (c(g) << 8) | c(b);
    }
    static uint32_t colorOf(const std::vector<double>& v) {
        if (v.size() == 1) return rgb(v[0], v[0], v[0]);
        if (v.size() == 3) return rgb(v[0], v[1], v[2]);
        if (v.size() == 4) return rgb((1 - v[0]) * (1 - v[3]), (1 - v[1]) * (1 - v[3]), (1 - v[2]) * (1 - v[3]));
        return 0;
    }

    void image(const Obj& xo, const GState& gs) {
        double xs[4], ys[4];
        const double ux[4] = {0, 1, 0, 1}, uy[4] = {0, 0, 1, 1};
        for (int k = 0; k < 4; ++k) {
            double px, py;
            apply(gs.ctm, ux[k], uy[k], px, py);
            toShown(px, py, xs[k], ys[k]);
        }
        PageImage im;
        im.x = (float)*std::min_element(xs, xs + 4);
        im.y = (float)*std::min_element(ys, ys + 4);
        im.w = (float)*std::max_element(xs, xs + 4) - im.x;
        im.h = (float)*std::max_element(ys, ys + 4) - im.y;
        if (im.w < 4 || im.h < 4 || out_.images.size() > 500) return;
        if (const Obj* m = xo.get("ImageMask"); m && m->t == Obj::Bool && m->b) return;
        im.pxW = (int)(xo.get("Width") ? d_.get(*xo.get("Width")).number() : 0);
        im.pxH = (int)(xo.get("Height") ? d_.get(*xo.get("Height")).number() : 0);
        if (opt_.images && im.pxW > 0 && im.pxH > 0 && (int64_t)im.pxW * im.pxH <= 40000000) decodeImage(xo, im);
        out_.images.push_back(std::move(im));
    }

    void decodeImage(const Obj& xo, PageImage& im) {
        std::string data, codec;
        if (!d_.streamData(xo, data, &codec)) return;
        if (imageBytes_ + data.size() > opt_.maxImageBytes * 8) return;
        if (codec == "DCTDecode") {
            if (data.size() > opt_.maxImageBytes) return;
            im.mime = "image/jpeg";
            im.data.assign(data.begin(), data.end());
            imageBytes_ += data.size();
            return;
        }
        if (!codec.empty()) return;   // JPX, CCITT, JBIG2: the app renders the page instead
        int bpc = xo.get("BitsPerComponent") ? (int)d_.get(*xo.get("BitsPerComponent")).number() : 8;
        Obj cs = xo.get("ColorSpace") ? d_.get(*xo.get("ColorSpace")) : Obj::name("DeviceGray");
        int comps = 1;
        std::string palette;
        int palComps = 3;
        auto compsOf = [&](const Obj& c) -> int {
            if (c.t == Obj::Name) return c.s == "DeviceRGB" || c.s == "CalRGB" ? 3 : c.s == "DeviceCMYK" ? 4 : 1;
            if (c.t == Obj::Arr && !c.a.empty()) {
                std::string n = name(c.a[0]);
                if (n == "ICCBased" && c.a.size() > 1) {
                    Obj st = d_.get(c.a[1]);
                    if (const Obj* nn = st.get("N")) return (int)d_.get(*nn).number();
                    return 3;
                }
                if (n == "CalRGB" || n == "Lab") return 3;
                if (n == "CalGray") return 1;
            }
            return 0;
        };
        if (cs.t == Obj::Arr && !cs.a.empty() && name(cs.a[0]) == "Indexed" && cs.a.size() >= 4) {
            palComps = compsOf(d_.get(cs.a[1]));
            Obj lk = d_.get(cs.a[3]);
            if (lk.t == Obj::Str) palette = lk.s;
            else if (lk.t == Obj::Stream) d_.streamData(lk, palette);
            comps = 1;
            if (palComps != 1 && palComps != 3 && palComps != 4) return;
        } else {
            comps = compsOf(cs);
            if (comps != 1 && comps != 3 && comps != 4) return;
        }
        if (bpc != 8 && bpc != 1 && !(palette.size() && (bpc == 2 || bpc == 4))) return;
        int w = im.pxW, h = im.pxH;
        size_t row = ((size_t)w * comps * bpc + 7) / 8;
        if (data.size() < row * h) return;
        img::Rgba out;
        out.w = w;
        out.h = h;
        out.px.resize((size_t)w * h * 4);
        bool invert1 = false;
        if (const Obj* dc = xo.get("Decode")) {
            Obj da = d_.get(*dc);
            if (da.a.size() >= 2 && d_.get(da.a[0]).number() > d_.get(da.a[1]).number()) invert1 = true;
        }
        for (int y = 0; y < h; ++y) {
            const unsigned char* src = (const unsigned char*)data.data() + row * y;
            for (int x = 0; x < w; ++x) {
                u8* px = out.at(x, y);
                px[3] = 255;
                auto sample = [&](int i) -> int {
                    if (bpc == 8) return src[i];
                    size_t bit = (size_t)i * bpc;
                    int v = (src[bit / 8] >> (8 - bpc - (int)(bit % 8))) & ((1 << bpc) - 1);
                    return v;
                };
                if (!palette.empty()) {
                    int idx = sample(x);
                    size_t o = (size_t)idx * palComps;
                    if (o + palComps > palette.size()) continue;
                    const unsigned char* pc = (const unsigned char*)palette.data() + o;
                    if (palComps == 1) px[0] = px[1] = px[2] = pc[0];
                    else if (palComps == 3) { px[0] = pc[0]; px[1] = pc[1]; px[2] = pc[2]; }
                    else {
                        double k = pc[3] / 255.0;
                        px[0] = (u8)(255 * (1 - pc[0] / 255.0) * (1 - k));
                        px[1] = (u8)(255 * (1 - pc[1] / 255.0) * (1 - k));
                        px[2] = (u8)(255 * (1 - pc[2] / 255.0) * (1 - k));
                    }
                    continue;
                }
                if (comps == 1) {
                    int v = sample(x);
                    if (bpc == 1) v = v ? 255 : 0;
                    if (invert1) v = 255 - v;
                    px[0] = px[1] = px[2] = (u8)v;
                } else if (comps == 3) {
                    px[0] = src[x * 3];
                    px[1] = src[x * 3 + 1];
                    px[2] = src[x * 3 + 2];
                } else {
                    double c = src[x * 4] / 255.0, m = src[x * 4 + 1] / 255.0, yy = src[x * 4 + 2] / 255.0, k = src[x * 4 + 3] / 255.0;
                    px[0] = (u8)(255 * (1 - c) * (1 - k));
                    px[1] = (u8)(255 * (1 - m) * (1 - k));
                    px[2] = (u8)(255 * (1 - yy) * (1 - k));
                }
            }
        }
        // soft mask of the same size: transparency
        if (const Obj* sm = xo.get("SMask")) {
            Obj smo = d_.get(*sm);
            std::string md, mc;
            if (smo.t == Obj::Stream && d_.streamData(smo, md, &mc) && mc.empty()) {
                int mw = (int)(smo.get("Width") ? d_.get(*smo.get("Width")).number() : 0);
                int mh = (int)(smo.get("Height") ? d_.get(*smo.get("Height")).number() : 0);
                int mb = (int)(smo.get("BitsPerComponent") ? d_.get(*smo.get("BitsPerComponent")).number() : 8);
                if (mw == w && mh == h && mb == 8 && md.size() >= (size_t)w * h)
                    for (size_t k = 0; k < (size_t)w * h; ++k) out.px[k * 4 + 3] = (u8)md[k];
            }
        }
        Bytes png = img::encodePng(out);
        if (png.empty() || png.size() > opt_.maxImageBytes) return;
        imageBytes_ += png.size();
        im.mime = "image/png";
        im.data = std::move(png);
    }

    void exec(const std::string& content, const Obj& res, GState& gs, int depth) {
        if (depth > 12) return;
        Lexer lx(content);
        std::vector<Tok> st;
        std::vector<GState> stack;
        M tm{1, 0, 0, 1, 0, 0}, tlm = tm;
        auto num = [&](size_t i) { return i < st.size() && st[i].k == Tok::Num ? st[i].n : 0.0; };
        while (true) {
            if (++ops_ > 6000000) return;
            Tok t = lx.next();
            if (t.k == Tok::End) break;
            if (t.k == Tok::DictB) {   // inline dictionaries (BDC properties): skip
                int dd = 1;
                while (dd > 0) {
                    Tok u = lx.next();
                    if (u.k == Tok::End) return;
                    if (u.k == Tok::DictB) ++dd;
                    if (u.k == Tok::DictE) --dd;
                }
                st.push_back(Tok{});
                continue;
            }
            if (t.k != Tok::Op) {
                if (st.size() < 100000) st.push_back(std::move(t));
                continue;
            }
            const std::string& op = t.s;
            size_t n = st.size();
            if (op == "q") { if (stack.size() < 64) stack.push_back(gs); }
            else if (op == "Q") { if (!stack.empty()) { gs = stack.back(); stack.pop_back(); } }
            else if (op == "cm" && n >= 6) gs.ctm = mul({num(n - 6), num(n - 5), num(n - 4), num(n - 3), num(n - 2), num(n - 1)}, gs.ctm);
            else if (op == "BT") { tm = tlm = {1, 0, 0, 1, 0, 0}; }
            else if (op == "Tf" && n >= 2) {
                gs.fs = num(n - 1);
                std::string fname = st[n - 2].k == Tok::Name ? st[n - 2].s : std::string();
                Obj fr = lookup(res, "Font", fname);
                gs.font = fr.t != Obj::Null ? font(fr) : nullptr;
                gs.fontIdx = gs.font ? familyIndex(gs.font->family) : 0;
            }
            else if (op == "Td" && n >= 2) { tlm = mul({1, 0, 0, 1, num(n - 2), num(n - 1)}, tlm); tm = tlm; }
            else if (op == "TD" && n >= 2) { gs.tl = -num(n - 1); tlm = mul({1, 0, 0, 1, num(n - 2), num(n - 1)}, tlm); tm = tlm; }
            else if (op == "Tm" && n >= 6) { tm = tlm = {num(n - 6), num(n - 5), num(n - 4), num(n - 3), num(n - 2), num(n - 1)}; }
            else if (op == "T*") { tlm = mul({1, 0, 0, 1, 0, -gs.tl}, tlm); tm = tlm; }
            else if (op == "Tc" && n >= 1) gs.tc = num(n - 1);
            else if (op == "Tw" && n >= 1) gs.tw = num(n - 1);
            else if (op == "Tz" && n >= 1) gs.th = num(n - 1) / 100.0;
            else if (op == "TL" && n >= 1) gs.tl = num(n - 1);
            else if (op == "Ts" && n >= 1) gs.ts = num(n - 1);
            else if (op == "Tr" && n >= 1) gs.mode = (int)num(n - 1);
            else if (op == "Tj" && n >= 1 && st[n - 1].k == Tok::Str) showText(st[n - 1].s, gs, tm);
            else if (op == "'" && n >= 1) {
                tlm = mul({1, 0, 0, 1, 0, -gs.tl}, tlm);
                tm = tlm;
                if (st[n - 1].k == Tok::Str) showText(st[n - 1].s, gs, tm);
            } else if (op == "\"" && n >= 3) {
                gs.tw = num(n - 3);
                gs.tc = num(n - 2);
                tlm = mul({1, 0, 0, 1, 0, -gs.tl}, tlm);
                tm = tlm;
                if (st[n - 1].k == Tok::Str) showText(st[n - 1].s, gs, tm);
            } else if (op == "TJ") {
                size_t a = n;
                while (a > 0 && st[a - 1].k != Tok::ArrB) --a;
                for (size_t k = a; k < n; ++k) {
                    if (st[k].k == Tok::Str) showText(st[k].s, gs, tm);
                    else if (st[k].k == Tok::Num) tm = mul({1, 0, 0, 1, -st[k].n / 1000.0 * gs.fs * gs.th, 0}, tm);
                }
            } else if (op == "g" || op == "rg" || op == "k" || op == "sc" || op == "scn") {
                std::vector<double> v;
                for (size_t k = 0; k < n; ++k) {
                    if (st[k].k == Tok::Num) v.push_back(st[k].n);
                    else v.clear();
                }
                if (op == "g" && v.size() >= 1) gs.fill = colorOf({v.back()});
                else if (op == "rg" && v.size() >= 3) gs.fill = colorOf({v[v.size() - 3], v[v.size() - 2], v[v.size() - 1]});
                else if (op == "k" && v.size() >= 4) gs.fill = colorOf({v[v.size() - 4], v[v.size() - 3], v[v.size() - 2], v[v.size() - 1]});
                else if ((op == "sc" || op == "scn") && (v.size() == 1 || v.size() == 3 || v.size() == 4) && n == v.size()) gs.fill = colorOf(v);
            } else if (op == "Do" && n >= 1 && st[n - 1].k == Tok::Name) {
                Obj ref = lookup(res, "XObject", st[n - 1].s);
                Obj xo = d_.get(ref);
                if (xo.t == Obj::Stream) {
                    std::string sub = xo.get("Subtype") ? name(*xo.get("Subtype")) : std::string();
                    if (sub == "Image") image(xo, gs);
                    else if (sub == "Form") {
                        std::string data;
                        if (d_.streamData(xo, data)) {
                            GState inner = gs;
                            if (const Obj* m = xo.get("Matrix")) {
                                Obj ma = d_.get(*m);
                                if (ma.a.size() == 6) {
                                    M fm;
                                    for (int k = 0; k < 6; ++k) fm[(size_t)k] = d_.get(ma.a[(size_t)k]).number();
                                    inner.ctm = mul(fm, gs.ctm);
                                }
                            }
                            Obj r2 = xo.get("Resources") ? d_.get(*xo.get("Resources")) : res;
                            exec(data, r2.isDict() ? r2 : res, inner, depth + 1);
                        }
                    }
                }
            } else if (op == "BI") {
                while (true) {
                    Tok u = lx.next();
                    if (u.k == Tok::End) return;
                    if (u.k == Tok::Op && u.s == "ID") { lx.skipInlineImage(); break; }
                }
            }
            st.clear();
        }
    }
};

}  // namespace

bool PageText::needsOcr() const {
    if (fromOcr) return false;
    if (chars.empty()) return true;
    if (glyphs > 20 && unmapped * 10 > glyphs * 3) return true;
    size_t letters = 0;
    for (auto& c : chars)
        for (auto ch : c.text) if ((ch >= u'0' && ch <= u'9') || (ch >= u'A' && ch <= u'z') || (ch >= 0xC0 && ch < 0x2000)) ++letters;
    return letters < 3 && hasPageImage();
}

bool PageText::hasPageImage() const {
    for (auto& im : images) if (im.w * im.h > w * h * 0.5f) return true;
    return false;
}

PageText extractPage(Document& d, int index, const ExtractOptions& opt) {
    PageText out;
    if (index < 0 || index >= (int)d.pages().size()) return out;
    Reader r(d, index, opt, out);
    r.run();
    return out;
}

}  // namespace sc::pdf
