#include "time/timezone.h"

#include <deque>
#include <mutex>
#include <stdexcept>

#include "core/strings.h"

namespace tbill {

namespace {

const std::vector<TimeZone>& builtins() {
    static const std::vector<TimeZone> zones = {
        TimeZone("UTC", 0, DstRule::None),
        TimeZone("America/New_York", -5 * 3600, DstRule::UnitedStates),
        TimeZone("America/Chicago", -6 * 3600, DstRule::UnitedStates),
        TimeZone("America/Denver", -7 * 3600, DstRule::UnitedStates),
        TimeZone("America/Phoenix", -7 * 3600, DstRule::None),
        TimeZone("America/Los_Angeles", -8 * 3600, DstRule::UnitedStates),
        TimeZone("America/Anchorage", -9 * 3600, DstRule::UnitedStates),
        TimeZone("Pacific/Honolulu", -10 * 3600, DstRule::None),
        TimeZone("America/Jamaica", -5 * 3600, DstRule::None),
        TimeZone("America/Sao_Paulo", -3 * 3600, DstRule::None),
        TimeZone("Europe/London", 0, DstRule::EuropeanUnion),
        TimeZone("Europe/Dublin", 0, DstRule::EuropeanUnion),
        TimeZone("Europe/Paris", 3600, DstRule::EuropeanUnion),
        TimeZone("Europe/Berlin", 3600, DstRule::EuropeanUnion),
        TimeZone("Europe/Madrid", 3600, DstRule::EuropeanUnion),
        TimeZone("Europe/Athens", 2 * 3600, DstRule::EuropeanUnion),
        TimeZone("Africa/Johannesburg", 2 * 3600, DstRule::None),
        TimeZone("Asia/Dubai", 4 * 3600, DstRule::None),
        TimeZone("Asia/Kolkata", 5 * 3600 + 1800, DstRule::None),
        TimeZone("Asia/Singapore", 8 * 3600, DstRule::None),
        TimeZone("Asia/Tokyo", 9 * 3600, DstRule::None),
        TimeZone("Australia/Brisbane", 10 * 3600, DstRule::None),
        TimeZone("Australia/Sydney", 10 * 3600, DstRule::Australia),
        TimeZone("Australia/Melbourne", 10 * 3600, DstRule::Australia),
        TimeZone("Pacific/Auckland", 12 * 3600, DstRule::None),
    };
    return zones;
}

std::mutex g_fixedMu;
std::deque<TimeZone> g_fixed;  // deque keeps references stable

}  // namespace

TimeZone::TimeZone(std::string name, int standardOffsetSeconds, DstRule rule)
    : name_(std::move(name)), stdOffset_(standardOffsetSeconds), rule_(rule) {}

const TimeZone& TimeZone::utc() { return builtins().front(); }

const TimeZone* TimeZone::find(std::string_view name) {
    for (const TimeZone& z : builtins())
        if (core::iequals(z.name(), name)) return &z;
    std::string n(name);
    if ((core::startsWith(n, "UTC") || core::startsWith(n, "GMT")) && n.size() == 9 && (n[3] == '+' || n[3] == '-') &&
        n[6] == ':') {
        auto h = core::parseInt(n.substr(4, 2)), m = core::parseInt(n.substr(7, 2));
        if (!h || !m || *h > 14 || *m > 59) return nullptr;
        int off = static_cast<int>(*h * 3600 + *m * 60) * (n[3] == '-' ? -1 : 1);
        std::lock_guard<std::mutex> lock(g_fixedMu);
        for (const TimeZone& z : g_fixed)
            if (z.name() == n) return &z;
        g_fixed.emplace_back(n, off, DstRule::None);
        return &g_fixed.back();
    }
    return nullptr;
}

std::vector<std::string> TimeZone::names() {
    std::vector<std::string> out;
    for (const TimeZone& z : builtins()) out.push_back(z.name());
    return out;
}

void TimeZone::transitions(int year, Instant& start, Instant& end) const {
    switch (rule_) {
        case DstRule::None:
            start = end = 0;
            return;
        case DstRule::UnitedStates: {
            Date s = nthWeekday(year, 3, Weekday::Sunday, 1);
            Date e = nthWeekday(year, 11, Weekday::Sunday, 1);
            start = s.atUtc(2) - stdOffset_;               // 02:00 standard time
            end = e.atUtc(2) - (stdOffset_ + 3600);        // 02:00 daylight time
            return;
        }
        case DstRule::EuropeanUnion: {
            start = nthWeekday(year, 3, Weekday::Sunday, -1).atUtc(1);
            end = nthWeekday(year, 10, Weekday::Sunday, -1).atUtc(1);
            return;
        }
        case DstRule::Australia: {
            // Southern hemisphere: `start` is when DST begins in October,
            // `end` when it ends in April of the same calendar year.
            start = nthWeekday(year, 10, Weekday::Sunday, 1).atUtc(2) - stdOffset_;
            end = nthWeekday(year, 4, Weekday::Sunday, 1).atUtc(3) - (stdOffset_ + 3600);
            return;
        }
    }
}

int TimeZone::offsetAt(Instant t) const {
    if (rule_ == DstRule::None) return stdOffset_;
    int year = Date::ofInstant(t + stdOffset_).year;
    Instant start, end;
    transitions(year, start, end);
    bool dst;
    if (rule_ == DstRule::Australia) dst = t < end || t >= start;
    else dst = t >= start && t < end;
    return dst ? stdOffset_ + 3600 : stdOffset_;
}

std::string TimeZone::formatLocal(Instant t) const {
    int off = offsetAt(t);
    Instant local = t + off;
    Date d = Date::ofInstant(local);
    int sod = secondOfDay(local);
    int aoff = off < 0 ? -off : off;
    return core::format("%sT%02d:%02d:%02d%c%02d:%02d", d.toString().c_str(), sod / 3600, (sod / 60) % 60, sod % 60,
                        off < 0 ? '-' : '+', aoff / 3600, (aoff / 60) % 60);
}

Instant TimeZone::startOfDay(const Date& d) const {
    // Try the standard and daylight offsets; pick the one that maps back.
    for (int off : {stdOffset_, stdOffset_ + 3600}) {
        Instant guess = d.atUtc() - off;
        if (offsetAt(guess) == off) return guess;
    }
    // Midnight falls in a gap: the day starts at the transition.
    Instant guess = d.atUtc() - stdOffset_;
    while (localDate(guess) < d) guess += 60;
    return guess;
}

}  // namespace tbill
