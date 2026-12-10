#include "billing/calc.h"
#include "test.h"

using namespace tbill;
using core::Value;

TEST(billing, tax_exclusive) {
    TaxResult r = computeTax(10000, 2000, false, Rounding::HalfEven);
    CHECK_EQ(r.tax, int64_t(2000));
    CHECK_EQ(r.taxable, int64_t(10000));
    TaxResult small = computeTax(333, 825, false, Rounding::HalfEven);
    CHECK_EQ(small.tax, int64_t(27));  // 27.4725
    TaxResult zero = computeTax(500, 0, false, Rounding::HalfEven);
    CHECK_EQ(zero.tax, int64_t(0));
    CHECK_THROWS(computeTax(100, -1, false, Rounding::HalfEven));
}

TEST(billing, usage_aggregation) {
    std::vector<UsageRecord> recs;
    auto add = [&](int64_t q, Instant t, UsageAction a = UsageAction::Increment) {
        UsageRecord r;
        r.quantity = q;
        r.timestamp = t;
        r.action = a;
        recs.push_back(r);
    };
    add(5, 100);
    add(7, 200);
    add(3, 300);
    add(100, 1000);  // outside
    CHECK_EQ(aggregateUsage(recs, 0, 1000, UsageAggregate::Sum), int64_t(15));
    CHECK_EQ(aggregateUsage(recs, 0, 1000, UsageAggregate::Max), int64_t(7));
    CHECK_EQ(aggregateUsage(recs, 0, 1000, UsageAggregate::LastDuringPeriod), int64_t(15));
    add(2, 250, UsageAction::Set);
    CHECK_EQ(aggregateUsage(recs, 0, 1000, UsageAggregate::Sum), int64_t(5));
    CHECK_EQ(aggregateUsage(recs, 150, 260, UsageAggregate::Sum), int64_t(2));
    CHECK_EQ(aggregateUsage(recs, 2000, 3000, UsageAggregate::Sum), int64_t(0));
}

TEST(billing, totals_with_coupon_and_tax) {
    Invoice inv;
    inv.currency = "USD";
    InvoiceLine a;
    a.amount = 10000;
    InvoiceLine b;
    b.amount = 2000;
    b.taxable = false;
    inv.lines = {a, b};
    Coupon c;
    c.id = "TENOFF";
    c.percentOffBps = 1000;
    TaxRate t;
    t.id = "txr";
    t.rateBps = 500;
    computeTotals(inv, &c, &t, Rounding::HalfEven);
    CHECK_EQ(inv.subtotal, int64_t(12000));
    CHECK_EQ(inv.discount, int64_t(1200));
    CHECK_EQ(inv.tax, int64_t(440));  // 5% of (10000 - 1200)
    CHECK_EQ(inv.total, int64_t(12000 - 1200 + 440));
    CHECK_EQ(inv.couponId, std::string("TENOFF"));
    computeTotals(inv, nullptr, nullptr, Rounding::HalfEven);
    CHECK_EQ(inv.total, int64_t(12000));
    CHECK(inv.couponId.empty());
}

TEST(billing, amount_off_coupon) {
    Coupon c;
    c.id = "FIVE";
    c.amountOff = 500;
    c.currency = "USD";
    CHECK_EQ(c.discountFor(300, "USD"), int64_t(300));
    CHECK_EQ(c.discountFor(3000, "USD"), int64_t(500));
    CHECK_EQ(c.discountFor(3000, "EUR"), int64_t(0));
    c.validate();
    Coupon both = c;
    both.percentOffBps = 100;
    CHECK_THROWS(both.validate());
}

TEST(billing, coupon_durations) {
    Coupon once;
    once.duration = CouponDuration::Once;
    CHECK(couponApplies(once, 0, 0, 0));
    CHECK(!couponApplies(once, 0, 1000, 1));
    Coupon forever;
    forever.duration = CouponDuration::Forever;
    CHECK(couponApplies(forever, 0, 1'000'000'000, 50));
    Coupon rep;
    rep.duration = CouponDuration::Repeating;
    rep.durationInMonths = 3;
    Instant start = Date(2026, 1, 10).atUtc();
    CHECK(couponApplies(rep, start, Date(2026, 2, 10).atUtc(), 1));
    CHECK(!couponApplies(rep, start, Date(2026, 6, 10).atUtc(), 5));
    rep.valid = false;
    CHECK(!couponApplies(rep, start, start, 0));
}

TEST(billing, proration_edges) {
    Instant s = Date(2026, 4, 1).atUtc(), e = Date(2026, 5, 1).atUtc();
    Proration atEnd = prorate(3000, 6000, s, e, e, Rounding::HalfEven);
    CHECK_EQ(atEnd.credit, int64_t(0));
    CHECK_EQ(atEnd.charge, int64_t(0));
    CHECK_EQ(atEnd.periodDays, int64_t(30));
    CHECK_THROWS(prorate(1, 1, e, s, s, Rounding::HalfEven));
    CHECK_THROWS(prorate(1, 1, s, e, e + 1, Rounding::HalfEven));
}

TEST(billing, entity_json) {
    Customer c;
    c.id = "cus_1";
    c.name = "Ada";
    c.creditBalance = 42;
    CHECK_EQ(Customer::fromJson(c.toJson()).toJson().dump(), c.toJson().dump());
    Subscription s;
    s.id = "sub_1";
    s.trialEnd = 12345;
    s.status = SubStatus::PastDue;
    CHECK_EQ(Subscription::fromJson(s.toJson()).toJson().dump(), s.toJson().dump());
    Invoice inv;
    inv.id = "in_1";
    inv.lines.push_back(InvoiceLine{});
    inv.paidAt = 99;
    CHECK_EQ(Invoice::fromJson(inv.toJson()).toJson().dump(), inv.toJson().dump());
    CHECK_THROWS(parseSubStatus("sleeping"));
    CHECK_THROWS(UsageRecord::fromJson(Value::parse(R"({"action":"double"})")));
}
