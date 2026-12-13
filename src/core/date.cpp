#include "core/date.h"

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <ctime>

namespace sc {

// Howard Hinnant's civil date algorithms.
int Date::days() const {
    int yy = y - (m <= 2);
    int era = (yy >= 0 ? yy : yy - 399) / 400;
    unsigned yoe = unsigned(yy - era * 400);
    unsigned doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return era * 146097 + int(doe) - 719468;
}

Date Date::fromDays(int z) {
    z += 719468;
    int era = (z >= 0 ? z : z - 146096) / 146097;
    unsigned doe = unsigned(z - era * 146097);
    unsigned yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    int yy = int(yoe) + era * 400;
    unsigned doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    unsigned mp = (5 * doy + 2) / 153;
    int dd = int(doy - (153 * mp + 2) / 5 + 1);
    int mm = int(mp < 10 ? mp + 3 : mp - 9);
    return {yy + (mm <= 2), mm, dd};
}

int Date::weekday() const {
    int z = days();  // 1970-01-01 was a Thursday (3 when Monday = 0)
    return ((z % 7) + 7 + 3) % 7;
}

int Date::daysInMonth(int y, int m) {
    static const int dm[] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    if (m == 2) return ((y % 4 == 0 && y % 100 != 0) || y % 400 == 0) ? 29 : 28;
    return dm[(m - 1) % 12];
}

Date Date::addMonths(int n) const {
    int total = y * 12 + (m - 1) + n;
    Date r{total / 12, total % 12 + 1, d};
    int dim = daysInMonth(r.y, r.m);
    if (r.d > dim) r.d = dim;
    return r;
}

bool Date::valid() const {
    return y >= 1900 && y <= 2999 && m >= 1 && m <= 12 && d >= 1 && d <= daysInMonth(y, m);
}

Date Date::today() {
    std::time_t t = std::time(nullptr);
    std::tm tm{};
#ifdef _WIN32
    localtime_s(&tm, &t);
#else
    localtime_r(&t, &tm);
#endif
    return {tm.tm_year + 1900, tm.tm_mon + 1, tm.tm_mday};
}

int64_t unixNow() { return static_cast<int64_t>(std::time(nullptr)); }

int64_t unixNowMs() {
    using namespace std::chrono;
    return duration_cast<milliseconds>(system_clock::now().time_since_epoch()).count();
}

int Date::isoWeek() const {
    // Thursday of this week decides the year
    Date th = addDays(3 - weekday());
    Date jan1{th.y, 1, 1};
    return (th.days() - jan1.days()) / 7 + 1;
}

std::string Date::iso() const {
    if (!set()) return {};
    char b[16];
    std::snprintf(b, sizeof(b), "%04d-%02d-%02d", y, m, d);
    return b;
}

Date Date::parseIso(std::string_view s) {
    if (s.size() < 10) return {};
    auto num = [&](size_t a, size_t n) {
        int v = 0;
        for (size_t i = a; i < a + n; ++i) {
            if (s[i] < '0' || s[i] > '9') return -1;
            v = v * 10 + (s[i] - '0');
        }
        return v;
    };
    if (s[4] != '-' || s[7] != '-') return {};
    Date r{num(0, 4), num(5, 2), num(8, 2)};
    return r.valid() ? r : Date{};
}

Date weekStart(Date d, int fdow) { return d.addDays(-((d.weekday() - fdow + 7) % 7)); }

std::string utcNowIso() {
    int64_t ms = unixNowMs();
    std::time_t t = (std::time_t)(ms / 1000);
    std::tm tm{};
#ifdef _WIN32
    gmtime_s(&tm, &t);
#else
    gmtime_r(&t, &tm);
#endif
    char b[96];
    std::snprintf(b, sizeof(b), "%04d-%02d-%02dT%02d:%02d:%02d.%03dZ", tm.tm_year + 1900, tm.tm_mon + 1, tm.tm_mday,
                  tm.tm_hour, tm.tm_min, tm.tm_sec, (int)(ms % 1000));
    return b;
}

static bool utcToLocal(const std::string& iso, std::tm& out) {
    if (iso.size() < 19) return false;
    std::tm tm{};
    tm.tm_year = std::atoi(iso.substr(0, 4).c_str()) - 1900;
    tm.tm_mon = std::atoi(iso.substr(5, 2).c_str()) - 1;
    tm.tm_mday = std::atoi(iso.substr(8, 2).c_str());
    tm.tm_hour = std::atoi(iso.substr(11, 2).c_str());
    tm.tm_min = std::atoi(iso.substr(14, 2).c_str());
    tm.tm_sec = std::atoi(iso.substr(17, 2).c_str());
#ifdef _WIN32
    std::time_t t = _mkgmtime(&tm);
    return localtime_s(&out, &t) == 0;
#else
    std::time_t t = timegm(&tm);
    return localtime_r(&t, &out) != nullptr;
#endif
}

Date localDateOfUtc(const std::string& iso) {
    std::tm tm{};
    if (!utcToLocal(iso, tm)) return {};
    return {tm.tm_year + 1900, tm.tm_mon + 1, tm.tm_mday};
}

std::string localTimeOfUtc(const std::string& iso) {
    std::tm tm{};
    if (!utcToLocal(iso, tm)) return {};
    char b[8];
    std::snprintf(b, sizeof(b), "%02d:%02d", tm.tm_hour, tm.tm_min);
    return b;
}

}  // namespace sc
