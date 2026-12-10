#include "money/money.h"

#include <algorithm>
#include <cctype>
#include <limits>
#include <numeric>
#include <stdexcept>

#include "core/strings.h"

namespace tbill {

namespace {

const std::vector<Currency> kCurrencies = {
    {"AUD", 2, "A$", "Australian dollar"}, {"BHD", 3, "", "Bahraini dinar"},
    {"BRL", 2, "R$", "Brazilian real"},    {"CAD", 2, "C$", "Canadian dollar"},
    {"CHF", 2, "", "Swiss franc"},         {"CLP", 0, "", "Chilean peso"},
    {"CNY", 2, "", "Chinese yuan"},        {"DKK", 2, "", "Danish krone"},
    {"EUR", 2, "\xE2\x82\xAC", "Euro"},    {"GBP", 2, "\xC2\xA3", "Pound sterling"},
    {"HKD", 2, "HK$", "Hong Kong dollar"}, {"INR", 2, "\xE2\x82\xB9", "Indian rupee"},
    {"ISK", 0, "", "Icelandic krona"},     {"JMD", 2, "J$", "Jamaican dollar"},
    {"JOD", 3, "", "Jordanian dinar"},     {"JPY", 0, "\xC2\xA5", "Japanese yen"},
    {"KRW", 0, "\xE2\x82\xA9", "South Korean won"}, {"KWD", 3, "", "Kuwaiti dinar"},
    {"MXN", 2, "MX$", "Mexican peso"},     {"NOK", 2, "", "Norwegian krone"},
    {"NZD", 2, "NZ$", "New Zealand dollar"}, {"OMR", 3, "", "Omani rial"},
    {"PLN", 2, "", "Polish zloty"},        {"SEK", 2, "", "Swedish krona"},
    {"SGD", 2, "S$", "Singapore dollar"},  {"TND", 3, "", "Tunisian dinar"},
    {"USD", 2, "$", "US dollar"},          {"ZAR", 2, "R", "South African rand"},
};

// Unsigned 128-bit helpers for mulDiv; portable (no __int128 on MSVC).
struct U128 {
    uint64_t hi = 0, lo = 0;
};

U128 mul64(uint64_t a, uint64_t b) {
    uint64_t aLo = a & 0xFFFFFFFFULL, aHi = a >> 32;
    uint64_t bLo = b & 0xFFFFFFFFULL, bHi = b >> 32;
    uint64_t p0 = aLo * bLo, p1 = aLo * bHi, p2 = aHi * bLo, p3 = aHi * bHi;
    uint64_t mid = (p0 >> 32) + (p1 & 0xFFFFFFFFULL) + (p2 & 0xFFFFFFFFULL);
    U128 r;
    r.lo = (p0 & 0xFFFFFFFFULL) | (mid << 32);
    r.hi = p3 + (p1 >> 32) + (p2 >> 32) + (mid >> 32);
    return r;
}

// Divides n by d; returns the quotient (must fit 64 bits) and the remainder.
uint64_t div128(U128 n, uint64_t d, uint64_t& rem) {
    if (n.hi >= d) throw std::overflow_error("mulDiv result does not fit in 64 bits");
    uint64_t q = 0, r = n.hi;
    for (int i = 63; i >= 0; --i) {
        bool carry = (r >> 63) != 0;
        r = (r << 1) | ((n.lo >> i) & 1);
        if (carry || r >= d) {
            r -= d;
            q |= (1ULL << i);
        }
    }
    rem = r;
    return q;
}

uint64_t magnitude(int64_t v) {
    return v < 0 ? static_cast<uint64_t>(-(v + 1)) + 1 : static_cast<uint64_t>(v);
}

// Rounds a non-negative quotient q with remainder r (< d) away from zero when required.
uint64_t roundMagnitude(uint64_t q, uint64_t r, uint64_t d, bool negative, Rounding mode) {
    if (r == 0) return q;
    bool twiceGreater = r > d - r;
    bool tie = r == d - r;
    switch (mode) {
        case Rounding::Down: return q;
        case Rounding::Up: return q + 1;
        case Rounding::HalfUp: return (twiceGreater || tie) ? q + 1 : q;
        case Rounding::HalfDown: return twiceGreater ? q + 1 : q;
        case Rounding::HalfEven: return (twiceGreater || (tie && (q & 1))) ? q + 1 : q;
    }
    (void)negative;
    return q;
}

bool fitsProduct(int64_t a, int64_t b) {
    if (a == 0 || b == 0) return true;
    uint64_t ma = magnitude(a), mb = magnitude(b);
    return ma <= static_cast<uint64_t>(std::numeric_limits<int64_t>::max()) / mb;
}

}  // namespace

const std::vector<Currency>& allCurrencies() { return kCurrencies; }

const Currency* findCurrency(std::string_view code) {
    std::string upper = core::toUpper(code);
    for (const auto& c : kCurrencies)
        if (c.code == upper) return &c;
    return nullptr;
}

const Currency& currency(std::string_view code) {
    const Currency* c = findCurrency(code);
    if (!c) throw std::invalid_argument("unknown currency '" + std::string(code) + "'");
    return *c;
}

int64_t pow10(int exponent) {
    int64_t v = 1;
    for (int i = 0; i < exponent; ++i) v *= 10;
    return v;
}

Rounding parseRounding(std::string_view name) {
    std::string n = core::toLower(name);
    if (n == "half_up") return Rounding::HalfUp;
    if (n == "half_even" || n == "bankers") return Rounding::HalfEven;
    if (n == "half_down") return Rounding::HalfDown;
    if (n == "up") return Rounding::Up;
    if (n == "down") return Rounding::Down;
    throw std::invalid_argument("unknown rounding mode '" + std::string(name) + "'");
}

const char* roundingName(Rounding r) {
    switch (r) {
        case Rounding::HalfUp: return "half_up";
        case Rounding::HalfEven: return "half_even";
        case Rounding::HalfDown: return "half_down";
        case Rounding::Up: return "up";
        case Rounding::Down: return "down";
    }
    return "half_even";
}

int64_t roundDiv(int64_t n, int64_t d, Rounding mode) {
    if (d <= 0) throw std::invalid_argument("roundDiv: divisor must be positive");
    int64_t q = n / d;
    int64_t r = n % d;
    if (r == 0) return q;
    int64_t sign = n < 0 ? -1 : 1;
    int64_t twice = 2 * (r < 0 ? -r : r);
    switch (mode) {
        case Rounding::Down: return q;
        case Rounding::Up: return q + sign;
        case Rounding::HalfUp: return twice >= d ? q + sign : q;
        case Rounding::HalfDown: return twice > d ? q + sign : q;
        case Rounding::HalfEven:
            if (twice > d || (twice == d && q % 2 == 1)) return q + sign;
            return q;
    }
    return q;
}

int64_t mulDiv(int64_t a, int64_t b, int64_t d, Rounding mode) {
    if (d <= 0) throw std::invalid_argument("mulDiv: divisor must be positive");
    if (fitsProduct(a, b)) return roundDiv(a * b, d, mode);
    bool negative = (a < 0) != (b < 0);
    U128 p = mul64(magnitude(a), magnitude(b));
    uint64_t rem = 0;
    uint64_t q = div128(p, static_cast<uint64_t>(d), rem);
    q = roundMagnitude(q, rem, static_cast<uint64_t>(d), negative, mode);
    if (q > static_cast<uint64_t>(std::numeric_limits<int64_t>::max()))
        throw std::overflow_error("mulDiv result does not fit in 64 bits");
    int64_t v = static_cast<int64_t>(q);
    return negative ? -v : v;
}

std::string formatMinor(int64_t minor, int exponent) {
    uint64_t mag = magnitude(minor);
    std::string digits = std::to_string(mag);
    if (exponent > 0) {
        if (digits.size() <= static_cast<size_t>(exponent))
            digits.insert(0, static_cast<size_t>(exponent) + 1 - digits.size(), '0');
        digits.insert(digits.size() - static_cast<size_t>(exponent), ".");
    }
    return minor < 0 ? "-" + digits : digits;
}

Money::Money(int64_t minor, std::string currencyCode) : minor_(minor), currency_(core::toUpper(currencyCode)) {
    (void)currency(currency_);
}

int Money::exponent() const { return currency(currency_).exponent; }

Money Money::parse(std::string_view text, std::string_view currencyCode, Rounding mode) {
    const Currency& cur = currency(currencyCode);
    std::string s;
    for (char c : core::trim(text))
        if (c != ',' && c != '_' && c != ' ') s.push_back(c);
    if (s.empty()) throw std::invalid_argument("empty amount");
    bool negative = false;
    size_t i = 0;
    if (s[0] == '-' || s[0] == '+') {
        negative = s[0] == '-';
        i = 1;
    }
    std::string intPart, fracPart;
    bool seenDot = false;
    for (; i < s.size(); ++i) {
        char c = s[i];
        if (c == '.') {
            if (seenDot) throw std::invalid_argument("invalid amount '" + std::string(text) + "'");
            seenDot = true;
        } else if (std::isdigit(static_cast<unsigned char>(c))) {
            (seenDot ? fracPart : intPart).push_back(c);
        } else {
            throw std::invalid_argument("invalid amount '" + std::string(text) + "'");
        }
    }
    if (intPart.empty() && fracPart.empty()) throw std::invalid_argument("invalid amount '" + std::string(text) + "'");
    if (intPart.size() > 15) throw std::invalid_argument("amount too large");
    int64_t whole = intPart.empty() ? 0 : std::stoll(intPart);
    int64_t scale = pow10(cur.exponent);
    int64_t minor = whole * scale;
    if (!fracPart.empty()) {
        if (fracPart.size() > 9) fracPart.resize(9);
        int64_t fracScale = pow10(static_cast<int>(fracPart.size()));
        int64_t frac = std::stoll(fracPart) * scale;
        int64_t rounded = roundDiv(negative ? -frac : frac, fracScale, mode);
        return Money((negative ? -minor : minor) + rounded, cur.code);
    }
    return Money(negative ? -minor : minor, cur.code);
}

std::string Money::toString() const { return formatMinor(minor_, exponent()); }

std::string Money::display() const {
    const Currency& cur = currency(currency_);
    std::string plain = formatMinor(minor_ < 0 ? -minor_ : minor_, cur.exponent);
    size_t dot = plain.find('.');
    size_t intEnd = dot == std::string::npos ? plain.size() : dot;
    std::string grouped;
    for (size_t i = 0; i < intEnd; ++i) {
        if (i > 0 && (intEnd - i) % 3 == 0) grouped.push_back(',');
        grouped.push_back(plain[i]);
    }
    grouped += plain.substr(intEnd);
    std::string sign = minor_ < 0 ? "-" : "";
    if (!cur.symbol.empty()) return sign + cur.symbol + grouped;
    return sign + grouped + " " + cur.code;
}

core::Value Money::toJson() const {
    return core::Value::object({{"amount", minor_}, {"currency", currency_}, {"display", display()}});
}

Money Money::fromJson(const core::Value& v) {
    if (v.isObject()) {
        std::string cur = v.getString("currency", "USD");
        const core::Value* amt = v.find("amount");
        if (!amt) throw std::invalid_argument("money object needs 'amount'");
        if (amt->isString()) return parse(amt->asString(), cur);
        return Money(amt->asInt(), cur);
    }
    throw std::invalid_argument("money must be an object with amount and currency");
}

void Money::requireSame(const Money& o) const {
    if (currency_ != o.currency_)
        throw std::invalid_argument("currency mismatch: " + currency_ + " vs " + o.currency_);
}

Money Money::operator+(const Money& o) const {
    requireSame(o);
    return Money(minor_ + o.minor_, currency_);
}

Money Money::operator-(const Money& o) const {
    requireSame(o);
    return Money(minor_ - o.minor_, currency_);
}

Money& Money::operator+=(const Money& o) {
    requireSame(o);
    minor_ += o.minor_;
    return *this;
}

Money& Money::operator-=(const Money& o) {
    requireSame(o);
    minor_ -= o.minor_;
    return *this;
}

Money Money::times(int64_t quantity) const {
    if (!fitsProduct(minor_, quantity)) throw std::overflow_error("amount overflow");
    return Money(minor_ * quantity, currency_);
}

Money Money::mulRatio(int64_t num, int64_t den, Rounding mode) const {
    return Money(mulDiv(minor_, num, den, mode), currency_);
}

std::vector<Money> Money::allocate(const std::vector<int64_t>& weights) const {
    if (weights.empty()) throw std::invalid_argument("allocate needs at least one weight");
    int64_t total = 0;
    for (int64_t w : weights) {
        if (w < 0) throw std::invalid_argument("allocate weights must be non-negative");
        total += w;
    }
    if (total == 0) throw std::invalid_argument("allocate weights must not all be zero");
    std::vector<Money> parts;
    std::vector<std::pair<uint64_t, size_t>> remainders;
    int64_t assigned = 0;
    for (size_t i = 0; i < weights.size(); ++i) {
        int64_t share = mulDiv(minor_, weights[i], total, Rounding::Down);
        uint64_t remainder = 0;
        div128(mul64(magnitude(minor_), static_cast<uint64_t>(weights[i])), static_cast<uint64_t>(total), remainder);
        parts.emplace_back(share, currency_);
        remainders.emplace_back(remainder, i);
        assigned += share;
    }
    int64_t left = minor_ - assigned;
    std::stable_sort(remainders.begin(), remainders.end(),
                     [](const auto& a, const auto& b) { return a.first > b.first; });
    int64_t step = left < 0 ? -1 : 1;
    for (size_t k = 0; left != 0; k = (k + 1) % remainders.size()) {
        parts[remainders[k].second].minor_ += step;
        left -= step;
    }
    return parts;
}

bool Money::operator<(const Money& o) const {
    requireSame(o);
    return minor_ < o.minor_;
}

}  // namespace tbill
