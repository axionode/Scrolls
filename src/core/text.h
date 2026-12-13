#pragma once
#include <string>
#include <string_view>
#include <vector>

namespace sc {

std::string toUtf8(std::wstring_view w);
std::wstring fromUtf8(std::string_view s);

std::wstring trim(std::wstring_view s);
std::wstring lower(std::wstring_view s);          // simple Latin + Cyrillic lowercase for search
std::wstring upper(std::wstring_view s);
bool containsCI(std::wstring_view hay, std::wstring_view needle);
bool startsWithCI(std::wstring_view s, std::wstring_view prefix);
bool equalsCI(std::wstring_view a, std::wstring_view b);
std::vector<std::wstring> splitLines(std::wstring_view s);
std::wstring firstLine(std::wstring_view s, size_t maxChars = 120);
std::wstring initialsOf(std::wstring_view name);   // "Иван Петров" -> "ИП"
std::wstring itow(long long v);
std::wstring pad2(int v);

}  // namespace sc
