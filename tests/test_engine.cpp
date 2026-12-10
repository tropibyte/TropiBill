#include <memory>

#include "engine/engine.h"
#include "test.h"

using namespace tbill;
using core::Value;

namespace {

const Instant kStart = Date(2026, 1, 15).atUtc();

std::unique_ptr<BillingEngine> makeEngine(EngineSettings s = {}) { return std::make_unique<BillingEngine>(s, kStart); }

std::string customer(BillingEngine& e, const char* token = "tok_visa", const char* region = "") {
    return e
        .createCustomer(Value::object({{"name", "Ada"},
                                       {"email", "ada@example.com"},
                                       {"currency", "USD"},
                                       {"tax_region", region},
                                       {"time_zone", "America/New_York"},
                                       {"default_payment_token", token}}))
        .id;
}

void monthlyPlan(BillingEngine& e, const char* id = "basic", int64_t amount = 2000, int trialDays = 0) {
    e.createPlan(Value::object({{"id", id}, {"currency", "USD"}, {"unit_amount", amount}, {"trial_period_days", trialDays}}));
}

std::string subscribe(BillingEngine& e, const std::string& cus, const char* plan = "basic", Value extra = Value::object()) {
    Value body = extra;
    body.set("customer", cus);
    body.set("plan", plan);
    return e.createSubscription(body).id;
}

}  // namespace

TEST(engine, subscription_renews_monthly) {
    auto e = makeEngine();
    std::string cus = customer(*e);
    monthlyPlan(*e);
    std::string sub = subscribe(*e, cus);
    Subscription s = e->getSubscription(sub);
    CHECK(s.status == SubStatus::Active);
    CHECK_EQ(formatInstant(s.currentPeriodEnd), std::string("2026-02-15T00:00:00Z"));
    REQUIRE(e->listInvoices(cus).size() == 1);
    Invoice first = e->listInvoices(cus)[0];
    CHECK(first.status == InvoiceStatus::Paid);
    CHECK_EQ(first.number, std::string("TB-000001"));
    CHECK_EQ(first.total, int64_t(2000));
    CHECK_EQ(first.invoiceDate.toString(), std::string("2026-01-14"));  // New York time
    int events = e->advanceTo(Date(2026, 3, 20).atUtc());
    CHECK_EQ(events, 2);
    CHECK_EQ(e->listInvoices(cus).size(), size_t(3));
    s = e->getSubscription(sub);
    CHECK_EQ(formatInstant(s.currentPeriodEnd), std::string("2026-04-15T00:00:00Z"));
    CHECK_EQ(e->ledger().balance(accounts::kCash, "USD"), int64_t(6000));
    CHECK(e->ledger().trialBalance().getBool("balanced"));
    CHECK_THROWS(e->advanceTo(kStart));
}

TEST(engine, trial_converts_to_paid) {
    auto e = makeEngine();
    std::string cus = customer(*e);
    monthlyPlan(*e, "trial", 1500, 10);
    std::string sub = subscribe(*e, cus, "trial");
    CHECK(e->getSubscription(sub).status == SubStatus::Trialing);
    CHECK(e->listInvoices(cus).empty());
    e->advanceTo(Date(2026, 1, 26).atUtc());
    Subscription s = e->getSubscription(sub);
    CHECK(s.status == SubStatus::Active);
    CHECK_EQ(formatInstant(s.currentPeriodStart), std::string("2026-01-25T00:00:00Z"));
    CHECK_EQ(formatInstant(s.currentPeriodEnd), std::string("2026-02-25T00:00:00Z"));
    REQUIRE(e->listInvoices(cus).size() == 1);
    CHECK_EQ(e->listInvoices(cus)[0].amountPaid, int64_t(1500));
}

TEST(engine, cancel_at_period_end) {
    auto e = makeEngine();
    std::string cus = customer(*e);
    monthlyPlan(*e);
    std::string sub = subscribe(*e, cus);
    e->cancelSubscription(sub, true, false);
    CHECK(e->getSubscription(sub).status == SubStatus::Active);
    e->advanceTo(Date(2026, 4, 1).atUtc());
    Subscription s = e->getSubscription(sub);
    CHECK(s.status == SubStatus::Canceled);
    CHECK_EQ(formatInstant(*s.endedAt), std::string("2026-02-15T00:00:00Z"));
    CHECK_EQ(e->listInvoices(cus).size(), size_t(1));
    CHECK_THROWS(e->cancelSubscription(sub, false, false));
}

