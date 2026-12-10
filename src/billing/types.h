// Billing entities: customers, coupons, tax rates, subscriptions, invoices
// and usage records.
#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "catalog/plan.h"
#include "core/json.h"
#include "money/money.h"
#include "time/date.h"

namespace tbill {

struct Customer {
    std::string id;
    std::string name;
    std::string email;
    std::string currency = "USD";
    std::string taxRegion;           // e.g. "US-GA", "GB", "DE"
    std::string timeZone = "UTC";
    int64_t creditBalance = 0;       // minor units the customer can spend on future invoices
    std::string defaultPaymentToken; // simulated card token
    core::Value metadata = core::Value::object();
    Instant createdAt = 0;

    core::Value toJson() const;
    static Customer fromJson(const core::Value& v);
};

enum class CouponDuration { Once, Repeating, Forever };
const char* couponDurationName(CouponDuration d);
CouponDuration parseCouponDuration(const std::string& s);

struct Coupon {
    std::string id;
    std::string name;
    int64_t percentOffBps = 0;  // 2500 = 25%
    int64_t amountOff = 0;      // minor units, in `currency`
    std::string currency;
    CouponDuration duration = CouponDuration::Once;
    int durationInMonths = 0;
    int maxRedemptions = 0;     // 0 = unlimited
    int timesRedeemed = 0;
    bool valid = true;

    void validate() const;
    // Discount (positive) for an amount in minor units.
    int64_t discountFor(int64_t amount, const std::string& amountCurrency) const;
    core::Value toJson() const;
    static Coupon fromJson(const core::Value& v);
};

struct TaxRate {
    std::string id;
    std::string displayName;
    std::string region;   // matches Customer::taxRegion; "*" matches every region
    int64_t rateBps = 0;  // 2000 = 20%
    bool inclusive = false;
    bool active = true;

    core::Value toJson() const;
    static TaxRate fromJson(const core::Value& v);
};

enum class SubStatus { Trialing, Active, PastDue, Canceled, Paused, Incomplete };
const char* subStatusName(SubStatus s);
SubStatus parseSubStatus(const std::string& s);

struct Subscription {
    std::string id;
    std::string customerId;
    std::string planId;
    int64_t quantity = 1;
    SubStatus status = SubStatus::Active;
    Instant startedAt = 0;
    Instant billingAnchor = 0;    // start of the first billed period
    int anchorDay = 1;            // day of month periods renew on
    int periodIndex = 0;          // periods elapsed since the anchor
    Instant currentPeriodStart = 0;
    Instant currentPeriodEnd = 0;
    std::optional<Instant> trialEnd;
    bool cancelAtPeriodEnd = false;
    std::optional<Instant> canceledAt;
    std::optional<Instant> endedAt;
    std::optional<Instant> pausedAt;
    std::string couponId;
    std::optional<Instant> discountStart;
    std::string latestInvoiceId;
    core::Value metadata = core::Value::object();

    bool isLive() const { return status != SubStatus::Canceled; }
    core::Value toJson() const;
    static Subscription fromJson(const core::Value& v);
};

enum class InvoiceStatus { Draft, Open, Paid, Void, Uncollectible };
const char* invoiceStatusName(InvoiceStatus s);
InvoiceStatus parseInvoiceStatus(const std::string& s);

enum class LineKind { Subscription, Proration, Usage, Adjustment };
const char* lineKindName(LineKind k);
LineKind parseLineKind(const std::string& s);

struct InvoiceLine {
    LineKind kind = LineKind::Subscription;
    std::string description;
    std::string planId;
    int64_t quantity = 1;
    int64_t amount = 0;  // minor units, negative for credits
    Instant periodStart = 0;
    Instant periodEnd = 0;
    bool discountable = true;
    bool taxable = true;

    core::Value toJson(const std::string& currency) const;
    static InvoiceLine fromJson(const core::Value& v);
};

struct Invoice {
    std::string id;
    std::string number;  // assigned when finalized
    std::string customerId;
    std::string subscriptionId;
    std::string currency = "USD";
    InvoiceStatus status = InvoiceStatus::Draft;
    std::vector<InvoiceLine> lines;
    int64_t subtotal = 0;
    int64_t discount = 0;
    int64_t tax = 0;
    int64_t total = 0;
    int64_t creditApplied = 0;
    int64_t amountDue = 0;
    int64_t amountPaid = 0;
    int64_t amountRefunded = 0;
    std::string couponId;
    std::string taxRateId;
    int64_t taxRateBps = 0;
    bool taxInclusive = false;
    Instant periodStart = 0;
    Instant periodEnd = 0;
    Instant createdAt = 0;
    std::optional<Instant> finalizedAt;
    std::optional<Instant> paidAt;
    Date invoiceDate;  // in the customer's time zone
    Date dueDate;
    int attemptCount = 0;
    std::optional<Instant> nextPaymentAttempt;

    int64_t amountRemaining() const { return amountDue - amountPaid; }
    core::Value toJson() const;
    static Invoice fromJson(const core::Value& v);
};

enum class UsageAction { Increment, Set };

struct UsageRecord {
    std::string id;
    std::string subscriptionId;
    int64_t quantity = 0;
    Instant timestamp = 0;
    UsageAction action = UsageAction::Increment;
    std::string idempotencyKey;

    core::Value toJson() const;
    static UsageRecord fromJson(const core::Value& v);
};

// Optional helpers for JSON fields.
core::Value optInstant(const std::optional<Instant>& t);
std::optional<Instant> readOptInstant(const core::Value& v, const char* key);

}  // namespace tbill
