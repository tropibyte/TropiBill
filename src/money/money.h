// Currencies, money amounts and rounding.
//
// Amounts are integers in the currency's minor unit (cents for USD, yen for
// JPY, fils for BHD). Arithmetic between different currencies throws.
#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include "core/json.h"

namespace tbill {

struct Currency {
    std::string code;    // ISO 4217
    int exponent;        // digits after the decimal point
    std::string symbol;  // display symbol, may be empty
    std::string name;
};

// Looks up an ISO 4217 code (case-insensitive). Returns nullptr when unknown.
const Currency* findCurrency(std::string_view code);
// Throws std::invalid_argument when unknown.
const Currency& currency(std::string_view code);
const std::vector<Currency>& allCurrencies();
int64_t pow10(int exponent);

enum class Rounding { HalfUp, HalfEven, HalfDown, Up, Down };

Rounding parseRounding(std::string_view name);  // throws std::invalid_argument
const char* roundingName(Rounding r);

// n / d rounded to an integer. d must be positive.
int64_t roundDiv(int64_t n, int64_t d, Rounding mode);
// a * b / d rounded, exact even when a * b overflows 64 bits.
int64_t mulDiv(int64_t a, int64_t b, int64_t d, Rounding mode);

class Money {
public:
    Money() = default;
    Money(int64_t minor, std::string currencyCode);

    // Parses a decimal amount ("12.34", "-0.5", "1,234.00") in the given currency.
    // Extra fraction digits are rounded with the given mode.
    static Money parse(std::string_view amount, std::string_view currencyCode, Rounding mode = Rounding::HalfEven);
    static Money zero(std::string currencyCode) { return Money(0, std::move(currencyCode)); }

    int64_t minor() const { return minor_; }
    const std::string& currencyCode() const { return currency_; }
    int exponent() const;
    bool isZero() const { return minor_ == 0; }
    bool isNegative() const { return minor_ < 0; }

    // "12.34" (no symbol, no grouping).
    std::string toString() const;
    // "$1,234.56", "¥1,235", "1,234.567 BHD".
    std::string display() const;
    core::Value toJson() const;
    static Money fromJson(const core::Value& v);

    Money operator-() const { return Money(-minor_, currency_); }
    Money operator+(const Money& o) const;
    Money operator-(const Money& o) const;
    Money& operator+=(const Money& o);
    Money& operator-=(const Money& o);
    Money times(int64_t quantity) const;
    Money mulRatio(int64_t num, int64_t den, Rounding mode) const;
    // Basis points: 1 bp = 0.01%.
    Money percentBps(int64_t bps, Rounding mode) const { return mulRatio(bps, 10000, mode); }

    // Splits the amount proportionally to the weights using the largest
    // remainder method; the parts always add up to the original amount.
    std::vector<Money> allocate(const std::vector<int64_t>& weights) const;

    bool operator==(const Money& o) const { return minor_ == o.minor_ && currency_ == o.currency_; }
    bool operator!=(const Money& o) const { return !(*this == o); }
    bool operator<(const Money& o) const;
    bool operator<=(const Money& o) const { return *this < o || *this == o; }
    bool operator>(const Money& o) const { return o < *this; }
    bool operator>=(const Money& o) const { return o <= *this; }

private:
    void requireSame(const Money& o) const;
    int64_t minor_ = 0;
    std::string currency_ = "USD";
};

// Formats a minor-unit amount using the given exponent: (1234, 2) -> "12.34".
std::string formatMinor(int64_t minor, int exponent);

}  // namespace tbill
