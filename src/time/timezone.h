// A small built-in time zone database with the current daylight-saving
// rules for the zones TropiBill customers use. Invoice dates, due dates and
// statement periods are shown in the customer's zone.
#pragma once

#include <string>
#include <string_view>
#include <vector>

#include "time/date.h"

namespace tbill {

enum class DstRule {
    None,
    UnitedStates,  // 2nd Sunday of March 02:00 local -> 1st Sunday of November 02:00 local
    EuropeanUnion, // last Sunday of March 01:00 UTC -> last Sunday of October 01:00 UTC
    Australia,     // 1st Sunday of October 02:00 local -> 1st Sunday of April 03:00 local
};

class TimeZone {
public:
    TimeZone(std::string name, int standardOffsetSeconds, DstRule rule);

    static const TimeZone& utc();
    // Finds a zone by IANA name ("America/New_York") or fixed offset
    // ("UTC+05:30"). Returns nullptr when unknown.
    static const TimeZone* find(std::string_view name);
    static std::vector<std::string> names();

    const std::string& name() const { return name_; }
    int standardOffset() const { return stdOffset_; }
    // UTC offset in seconds in effect at the instant.
    int offsetAt(Instant t) const;
    bool isDst(Instant t) const { return offsetAt(t) != stdOffset_; }

    Date localDate(Instant t) const { return Date::ofInstant(t + offsetAt(t)); }
    // Local wall-clock time "2026-03-08T03:00:00-04:00".
    std::string formatLocal(Instant t) const;
    // The instant of local midnight at the start of the date. On days where
    // midnight does not exist, the first valid instant after it.
    Instant startOfDay(const Date& d) const;

private:
    // DST start and end instants (UTC) for the year.
    void transitions(int year, Instant& start, Instant& end) const;

    std::string name_;
    int stdOffset_;
    DstRule rule_;
};

}  // namespace tbill