TEST(engine, dunning_recovers) {
    auto e = makeEngine();
    std::string cus = customer(*e, "tok_fail_2");
    monthlyPlan(*e);
    std::string sub = subscribe(*e, cus);
    Invoice inv = e->listInvoices(cus)[0];
    CHECK(inv.status == InvoiceStatus::Open);
    CHECK(e->getSubscription(sub).status == SubStatus::PastDue);
    CHECK_EQ(formatInstant(*inv.nextPaymentAttempt), std::string("2026-01-16T00:00:00Z"));
    e->advanceTo(Date(2026, 1, 17).atUtc());
    inv = e->getInvoice(inv.id);
    CHECK_EQ(inv.attemptCount, 2);
    CHECK_EQ(formatInstant(*inv.nextPaymentAttempt), std::string("2026-01-19T00:00:00Z"));
    e->advanceTo(Date(2026, 1, 20).atUtc());
    inv = e->getInvoice(inv.id);
    CHECK(inv.status == InvoiceStatus::Paid);
    CHECK_EQ(inv.attemptCount, 3);
    CHECK(e->getSubscription(sub).status == SubStatus::Active);
}

TEST(engine, dunning_exhausted_leave_past_due) {
    EngineSettings settings;
    settings.finalAction = FinalDunningAction::LeavePastDue;
    settings.dunningDays = {1, 2};
    auto e = makeEngine(settings);
    std::string cus = customer(*e, "tok_decline");
    monthlyPlan(*e);
    std::string sub = subscribe(*e, cus);
    e->advanceTo(Date(2026, 1, 25).atUtc());
    Invoice inv = e->listInvoices(cus)[0];
    CHECK(inv.status == InvoiceStatus::Uncollectible);
    CHECK_EQ(inv.attemptCount, 3);
    CHECK(e->getSubscription(sub).status == SubStatus::PastDue);
    CHECK_EQ(e->ledger().balance(accounts::kBadDebt, "USD"), int64_t(2000));
    CHECK_EQ(e->ledger().balance(accounts::kReceivable, "USD"), int64_t(0));
}

TEST(engine, metered_usage_billed_in_arrears) {
    auto e = makeEngine();
    std::string cus = customer(*e);
    e->createPlan(Value::parse(R"({"id":"api","currency":"USD","unit_amount":10,"usage_type":"metered"})"));
    std::string sub = subscribe(*e, cus, "api");
    CHECK(e->listInvoices(cus).empty());
    e->advanceTo(Date(2026, 1, 20).atUtc());
    e->reportUsage(sub, Value::object({{"quantity", 20}, {"idempotency_key", "u1"}}));
    e->reportUsage(sub, Value::object({{"quantity", 20}, {"idempotency_key", "u1"}}));  // duplicate
    e->reportUsage(sub, Value::object({{"quantity", 10}}));
    CHECK_THROWS(e->reportUsage(sub, Value::object({{"quantity", -1}})));
    e->advanceTo(Date(2026, 2, 16).atUtc());
    REQUIRE(e->listInvoices(cus).size() == 1);
    Invoice inv = e->listInvoices(cus)[0];
    CHECK_EQ(inv.total, int64_t(300));
    CHECK(inv.lines[0].kind == LineKind::Usage);
    CHECK_EQ(inv.lines[0].quantity, int64_t(30));
}

