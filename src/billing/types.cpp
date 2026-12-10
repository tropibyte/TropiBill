#include "billing/types.h"

#include <stdexcept>

#include "core/strings.h"

namespace tbill {

using core::Value;

Value optInstant(const std::optional<Instant>& t) { return t ? Value(formatInstant(*t)) : Value(); }

std::optional<Instant> readOptInstant(const Value& v, const char* key) {
    const Value* f = v.find(key);
    if (!f || f->isNull()) return std::nullopt;
    if (f->isNumber()) return f->asInt();
    return parseInstant(f->asString());
}

static Instant readInstant(const Value& v, const char* key) { return readOptInstant(v, key).value_or(0); }

// ------------------------------------------------------------------ Customer

Value Customer::toJson() const {
    Value v = Value::object();
    v.set("id", id);
    v.set("object", "customer");
    v.set("name", name);
    v.set("email", email);
    v.set("currency", currency);
    v.set("tax_region", taxRegion);
    v.set("time_zone", timeZone);
    v.set("credit_balance", creditBalance);
    v.set("default_payment_token", defaultPaymentToken);
    v.set("metadata", metadata);
    v.set("created", formatInstant(createdAt));
    return v;
}

Customer Customer::fromJson(const Value& v) {
    Customer c;
    c.id = v.getString("id");
    c.name = v.getString("name");
    c.email = v.getString("email");
    c.currency = core::toUpper(v.getString("currency", "USD"));
    c.taxRegion = core::toUpper(v.getString("tax_region"));
    c.timeZone = v.getString("time_zone", "UTC");
    c.creditBalance = v.getInt("credit_balance", 0);
    c.defaultPaymentToken = v.getString("default_payment_token");
    if (const Value* m = v.find("metadata"); m && m->isObject()) c.metadata = *m;
    c.createdAt = readInstant(v, "created");
    return c;
}

// -------------------------------------------------------------------- Coupon

const char* couponDurationName(CouponDuration d) {
    switch (d) {
        case CouponDuration::Once: return "once";
        case CouponDuration::Repeating: return "repeating";
        case CouponDuration::Forever: return "forever";
    }
    return "once";
}

CouponDuration parseCouponDuration(const std::string& s) {
    std::string n = core::toLower(s);
    if (n.empty() || n == "once") return CouponDuration::Once;
    if (n == "repeating") return CouponDuration::Repeating;
    if (n == "forever") return CouponDuration::Forever;
    throw std::invalid_argument("unknown coupon duration '" + s + "'");
}

void Coupon::validate() const {
    if (id.empty()) throw std::invalid_argument("coupon id is required");
    if ((percentOffBps > 0) == (amountOff > 0))
        throw std::invalid_argument("a coupon needs exactly one of percent_off or amount_off");
    if (percentOffBps > 10000) throw std::invalid_argument("percent_off must be at most 100");
    if (amountOff > 0) (void)tbill::currency(currency);
    if (duration == CouponDuration::Repeating && durationInMonths < 1)
        throw std::invalid_argument("repeating coupons need duration_in_months >= 1");
}

int64_t Coupon::discountFor(int64_t amount, const std::string& amountCurrency) const {
    if (amount <= 0) return 0;
    if (percentOffBps > 0) return mulDiv(amount, percentOffBps, 10000, Rounding::HalfEven);
    if (core::toUpper(currency) != amountCurrency) return 0;
    return std::min(amount, amountOff);
}

Value Coupon::toJson() const {
    Value v = Value::object();
    v.set("id", id);
    v.set("object", "coupon");
    v.set("name", name);
    v.set("percent_off", percentOffBps > 0 ? Value(static_cast<double>(percentOffBps) / 100.0) : Value());
    v.set("amount_off", amountOff > 0 ? Value(amountOff) : Value());
    v.set("currency", currency.empty() ? Value() : Value(currency));
    v.set("duration", couponDurationName(duration));
    v.set("duration_in_months", durationInMonths > 0 ? Value(durationInMonths) : Value());
    v.set("max_redemptions", maxRedemptions);
    v.set("times_redeemed", timesRedeemed);
    v.set("valid", valid);
    return v;
}

Coupon Coupon::fromJson(const Value& v) {
    Coupon c;
    c.id = v.getString("id");
    c.name = v.getString("name");
    if (const Value* p = v.find("percent_off"); p && p->isNumber())
        c.percentOffBps = static_cast<int64_t>(p->asNumber() * 100.0 + 0.5);
    if (const Value* a = v.find("amount_off"); a && a->isNumber()) c.amountOff = a->asInt();
    c.currency = core::toUpper(v.getString("currency"));
    c.duration = parseCouponDuration(v.getString("duration", "once"));
    c.durationInMonths = static_cast<int>(v.getInt("duration_in_months", 0));
    c.maxRedemptions = static_cast<int>(v.getInt("max_redemptions", 0));
    c.timesRedeemed = static_cast<int>(v.getInt("times_redeemed", 0));
    c.valid = v.getBool("valid", true);
    return c;
}

// ------------------------------------------------------------------- TaxRate

Value TaxRate::toJson() const {
    Value v = Value::object();
    v.set("id", id);
    v.set("object", "tax_rate");
    v.set("display_name", displayName);
    v.set("region", region);
    v.set("percentage", static_cast<double>(rateBps) / 100.0);
    v.set("inclusive", inclusive);
    v.set("active", active);
    return v;
}

TaxRate TaxRate::fromJson(const Value& v) {
    TaxRate t;
    t.id = v.getString("id");
    t.displayName = v.getString("display_name", "Tax");
    t.region = core::toUpper(v.getString("region", "*"));
    double pct = v.getNumber("percentage", 0);
    if (pct < 0 || pct > 100) throw std::invalid_argument("percentage must be 0..100");
    t.rateBps = static_cast<int64_t>(pct * 100.0 + 0.5);
    t.inclusive = v.getBool("inclusive", false);
    t.active = v.getBool("active", true);
    return t;
}

// -------------------------------------------------------------- Subscription

const char* subStatusName(SubStatus s) {
    switch (s) {
        case SubStatus::Trialing: return "trialing";
        case SubStatus::Active: return "active";
        case SubStatus::PastDue: return "past_due";
        case SubStatus::Canceled: return "canceled";
        case SubStatus::Paused: return "paused";
        case SubStatus::Incomplete: return "incomplete";
    }
    return "active";
}

SubStatus parseSubStatus(const std::string& s) {
    for (SubStatus st : {SubStatus::Trialing, SubStatus::Active, SubStatus::PastDue, SubStatus::Canceled,
                         SubStatus::Paused, SubStatus::Incomplete})
        if (s == subStatusName(st)) return st;
    throw std::invalid_argument("unknown subscription status '" + s + "'");
}

Value Subscription::toJson() const {
    Value v = Value::object();
    v.set("id", id);
    v.set("object", "subscription");
    v.set("customer", customerId);
    v.set("plan", planId);
    v.set("quantity", quantity);
    v.set("status", subStatusName(status));
    v.set("start_date", formatInstant(startedAt));
    v.set("billing_cycle_anchor", formatInstant(billingAnchor));
    v.set("anchor_day", anchorDay);
    v.set("period_index", periodIndex);
    v.set("current_period_start", formatInstant(currentPeriodStart));
    v.set("current_period_end", formatInstant(currentPeriodEnd));
    v.set("trial_end", optInstant(trialEnd));
    v.set("cancel_at_period_end", cancelAtPeriodEnd);
    v.set("canceled_at", optInstant(canceledAt));
    v.set("ended_at", optInstant(endedAt));
    v.set("paused_at", optInstant(pausedAt));
    v.set("coupon", couponId.empty() ? Value() : Value(couponId));
    v.set("discount_start", optInstant(discountStart));
    v.set("latest_invoice", latestInvoiceId.empty() ? Value() : Value(latestInvoiceId));
    v.set("metadata", metadata);
    return v;
}

Subscription Subscription::fromJson(const Value& v) {
    Subscription s;
    s.id = v.getString("id");
    s.customerId = v.getString("customer");
    s.planId = v.getString("plan");
    s.quantity = v.getInt("quantity", 1);
    s.status = parseSubStatus(v.getString("status", "active"));
    s.startedAt = readInstant(v, "start_date");
    s.billingAnchor = readInstant(v, "billing_cycle_anchor");
    s.anchorDay = static_cast<int>(v.getInt("anchor_day", 1));
    s.periodIndex = static_cast<int>(v.getInt("period_index", 0));
    s.currentPeriodStart = readInstant(v, "current_period_start");
    s.currentPeriodEnd = readInstant(v, "current_period_end");
    s.trialEnd = readOptInstant(v, "trial_end");
    s.cancelAtPeriodEnd = v.getBool("cancel_at_period_end", false);
    s.canceledAt = readOptInstant(v, "canceled_at");
    s.endedAt = readOptInstant(v, "ended_at");
    s.pausedAt = readOptInstant(v, "paused_at");
    s.couponId = v.getString("coupon");
    s.discountStart = readOptInstant(v, "discount_start");
    s.latestInvoiceId = v.getString("latest_invoice");
    if (const Value* m = v.find("metadata"); m && m->isObject()) s.metadata = *m;
    return s;
}

// ------------------------------------------------------------------- Invoice

const char* invoiceStatusName(InvoiceStatus s) {
    switch (s) {
        case InvoiceStatus::Draft: return "draft";
        case InvoiceStatus::Open: return "open";
        case InvoiceStatus::Paid: return "paid";
        case InvoiceStatus::Void: return "void";
        case InvoiceStatus::Uncollectible: return "uncollectible";
    }
    return "draft";
}

InvoiceStatus parseInvoiceStatus(const std::string& s) {
    for (InvoiceStatus st : {InvoiceStatus::Draft, InvoiceStatus::Open, InvoiceStatus::Paid, InvoiceStatus::Void,
                             InvoiceStatus::Uncollectible})
        if (s == invoiceStatusName(st)) return st;
    throw std::invalid_argument("unknown invoice status '" + s + "'");
}

const char* lineKindName(LineKind k) {
    switch (k) {
        case LineKind::Subscription: return "subscription";
        case LineKind::Proration: return "proration";
        case LineKind::Usage: return "usage";
        case LineKind::Adjustment: return "adjustment";
    }
    return "subscription";
}

LineKind parseLineKind(const std::string& s) {
    for (LineKind k : {LineKind::Subscription, LineKind::Proration, LineKind::Usage, LineKind::Adjustment})
        if (s == lineKindName(k)) return k;
    throw std::invalid_argument("unknown line type '" + s + "'");
}

Value InvoiceLine::toJson(const std::string& currency) const {
    Value v = Value::object();
    v.set("type", lineKindName(kind));
    v.set("description", description);
    v.set("plan", planId.empty() ? Value() : Value(planId));
    v.set("quantity", quantity);
    v.set("amount", amount);
    v.set("amount_display", Money(amount, currency).display());
    v.set("period_start", formatInstant(periodStart));
    v.set("period_end", formatInstant(periodEnd));
    v.set("discountable", discountable);
    v.set("taxable", taxable);
    return v;
}

InvoiceLine InvoiceLine::fromJson(const Value& v) {
    InvoiceLine l;
    l.kind = parseLineKind(v.getString("type", "subscription"));
    l.description = v.getString("description");
    l.planId = v.getString("plan");
    l.quantity = v.getInt("quantity", 1);
    l.amount = v.getInt("amount", 0);
    l.periodStart = readInstant(v, "period_start");
    l.periodEnd = readInstant(v, "period_end");
    l.discountable = v.getBool("discountable", true);
    l.taxable = v.getBool("taxable", true);
    return l;
}

Value Invoice::toJson() const {
    Value v = Value::object();
    v.set("id", id);
    v.set("object", "invoice");
    v.set("number", number.empty() ? Value() : Value(number));
    v.set("customer", customerId);
    v.set("subscription", subscriptionId.empty() ? Value() : Value(subscriptionId));
    v.set("currency", currency);
    v.set("status", invoiceStatusName(status));
    Value lv = Value::array();
    for (const InvoiceLine& l : lines) lv.push(l.toJson(currency));
    v.set("lines", lv);
    v.set("subtotal", subtotal);
    v.set("discount", discount);
    v.set("tax", tax);
    v.set("total", total);
    v.set("credit_applied", creditApplied);
    v.set("amount_due", amountDue);
    v.set("amount_paid", amountPaid);
    v.set("amount_refunded", amountRefunded);
    v.set("amount_remaining", amountRemaining());
    v.set("total_display", Money(total, currency).display());
    v.set("coupon", couponId.empty() ? Value() : Value(couponId));
    v.set("tax_rate", taxRateId.empty() ? Value() : Value(taxRateId));
    v.set("tax_rate_bps", taxRateBps);
    v.set("tax_inclusive", taxInclusive);
    v.set("period_start", formatInstant(periodStart));
    v.set("period_end", formatInstant(periodEnd));
    v.set("created", formatInstant(createdAt));
    v.set("finalized_at", optInstant(finalizedAt));
    v.set("paid_at", optInstant(paidAt));
    v.set("invoice_date", invoiceDate.toString());
    v.set("due_date", dueDate.toString());
    v.set("attempt_count", attemptCount);
    v.set("next_payment_attempt", optInstant(nextPaymentAttempt));
    return v;
}

Invoice Invoice::fromJson(const Value& v) {
    Invoice inv;
    inv.id = v.getString("id");
    inv.number = v.getString("number");
    inv.customerId = v.getString("customer");
    inv.subscriptionId = v.getString("subscription");
    inv.currency = v.getString("currency", "USD");
    inv.status = parseInvoiceStatus(v.getString("status", "draft"));
    if (const Value* lv = v.find("lines"))
        for (const Value& l : lv->asArray()) inv.lines.push_back(InvoiceLine::fromJson(l));
    inv.subtotal = v.getInt("subtotal");
    inv.discount = v.getInt("discount");
    inv.tax = v.getInt("tax");
    inv.total = v.getInt("total");
    inv.creditApplied = v.getInt("credit_applied");
    inv.amountDue = v.getInt("amount_due");
    inv.amountPaid = v.getInt("amount_paid");
    inv.amountRefunded = v.getInt("amount_refunded");
    inv.couponId = v.getString("coupon");
    inv.taxRateId = v.getString("tax_rate");
    inv.taxRateBps = v.getInt("tax_rate_bps");
    inv.taxInclusive = v.getBool("tax_inclusive");
    inv.periodStart = readInstant(v, "period_start");
    inv.periodEnd = readInstant(v, "period_end");
    inv.createdAt = readInstant(v, "created");
    inv.finalizedAt = readOptInstant(v, "finalized_at");
    inv.paidAt = readOptInstant(v, "paid_at");
    inv.invoiceDate = Date::parse(v.getString("invoice_date", "1970-01-01"));
    inv.dueDate = Date::parse(v.getString("due_date", "1970-01-01"));
    inv.attemptCount = static_cast<int>(v.getInt("attempt_count"));
    inv.nextPaymentAttempt = readOptInstant(v, "next_payment_attempt");
    return inv;
}

// --------------------------------------------------------------------- Usage

Value UsageRecord::toJson() const {
    Value v = Value::object();
    v.set("id", id);
    v.set("object", "usage_record");
    v.set("subscription", subscriptionId);
    v.set("quantity", quantity);
    v.set("timestamp", formatInstant(timestamp));
    v.set("action", action == UsageAction::Set ? "set" : "increment");
    v.set("idempotency_key", idempotencyKey.empty() ? Value() : Value(idempotencyKey));
    return v;
}

UsageRecord UsageRecord::fromJson(const Value& v) {
    UsageRecord u;
    u.id = v.getString("id");
    u.subscriptionId = v.getString("subscription");
    u.quantity = v.getInt("quantity");
    u.timestamp = readInstant(v, "timestamp");
    std::string action = v.getString("action", "increment");
    if (action != "increment" && action != "set") throw std::invalid_argument("action must be increment or set");
    u.action = action == "set" ? UsageAction::Set : UsageAction::Increment;
    u.idempotencyKey = v.getString("idempotency_key");
    return u;
}

}  // namespace tbill
