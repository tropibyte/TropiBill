#include "time/date.h"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <stdexcept>

#include "core/strings.h"

namespace tbill {

bool isLeapYear(int y) { return (y % 4 == 0 && y % 100 != 0) || y % 400 == 0; }

int daysInMonth(int y, int m) {
    static const int kDays[12] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    if (m < 1 || m > 12) throw std::invalid_argument("month out of range");
    return m == 2 && isLeapYear(y) ? 29 : kDays[m - 1];
}

Date::Date(int y, int m, int d) : year(y), month(m), day(d) {
    if (m < 1 || m > 12) throw std::invalid_argument(core::format("invalid month %d", m));
    if (d < 1 || d > daysInMonth(y, m)) throw std::invalid_argument(core::format("invalid day %04d-%02d-%02d", y, m, d));
}

int64_t Date::floorDiv(int64_t a, int64_t b) {
    int64_t q = a / b;
    if ((a % b != 0) && ((a < 0) != (b < 0))) --q;
    return q;
}

// Howard Hinnant's days_from_civil / civil_from_days.
int64_t Date::toDays() const {
    int64_t y = year - (month <= 2 ? 1 : 0);
    int64_t era = floorDiv(y, 400);
    int64_t yoe = y - era * 400;
    int64_t mp = (month + 9) % 12;
    int64_t doy = (153 * mp + 2) / 5 + day - 1;
    int64_t doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return era * 146097 + doe - 719468;
}

Date Date::fromDays(int64_t z) {
    z += 719468;
    int64_t era = floorDiv(z, 146097);
    int64_t doe = z - era * 146097;
    int64_t yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    int64_t y = yoe + era * 400;
    int64_t doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    int64_t mp = (5 * doy + 2) / 153;
    int64_t d = doy - (153 * mp + 2) / 5 + 1;
    int64_t m = mp < 10 ? mp + 3 : mp - 9;
    Date out;
    out.year = static_cast<int>(y + (m <= 2 ? 1 : 0));
    out.month = static_cast<int>(m);
    out.day = static_cast<int>(d);
    return out;
}

Date Date::parse(std::string_view text) {
    text = core::trim(text);
    int y, m, d;
    char tail;
    std::string s(text);
    if (s.size() != 10 || std::sscanf(s.c_str(), "%4d-%2d-%2d%c", &y, &m, &d, &tail) != 3 || s[4] != '-' || s[7] != '-')
        throw std::invalid_argument("invalid date '" + s + "', expected YYYY-MM-DD");
    return Date(y, m, d);
}

Instant Date::atUtc(int hour, int minute, int second) const {
    return toDays() * kSecondsPerDay + hour * 3600 + minute * 60 + second;
}

std::string Date::toString() const { return core::format("%04d-%02d-%02d", year, month, day); }

Weekday Date::weekday() const {
    int64_t z = toDays();
    int64_t w = z >= -4 ? (z + 4) % 7 : (z + 5) % 7 + 6;
    return static_cast<Weekday>(w);
}

Date Date::addMonths(int months) const { return addMonthsAnchored(*this, months, day); }

Date Date::endOfMonth() const { return Date(year, month, daysInMonth(year, month)); }

int64_t daysBetween(const Date& a, const Date& b) { return b.toDays() - a.toDays(); }

Date nthWeekday(int year, int month, Weekday wd, int n) {
    if (n == -1) {
        Date last(year, month, daysInMonth(year, month));
        int back = (static_cast<int>(last.weekday()) - static_cast<int>(wd) + 7) % 7;
        return last.addDays(-back);
    }
    if (n < 1 || n > 5) throw std::invalid_argument("nthWeekday: n must be 1..5 or -1");
    Date first(year, month, 1);
    int fwd = (static_cast<int>(wd) - static_cast<int>(first.weekday()) + 7) % 7;
    Date d = first.addDays(fwd + 7 * (n - 1));
    if (d.month != month) throw std::invalid_argument("month has no such weekday");
    return d;
}

Date addMonthsAnchored(const Date& from, int months, int anchorDay) {
    if (anchorDay < 1 || anchorDay > 31) throw std::invalid_argument("anchor day must be 1..31");
    int64_t total = static_cast<int64_t>(from.year) * 12 + (from.month - 1) + months;
    int y = static_cast<int>(Date::floorDiv(total, 12));
    int m = static_cast<int>(total - static_cast<int64_t>(y) * 12) + 1;
    return Date(y, m, std::min(anchorDay, daysInMonth(y, m)));
}

Instant parseInstant(std::string_view text) {
    std::string s(core::trim(text));
    if (s.size() == 10) return Date::parse(s).atUtc();
    if (s.size() < 19 || (s[10] != 'T' && s[10] != 't' && s[10] != ' '))
        throw std::invalid_argument("invalid timestamp '" + s + "'");
    Date d = Date::parse(s.substr(0, 10));
    int hh, mm, ss;
    if (std::sscanf(s.c_str() + 11, "%2d:%2d:%2d", &hh, &mm, &ss) != 3 || s[13] != ':' || s[16] != ':' || hh > 23 ||
        mm > 59 || ss > 60)
        throw std::invalid_argument("invalid time in '" + s + "'");
    size_t pos = 19;
    if (pos < s.size() && s[pos] == '.') {
        ++pos;
        while (pos < s.size() && std::isdigit(static_cast<unsigned char>(s[pos]))) ++pos;
    }
    int64_t offset = 0;
    std::string tz = s.substr(pos);
    if (tz.empty() || tz == "Z" || tz == "z") {
        offset = 0;
    } else if ((tz[0] == '+' || tz[0] == '-') && tz.size() == 6 && tz[3] == ':') {
        int oh = std::stoi(tz.substr(1, 2)), om = std::stoi(tz.substr(4, 2));
        offset = (oh * 3600 + om * 60) * (tz[0] == '-' ? -1 : 1);
    } else {
        throw std::invalid_argument("invalid UTC offset in '" + s + "'");
    }
    return d.atUtc(hh, mm, std::min(ss, 59)) - offset;
}

std::string formatInstant(Instant t) {
    Date d = Date::ofInstant(t);
    int sod = secondOfDay(t);
    return core::format("%sT%02d:%02d:%02dZ", d.toString().c_str(), sod / 3600, (sod / 60) % 60, sod % 60);
}

int secondOfDay(Instant t) { return static_cast<int>(t - Date::floorDiv(t, kSecondsPerDay) * kSecondsPerDay); }

}  // namespace tbill
