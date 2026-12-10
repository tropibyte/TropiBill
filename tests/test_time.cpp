#include "test.h"
#include "time/date.h"
#include "time/timezone.h"

using namespace tbill;

TEST(time, civil_round_trip) {
    for (int64_t d = -800000; d <= 800000; d += 997) CHECK_EQ(Date::fromDays(d).toDays(), d);
    CHECK_EQ(Date(1970, 1, 1).toDays(), int64_t(0));
    CHECK_EQ(Date(2000, 3, 1).toDays(), int64_t(11017));
    CHECK_EQ(Date::fromDays(-1).toString(), std::string("1969-12-31"));
    CHECK(Date(2024, 2, 29).weekday() == Weekday::Thursday);
    CHECK(Date(1970, 1, 1).weekday() == Weekday::Thursday);
    CHECK_THROWS(Date(2023, 2, 29));
    CHECK_THROWS(Date::parse("2026-13-01"));
    CHECK_EQ(Date::parse("2026-01-31").toString(), std::string("2026-01-31"));
}

TEST(time, month_arithmetic) {
    CHECK_EQ(Date(2026, 1, 31).addMonths(1).toString(), std::string("2026-02-28"));
    CHECK_EQ(Date(2024, 1, 31).addMonths(1).toString(), std::string("2024-02-29"));
    CHECK_EQ(Date(2026, 1, 15).addMonths(-2).toString(), std::string("2025-11-15"));
    CHECK_EQ(Date(2026, 12, 1).addMonths(1).toString(), std::string("2027-01-01"));
    CHECK_EQ(addMonthsAnchored(Date(2026, 2, 28), 1, 31).toString(), std::string("2026-03-31"));
    CHECK_EQ(addMonthsAnchored(Date(2026, 3, 31), 1, 31).toString(), std::string("2026-04-30"));
    CHECK_EQ(Date(2024, 2, 29).addYears(1).toString(), std::string("2025-02-28"));
    CHECK_EQ(daysBetween(Date(2026, 1, 1), Date(2027, 1, 1)), int64_t(365));
    CHECK_EQ(Date(2026, 2, 10).endOfMonth().day, 28);
}

TEST(time, nth_weekday) {
    CHECK_EQ(nthWeekday(2026, 3, Weekday::Sunday, 2).toString(), std::string("2026-03-08"));
    CHECK_EQ(nthWeekday(2026, 11, Weekday::Sunday, 1).toString(), std::string("2026-11-01"));
    CHECK_EQ(nthWeekday(2026, 3, Weekday::Sunday, -1).toString(), std::string("2026-03-29"));
    CHECK_EQ(nthWeekday(2026, 10, Weekday::Sunday, -1).toString(), std::string("2026-10-25"));
    CHECK_THROWS(nthWeekday(2026, 2, Weekday::Sunday, 5));
}

TEST(time, instants) {
    CHECK_EQ(parseInstant("1970-01-02"), int64_t(86400));
    CHECK_EQ(parseInstant("2026-01-31T10:00:00Z"), Date(2026, 1, 31).atUtc(10));
    CHECK_EQ(parseInstant("2026-01-31T10:00:00+05:30"), Date(2026, 1, 31).atUtc(4, 30));
    CHECK_EQ(parseInstant("2026-01-31T10:00:00.250-02:00"), Date(2026, 1, 31).atUtc(12));
    CHECK_EQ(formatInstant(Date(2026, 1, 31).atUtc(23, 59, 58)), std::string("2026-01-31T23:59:58Z"));
    CHECK_EQ(formatInstant(-1), std::string("1969-12-31T23:59:59Z"));
    CHECK_THROWS(parseInstant("2026-01-31T25:00:00Z"));
    CHECK_THROWS(parseInstant("yesterday"));
}

TEST(time, zones_us) {
    const TimeZone* ny = TimeZone::find("America/New_York");
    REQUIRE(ny != nullptr);
    CHECK_EQ(ny->offsetAt(Date(2026, 1, 15).atUtc(12)), -5 * 3600);
    CHECK_EQ(ny->offsetAt(Date(2026, 7, 4).atUtc(12)), -4 * 3600);
    // DST ends 2026-11-01 at 02:00 EDT = 06:00 UTC.
    CHECK_EQ(ny->offsetAt(Date(2026, 11, 1).atUtc(5, 59)), -4 * 3600);
    CHECK_EQ(ny->offsetAt(Date(2026, 11, 1).atUtc(6, 0)), -5 * 3600);
    CHECK_EQ(ny->offsetAt(Date(2026, 3, 9).atUtc(12)), -4 * 3600);
    CHECK_EQ(ny->localDate(Date(2026, 1, 15).atUtc(3)).toString(), std::string("2026-01-14"));
    CHECK_EQ(ny->formatLocal(Date(2026, 7, 4).atUtc(16)), std::string("2026-07-04T12:00:00-04:00"));
    const TimeZone* phx = TimeZone::find("america/phoenix");
    REQUIRE(phx != nullptr);
    CHECK_EQ(phx->offsetAt(Date(2026, 7, 4).atUtc(12)), -7 * 3600);
}

TEST(time, zones_eu_and_au) {
    const TimeZone* paris = TimeZone::find("Europe/Paris");
    REQUIRE(paris != nullptr);
    CHECK_EQ(paris->offsetAt(Date(2026, 3, 29).atUtc(0, 59)), 3600);
    CHECK_EQ(paris->offsetAt(Date(2026, 3, 29).atUtc(1, 0)), 7200);
    CHECK_EQ(paris->offsetAt(Date(2026, 10, 25).atUtc(0, 59)), 7200);
    CHECK_EQ(paris->offsetAt(Date(2026, 10, 25).atUtc(1, 0)), 3600);
    const TimeZone* syd = TimeZone::find("Australia/Sydney");
    REQUIRE(syd != nullptr);
    CHECK_EQ(syd->offsetAt(Date(2026, 1, 15).atUtc(0)), 11 * 3600);
    CHECK_EQ(syd->offsetAt(Date(2026, 6, 15).atUtc(0)), 10 * 3600);
    CHECK_EQ(syd->offsetAt(Date(2026, 12, 15).atUtc(0)), 11 * 3600);
    const TimeZone* fixed = TimeZone::find("UTC+05:30");
    REQUIRE(fixed != nullptr);
    CHECK_EQ(fixed->offsetAt(0), 5 * 3600 + 1800);
    CHECK(TimeZone::find("Mars/Olympus") == nullptr);
}

TEST(time, start_of_day) {
    const TimeZone* ny = TimeZone::find("America/New_York");
    CHECK_EQ(ny->startOfDay(Date(2026, 1, 15)), Date(2026, 1, 15).atUtc(5));
    CHECK_EQ(ny->startOfDay(Date(2026, 7, 15)), Date(2026, 7, 15).atUtc(4));
    CHECK_EQ(TimeZone::utc().startOfDay(Date(2026, 7, 15)), Date(2026, 7, 15).atUtc());
}
