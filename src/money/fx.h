// Dated foreign-exchange rates and conversion.
#pragma once

#include <map>
#include <mutex>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "core/json.h"
#include "money/money.h"
#include "time/date.h"

namespace tbill {

// A rate is stored as an integer scaled by 1e9: 1 unit of `from` buys
// rate / 1e9 units of `to` (whole units, not minor units).
constexpr int64_t kRateScale = 1'000'000'000;

struct FxRate {
    std::string from;
    std::string to;
    Date effective;
    int64_t rateE9 = 0;
    core::Value toJson() const;
};

// Parses "149.875" into a 1e9-scaled integer.
int64_t parseRate(std::string_view text);
std::string formatRate(int64_t rateE9);

class FxTable {
public:
    explicit FxTable(std::string baseCurrency = "USD") : base_(std::move(baseCurrency)) {}

    void setRate(const std::string& from, const std::string& to, Date effective, int64_t rateE9);
    // Effective rate on a date: direct, inverse, or through the base currency.
    std::optional<int64_t> rate(const std::string& from, const std::string& to, Date asOf) const;
    // Converts into the target currency, rounding to its minor unit.
    Money convert(const Money& amount, const std::string& to, Date asOf, Rounding mode = Rounding::HalfEven) const;

    std::vector<FxRate> all() const;
    const std::string& base() const { return base_; }
    core::Value toJson() const;
    void loadJson(const core::Value& v);

private:
    std::optional<int64_t> direct(const std::string& from, const std::string& to, Date asOf) const;

    std::string base_;
    mutable std::mutex mu_;
    // (from, to) -> effective date -> rate
    std::map<std::pair<std::string, std::string>, std::map<Date, int64_t>> rates_;
};

}  // namespace tbill
