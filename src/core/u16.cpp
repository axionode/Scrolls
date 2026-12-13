#include "core/u16.h"

namespace sc {

char32_t codePointAt(std::u16string_view s, size_t i, int* len) {
    if (i >= s.size()) { if (len) *len = 0; return 0; }
    char16_t c = s[i];
    if (isHighSurrogate(c) && i + 1 < s.size() && isLowSurrogate(s[i + 1])) {
        if (len) *len = 2;
        return 0x10000 + (((char32_t)c - 0xD800) << 10) + ((char32_t)s[i + 1] - 0xDC00);
    }
    if (len) *len = 1;
    return c;
}

void appendCodePoint(Text& out, char32_t cp) {
    if (cp >= 0x10000 && cp <= 0x10FFFF) {
        cp -= 0x10000;
        out.push_back((char16_t)(0xD800 + (cp >> 10)));
        out.push_back((char16_t)(0xDC00 + (cp & 0x3FF)));
    } else {
        out.push_back((char16_t)cp);
    }
}

std::string utf8Of(std::u16string_view s) {
    std::string out;
    out.reserve(s.size() + s.size() / 2);
    for (size_t i = 0; i < s.size();) {
        int n = 1;
        char32_t cp = codePointAt(s, i, &n);
        i += n;
        if (cp < 0x80) out.push_back((char)cp);
        else if (cp < 0x800) { out.push_back((char)(0xC0 | (cp >> 6))); out.push_back((char)(0x80 | (cp & 0x3F))); }
        else if (cp < 0x10000) {
            out.push_back((char)(0xE0 | (cp >> 12)));
            out.push_back((char)(0x80 | ((cp >> 6) & 0x3F)));
            out.push_back((char)(0x80 | (cp & 0x3F)));
        } else {
            out.push_back((char)(0xF0 | (cp >> 18)));
            out.push_back((char)(0x80 | ((cp >> 12) & 0x3F)));
            out.push_back((char)(0x80 | ((cp >> 6) & 0x3F)));
            out.push_back((char)(0x80 | (cp & 0x3F)));
        }
    }
    return out;
}

Text textOf(std::string_view s) {
    Text out;
    out.reserve(s.size());
    for (size_t i = 0; i < s.size();) {
        unsigned char c = (unsigned char)s[i];
        char32_t cp = 0xFFFD;
        size_t n = 1;
        if (c < 0x80) cp = c;
        else if ((c >> 5) == 6 && i + 1 < s.size()) { cp = ((c & 0x1F) << 6) | (s[i + 1] & 0x3F); n = 2; }
        else if ((c >> 4) == 14 && i + 2 < s.size()) { cp = ((c & 0x0F) << 12) | ((s[i + 1] & 0x3F) << 6) | (s[i + 2] & 0x3F); n = 3; }
        else if ((c >> 3) == 30 && i + 3 < s.size()) {
            cp = ((c & 0x07) << 18) | ((s[i + 1] & 0x3F) << 12) | ((s[i + 2] & 0x3F) << 6) | (s[i + 3] & 0x3F);
            n = 4;
        }
        i += n;
        appendCodePoint(out, cp);
    }
    return out;
}

std::wstring wideOf(std::u16string_view s) {
    if constexpr (sizeof(wchar_t) == 2) {
        return std::wstring(s.begin(), s.end());
    } else {
        std::wstring out;
        out.reserve(s.size());
        for (size_t i = 0; i < s.size();) {
            int n = 1;
            out.push_back((wchar_t)codePointAt(s, i, &n));
            i += n;
        }
        return out;
    }
}

Text textOfWide(std::wstring_view w) {
    if constexpr (sizeof(wchar_t) == 2) {
        return Text(w.begin(), w.end());
    } else {
        Text out;
        out.reserve(w.size());
        for (wchar_t c : w) appendCodePoint(out, (char32_t)c);
        return out;
    }
}

}  // namespace sc
