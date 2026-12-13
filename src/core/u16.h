#pragma once
// UTF-16 document text (ADR-0004) and conversions. Portable: on Windows wchar_t is UTF-16, on Linux UTF-32.
#include <string>
#include <string_view>

namespace sc {

using Text = std::u16string;

std::string utf8Of(std::u16string_view s);
Text textOf(std::string_view utf8);
std::wstring wideOf(std::u16string_view s);
Text textOfWide(std::wstring_view w);

inline bool isHighSurrogate(char16_t c) { return c >= 0xD800 && c <= 0xDBFF; }
inline bool isLowSurrogate(char16_t c) { return c >= 0xDC00 && c <= 0xDFFF; }

// Code point at i (combines surrogate pairs); len receives 1 or 2.
char32_t codePointAt(std::u16string_view s, size_t i, int* len = nullptr);
void appendCodePoint(Text& out, char32_t cp);

}  // namespace sc