TEST(engine, plan_change_invoices_prorations) {
    auto e = makeEngine();
    std::string cus = customer(*e);
    monthlyPlan(*e, "basic", 3100);
    monthlyPlan(*e, "pro", 6200);
    std::string sub = subscribe(*e, cus);
    e->advanceTo(Date(2026, 1, 30).atUtc());
    e->changeSubscription(sub, Value::object({{"plan", "pro"}, {"proration_behavior", "always_invoice"}}));
    std::vector<Invoice> invs = e->listInvoices(cus);
    REQUIRE(invs.size() == 2);
    const Invoice& pr = invs[1];
    REQUIRE(pr.lines.size() == 2);
    CHECK(pr.lines[0].kind == LineKind::Proration);
    CHECK(pr.lines[0].amount < 0);
    CHECK(pr.lines[1].amount > 0);
    CHECK(pr.total > 0);
    CHECK_EQ(e->getSubscription(sub).planId, std::string("pro"));
    CHECK_THROWS(e->changeSubscription(sub, Value::object({{"plan", "missing"}})));
}

TEST(engine, pending_prorations_ride_on_next_invoice) {
    auto e = makeEngine();
    std::string cus = customer(*e);
    monthlyPlan(*e, "basic", 3100);
    std::string sub = subscribe(*e, cus);
    e->advanceTo(Date(2026, 2, 1).atUtc());
    e->changeSubscription(sub, Value::object({{"quantity", 2}}));
    CHECK_EQ(e->pendingLines(sub).size(), size_t(2));
    CHECK_EQ(e->getSubscription(sub).quantity, int64_t(2));
    e->advanceTo(Date(2026, 2, 16).atUtc());
    CHECK(e->pendingLines(sub).empty());
    Invoice inv = e->listInvoices(cus).back();
    CHECK_EQ(inv.lines.size(), size_t(3));
    CHECK_EQ(inv.lines[0].amount, int64_t(6200));
}

TEST(engine, pause_and_resume) {
    auto e = makeEngine();
    std::string cus = customer(*e);
    monthlyPlan(*e);
    std::string sub = subscribe(*e, cus);
    e->pauseSubscription(sub);
    e->advanceTo(Date(2026, 3, 1).atUtc());
    CHECK_EQ(e->listInvoices(cus).size(), size_t(1));
    e->resumeSubscription(sub);
    e->advanceTo(Date(2026, 3, 16).atUtc());
    CHECK_EQ(e->listInvoices(cus).size(), size_t(2));
    CHECK_THROWS(e->resumeSubscription(sub));
}

TEST(engine, coupon_once_and_tax) {
    auto e = makeEngine();
    std::string cus = customer(*e, "tok_visa", "US-GA");
    monthlyPlan(*e, "basic", 10000);
    e->createCoupon(Value::parse(R"({"id":"HALF","percent_off":50,"duration":"once"})"));
    e->createTaxRate(Value::parse(R"({"id":"ga","region":"US-GA","percentage":8,"display_name":"GA sales tax"})"));
    std::string sub = subscribe(*e, cus, "basic", Value::object({{"coupon", "HALF"}}));
    Invoice first = e->listInvoices(cus)[0];
    CHECK_EQ(first.discount, int64_t(5000));
    CHECK_EQ(first.tax, int64_t(400));
    CHECK_EQ(first.total, int64_t(5400));
    e->advanceTo(Date(2026, 2, 16).atUtc());
    Invoice second = e->listInvoices(cus)[1];
    CHECK_EQ(second.discount, int64_t(0));
    CHECK_EQ(second.total, int64_t(10800));
    CHECK_EQ(e->getCoupon("HALF").timesRedeemed, 1);
    CHECK_EQ(e->ledger().balance(accounts::kTaxPayable, "USD"), int64_t(-1200));
}

TEST(engine, tax_rate_fallbacks) {
    auto e = makeEngine();
    e->createTaxRate(Value::parse(R"({"id":"de","region":"DE","percentage":19})"));
    e->createTaxRate(Value::parse(R"({"id":"any","region":"*","percentage":1})"));
    CHECK_EQ(e->taxRateFor("DE")->id, std::string("de"));
    CHECK_EQ(e->taxRateFor("DE-BY")->id, std::string("de"));
    CHECK_EQ(e->taxRateFor("FR")->id, std::string("any"));
}

