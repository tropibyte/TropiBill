#include "money/fx.h"

#include <stdexcept>

#include "core/strings.h"

namespace tbill {

core::Value FxRate::toJson() const {
    return core::Value::object(
        {{"from", from}, {"to", to}, {"effective", effective.toString()}, {"rate", formatRate(rateE9)}});
}

int64_t parseRate(std::string_view text) {
    std::string s(core::trim(text));
    size_t dot = s.find('.');
    std::string whole = dot == std::string::npos ? s : s.substr(0, dot);
    std::string frac = dot == std::string::npos ? "" : s.substr(dot + 1);
    if (frac.size() > 9) frac.resize(9);
    while (frac.size() < 9) frac.push_back('0');
    auto w = core::parseInt(whole.empty() ? "0" : whole);
    auto f = core::parseInt(frac);
    if (!w || !f || *w < 0) throw std::invalid_argument("invalid rate '" + std::string(text) + "'");
    int64_t rate = *w * kRateScale + *f;
    if (rate <= 0) throw std::invalid_argument("rate must be positive");
    return rate;
}

std::string formatRate(int64_t rateE9) {
    std::string s = formatMinor(rateE9, 9);
    while (!s.empty() && s.back() == '0') s.pop_back();
    if (!s.empty() && s.back() == '.') s.pop_back();
    return s;
}

void FxTable::setRate(const std::string& from, const std::string& to, Date effective, int64_t rateE9) {
    if (rateE9 <= 0) throw std::invalid_argument("rate must be positive");
    std::string f = currency(from).code, t = currency(to).code;
    if (f == t) throw std::invalid_argument("rate needs two different currencies");
    std::lock_guard<std::mutex> lock(mu_);
    rates_[{f, t}][effective] = rateE9;
}

std::optional<int64_t> FxTable::direct(const std::string& from, const std::string& to, Date asOf) const {
    auto it = rates_.find({from, to});
    if (it != rates_.end()) {
        auto r = it->second.upper_bound(asOf);
        if (r != it->second.begin()) return std::prev(r)->second;
    }
    auto inv = rates_.find({to, from});
    if (inv != rates_.end()) {
        auto r = inv->second.upper_bound(asOf);
        if (r != inv->second.begin()) {
            int64_t back = std::prev(r)->second;
            return mulDiv(kRateScale, kRateScale, back, Rounding::HalfEven);
        }
    }
    return std::nullopt;
}

std::optional<int64_t> FxTable::rate(const std::string& from, const std::string& to, Date asOf) const {
    std::string f = currency(from).code, t = currency(to).code;
    if (f == t) return kRateScale;
    std::lock_guard<std::mutex> lock(mu_);
    if (auto d = direct(f, t, asOf)) return d;
    if (f != base_ && t != base_) {
        auto a = direct(f, base_, asOf);
        auto b = direct(base_, t, asOf);
        if (a && b) return mulDiv(*a, *b, kRateScale, Rounding::HalfEven);
    }
    return std::nullopt;
}

Money FxTable::convert(const Money& amount, const std::string& to, Date asOf, Rounding mode) const {
    const Currency& target = currency(to);
    if (target.code == amount.currencyCode()) return amount;
    auto r = rate(amount.currencyCode(), target.code, asOf);
    if (!r) throw std::invalid_argument("no exchange rate from " + amount.currencyCode() + " to " + target.code + " on " +
                                        asOf.toString());
    // Apply the 1e9-scaled rate to the amount in minor units.
    int64_t minor = mulDiv(amount.minor(), *r, kRateScale, mode);
    return Money(minor, target.code);
}

std::vector<FxRate> FxTable::all() const {
    std::lock_guard<std::mutex> lock(mu_);
    std::vector<FxRate> out;
    for (const auto& [pair, byDate] : rates_)
        for (const auto& [date, rate] : byDate) out.push_back({pair.first, pair.second, date, rate});
    return out;
}

core::Value FxTable::toJson() const {
    core::Value arr = core::Value::array();
    for (const FxRate& r : all()) arr.push(r.toJson());
    return core::Value::object({{"base", base_}, {"rates", arr}});
}

void FxTable::loadJson(const core::Value& v) {
    base_ = v.getString("base", base_);
    if (const core::Value* rates = v.find("rates")) {
        for (const core::Value& r : rates->asArray())
            setRate(r.getString("from"), r.getString("to"), Date::parse(r.getString("effective")),
                    parseRate(r.getString("rate")));
    }
}

}  // namespace tbill
