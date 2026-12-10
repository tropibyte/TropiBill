// Civil (proleptic Gregorian) dates and UTC instants.
#pragma once

#include <cstdint>
#include <string>
#include <string_view>

namespace tbill {

// Seconds since 1970-01-01T00:00:00Z.
using Instant = int64_t;
constexpr int64_t kSecondsPerDay = 86400;

enum class Weekday { Sunday = 0, Monday, Tuesday, Wednesday, Thursday, Friday, Saturday };

struct Date {
    int year = 1970;
    int month = 1;  // 1..12
    int day = 1;    // 1..31

    Date() = default;
    Date(int y, int m, int d);

    static Date fromDays(int64_t daysSinceEpoch);
    static Date parse(std::string_view text);  // "YYYY-MM-DD"; throws std::invalid_argument
    static Date ofInstant(Instant t) { return fromDays(floorDiv(t, kSecondsPerDay)); }

    int64_t toDays() const;
    Instant atUtc(int hour = 0, int minute = 0, int second = 0) const;
    std::string toString() const;
    Weekday weekday() const;

    Date addDays(int64_t n) const { return fromDays(toDays() + n); }
    // Adds months, clamping the day to the end of the target month.
    Date addMonths(int months) const;
    Date addYears(int years) const { return addMonths(years * 12); }
    Date startOfMonth() const { return Date(year, month, 1); }
    Date endOfMonth() const;

    static int64_t floorDiv(int64_t a, int64_t b);

    bool operator==(const Date& o) const { return year == o.year && month == o.month && day == o.day; }
    bool operator!=(const Date& o) const { return !(*this == o); }
    bool operator<(const Date& o) const { return toDays() < o.toDays(); }
    bool operator<=(const Date& o) const { return toDays() <= o.toDays(); }
    bool operator>(const Date& o) const { return toDays() > o.toDays(); }
    bool operator>=(const Date& o) const { return toDays() >= o.toDays(); }
};

bool isLeapYear(int year);
int daysInMonth(int year, int month);
int64_t daysBetween(const Date& a, const Date& b);  // b - a

// The nth (1-based) given weekday of a month; n = -1 is the last one.
Date nthWeekday(int year, int month, Weekday wd, int n);

// Moves `from` forward by `months`, then puts the day on `anchorDay` (1..31),
// clamped to the length of the resulting month. Billing anchors use this so
// that a subscription anchored on the 31st keeps renewing on month ends.
Date addMonthsAnchored(const Date& from, int months, int anchorDay);

// ISO-8601 instants: "2026-01-31T10:00:00Z", "2026-01-31T10:00:00+05:30",
// "2026-01-31" (midnight UTC). Throws std::invalid_argument.
Instant parseInstant(std::string_view text);
std::string formatInstant(Instant t);  // "YYYY-MM-DDTHH:MM:SSZ"
int secondOfDay(Instant t);

}  // namespace tbill
