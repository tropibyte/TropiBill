#include "money/fx.h"
#include "money/money.h"
#include "test.h"

using namespace tbill;

TEST(money, currencies) {
    CHECK_EQ(currency("usd").exponent, 2);
    CHECK_EQ(currency("JPY").exponent, 0);
    CHECK_EQ(currency("BHD").exponent, 3);
    CHECK(findCurrency("XXX") == nullptr);
    CHECK_THROWS(currency("ABC"));
    CHECK_EQ(pow10(3), int64_t(1000));
}

TEST(money, round_div_modes) {
    CHECK_EQ(roundDiv(25, 10, Rounding::HalfUp), int64_t(3));
    CHECK_EQ(roundDiv(25, 10, Rounding::HalfEven), int64_t(2));
    CHECK_EQ(roundDiv(35, 10, Rounding::HalfEven), int64_t(4));
    CHECK_EQ(roundDiv(25, 10, Rounding::HalfDown), int64_t(2));
    CHECK_EQ(roundDiv(21, 10, Rounding::Up), int64_t(3));
    CHECK_EQ(roundDiv(29, 10, Rounding::Down), int64_t(2));
    CHECK_EQ(roundDiv(-25, 10, Rounding::HalfUp), int64_t(-3));
    CHECK_EQ(roundDiv(-25, 10, Rounding::HalfEven), int64_t(-2));
    CHECK_EQ(roundDiv(-21, 10, Rounding::Up), int64_t(-3));
    CHECK_EQ(roundDiv(-29, 10, Rounding::Down), int64_t(-2));
    CHECK_EQ(roundDiv(-26, 10, Rounding::HalfDown), int64_t(-3));
    CHECK_EQ(roundDiv(40, 10, Rounding::Up), int64_t(4));
    CHECK_THROWS(roundDiv(1, 0, Rounding::HalfUp));
}

TEST(money, mul_div_wide) {
    // 9e15 * 3e6 overflows 64 bits; the 128-bit path must still be exact.
    CHECK_EQ(mulDiv(9'000'000'000'000'000LL, 3'000'000, 6'000'000, Rounding::HalfEven), int64_t(4'500'000'000'000'000LL));
    CHECK_EQ(mulDiv(-9'000'000'000'000'000LL, 3'000'001, 3'000'000, Rounding::Down), int64_t(-9'000'003'000'000'000LL));
    CHECK_EQ(mulDiv(7, 3, 2, Rounding::HalfEven), int64_t(10));
    CHECK_THROWS(mulDiv(INT64_MAX, INT64_MAX, 1, Rounding::Down));
}

TEST(money, parse_and_format) {
    CHECK_EQ(Money::parse("12.34", "USD").minor(), int64_t(1234));
    CHECK_EQ(Money::parse("1,234.5", "USD").minor(), int64_t(123450));
    CHECK_EQ(Money::parse("-0.07", "USD").minor(), int64_t(-7));
    CHECK_EQ(Money::parse("100", "JPY").minor(), int64_t(100));
    CHECK_EQ(Money::parse("1.2345", "BHD").minor(), int64_t(1234));  // half-even: 1234.5 -> 1234
    CHECK_EQ(Money::parse("0.125", "USD", Rounding::HalfUp).minor(), int64_t(13));
    CHECK_THROWS(Money::parse("1.2.3", "USD"));
    CHECK_THROWS(Money::parse("abc", "USD"));
    CHECK_EQ(Money(1234, "USD").toString(), std::string("12.34"));
    CHECK_EQ(Money(-5, "USD").toString(), std::string("-0.05"));
    CHECK_EQ(Money(5, "BHD").toString(), std::string("0.005"));
    CHECK_EQ(Money(123456789, "USD").display(), std::string("$1,234,567.89"));
    CHECK_EQ(Money(1234567, "BHD").display(), std::string("1,234.567 BHD"));
    CHECK_EQ(Money(-150, "USD").display(), std::string("-$1.50"));
}

TEST(money, arithmetic) {
    Money a(1000, "USD"), b(250, "USD");
    CHECK_EQ((a + b).minor(), int64_t(1250));
    CHECK_EQ((a - b).minor(), int64_t(750));
    CHECK_EQ(a.times(3).minor(), int64_t(3000));
    CHECK(b < a);
    CHECK_THROWS(a + Money(1, "EUR"));
    CHECK_EQ(Money(1000, "USD").percentBps(825, Rounding::HalfEven).minor(), int64_t(82));
    Money j = Money::fromJson(core::Value::object({{"amount", "9.99"}, {"currency", "EUR"}}));
    CHECK_EQ(j.minor(), int64_t(999));
    CHECK_EQ(Money::fromJson(j.toJson()), j);
}

TEST(money, allocate) {
    std::vector<Money> parts = Money(100, "USD").allocate({1, 1, 1});
    REQUIRE(parts.size() == 3);
    CHECK_EQ(parts[0].minor() + parts[1].minor() + parts[2].minor(), int64_t(100));
    CHECK_EQ(parts[0].minor(), int64_t(34));
    std::vector<Money> neg = Money(-100, "USD").allocate({3, 7});
    CHECK_EQ(neg[0].minor() + neg[1].minor(), int64_t(-100));
    CHECK_EQ(neg[1].minor(), int64_t(-70));
    CHECK_THROWS(Money(1, "USD").allocate({0, 0}));
}

TEST(money, fx_rates) {
    FxTable fx("USD");
    fx.setRate("EUR", "USD", Date(2026, 1, 1), parseRate("1.10"));
    fx.setRate("EUR", "USD", Date(2026, 2, 1), parseRate("1.20"));
    fx.setRate("USD", "GBP", Date(2026, 1, 1), parseRate("0.8"));
    CHECK_EQ(formatRate(parseRate("1.10")), std::string("1.1"));
    CHECK_EQ(fx.rate("EUR", "USD", Date(2026, 1, 20)).value_or(0), parseRate("1.1"));
    CHECK_EQ(fx.rate("EUR", "USD", Date(2026, 2, 20)).value_or(0), parseRate("1.2"));
    CHECK(!fx.rate("EUR", "USD", Date(2025, 12, 31)).has_value());
    CHECK_EQ(fx.convert(Money(10000, "EUR"), "USD", Date(2026, 1, 5)).minor(), int64_t(11000));
    // inverse
    CHECK_EQ(fx.convert(Money(11000, "USD"), "EUR", Date(2026, 1, 5)).minor(), int64_t(10000));
    // through the base currency: EUR -> USD -> GBP
    CHECK_EQ(fx.convert(Money(10000, "EUR"), "GBP", Date(2026, 1, 5)).minor(), int64_t(8800));
    CHECK_THROWS(fx.convert(Money(100, "EUR"), "CHF", Date(2026, 1, 5)));
    FxTable copy;
    copy.loadJson(fx.toJson());
    CHECK_EQ(copy.all().size(), fx.all().size());
}
