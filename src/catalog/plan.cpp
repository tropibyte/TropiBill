#include "catalog/plan.h"

#include <algorithm>
#include <stdexcept>

#include "core/strings.h"

namespace tbill {

const char* intervalName(Interval i) {
    switch (i) {
        case Interval::Day: return "day";
        case Interval::Week: return "week";
        case Interval::Month: return "month";
        case Interval::Year: return "year";
    }
    return "month";
}

Interval parseInterval(const std::string& s) {
    std::string n = core::toLower(s);
    if (n == "day") return Interval::Day;
    if (n == "week") return Interval::Week;
    if (n == "month") return Interval::Month;
    if (n == "year") return Interval::Year;
    throw std::invalid_argument("unknown interval '" + s + "'");
}

const char* tiersModeName(TiersMode m) {
    switch (m) {
        case TiersMode::None: return "none";
        case TiersMode::Graduated: return "graduated";
        case TiersMode::Volume: return "volume";
    }
    return "none";
}

TiersMode parseTiersMode(const std::string& s) {
    std::string n = core::toLower(s);
    if (n.empty() || n == "none") return TiersMode::None;
    if (n == "graduated") return TiersMode::Graduated;
    if (n == "volume") return TiersMode::Volume;
    throw std::invalid_argument("unknown tiers_mode '" + s + "'");
}

const char* usageTypeName(UsageType u) { return u == UsageType::Metered ? "metered" : "licensed"; }

UsageType parseUsageType(const std::string& s) {
    std::string n = core::toLower(s);
    if (n.empty() || n == "licensed") return UsageType::Licensed;
    if (n == "metered") return UsageType::Metered;
    throw std::invalid_argument("unknown usage_type '" + s + "'");
}

const char* aggregateName(UsageAggregate a) {
    switch (a) {
        case UsageAggregate::Sum: return "sum";
        case UsageAggregate::Max: return "max";
        case UsageAggregate::LastDuringPeriod: return "last_during_period";
    }
    return "sum";
}

UsageAggregate parseAggregate(const std::string& s) {
    std::string n = core::toLower(s);
    if (n.empty() || n == "sum") return UsageAggregate::Sum;
    if (n == "max") return UsageAggregate::Max;
    if (n == "last_during_period" || n == "last") return UsageAggregate::LastDuringPeriod;
    throw std::invalid_argument("unknown aggregate_usage '" + s + "'");
}

const char* taxBehaviorName(TaxBehavior t) { return t == TaxBehavior::Inclusive ? "inclusive" : "exclusive"; }

TaxBehavior parseTaxBehavior(const std::string& s) {
    std::string n = core::toLower(s);
    if (n.empty() || n == "exclusive") return TaxBehavior::Exclusive;
    if (n == "inclusive") return TaxBehavior::Inclusive;
    throw std::invalid_argument("unknown tax_behavior '" + s + "'");
}

int64_t Plan::amountFor(int64_t quantity) const {
    if (quantity < 0) throw std::invalid_argument("quantity must not be negative");
    switch (tiersMode) {
        case TiersMode::None:
            return Money(unitAmount, currency).times(quantity).minor();
        case TiersMode::Graduated: {
            int64_t total = 0, lower = 0;
            for (const Tier& t : tiers) {
                if (quantity <= lower) break;
                int64_t upper = t.upTo ? std::min(*t.upTo, quantity) : quantity;
                int64_t units = upper - lower;
                total += units * t.unitAmount + t.flatAmount;
                lower = upper;
                if (!t.upTo) break;
            }
            return total;
        }
        case TiersMode::Volume: {
            for (const Tier& t : tiers) {
                if (!t.upTo || quantity < *t.upTo) return quantity * t.unitAmount + t.flatAmount;
            }
            const Tier& last = tiers.back();
            return quantity * last.unitAmount + last.flatAmount;
        }
    }
    return 0;
}

int64_t Plan::monthlyAmount(int64_t quantity) const {
    int64_t per = amountFor(quantity);
    switch (interval) {
        case Interval::Day: return mulDiv(per, 365, 12LL * intervalCount, Rounding::HalfEven);
        case Interval::Week: return mulDiv(per, 52, 12LL * intervalCount, Rounding::HalfEven);
        case Interval::Month: return roundDiv(per, intervalCount, Rounding::HalfEven);
        case Interval::Year: return roundDiv(per, 12LL * intervalCount, Rounding::HalfEven);
    }
    return per;
}

void Plan::validate() const {
    if (id.empty()) throw std::invalid_argument("plan id is required");
    (void)tbill::currency(currency);
    if (intervalCount < 1 || intervalCount > 365) throw std::invalid_argument("interval_count must be 1..365");
    if (trialDays < 0 || trialDays > 730) throw std::invalid_argument("trial_period_days must be 0..730");
    if (tiersMode == TiersMode::None) {
        if (unitAmount < 0) throw std::invalid_argument("unit_amount must not be negative");
        return;
    }
    if (tiers.empty()) throw std::invalid_argument("tiered plans need at least one tier");
    int64_t prev = 0;
    for (size_t i = 0; i < tiers.size(); ++i) {
        const Tier& t = tiers[i];
        if (t.unitAmount < 0 || t.flatAmount < 0) throw std::invalid_argument("tier amounts must not be negative");
        if (!t.upTo) {
            if (i + 1 != tiers.size()) throw std::invalid_argument("only the last tier may be unbounded");
            continue;
        }
        if (*t.upTo <= prev) throw std::invalid_argument("tier up_to values must increase");
        prev = *t.upTo;
    }
    if (tiers.back().upTo) throw std::invalid_argument("the last tier must be unbounded (up_to: \"inf\")");
}

core::Value Plan::toJson() const {
    core::Value v = core::Value::object();
    v.set("id", id);
    v.set("object", "plan");
    v.set("product", product);
    v.set("nickname", nickname);
    v.set("currency", currency);
    v.set("interval", intervalName(interval));
    v.set("interval_count", intervalCount);
    v.set("unit_amount", unitAmount);
    v.set("tiers_mode", tiersModeName(tiersMode));
    core::Value tv = core::Value::array();
    for (const Tier& t : tiers) {
        core::Value o = core::Value::object();
        o.set("up_to", t.upTo ? core::Value(*t.upTo) : core::Value("inf"));
        o.set("unit_amount", t.unitAmount);
        o.set("flat_amount", t.flatAmount);
        tv.push(o);
    }
    v.set("tiers", tv);
    v.set("trial_period_days", trialDays);
    v.set("usage_type", usageTypeName(usageType));
    v.set("aggregate_usage", aggregateName(aggregate));
    v.set("tax_behavior", taxBehaviorName(taxBehavior));
    v.set("active", active);
    return v;
}

Plan Plan::fromJson(const core::Value& v) {
    Plan p;
    p.id = v.getString("id");
    p.product = v.getString("product");
    p.nickname = v.getString("nickname");
    p.currency = core::toUpper(v.getString("currency", "USD"));
    p.interval = parseInterval(v.getString("interval", "month"));
    p.intervalCount = static_cast<int>(v.getInt("interval_count", 1));
    if (const core::Value* ua = v.find("unit_amount")) {
        p.unitAmount = ua->isString() ? Money::parse(ua->asString(), p.currency).minor() : ua->asInt();
    }
    p.tiersMode = parseTiersMode(v.getString("tiers_mode", "none"));
    if (const core::Value* tiers = v.find("tiers")) {
        for (const core::Value& t : tiers->asArray()) {
            Tier tier;
            const core::Value* up = t.find("up_to");
            if (up && up->isNumber()) tier.upTo = up->asInt();
            else if (up && up->isString() && up->asString() != "inf") throw std::invalid_argument("up_to must be a number or \"inf\"");
            tier.unitAmount = t.getInt("unit_amount");
            tier.flatAmount = t.getInt("flat_amount");
            p.tiers.push_back(tier);
        }
    }
    p.trialDays = static_cast<int>(v.getInt("trial_period_days", 0));
    p.usageType = parseUsageType(v.getString("usage_type", "licensed"));
    p.aggregate = parseAggregate(v.getString("aggregate_usage", "sum"));
    p.taxBehavior = parseTaxBehavior(v.getString("tax_behavior", "exclusive"));
    p.active = v.getBool("active", true);
    return p;
}

Date advancePeriod(const Date& from, Interval interval, int count, int anchorDay) {
    switch (interval) {
        case Interval::Day: return from.addDays(count);
        case Interval::Week: return from.addDays(7LL * count);
        case Interval::Month: return addMonthsAnchored(from, count, anchorDay);
        case Interval::Year: return addMonthsAnchored(from, 12 * count, anchorDay);
    }
    return from;
}

}  // namespace tbill
