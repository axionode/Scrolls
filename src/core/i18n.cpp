#include "core/i18n.h"

#include <cwchar>

namespace sc {

namespace {
struct Entry { const wchar_t* en; const wchar_t* ru; };
#define SC_TABLE_ITEM(id, en, ru) {en, ru},
const Entry kTable[] = { SC_STRINGS(SC_TABLE_ITEM) };
#undef SC_TABLE_ITEM
static_assert(sizeof(kTable) / sizeof(kTable[0]) == (size_t)S::Count, "string table out of sync");

Lang g_lang = Lang::En;

const wchar_t* kMonthsEn[] = {L"January", L"February", L"March", L"April", L"May", L"June", L"July",
                              L"August", L"September", L"October", L"November", L"December"};
const wchar_t* kMonthsRuNom[] = {L"Январь", L"Февраль", L"Март", L"Апрель", L"Май", L"Июнь", L"Июль",
                                 L"Август", L"Сентябрь", L"Октябрь", L"Ноябрь", L"Декабрь"};
const wchar_t* kMonthsRuGen[] = {L"января", L"февраля", L"марта", L"апреля", L"мая", L"июня", L"июля",
                                 L"августа", L"сентября", L"октября", L"ноября", L"декабря"};
const wchar_t* kMonthsShortEn[] = {L"Jan", L"Feb", L"Mar", L"Apr", L"May", L"Jun", L"Jul", L"Aug", L"Sep", L"Oct", L"Nov", L"Dec"};
const wchar_t* kMonthsShortRu[] = {L"янв", L"фев", L"мар", L"апр", L"мая", L"июн", L"июл", L"авг", L"сен", L"окт", L"ноя", L"дек"};
const wchar_t* kWdEn[] = {L"Mo", L"Tu", L"We", L"Th", L"Fr", L"Sa", L"Su"};
const wchar_t* kWdRu[] = {L"Пн", L"Вт", L"Ср", L"Чт", L"Пт", L"Сб", L"Вс"};
const wchar_t* kWdLongEn[] = {L"Monday", L"Tuesday", L"Wednesday", L"Thursday", L"Friday", L"Saturday", L"Sunday"};
const wchar_t* kWdLongRu[] = {L"понедельник", L"вторник", L"среда", L"четверг", L"пятница", L"суббота", L"воскресенье"};
}  // namespace

void setLang(Lang l) { g_lang = l; }
Lang lang() { return g_lang; }

const wchar_t* trIn(S s, Lang l) {
    const Entry& e = kTable[(int)s];
    return l == Lang::Ru ? e.ru : e.en;
}
const wchar_t* tr(S s) { return trIn(s, g_lang); }

std::wstring plural(long long n, S one, S few, S many) {
    long long a = n < 0 ? -n : n;
    if (g_lang == Lang::En) return tr(a == 1 ? one : many);
    long long m10 = a % 10, m100 = a % 100;
    if (m10 == 1 && m100 != 11) return tr(one);
    if (m10 >= 2 && m10 <= 4 && (m100 < 12 || m100 > 14)) return tr(few);
    return tr(many);
}

std::wstring countOf(long long n, S one, S few, S many) { return std::to_wstring(n) + L" " + plural(n, one, few, many); }

std::wstring monthName(int m, bool standalone) {
    m = ((m - 1) % 12 + 12) % 12;
    if (g_lang == Lang::En) return kMonthsEn[m];
    return standalone ? kMonthsRuNom[m] : kMonthsRuGen[m];
}
std::wstring monthShort(int m) {
    int i = ((m - 1) % 12 + 12) % 12;
    return g_lang == Lang::En ? std::wstring(kMonthsShortEn[i]) : std::wstring(kMonthsShortRu[i]);
}
std::wstring weekdayShort(int wd) {
    int i = ((wd % 7) + 7) % 7;
    return g_lang == Lang::En ? std::wstring(kWdEn[i]) : std::wstring(kWdRu[i]);
}
std::wstring weekdayLong(int wd) {
    int i = ((wd % 7) + 7) % 7;
    return g_lang == Lang::En ? std::wstring(kWdLongEn[i]) : std::wstring(kWdLongRu[i]);
}

std::wstring dateLong(const Date& d) {
    if (!d.set()) return {};
    if (g_lang == Lang::En) return monthName(d.m, true) + L" " + std::to_wstring(d.d) + L", " + std::to_wstring(d.y);
    return std::to_wstring(d.d) + L" " + monthName(d.m, false) + L" " + std::to_wstring(d.y);
}
std::wstring dateShort(const Date& d) {
    if (!d.set()) return {};
    if (g_lang == Lang::En) return monthShort(d.m) + L" " + std::to_wstring(d.d);
    return std::to_wstring(d.d) + L" " + monthShort(d.m);
}
std::wstring dateNum(const Date& d) {
    if (!d.set()) return {};
    wchar_t b[24];
    if (g_lang == Lang::En) swprintf(b, 24, L"%02d/%02d/%04d", d.m, d.d, d.y);
    else swprintf(b, 24, L"%02d.%02d.%04d", d.d, d.m, d.y);
    return b;
}
std::wstring dateDayLabel(const Date& d) { return d.set() ? weekdayShort(d.weekday()) + L" " + std::to_wstring(d.d) : L""; }
std::wstring dateRelative(const Date& d, const Date& t) {
    if (!d.set()) return {};
    if (d == t) return tr(S::Today);
    if (d == t.addDays(1)) return tr(S::Tomorrow);
    if (d == t.addDays(-1)) return tr(S::Yesterday);
    std::wstring s = dateShort(d);
    if (d.y != t.y) s += L" " + std::to_wstring(d.y);
    return s;
}
std::wstring dateHeading(const Date& d) { return d.set() ? dateNum(d) + L", " + weekdayLong(d.weekday()) : L""; }

}  // namespace sc
