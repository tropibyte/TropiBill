// Pure billing calculations: tax, proration, usage aggregation and invoice
// totals. Nothing here touches engine state, which keeps it easy to test.
#pragma once

#include <cstdint>
#include <vector>

#include "billing/types.h"

namespace tbill {

struct TaxResult {
    int64_t taxable = 0;  // amount the tax applies to (net of tax)
    int64_t tax = 0;
};

// Exclusive: tax is added on top of `amount`.
// Inclusive: `amount` already contains the tax; it is split into net + tax.
TaxResult computeTax(int64_t amount, int64_t rateBps, bool inclusive, Rounding mode);

struct Proration {
    int64_t credit = 0;  // negative: unused time on the old price
    int64_t charge = 0;  // positive: remaining time on the new price
    int64_t remainingDays = 0;
    int64_t periodDays = 0;
};

// Prorates a change at `at` inside the period [start, end). Time is measured
// in days; a partly used day counts as remaining.
Proration prorate(int64_t oldAmount, int64_t newAmount, Instant start, Instant end, Instant at, Rounding mode);

// Aggregated usage quantity for records with start <= timestamp < end.
int64_t aggregateUsage(const std::vector<UsageRecord>& records, Instant start, Instant end, UsageAggregate how);

// Fills subtotal, discount, tax and total from the lines. `coupon` is the
// coupon to apply to this invoice (or null); `taxRate` likewise.
void computeTotals(Invoice& inv, const Coupon* coupon, const TaxRate* taxRate, Rounding mode);

// True when a subscription discount that started at `discountStart` still
// applies to a period starting at `periodStart`.
bool couponApplies(const Coupon& coupon, Instant discountStart, Instant periodStart, int invoicesAlreadyDiscounted);

}  // namespace tbill