TEST(engine, one_off_invoice_void_and_refund) {
    auto e = makeEngine();
    std::string cus = customer(*e, "tok_decline");
    Invoice inv = e->createInvoice(Value::parse(std::string(R"({"customer":")") + cus +
                                                R"(","lines":[{"description":"Setup","amount":"25.00"}]})"));
    CHECK(inv.status == InvoiceStatus::Open);
    CHECK_EQ(inv.amountDue, int64_t(2500));
    Invoice voided = e->voidInvoice(inv.id);
    CHECK(voided.status == InvoiceStatus::Void);
    CHECK_EQ(e->ledger().balance(accounts::kReceivable, "USD"), int64_t(0));
    CHECK_THROWS(e->voidInvoice(inv.id));

    Invoice paid = e->createInvoice(Value::parse(std::string(R"({"customer":")") + cus +
                                                 R"(","lines":[{"description":"Consulting","amount":4000}]})"));
    paid = e->payInvoice(paid.id, "tok_visa", "pay-1");
    CHECK(paid.status == InvoiceStatus::Paid);
    std::vector<Payment> pays = e->payments().forInvoice(paid.id);
    Payment ok;
    for (const Payment& p : pays)
        if (p.succeeded()) ok = p;
    REQUIRE(!ok.id.empty());
    e->refundPayment(ok.id, 1000);
    CHECK_EQ(e->getInvoice(paid.id).amountRefunded, int64_t(1000));
    CHECK_EQ(e->ledger().balance(accounts::kRefunds, "USD"), int64_t(1000));
    CHECK_EQ(e->ledger().balance(accounts::kCash, "USD"), int64_t(3000));
}

TEST(engine, credit_adjustments) {
    auto e = makeEngine();
    std::string cus = customer(*e);
    CHECK_EQ(e->adjustCredit(cus, 500, "goodwill").creditBalance, int64_t(500));
    CHECK_EQ(e->ledger().balance(accounts::kCustomerCredit, "USD"), int64_t(-500));
    CHECK_THROWS(e->adjustCredit(cus, -600, "too much"));
    CHECK_EQ(e->adjustCredit(cus, -500, "remove").creditBalance, int64_t(0));
}

TEST(engine, validation_errors) {
    auto e = makeEngine();
    CHECK_THROWS(e->createCustomer(Value::object({{"currency", "XYZ"}})));
    CHECK_THROWS(e->createCustomer(Value::object({{"time_zone", "Nowhere/Land"}})));
    std::string cus = customer(*e);
    e->createPlan(Value::parse(R"({"id":"eur","currency":"EUR","unit_amount":100})"));
    CHECK_THROWS(subscribe(*e, cus, "eur"));
    CHECK_THROWS(e->createPlan(Value::parse(R"({"id":"eur","currency":"EUR","unit_amount":100})")));
    CHECK_THROWS(e->getSubscription("sub_missing"));
}

TEST(engine, mrr_report) {
    auto e = makeEngine();
    std::string cus = customer(*e);
    monthlyPlan(*e, "basic", 2000);
    e->createPlan(Value::parse(R"({"id":"yearly","currency":"USD","unit_amount":24000,"interval":"year"})"));
    subscribe(*e, cus, "basic", Value::object({{"quantity", 2}}));
    subscribe(*e, cus, "yearly");
    Value mrr = e->mrrReport();
    CHECK_EQ(mrr.getInt("active_subscriptions"), int64_t(2));
    CHECK_EQ(mrr.at("total").getInt("amount"), int64_t(6000));
}

TEST(engine, snapshot_round_trip) {
    auto e = makeEngine();
    std::string cus = customer(*e);
    monthlyPlan(*e);
    std::string sub = subscribe(*e, cus);
    e->advanceTo(Date(2026, 2, 20).atUtc());
    Value snap = e->snapshot();
    BillingEngine copy;
    copy.restore(snap);
    CHECK_EQ(copy.snapshot().dump(), snap.dump());
    CHECK_EQ(copy.now(), e->now());
    copy.advanceTo(Date(2026, 3, 16).atUtc());
    CHECK_EQ(copy.listInvoices(cus).size(), size_t(3));
    CHECK_EQ(copy.listInvoices(cus).back().number, std::string("TB-000003"));
}
