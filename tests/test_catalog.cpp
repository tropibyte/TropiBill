#include "catalog/plan.h"
#include "test.h"

using namespace tbill;
using core::Value;

static Plan tiered(const char* mode) {
    return Plan::fromJson(Value::parse(std::string(R"({"id":"api","currency":"USD","tiers_mode":")") + mode +
                                       R"(","tiers":[{"up_to":10,"unit_amount":100},{"up_to":100,"unit_amount":50,"flat_amount":200},{"up_to":"inf","unit_amount":10}]})"));
}

TEST(catalog, flat_price) {
    Plan p = Plan::fromJson(Value::parse(R"({"id":"pro","currency":"usd","unit_amount":"19.99"})"));
    p.validate();
    CHECK_EQ(p.currency, std::string("USD"));
    CHECK_EQ(p.unitAmount, int64_t(1999));
    CHECK_EQ(p.amountFor(3), int64_t(5997));
    CHECK_EQ(p.amountFor(0), int64_t(0));
    CHECK_THROWS(p.amountFor(-1));
}

TEST(catalog, graduated_tiers) {
    Plan p = tiered("graduated");
    p.validate();
    CHECK_EQ(p.amountFor(5), int64_t(500));
    CHECK_EQ(p.amountFor(10), int64_t(1000));
    CHECK_EQ(p.amountFor(11), int64_t(1000 + 50 + 200));
    CHECK_EQ(p.amountFor(150), int64_t(1000 + 90 * 50 + 200 + 50 * 10));
}

TEST(catalog, volume_tiers) {
    Plan p = tiered("volume");
    p.validate();
    CHECK_EQ(p.amountFor(5), int64_t(500));
    CHECK_EQ(p.amountFor(50), int64_t(50 * 50 + 200));
    CHECK_EQ(p.amountFor(500), int64_t(5000));
}

TEST(catalog, validation) {
    Plan bad = tiered("graduated");
    bad.tiers.back().upTo = 1000;
    CHECK_THROWS(bad.validate());
    Plan order = tiered("volume");
    order.tiers[1].upTo = 5;
    CHECK_THROWS(order.validate());
    Plan cur = Plan::fromJson(Value::parse(R"({"id":"x","currency":"ZZZ"})"));
    CHECK_THROWS(cur.validate());
    CHECK_THROWS(Plan::fromJson(Value::parse(R"({"id":"x","interval":"fortnight"})")));
}

TEST(catalog, json_round_trip) {
    Plan p = tiered("graduated");
    p.interval = Interval::Year;
    p.trialDays = 14;
    Plan q = Plan::fromJson(p.toJson());
    CHECK_EQ(q.toJson().dump(), p.toJson().dump());
}

TEST(catalog, monthly_amount) {
    Plan y = Plan::fromJson(Value::parse(R"({"id":"y","currency":"USD","unit_amount":12000,"interval":"year"})"));
    CHECK_EQ(y.monthlyAmount(1), int64_t(1000));
    Plan q = Plan::fromJson(Value::parse(R"({"id":"q","currency":"USD","unit_amount":3000,"interval":"month","interval_count":3})"));
    CHECK_EQ(q.monthlyAmount(2), int64_t(2000));
}

TEST(catalog, advance_period) {
    CHECK_EQ(advancePeriod(Date(2026, 1, 31), Interval::Month, 1, 31).toString(), std::string("2026-02-28"));
    CHECK_EQ(advancePeriod(Date(2026, 1, 31), Interval::Week, 2, 31).toString(), std::string("2026-02-14"));
    CHECK_EQ(advancePeriod(Date(2024, 2, 29), Interval::Year, 1, 29).toString(), std::string("2025-02-28"));
    CHECK_EQ(advancePeriod(Date(2026, 1, 1), Interval::Day, 30, 1).toString(), std::string("2026-01-31"));
}
