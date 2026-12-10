#include "engine/engine.h"

#include <algorithm>
#include <stdexcept>

#include "core/http.h"
#include "core/log.h"
#include "core/strings.h"

namespace tbill {

using core::HttpError;
using core::Value;

// ------------------------------------------------------------------ settings

Value EngineSettings::toJson() const {
    Value days = Value::array();
    for (int d : dunningDays) days.push(d);
    return Value::object({{"rounding", roundingName(rounding)},
                          {"dunning_days", days},
                          {"final_action", finalAction == FinalDunningAction::Cancel ? "cancel" : "leave_past_due"},
                          {"days_until_due", daysUntilDue},
                          {"invoice_prefix", invoicePrefix},
                          {"reporting_currency", reportingCurrency}});
}

EngineSettings EngineSettings::fromJson(const Value& v) {
    EngineSettings s;
    s.rounding = parseRounding(v.getString("rounding", "half_even"));
    if (const Value* d = v.find("dunning_days")) {
        s.dunningDays.clear();
        for (const Value& x : d->asArray()) {
            if (x.asInt() < 1) throw std::invalid_argument("dunning_days must be positive");
            s.dunningDays.push_back(static_cast<int>(x.asInt()));
        }
    }
    std::string fa = v.getString("final_action", "cancel");
    if (fa != "cancel" && fa != "leave_past_due") throw std::invalid_argument("final_action must be cancel or leave_past_due");
    s.finalAction = fa == "cancel" ? FinalDunningAction::Cancel : FinalDunningAction::LeavePastDue;
    s.daysUntilDue = static_cast<int>(v.getInt("days_until_due", 0));
    s.invoicePrefix = v.getString("invoice_prefix", "TB");
    s.reportingCurrency = core::toUpper(v.getString("reporting_currency", "USD"));
    return s;
}

ProrationBehavior parseProrationBehavior(const std::string& s) {
    if (s.empty() || s == "create_prorations") return ProrationBehavior::CreateProrations;
    if (s == "none") return ProrationBehavior::None;
    if (s == "always_invoice") return ProrationBehavior::AlwaysInvoice;
    throw std::invalid_argument("unknown proration_behavior '" + s + "'");
}

// -------------------------------------------------------------------- basics

BillingEngine::BillingEngine(EngineSettings settings, Instant start)
    : settings_(std::move(settings)), now_(start), fx_(settings_.reportingCurrency) {}

Instant BillingEngine::now() const {
    Lock lock(mu_);
    return now_;
}

std::string BillingEngine::nextId(const char* prefix) {
    return core::format("%s_%06llu", prefix, static_cast<unsigned long long>(seq_++));
}

Customer& BillingEngine::customerRef(const std::string& id) {
    auto it = customers_.find(id);
    if (it == customers_.end()) throw HttpError(404, "no such customer: " + id, "resource_missing");
    return it->second;
}

Subscription& BillingEngine::subscriptionRef(const std::string& id) {
    auto it = subscriptions_.find(id);
    if (it == subscriptions_.end()) throw HttpError(404, "no such subscription: " + id, "resource_missing");
    return it->second;
}

Invoice& BillingEngine::invoiceRef(const std::string& id) {
    auto it = invoices_.find(id);
    if (it == invoices_.end()) throw HttpError(404, "no such invoice: " + id, "resource_missing");
    return it->second;
}

const Plan& BillingEngine::planRef(const std::string& id) const {
    auto it = plans_.find(id);
    if (it == plans_.end()) throw HttpError(404, "no such plan: " + id, "resource_missing");
    return it->second;
}

const TimeZone& BillingEngine::zoneFor(const Customer& c) const {
    const TimeZone* z = TimeZone::find(c.timeZone);
    return z ? *z : TimeZone::utc();
}

// ----------------------------------------------------------------- customers

Customer BillingEngine::createCustomer(const Value& body) {
    Lock lock(mu_);
    Customer c = Customer::fromJson(body);
    c.id = nextId("cus");
    c.createdAt = now_;
    c.creditBalance = 0;
    (void)currency(c.currency);
    if (!TimeZone::find(c.timeZone)) throw std::invalid_argument("unknown time_zone '" + c.timeZone + "'");
    if (c.email.find('@') == std::string::npos && !c.email.empty())
        throw std::invalid_argument("email address is not valid");
    customers_[c.id] = c;
    return c;
}

Customer BillingEngine::updateCustomer(const std::string& id, const Value& body) {
    Lock lock(mu_);
    Customer& c = customerRef(id);
    if (body.has("name")) c.name = body.getString("name");
    if (body.has("email")) c.email = body.getString("email");
    if (body.has("tax_region")) c.taxRegion = core::toUpper(body.getString("tax_region"));
    if (body.has("time_zone")) {
        std::string tz = body.getString("time_zone");
        if (!TimeZone::find(tz)) throw std::invalid_argument("unknown time_zone '" + tz + "'");
        c.timeZone = tz;
    }
    if (body.has("default_payment_token")) c.defaultPaymentToken = body.getString("default_payment_token");
    if (const Value* m = body.find("metadata"); m && m->isObject()) c.metadata = *m;
    if (body.has("currency") && core::toUpper(body.getString("currency")) != c.currency) {
        for (const auto& [sid, s] : subscriptions_)
            if (s.customerId == id && s.isLive()) throw HttpError(409, "cannot change currency with live subscriptions");
        c.currency = currency(body.getString("currency")).code;
    }
    return c;
}

Customer BillingEngine::getCustomer(const std::string& id) const {
    Lock lock(mu_);
    return const_cast<BillingEngine*>(this)->customerRef(id);
}

std::vector<Customer> BillingEngine::listCustomers() const {
    Lock lock(mu_);
    std::vector<Customer> out;
    for (const auto& [id, c] : customers_) out.push_back(c);
    return out;
}

Customer BillingEngine::adjustCredit(const std::string& id, int64_t amount, const std::string& memo) {
    Lock lock(mu_);
    Customer& c = customerRef(id);
    if (c.creditBalance + amount < 0) throw std::invalid_argument("credit balance cannot go negative");
    Date day = zoneFor(c).localDate(now_);
    ledger_.postSimple(day, memo.empty() ? "credit adjustment" : memo, c.id, accounts::kRefunds,
                       accounts::kCustomerCredit, c.currency, amount);
    c.creditBalance += amount;
    return c;
}

// ------------------------------------------------------------------- catalog

Plan BillingEngine::createPlan(const Value& body) {
    Lock lock(mu_);
    Plan p = Plan::fromJson(body);
    if (p.id.empty()) p.id = nextId("plan");
    if (plans_.count(p.id)) throw HttpError(409, "plan already exists: " + p.id, "resource_exists");
    p.validate();
    plans_[p.id] = p;
    return p;
}

Plan BillingEngine::getPlan(const std::string& id) const {
    Lock lock(mu_);
    return planRef(id);
}

std::vector<Plan> BillingEngine::listPlans() const {
    Lock lock(mu_);
    std::vector<Plan> out;
    for (const auto& [id, p] : plans_) out.push_back(p);
    return out;
}

Plan BillingEngine::archivePlan(const std::string& id) {
    Lock lock(mu_);
    planRef(id);
    plans_[id].active = false;
    return plans_[id];
}

Coupon BillingEngine::createCoupon(const Value& body) {
    Lock lock(mu_);
    Coupon c = Coupon::fromJson(body);
    if (c.id.empty()) c.id = nextId("coupon");
    if (coupons_.count(c.id)) throw HttpError(409, "coupon already exists: " + c.id, "resource_exists");
    c.timesRedeemed = 0;
    c.validate();
    coupons_[c.id] = c;
    return c;
}

Coupon BillingEngine::getCoupon(const std::string& id) const {
    Lock lock(mu_);
    auto it = coupons_.find(id);
    if (it == coupons_.end()) throw HttpError(404, "no such coupon: " + id, "resource_missing");
    return it->second;
}

std::vector<Coupon> BillingEngine::listCoupons() const {
    Lock lock(mu_);
    std::vector<Coupon> out;
    for (const auto& [id, c] : coupons_) out.push_back(c);
    return out;
}

TaxRate BillingEngine::createTaxRate(const Value& body) {
    Lock lock(mu_);
    TaxRate t = TaxRate::fromJson(body);
    if (t.id.empty()) t.id = nextId("txr");
    if (taxRates_.count(t.id)) throw HttpError(409, "tax rate already exists: " + t.id, "resource_exists");
    taxRates_[t.id] = t;
    return t;
}

std::vector<TaxRate> BillingEngine::listTaxRates() const {
    Lock lock(mu_);
    std::vector<TaxRate> out;
    for (const auto& [id, t] : taxRates_) out.push_back(t);
    return out;
}

std::optional<TaxRate> BillingEngine::taxRateFor(const std::string& region) const {
    Lock lock(mu_);
    std::optional<TaxRate> wildcard;
    std::optional<TaxRate> country;
    std::string upper = core::toUpper(region);
    std::string countryCode = upper.substr(0, upper.find('-'));
    for (const auto& [id, t] : taxRates_) {
        if (!t.active) continue;
        if (!upper.empty() && t.region == upper) return t;
        if (!countryCode.empty() && t.region == countryCode) country = t;
        if (t.region == "*") wildcard = t;
    }
    return country ? country : wildcard;
}

// ------------------------------------------------------------- subscriptions

Instant BillingEngine::periodEndFor(const Subscription& s, const Plan& p, int k) const {
    Date anchor = Date::ofInstant(s.billingAnchor);
    Date d = advancePeriod(anchor, p.interval, p.intervalCount * k, s.anchorDay);
    return d.atUtc() + secondOfDay(s.billingAnchor);
}

Subscription BillingEngine::createSubscription(const Value& body) {
    Lock lock(mu_);
    Customer& cust = customerRef(body.getString("customer"));
    const Plan& plan = planRef(body.getString("plan"));
    if (!plan.active) throw HttpError(409, "plan is archived: " + plan.id);
    if (plan.currency != cust.currency)
        throw std::invalid_argument("plan currency " + plan.currency + " does not match customer currency " + cust.currency);
    Subscription s;
    s.id = nextId("sub");
    s.customerId = cust.id;
    s.planId = plan.id;
    s.quantity = body.getInt("quantity", 1);
    if (s.quantity < 0 || (plan.usageType == UsageType::Licensed && s.quantity == 0))
        throw std::invalid_argument("quantity must be positive");
    if (const Value* m = body.find("metadata"); m && m->isObject()) s.metadata = *m;
    if (body.has("default_payment_token")) cust.defaultPaymentToken = body.getString("default_payment_token");
    s.startedAt = now_;
    std::string couponId = body.getString("coupon");
    if (!couponId.empty()) {
        auto it = coupons_.find(couponId);
        if (it == coupons_.end()) throw HttpError(404, "no such coupon: " + couponId, "resource_missing");
        Coupon& c = it->second;
        if (!c.valid || (c.maxRedemptions > 0 && c.timesRedeemed >= c.maxRedemptions))
            throw HttpError(409, "coupon is no longer redeemable: " + couponId);
        if (c.amountOff > 0 && c.currency != plan.currency)
            throw std::invalid_argument("coupon currency does not match the plan");
        ++c.timesRedeemed;
        s.couponId = couponId;
        s.discountStart = now_;
    }
    int trialDays = static_cast<int>(body.getInt("trial_period_days", plan.trialDays));
    if (trialDays < 0) throw std::invalid_argument("trial_period_days must not be negative");
    if (trialDays > 0) {
        s.status = SubStatus::Trialing;
        s.trialEnd = now_ + static_cast<int64_t>(trialDays) * kSecondsPerDay;
        s.billingAnchor = *s.trialEnd;
        s.anchorDay = Date::ofInstant(s.billingAnchor).day;
        s.periodIndex = -1;
        s.currentPeriodStart = now_;
        s.currentPeriodEnd = *s.trialEnd;
        subscriptions_[s.id] = s;
        return s;
    }
    s.status = SubStatus::Active;
    s.billingAnchor = now_;
    s.anchorDay = static_cast<int>(body.getInt("anchor_day", Date::ofInstant(now_).day));
    if (s.anchorDay < 1 || s.anchorDay > 31) throw std::invalid_argument("anchor_day must be 1..31");
    s.periodIndex = 0;
    s.currentPeriodStart = now_;
    s.currentPeriodEnd = periodEndFor(s, plan, 1);
    subscriptions_[s.id] = s;
    Subscription& stored = subscriptions_[s.id];
    if (plan.usageType == UsageType::Licensed) {
        InvoiceLine line;
        line.kind = LineKind::Subscription;
        line.planId = plan.id;
        line.quantity = stored.quantity;
        line.amount = plan.amountFor(stored.quantity);
        line.description = core::format("%lld x %s", static_cast<long long>(stored.quantity),
                                        plan.nickname.empty() ? plan.id.c_str() : plan.nickname.c_str());
        line.periodStart = stored.currentPeriodStart;
        line.periodEnd = stored.currentPeriodEnd;
        Invoice& inv = buildInvoice(&stored, cust.id, stored.currentPeriodStart, stored.currentPeriodEnd, {line});
        finalizeInvoice(inv, couponFor(stored, stored.currentPeriodStart));
    }
    return subscriptions_[s.id];
}

Subscription BillingEngine::getSubscription(const std::string& id) const {
    Lock lock(mu_);
    return const_cast<BillingEngine*>(this)->subscriptionRef(id);
}

std::vector<Subscription> BillingEngine::listSubscriptions(const std::string& customerId) const {
    Lock lock(mu_);
    std::vector<Subscription> out;
    for (const auto& [id, s] : subscriptions_)
        if (customerId.empty() || s.customerId == customerId) out.push_back(s);
    return out;
}

Subscription BillingEngine::changeSubscription(const std::string& id, const Value& body) {
    Lock lock(mu_);
    Subscription& s = subscriptionRef(id);
    if (!s.isLive()) throw HttpError(409, "subscription is canceled");
    const Plan& oldPlan = planRef(s.planId);
    const Plan& newPlan = planRef(body.getString("plan", s.planId));
    int64_t newQty = body.getInt("quantity", s.quantity);
    if (newQty < 1 && newPlan.usageType == UsageType::Licensed) throw std::invalid_argument("quantity must be positive");
    if (!newPlan.active) throw HttpError(409, "plan is archived: " + newPlan.id);
    if (newPlan.currency != oldPlan.currency) throw std::invalid_argument("cannot change currency of a subscription");
    if (newPlan.interval != oldPlan.interval || newPlan.intervalCount != oldPlan.intervalCount)
        throw std::invalid_argument("changing the billing interval is not supported; cancel and resubscribe");
    ProrationBehavior behavior = parseProrationBehavior(body.getString("proration_behavior"));
    bool prorated = s.status != SubStatus::Trialing && s.status != SubStatus::Paused &&
                    behavior != ProrationBehavior::None && oldPlan.usageType == UsageType::Licensed &&
                    newPlan.usageType == UsageType::Licensed;
    if (prorated) {
        int64_t oldAmount = oldPlan.amountFor(s.quantity);
        int64_t newAmount = newPlan.amountFor(newQty);
        Proration p = prorate(oldAmount, newAmount, s.currentPeriodStart, s.currentPeriodEnd, now_, settings_.rounding);
        std::vector<InvoiceLine> lines;
        if (p.credit != 0) {
            InvoiceLine credit;
            credit.kind = LineKind::Proration;
            credit.planId = oldPlan.id;
            credit.quantity = s.quantity;
            credit.amount = p.credit;
            credit.description = "Unused time on " + (oldPlan.nickname.empty() ? oldPlan.id : oldPlan.nickname);
            credit.periodStart = now_;
            credit.periodEnd = s.currentPeriodEnd;
            credit.discountable = false;
            lines.push_back(credit);
        }
        if (p.charge != 0) {
            InvoiceLine charge;
            charge.kind = LineKind::Proration;
            charge.planId = newPlan.id;
            charge.quantity = newQty;
            charge.amount = p.charge;
            charge.description = "Remaining time on " + (newPlan.nickname.empty() ? newPlan.id : newPlan.nickname);
            charge.periodStart = now_;
            charge.periodEnd = s.currentPeriodEnd;
            charge.discountable = false;
            lines.push_back(charge);
        }
        if (behavior == ProrationBehavior::AlwaysInvoice && !lines.empty()) {
            s.planId = newPlan.id;
            s.quantity = newQty;
            Invoice& inv = buildInvoice(&s, s.customerId, now_, s.currentPeriodEnd, lines);
            finalizeInvoice(inv, nullptr);
            return subscriptionRef(id);
        }
        auto& pend = pending_[s.id];
        pend.insert(pend.end(), lines.begin(), lines.end());
    }
    s.planId = newPlan.id;
    s.quantity = newQty;
    return s;
}

Subscription BillingEngine::cancelSubscription(const std::string& id, bool atPeriodEnd, bool prorateCredit) {
    Lock lock(mu_);
    Subscription& s = subscriptionRef(id);
    if (!s.isLive()) throw HttpError(409, "subscription is already canceled");
    if (atPeriodEnd) {
        s.cancelAtPeriodEnd = true;
        s.canceledAt = now_;
        return s;
    }
    if (prorateCredit && s.status == SubStatus::Active) {
        const Plan& plan = planRef(s.planId);
        if (plan.usageType == UsageType::Licensed) {
            Proration p = prorate(plan.amountFor(s.quantity), 0, s.currentPeriodStart, s.currentPeriodEnd, now_,
                                  settings_.rounding);
            if (p.credit < 0) adjustCredit(s.customerId, -p.credit, "unused time on canceled subscription " + s.id);
        }
    }
    s.status = SubStatus::Canceled;
    s.canceledAt = now_;
    s.endedAt = now_;
    pending_.erase(s.id);
    return s;
}

Subscription BillingEngine::pauseSubscription(const std::string& id) {
    Lock lock(mu_);
    Subscription& s = subscriptionRef(id);
    if (s.status != SubStatus::Active) throw HttpError(409, "only active subscriptions can be paused");
    s.status = SubStatus::Paused;
    s.pausedAt = now_;
    return s;
}

Subscription BillingEngine::resumeSubscription(const std::string& id) {
    Lock lock(mu_);
    Subscription& s = subscriptionRef(id);
    if (s.status != SubStatus::Paused) throw HttpError(409, "subscription is not paused");
    s.status = SubStatus::Active;
    s.pausedAt.reset();
    return s;
}

UsageRecord BillingEngine::reportUsage(const std::string& subscriptionId, const Value& body) {
    Lock lock(mu_);
    Subscription& s = subscriptionRef(subscriptionId);
    if (!s.isLive()) throw HttpError(409, "subscription is canceled");
    if (planRef(s.planId).usageType != UsageType::Metered)
        throw std::invalid_argument("usage can only be reported for metered plans");
    UsageRecord u = UsageRecord::fromJson(body);
    if (u.quantity < 0) throw std::invalid_argument("quantity must not be negative");
    auto& records = usage_[subscriptionId];
    if (!u.idempotencyKey.empty()) {
        for (const UsageRecord& r : records)
            if (r.idempotencyKey == u.idempotencyKey) return r;
    }
    if (!body.has("timestamp")) u.timestamp = now_;
    if (u.timestamp > now_) throw std::invalid_argument("usage timestamp is in the future");
    if (u.timestamp < s.currentPeriodStart)
        throw std::invalid_argument("usage timestamp is before the current period");
    u.id = nextId("ur");
    u.subscriptionId = subscriptionId;
    records.push_back(u);
    return u;
}

std::vector<UsageRecord> BillingEngine::usageFor(const std::string& subscriptionId) const {
    Lock lock(mu_);
    auto it = usage_.find(subscriptionId);
    return it == usage_.end() ? std::vector<UsageRecord>{} : it->second;
}

std::vector<InvoiceLine> BillingEngine::pendingLines(const std::string& subscriptionId) const {
    Lock lock(mu_);
    auto it = pending_.find(subscriptionId);
    return it == pending_.end() ? std::vector<InvoiceLine>{} : it->second;
}

const Coupon* BillingEngine::couponFor(const Subscription& s, Instant periodStart) const {
    if (s.couponId.empty() || !s.discountStart) return nullptr;
    auto it = coupons_.find(s.couponId);
    if (it == coupons_.end()) return nullptr;
    int discounted = 0;
    for (const auto& [id, inv] : invoices_)
        if (inv.subscriptionId == s.id && inv.couponId == s.couponId) ++discounted;
    return couponApplies(it->second, *s.discountStart, periodStart, discounted) ? &it->second : nullptr;
}

// ------------------------------------------------------------------ renewals

void BillingEngine::renew(Subscription& s) {
    const Plan& plan = planRef(s.planId);
    Instant endedStart = s.currentPeriodStart, endedEnd = s.currentPeriodEnd;
    std::vector<InvoiceLine> lines;
    bool wasTrial = s.status == SubStatus::Trialing;

    if (plan.usageType == UsageType::Metered && !wasTrial && s.status != SubStatus::Paused) {
        auto it = usage_.find(s.id);
        int64_t qty = it == usage_.end() ? 0 : aggregateUsage(it->second, endedStart, endedEnd, plan.aggregate);
        InvoiceLine line;
        line.kind = LineKind::Usage;
        line.planId = plan.id;
        line.quantity = qty;
        line.amount = plan.amountFor(qty);
        line.description = core::format("%lld units of %s", static_cast<long long>(qty),
                                        plan.nickname.empty() ? plan.id.c_str() : plan.nickname.c_str());
        line.periodStart = endedStart;
        line.periodEnd = endedEnd;
        lines.push_back(line);
    }

    if (s.cancelAtPeriodEnd) {
        s.status = SubStatus::Canceled;
        s.endedAt = endedEnd;
        auto pend = pending_.find(s.id);
        if (pend != pending_.end()) {
            lines.insert(lines.end(), pend->second.begin(), pend->second.end());
            pending_.erase(pend);
        }
        if (!lines.empty()) {
            Invoice& inv = buildInvoice(&s, s.customerId, endedStart, endedEnd, lines);
            finalizeInvoice(inv, couponFor(s, endedStart));
        }
        return;
    }

    // Roll the period forward.
    if (wasTrial) {
        s.status = SubStatus::Active;
        s.periodIndex = 0;
        s.currentPeriodStart = s.billingAnchor;
        s.currentPeriodEnd = periodEndFor(s, plan, 1);
    } else {
        Date endDate = Date::ofInstant(s.currentPeriodEnd);
        Date next = advancePeriod(endDate, plan.interval, plan.intervalCount, endDate.day);
        s.periodIndex += 1;
        s.currentPeriodStart = s.currentPeriodEnd;
        s.currentPeriodEnd = next.atUtc() + secondOfDay(s.billingAnchor);
    }

    if (s.status == SubStatus::Paused) return;

    if (plan.usageType == UsageType::Licensed) {
        InvoiceLine line;
        line.kind = LineKind::Subscription;
        line.planId = plan.id;
        line.quantity = s.quantity;
        line.amount = plan.amountFor(s.quantity);
        line.description = core::format("%lld x %s", static_cast<long long>(s.quantity),
                                        plan.nickname.empty() ? plan.id.c_str() : plan.nickname.c_str());
        line.periodStart = s.currentPeriodStart;
        line.periodEnd = s.currentPeriodEnd;
        lines.push_back(line);
    }
    auto pend = pending_.find(s.id);
    if (pend != pending_.end()) {
        lines.insert(lines.end(), pend->second.begin(), pend->second.end());
        pending_.erase(pend);
    }
    if (lines.empty()) return;
    Invoice& inv = buildInvoice(&s, s.customerId, s.currentPeriodStart, s.currentPeriodEnd, lines);
    finalizeInvoice(inv, couponFor(s, s.currentPeriodStart));
}

std::optional<Instant> BillingEngine::nextEventTime() const {
    std::optional<Instant> next;
    auto consider = [&](Instant t) {
        if (!next || t < *next) next = t;
    };
    for (const auto& [id, s] : subscriptions_)
        if (s.isLive()) consider(s.currentPeriodEnd);
    for (const auto& [id, inv] : invoices_)
        if (inv.status == InvoiceStatus::Open && inv.nextPaymentAttempt) consider(*inv.nextPaymentAttempt);
    return next;
}

int BillingEngine::advanceTo(Instant t) {
    Lock lock(mu_);
    if (t < now_) throw std::invalid_argument("the billing clock cannot move backwards");
    int events = 0;
    for (int guard = 0; guard < 1'000'000; ++guard) {
        std::optional<Instant> next = nextEventTime();
        if (!next || *next > t) break;
        now_ = std::max(now_, *next);
        for (auto& [id, s] : subscriptions_) {
            if (s.isLive() && s.currentPeriodEnd <= now_) {
                renew(s);
                ++events;
            }
        }
        for (auto& [id, inv] : invoices_) {
            if (inv.status == InvoiceStatus::Open && inv.nextPaymentAttempt && *inv.nextPaymentAttempt <= now_) {
                inv.nextPaymentAttempt.reset();
                attemptPayment(inv, {}, {});
                ++events;
            }
        }
    }
    now_ = t;
    ledger_.recognize(Date::ofInstant(now_));
    return events;
}

// ------------------------------------------------------------------ invoices

Invoice& BillingEngine::buildInvoice(const Subscription* sub, const std::string& customerId, Instant periodStart,
                                     Instant periodEnd, std::vector<InvoiceLine> lines) {
    Customer& c = customerRef(customerId);
    Invoice inv;
    inv.id = nextId("in");
    inv.customerId = customerId;
    inv.subscriptionId = sub ? sub->id : std::string();
    inv.currency = c.currency;
    inv.lines = std::move(lines);
    inv.periodStart = periodStart;
    inv.periodEnd = periodEnd;
    inv.createdAt = now_;
    inv.invoiceDate = zoneFor(c).localDate(now_);
    inv.dueDate = inv.invoiceDate.addDays(settings_.daysUntilDue);
    invoices_[inv.id] = inv;
    if (sub) subscriptions_[sub->id].latestInvoiceId = inv.id;
    return invoices_[inv.id];
}

void BillingEngine::postInvoiceEntries(const Invoice& inv) {
    int64_t net = inv.total - inv.tax;
    JournalEntry e;
    e.date = inv.invoiceDate;
    e.memo = "invoice " + inv.number;
    e.reference = inv.id;
    auto add = [&](const char* account, int64_t debitPositive) {
        if (debitPositive > 0) e.lines.push_back({account, inv.currency, debitPositive, 0});
        else if (debitPositive < 0) e.lines.push_back({account, inv.currency, 0, -debitPositive});
    };
    if (inv.total >= 0) {
        add(accounts::kReceivable, inv.total);
    } else {
        add(accounts::kCustomerCredit, inv.total);  // credit note: customer gains credit
    }
    add(accounts::kDeferredRevenue, -net);
    add(accounts::kTaxPayable, -inv.tax);
    if (e.lines.size() >= 2) ledger_.post(e);
    if (inv.creditApplied > 0)
        ledger_.postSimple(inv.invoiceDate, "credit applied to " + inv.number, inv.id, accounts::kCustomerCredit,
                           accounts::kReceivable, inv.currency, inv.creditApplied);
    if (net > 0) {
        RecognitionSchedule s;
        s.reference = inv.id;
        s.currency = inv.currency;
        s.amount = net;
        s.start = Date::ofInstant(inv.periodStart);
        s.end = Date::ofInstant(inv.periodEnd);
        if (s.end <= s.start) s.end = s.start.addDays(1);
        ledger_.addSchedule(s);
    } else if (net < 0) {
        // Credits reduce revenue immediately.
        ledger_.postSimple(inv.invoiceDate, "credit note " + inv.number, inv.id, accounts::kRevenue,
                           accounts::kDeferredRevenue, inv.currency, -net);
    }
}

void BillingEngine::finalizeInvoice(Invoice& inv, const Coupon* coupon) {
    Customer c = customerRef(inv.customerId);
    std::optional<TaxRate> rate = taxRateFor(c.taxRegion);
    computeTotals(inv, coupon, rate ? &*rate : nullptr, settings_.rounding);
    inv.number = core::format("%s-%06llu", settings_.invoicePrefix.c_str(), static_cast<unsigned long long>(invoiceNumber_++));
    inv.status = InvoiceStatus::Open;
    inv.finalizedAt = now_;
    if (inv.total > 0 && c.creditBalance > 0) {
        inv.creditApplied = std::min(inv.total, c.creditBalance);
        c.creditBalance -= inv.creditApplied;
    } else if (inv.total < 0) {
        customerRef(inv.customerId).creditBalance += -inv.total;
    }
    inv.amountDue = std::max<int64_t>(0, inv.total - inv.creditApplied);
    postInvoiceEntries(inv);
    if (inv.amountDue == 0) {
        inv.status = InvoiceStatus::Paid;
        inv.paidAt = now_;
        return;
    }
    attemptPayment(inv, {}, {});
}

void BillingEngine::attemptPayment(Invoice& inv, const std::string& tokenOverride, const std::string& idempotencyKey) {
    Customer& c = customerRef(inv.customerId);
    std::string token = tokenOverride.empty() ? c.defaultPaymentToken : tokenOverride;
    Subscription* sub = inv.subscriptionId.empty() ? nullptr : &subscriptionRef(inv.subscriptionId);
    ++inv.attemptCount;
    bool ok = false;
    if (!token.empty()) {
        ChargeRequest req;
        req.invoiceId = inv.id;
        req.customerId = c.id;
        req.token = token;
        req.amount = inv.amountRemaining();
        req.currency = inv.currency;
        req.idempotencyKey = idempotencyKey;
        Payment p = payments_.charge(req, now_);
        if (p.succeeded() && p.status == PaymentStatus::Succeeded && p.amount == req.amount) {
            ok = true;
            inv.amountPaid += p.amount;
            ledger_.postSimple(zoneFor(c).localDate(now_), "payment " + p.id, inv.id, accounts::kCash,
                               accounts::kReceivable, inv.currency, p.amount);
        }
    }
    if (ok) {
        inv.status = InvoiceStatus::Paid;
        inv.paidAt = now_;
        inv.nextPaymentAttempt.reset();
        if (sub && sub->status == SubStatus::PastDue) sub->status = SubStatus::Active;
        return;
    }
    if (sub && sub->status == SubStatus::Active) sub->status = SubStatus::PastDue;
    size_t retriesUsed = static_cast<size_t>(inv.attemptCount - 1);
    if (retriesUsed < settings_.dunningDays.size()) {
        inv.nextPaymentAttempt = now_ + static_cast<int64_t>(settings_.dunningDays[retriesUsed]) * kSecondsPerDay;
        return;
    }
    onFinalFailure(inv);
}

void BillingEngine::onFinalFailure(Invoice& inv) {
    Customer& c = customerRef(inv.customerId);
    inv.nextPaymentAttempt.reset();
    inv.status = InvoiceStatus::Uncollectible;
    ledger_.postSimple(zoneFor(c).localDate(now_), "uncollectible " + inv.number, inv.id, accounts::kBadDebt,
                       accounts::kReceivable, inv.currency, inv.amountRemaining());
    if (inv.subscriptionId.empty()) return;
    Subscription& sub = subscriptionRef(inv.subscriptionId);
    if (settings_.finalAction == FinalDunningAction::Cancel && sub.status == SubStatus::Active) {
        sub.status = SubStatus::Canceled;
        sub.canceledAt = now_;
        sub.endedAt = now_;
        pending_.erase(sub.id);
        core::logInfo("dunning", "canceled " + sub.id + " after final failed payment on " + inv.number);
    }
}

Invoice BillingEngine::getInvoice(const std::string& id) const {
    Lock lock(mu_);
    return const_cast<BillingEngine*>(this)->invoiceRef(id);
}

std::vector<Invoice> BillingEngine::listInvoices(const std::string& customerId, const std::string& status) const {
    Lock lock(mu_);
    std::vector<Invoice> out;
    for (const auto& [id, inv] : invoices_) {
        if (!customerId.empty() && inv.customerId != customerId) continue;
        if (!status.empty() && status != invoiceStatusName(inv.status)) continue;
        out.push_back(inv);
    }
    return out;
}

Invoice BillingEngine::createInvoice(const Value& body) {
    Lock lock(mu_);
    Customer& c = customerRef(body.getString("customer"));
    std::vector<InvoiceLine> lines;
    const Value* lv = body.find("lines");
    if (!lv || !lv->isArray() || lv->size() == 0) throw std::invalid_argument("an invoice needs at least one line");
    for (const Value& l : lv->asArray()) {
        InvoiceLine line;
        line.kind = LineKind::Adjustment;
        line.description = l.getString("description", "Adjustment");
        const Value* amt = l.find("amount");
        if (!amt) throw std::invalid_argument("each line needs an amount");
        line.amount = amt->isString() ? Money::parse(amt->asString(), c.currency).minor() : amt->asInt();
        line.quantity = l.getInt("quantity", 1);
        line.taxable = l.getBool("taxable", true);
        line.discountable = l.getBool("discountable", true);
        line.periodStart = now_;
        line.periodEnd = now_;
        lines.push_back(line);
    }
    const Coupon* coupon = nullptr;
    std::string couponId = body.getString("coupon");
    if (!couponId.empty()) {
        auto it = coupons_.find(couponId);
        if (it == coupons_.end()) throw HttpError(404, "no such coupon: " + couponId, "resource_missing");
        coupon = &it->second;
    }
    Invoice& inv = buildInvoice(nullptr, c.id, now_, now_ + kSecondsPerDay, lines);
    if (body.getBool("auto_advance", true)) finalizeInvoice(inv, coupon);
    return inv;
}

Invoice BillingEngine::payInvoice(const std::string& id, const std::string& token, const std::string& idempotencyKey) {
    Lock lock(mu_);
    Invoice& inv = invoiceRef(id);
    if (inv.status == InvoiceStatus::Draft) finalizeInvoice(inv, nullptr);
    if (inv.status == InvoiceStatus::Paid) return inv;
    if (inv.status != InvoiceStatus::Open) throw HttpError(409, std::string("invoice is ") + invoiceStatusName(inv.status));
    inv.nextPaymentAttempt.reset();
    attemptPayment(inv, token, idempotencyKey);
    return inv;
}

Invoice BillingEngine::voidInvoice(const std::string& id) {
    Lock lock(mu_);
    Invoice& inv = invoiceRef(id);
    if (inv.status != InvoiceStatus::Open && inv.status != InvoiceStatus::Draft)
        throw HttpError(409, std::string("cannot void an invoice that is ") + invoiceStatusName(inv.status));
    if (inv.amountPaid > 0) throw HttpError(409, "cannot void an invoice with payments; refund instead");
    if (inv.status == InvoiceStatus::Open) {
        Customer& c = customerRef(inv.customerId);
        Date day = zoneFor(c).localDate(now_);
        for (const JournalEntry& e : ledger_.entries(inv.id)) {
            JournalEntry rev;
            rev.date = day;
            rev.memo = "void " + inv.number;
            rev.reference = inv.id;
            for (const JournalLine& l : e.lines) rev.lines.push_back({l.account, l.currency, l.credit, l.debit});
            ledger_.post(rev);
        }
        c.creditBalance += inv.creditApplied;
        ledger_.recognize(day);
    }
    inv.status = InvoiceStatus::Void;
    inv.nextPaymentAttempt.reset();
    return inv;
}

Payment BillingEngine::refundPayment(const std::string& paymentId, int64_t amount) {
    Lock lock(mu_);
    Payment before = payments_.get(paymentId);
    Payment after = payments_.refund(paymentId, amount, now_);
    int64_t refunded = after.amountRefunded - before.amountRefunded;
    Invoice& inv = invoiceRef(after.invoiceId);
    inv.amountRefunded += refunded;
    Customer& c = customerRef(inv.customerId);
    ledger_.postSimple(zoneFor(c).localDate(now_), "refund on " + inv.number, inv.id, accounts::kRefunds,
                       accounts::kCash, after.currency, refunded);
    return after;
}

// ------------------------------------------------------------------- reports

Value BillingEngine::mrrReport() const {
    Lock lock(mu_);
    std::map<std::string, int64_t> byCurrency;
    int activeCount = 0;
    for (const auto& [id, s] : subscriptions_) {
        if (s.status != SubStatus::Active && s.status != SubStatus::PastDue) continue;
        const Plan& p = planRef(s.planId);
        if (p.usageType != UsageType::Licensed) continue;
        byCurrency[p.currency] += p.monthlyAmount(s.quantity);
        ++activeCount;
    }
    Value v = Value::object();
    Value cur = Value::object();
    int64_t reporting = 0;
    bool complete = true;
    Date today = Date::ofInstant(now_);
    for (const auto& [code, amount] : byCurrency) {
        cur.set(code, Money(amount, code).toJson());
        try {
            reporting += fx_.convert(Money(amount, code), settings_.reportingCurrency, today, settings_.rounding).minor();
        } catch (const std::exception&) {
            complete = false;
        }
    }
    v.set("as_of", formatInstant(now_));
    v.set("active_subscriptions", activeCount);
    v.set("by_currency", cur);
    v.set("total", Money(reporting, settings_.reportingCurrency).toJson());
    v.set("total_complete", complete);
    return v;
}

// --------------------------------------------------------------- persistence

Value BillingEngine::snapshot() const {
    Lock lock(mu_);
    Value v = Value::object();
    v.set("version", 1);
    v.set("now", formatInstant(now_));
    v.set("seq", static_cast<long long>(seq_));
    v.set("invoice_number", static_cast<long long>(invoiceNumber_));
    v.set("settings", settings_.toJson());
    auto list = [](const auto& m) {
        Value a = Value::array();
        for (const auto& [id, x] : m) a.push(x.toJson());
        return a;
    };
    v.set("customers", list(customers_));
    v.set("plans", list(plans_));
    v.set("coupons", list(coupons_));
    v.set("tax_rates", list(taxRates_));
    v.set("subscriptions", list(subscriptions_));
    v.set("invoices", list(invoices_));
    Value usage = Value::array();
    for (const auto& [sid, recs] : usage_)
        for (const UsageRecord& r : recs) usage.push(r.toJson());
    v.set("usage", usage);
    Value pending = Value::object();
    for (const auto& [sid, lines] : pending_) {
        Value arr = Value::array();
        std::string cur = customers_.at(subscriptions_.at(sid).customerId).currency;
        for (const InvoiceLine& l : lines) arr.push(l.toJson(cur));
        pending.set(sid, arr);
    }
    v.set("pending_lines", pending);
    v.set("fx", fx_.toJson());
    v.set("ledger", ledger_.toJson());
    v.set("gateway", gateway_.toJson());
    v.set("payments", payments_.toJson());
    return v;
}

void BillingEngine::restore(const Value& v) {
    Lock lock(mu_);
    if (v.getInt("version", 0) != 1) throw std::invalid_argument("unsupported snapshot version");
    now_ = parseInstant(v.getString("now", "1970-01-01T00:00:00Z"));
    seq_ = static_cast<uint64_t>(v.getInt("seq", 1));
    invoiceNumber_ = static_cast<uint64_t>(v.getInt("invoice_number", 1));
    if (const Value* s = v.find("settings")) settings_ = EngineSettings::fromJson(*s);
    customers_.clear();
    plans_.clear();
    coupons_.clear();
    taxRates_.clear();
    subscriptions_.clear();
    invoices_.clear();
    usage_.clear();
    pending_.clear();
    for (const Value& x : v.at("customers").asArray()) {
        Customer c = Customer::fromJson(x);
        customers_[c.id] = c;
    }
    for (const Value& x : v.at("plans").asArray()) {
        Plan p = Plan::fromJson(x);
        plans_[p.id] = p;
    }
    for (const Value& x : v.at("coupons").asArray()) {
        Coupon c = Coupon::fromJson(x);
        coupons_[c.id] = c;
    }
    for (const Value& x : v.at("tax_rates").asArray()) {
        TaxRate t = TaxRate::fromJson(x);
        taxRates_[t.id] = t;
    }
    for (const Value& x : v.at("subscriptions").asArray()) {
        Subscription s = Subscription::fromJson(x);
        subscriptions_[s.id] = s;
    }
    for (const Value& x : v.at("invoices").asArray()) {
        Invoice inv = Invoice::fromJson(x);
        invoices_[inv.id] = inv;
    }
    for (const Value& x : v.at("usage").asArray()) {
        UsageRecord r = UsageRecord::fromJson(x);
        usage_[r.subscriptionId].push_back(r);
    }
    if (const Value* p = v.find("pending_lines"))
        for (const auto& [sid, arr] : p->asObject())
            for (const Value& l : arr.asArray()) pending_[sid].push_back(InvoiceLine::fromJson(l));
    if (const Value* f = v.find("fx")) fx_.loadJson(*f);
    if (const Value* l = v.find("ledger")) ledger_.loadJson(*l);
    if (const Value* g = v.find("gateway")) gateway_.loadJson(*g);
    if (const Value* p = v.find("payments")) payments_.loadJson(*p);
}

}  // namespace tbill
