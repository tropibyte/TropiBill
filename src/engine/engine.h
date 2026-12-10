// BillingEngine: the state of a TropiBill instance and the operations on it.
//
// All public methods are thread-safe. Time comes from the engine clock,
// which only moves when advanceTo() is called (the daemon advances it from
// the wall clock; tests and the API move it explicitly).
#pragma once

#include <map>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

#include "billing/calc.h"
#include "billing/types.h"
#include "catalog/plan.h"
#include "core/json.h"
#include "ledger/ledger.h"
#include "money/fx.h"
#include "payments/payments.h"
#include "time/timezone.h"

namespace tbill {

enum class FinalDunningAction { Cancel, LeavePastDue };

struct EngineSettings {
    Rounding rounding = Rounding::HalfEven;
    // Days to wait after each failed attempt before retrying. After the last
    // retry fails the invoice becomes uncollectible.
    std::vector<int> dunningDays{1, 3, 5, 7};
    FinalDunningAction finalAction = FinalDunningAction::Cancel;
    int daysUntilDue = 0;
    std::string invoicePrefix = "TB";
    std::string reportingCurrency = "USD";

    core::Value toJson() const;
    static EngineSettings fromJson(const core::Value& v);
};

enum class ProrationBehavior { CreateProrations, None, AlwaysInvoice };
ProrationBehavior parseProrationBehavior(const std::string& s);

class BillingEngine {
public:
    explicit BillingEngine(EngineSettings settings = {}, Instant start = 0);

    // ----- clock
    Instant now() const;
    // Processes every renewal, trial end and payment retry due up to `t`
    // in time order, then recognizes revenue. Returns the number of events.
    int advanceTo(Instant t);

    // ----- customers
    Customer createCustomer(const core::Value& body);
    Customer updateCustomer(const std::string& id, const core::Value& body);
    Customer getCustomer(const std::string& id) const;
    std::vector<Customer> listCustomers() const;
    // Grants (positive) or removes (negative) customer credit.
    Customer adjustCredit(const std::string& id, int64_t amount, const std::string& memo);

    // ----- catalog
    Plan createPlan(const core::Value& body);
    Plan getPlan(const std::string& id) const;
    std::vector<Plan> listPlans() const;
    Plan archivePlan(const std::string& id);
    Coupon createCoupon(const core::Value& body);
    Coupon getCoupon(const std::string& id) const;
    std::vector<Coupon> listCoupons() const;
    TaxRate createTaxRate(const core::Value& body);
    std::vector<TaxRate> listTaxRates() const;
    std::optional<TaxRate> taxRateFor(const std::string& region) const;
    FxTable& fx() { return fx_; }

    // ----- subscriptions
    Subscription createSubscription(const core::Value& body);
    Subscription getSubscription(const std::string& id) const;
    std::vector<Subscription> listSubscriptions(const std::string& customerId = {}) const;
    Subscription changeSubscription(const std::string& id, const core::Value& body);
    Subscription cancelSubscription(const std::string& id, bool atPeriodEnd, bool prorate);
    Subscription pauseSubscription(const std::string& id);
    Subscription resumeSubscription(const std::string& id);
    UsageRecord reportUsage(const std::string& subscriptionId, const core::Value& body);
    std::vector<UsageRecord> usageFor(const std::string& subscriptionId) const;
    std::vector<InvoiceLine> pendingLines(const std::string& subscriptionId) const;

    // ----- invoices and payments
    Invoice getInvoice(const std::string& id) const;
    std::vector<Invoice> listInvoices(const std::string& customerId = {}, const std::string& status = {}) const;
    // Creates and finalizes a one-off invoice from {"customer", "lines": [{description, amount}]}.
    Invoice createInvoice(const core::Value& body);
    Invoice payInvoice(const std::string& id, const std::string& token, const std::string& idempotencyKey);
    Invoice voidInvoice(const std::string& id);
    Payment refundPayment(const std::string& paymentId, int64_t amount);

    // ----- ledger and reports
    Ledger& ledger() { return ledger_; }
    PaymentService& payments() { return payments_; }
    Gateway& gateway() { return gateway_; }
    core::Value mrrReport() const;
    const EngineSettings& settings() const { return settings_; }

    // ----- persistence
    core::Value snapshot() const;
    void restore(const core::Value& snapshot);

private:
    using Lock = std::lock_guard<std::recursive_mutex>;

    std::string nextId(const char* prefix);
    Customer& customerRef(const std::string& id);
    Subscription& subscriptionRef(const std::string& id);
    Invoice& invoiceRef(const std::string& id);
    const Plan& planRef(const std::string& id) const;
    const TimeZone& zoneFor(const Customer& c) const;

    // End of billing period `k` counted from the subscription's anchor.
    Instant periodEndFor(const Subscription& s, const Plan& p, int k) const;
    void renew(Subscription& s);
    Invoice& buildInvoice(const Subscription* sub, const std::string& customerId, Instant periodStart,
                          Instant periodEnd, std::vector<InvoiceLine> lines);
    void finalizeInvoice(Invoice& inv, const Coupon* coupon);
    void postInvoiceEntries(const Invoice& inv);
    void attemptPayment(Invoice& inv, const std::string& tokenOverride, const std::string& idempotencyKey);
    void onFinalFailure(Invoice& inv);
    const Coupon* couponFor(const Subscription& s, Instant periodStart) const;
    std::optional<Instant> nextEventTime() const;

    mutable std::recursive_mutex mu_;
    EngineSettings settings_;
    Instant now_;
    uint64_t seq_ = 1;
    uint64_t invoiceNumber_ = 1;

    std::map<std::string, Customer> customers_;
    std::map<std::string, Plan> plans_;
    std::map<std::string, Coupon> coupons_;
    std::map<std::string, TaxRate> taxRates_;
    std::map<std::string, Subscription> subscriptions_;
    std::map<std::string, Invoice> invoices_;
    std::map<std::string, std::vector<UsageRecord>> usage_;
    std::map<std::string, std::vector<InvoiceLine>> pending_;

    FxTable fx_;
    Ledger ledger_;
    Gateway gateway_;
    PaymentService payments_{gateway_};
};

}  // namespace tbill
