#pragma once
// Calendar dates without time zones (ADR-0005: a task "on November 30" stays on November 30).
#include <cstdint>
#include <string>
#include <string_view>

namespace sc {

struct Date {
    int y = 0, m = 0, d = 0;  // y == 0: no date

    bool set() const { return y != 0; }
    static Date none() { return {}; }
    int key() const { return y * 10000 + m * 100 + d; }
    static Date fromKey(int k) { return k ? Date{k / 10000, (k / 100) % 100, k % 100} : Date{}; }
    int days() const;                 // days since 1970-01-01
    static Date fromDays(int z);
    int weekday() const;              // 0 = Monday ... 6 = Sunday
    Date addDays(int n) const { return fromDays(days() + n); }
    Date addMonths(int n) const;      // clamps the day
    bool operator==(const Date& o) const { return key() == o.key(); }
    bool operator!=(const Date& o) const { return key() != o.key(); }
    bool operator<(const Date& o) const { return key() < o.key(); }
    bool operator<=(const Date& o) const { return key() <= o.key(); }
    bool operator>(const Date& o) const { return key() > o.key(); }
    bool operator>=(const Date& o) const { return key() >= o.key(); }
    bool valid() const;
    Date firstOfMonth() const { return {y, m, 1}; }
    int isoWeek() const;

    std::string iso() const;          // "2026-11-30", "" when not set
    static Date parseIso(std::string_view s);  // none() when invalid

    static Date today();
    static int daysInMonth(int y, int m);
};

// Start of the week containing d (fdow: 0 = Monday, 6 = Sunday).
Date weekStart(Date d, int fdow);

int64_t unixNow();              // seconds
int64_t unixNowMs();            // milliseconds
std::string utcNowIso();        // "2026-11-28T13:05:00.123Z"
Date localDateOfUtc(const std::string& iso);  // local calendar date of a UTC moment
std::string localTimeOfUtc(const std::string& iso);  // "14:05"

}  // namespace sc
