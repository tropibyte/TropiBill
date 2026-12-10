#include "payments/payments.h"
#include "test.h"

using namespace tbill;

static ChargeRequest req(const char* token, int64_t amount, const char* key = "") {
    ChargeRequest r;
    r.invoiceId = "in_1";
    r.customerId = "cus_1";
    r.token = token;
    r.amount = amount;
    r.currency = "USD";
    r.idempotencyKey = key;
    return r;
}

TEST(payments, gateway_outcomes) {
    Gateway g;
    CHECK(g.charge("tok_visa", 100, "USD").outcome == ChargeOutcome::Succeeded);
    CHECK(g.charge("tok_decline", 100, "USD").outcome == ChargeOutcome::Declined);
    CHECK(g.charge("tok_insufficient", 100, "USD").outcome == ChargeOutcome::InsufficientFunds);
    CHECK(g.charge("tok_expired", 100, "USD").outcome == ChargeOutcome::ExpiredCard);
    CHECK(g.charge("tok_bogus", 100, "USD").outcome == ChargeOutcome::Declined);
    CHECK(g.charge("tok_fail_2", 100, "USD").outcome == ChargeOutcome::Declined);
    CHECK(g.charge("tok_fail_2", 100, "USD").outcome == ChargeOutcome::Declined);
    CHECK(g.charge("tok_fail_2", 100, "USD").outcome == ChargeOutcome::Succeeded);
    CHECK_EQ(g.captures().size(), size_t(2));
    CHECK_EQ(g.capturedTotal("USD"), int64_t(200));
    CHECK(g.charge("tok_visa", 0, "USD").outcome == ChargeOutcome::ProcessingError);
}

TEST(payments, charge_and_refund) {
    Gateway g;
    PaymentService ps(g);
    Payment p = ps.charge(req("tok_visa", 5000), 10);
    CHECK(p.succeeded());
    CHECK(!p.gatewayReference.empty());
    Payment r1 = ps.refund(p.id, 2000, 20);
    CHECK(r1.status == PaymentStatus::PartiallyRefunded);
    Payment r2 = ps.refund(p.id, 0, 30);
    CHECK(r2.status == PaymentStatus::Refunded);
    CHECK_EQ(r2.amountRefunded, int64_t(5000));
    CHECK_THROWS(ps.refund(p.id, 1, 40));
    CHECK_EQ(g.capturedTotal("USD"), int64_t(0));
    Payment f = ps.charge(req("tok_decline", 100), 50);
    CHECK(!f.succeeded());
    CHECK_EQ(f.failureCode, std::string("card_declined"));
    CHECK_THROWS(ps.refund(f.id, 1, 60));
    CHECK_THROWS(ps.get("pay_nope"));
    CHECK_EQ(ps.forInvoice("in_1").size(), size_t(2));
}

TEST(payments, idempotent_success) {
    Gateway g;
    PaymentService ps(g);
    Payment a = ps.charge(req("tok_visa", 700, "key-1"), 1);
    Payment b = ps.charge(req("tok_visa", 700, "key-1"), 2);
    CHECK_EQ(a.id, b.id);
    CHECK_EQ(g.captures().size(), size_t(1));
    CHECK_THROWS(ps.charge(req("tok_visa", 800, "key-1"), 3));
    PaymentService copy(g);
    copy.loadJson(ps.toJson());
    CHECK_EQ(copy.get(a.id).amount, int64_t(700));
}
