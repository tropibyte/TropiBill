#include "billing/calc.h"

#include <algorithm>
#include <stdexcept>

namespace tbill {

TaxResult computeTax(int64_t amount, int64_t rateBps, bool inclusive, Rounding mode) {
    if (rateBps < 0) throw std::invalid_argument("tax rate must not be negative");
    TaxResult r;
    if (rateBps == 0 || amount == 0) {
        r.taxable = amount;
        return r;
    }
    r.tax = mulDiv(amount, rateBps, 10000, mode);
    r.taxable = inclusive ? amount - r.tax : amount;
    return r;
}

Proration prorate(int64_t oldAmount, int64_t newAmount, Instant start, Instant end, Instant at, Rounding mode) {
    if (end <= start) throw std::invalid_argument("prorate: empty period");
    if (at < start || at > end) throw std::invalid_argument("prorate: change time is outside the period");
    Proration p;
    p.periodDays = (end - start + kSecondsPerDay - 1) / kSecondsPerDay;
    p.remainingDays = daysBetween(Date::ofInstant(at), Date::ofInstant(end)) + 1;
    if (at == end) p.remainingDays = 0;
    p.credit = -mulDiv(oldAmount, p.remainingDays, p.periodDays, mode);
    p.charge = mulDiv(newAmount, p.remainingDays, p.periodDays, mode);
    return p;
}

int64_t aggregateUsage(const std::vector<UsageRecord>& records, Instant start, Instant end, UsageAggregate how) {
    std::vector<const UsageRecord*> inPeriod;
    for (const UsageRecord& r : records)
        if (r.timestamp >= start && r.timestamp < end) inPeriod.push_back(&r);
    std::stable_sort(inPeriod.begin(), inPeriod.end(),
                     [](const UsageRecord* a, const UsageRecord* b) { return a->timestamp < b->timestamp; });
    int64_t running = 0, maxSeen = 0, last = 0;
    for (const UsageRecord* r : inPeriod) {
        running = r->action == UsageAction::Set ? r->quantity : running + r->quantity;
        maxSeen = std::max(maxSeen, r->quantity);
        last = running;
    }
    switch (how) {
        case UsageAggregate::Sum: return running;
        case UsageAggregate::Max: return maxSeen;
        case UsageAggregate::LastDuringPeriod: return last;
    }
    return running;
}

void computeTotals(Invoice& inv, const Coupon* coupon, const TaxRate* taxRate, Rounding mode) {
    int64_t subtotal = 0, discountable = 0, taxableLines = 0;
    for (const InvoiceLine& l : inv.lines) {
        subtotal += l.amount;
        if (l.discountable && l.amount > 0) discountable += l.amount;
        if (l.taxable) taxableLines += l.amount;
    }
    inv.subtotal = subtotal;
    inv.discount = coupon ? coupon->discountFor(discountable, inv.currency) : 0;
    inv.couponId = coupon && inv.discount > 0 ? coupon->id : std::string();
    int64_t taxableBase = taxableLines - inv.discount;
    if (taxRate && taxRate->active) {
        TaxResult t = computeTax(taxableBase, taxRate->rateBps, taxRate->inclusive, mode);
        inv.tax = t.tax;
        inv.taxRateId = taxRate->id;
        inv.taxRateBps = taxRate->rateBps;
        inv.taxInclusive = taxRate->inclusive;
    } else {
        inv.tax = 0;
        inv.taxRateId.clear();
        inv.taxRateBps = 0;
        inv.taxInclusive = false;
    }
    inv.total = subtotal - inv.discount + (inv.taxInclusive ? 0 : inv.tax);
}

bool couponApplies(const Coupon& coupon, Instant discountStart, Instant periodStart, int invoicesAlreadyDiscounted) {
    if (!coupon.valid) return false;
    switch (coupon.duration) {
        case CouponDuration::Once: return invoicesAlreadyDiscounted == 0;
        case CouponDuration::Forever: return true;
        case CouponDuration::Repeating: {
            Date start = Date::ofInstant(discountStart);
            Instant until = addMonthsAnchored(start, coupon.durationInMonths, start.day).atUtc() + secondOfDay(discountStart);
            return periodStart <= until;
        }
    }
    return false;
}

}  // namespace tbill
