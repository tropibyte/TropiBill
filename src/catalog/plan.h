// Products and price plans.
#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "core/json.h"
#include "money/money.h"
#include "time/date.h"

namespace tbill {

enum class Interval { Day, Week, Month, Year };
enum class TiersMode { None, Graduated, Volume };
enum class UsageType { Licensed, Metered };
enum class UsageAggregate { Sum, Max, LastDuringPeriod };
enum class TaxBehavior { Exclusive, Inclusive };

const char* intervalName(Interval i);
Interval parseInterval(const std::string& s);
const char* tiersModeName(TiersMode m);
TiersMode parseTiersMode(const std::string& s);
const char* usageTypeName(UsageType u);
UsageType parseUsageType(const std::string& s);
const char* aggregateName(UsageAggregate a);
UsageAggregate parseAggregate(const std::string& s);
const char* taxBehaviorName(TaxBehavior t);
TaxBehavior parseTaxBehavior(const std::string& s);

struct Tier {
    std::optional<int64_t> upTo;  // inclusive upper bound; nullopt = infinity
    int64_t unitAmount = 0;       // minor units per unit
    int64_t flatAmount = 0;       // minor units once for the tier
};

struct Plan {
    std::string id;
    std::string product;
    std::string nickname;
    std::string currency = "USD";
    Interval interval = Interval::Month;
    int intervalCount = 1;
    int64_t unitAmount = 0;  // minor units per unit when tiersMode == None
    TiersMode tiersMode = TiersMode::None;
    std::vector<Tier> tiers;
    int trialDays = 0;
    UsageType usageType = UsageType::Licensed;
    UsageAggregate aggregate = UsageAggregate::Sum;
    TaxBehavior taxBehavior = TaxBehavior::Exclusive;
    bool active = true;

    // Price for a quantity of units for one period, in minor units.
    int64_t amountFor(int64_t quantity) const;
    Money priceFor(int64_t quantity) const { return Money(amountFor(quantity), currency); }
    // Monthly-normalized amount for MRR reporting (rounded half-even).
    int64_t monthlyAmount(int64_t quantity) const;

    void validate() const;  // throws std::invalid_argument
    core::Value toJson() const;
    static Plan fromJson(const core::Value& v);
};

// Moves a period boundary forward by `count` intervals. For month and year
// intervals the day is placed on `anchorDay`, clamped to the month length.
Date advancePeriod(const Date& from, Interval interval, int count, int anchorDay);

}  // namespace tbill
