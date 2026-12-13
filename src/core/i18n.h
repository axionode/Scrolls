#pragma once
// ADR-0018: English and Russian, compiled into the exe. Every string has both translations by construction.
#include <string>

#include "core/date.h"
#include "core/strings.h"

namespace sc {

#define SC_ENUM_ITEM(id, en, ru) id,
enum class S : int { SC_STRINGS(SC_ENUM_ITEM) Count };
#undef SC_ENUM_ITEM

enum class Lang : int { En = 0, Ru = 1 };

void setLang(Lang l);
Lang lang();
const wchar_t* tr(S s);
const wchar_t* trIn(S s, Lang l);
inline std::wstring trs(S s) { return tr(s); }

std::wstring plural(long long n, S one, S few, S many);
std::wstring countOf(long long n, S one, S few, S many);  // "5 задач"
std::wstring monthName(int m, bool standalone);   // standalone: "Ноябрь"; in-phrase: "ноября"
std::wstring monthShort(int m);
std::wstring weekdayShort(int wd);                // 0 = Monday: "Пн"
std::wstring weekdayLong(int wd);                 // "понедельник" / "Monday"
std::wstring dateLong(const Date& d);             // "27 ноября 2026" / "November 27, 2026"
std::wstring dateShort(const Date& d);            // "27 ноя" / "Nov 27"
std::wstring dateNum(const Date& d);              // "27.11.2026"
std::wstring dateDayLabel(const Date& d);         // "Пн 30"
std::wstring dateRelative(const Date& d, const Date& today);  // "Сегодня", "Завтра", "Вчера" or dateShort
std::wstring dateHeading(const Date& d);          // "27.11.2026, пятница"

}  // namespace sc
