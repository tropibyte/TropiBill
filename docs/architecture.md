# TropiBill architecture

TropiBill is a subscription billing engine with a double-entry ledger. It is a
single C++20 process (`tbilld`) that serves a JSON REST API, keeps its state in
memory and snapshots it to a JSON file. Everything is deterministic: time comes
from a *billing clock* that tests (and the API) can move forward, and payments
go through a simulated gateway driven by test card tokens.

## Goals

- Correct money: integer minor units everywhere, explicit rounding modes, per
  currency exponents (JPY 0, USD 2, BHD 3).
- Correct calendars: billing anchors that survive short months, UTC timestamps
  with named time zones (US, EU and Australian daylight-saving rules) for
  invoice dates.
- Every financial event is a balanced journal entry; closed periods are
  immutable.
- Retry-safe: payment calls take idempotency keys.

## Layout

```
src/core/        JSON, HTTP server, strings, logging, config (shared, no domain logic)
src/money/       Currency table, Money, rounding, allocation, FX rates
src/time/        Civil dates, month arithmetic, timestamps, time zones
src/catalog/     Products, plans, tiered and volume pricing
src/billing/     Customers, coupons, tax, subscriptions, invoices, usage
src/ledger/      Accounts, journal entries, trial balance, period close, revenue recognition
src/payments/    Simulated gateway, idempotency store, payment attempts, dunning, refunds
src/engine/      BillingEngine: clock, cycle runner, orchestration; snapshot store
src/api/         REST routes
tools/tbilld/    Server executable
tools/tbill/     Command-line client for scripting the REST API offline (reports)
tests/           Unit and integration tests (single runner, `tb_tests`)
```

Libraries: `tb_core` -> `tb_domain` (money, time, catalog, billing, ledger,
payments, engine) -> `tb_api`. Tools link `tb_api`.

## Data model

| Entity | Key fields |
|---|---|
| Customer | id, name, email, currency, tax_region, time_zone, credit_balance |
| Plan | id, product, currency, interval (day/week/month/year), interval_count, unit_amount or tiers + tiers_mode (graduated/volume), trial_days, usage_type (licensed/metered) |
| Subscription | id, customer, plan, quantity, status (trialing/active/past_due/canceled/paused), billing_anchor (date), current_period_start/end, cancel_at_period_end, coupon |
| Invoice | id, number, customer, subscription, status (draft/open/paid/void/uncollectible), lines, subtotal, discount, tax, total, credit_applied, amount_due, amount_paid, period |
| Coupon | id, percent_off or amount_off+currency, duration (once/repeating/forever), duration_in_months |
| UsageRecord | subscription, quantity, timestamp, action (increment/set), idempotency key |
| JournalEntry | id, date, memo, lines[(account, debit, credit)] |
| Payment | id, invoice, amount, status, gateway reference, idempotency key |

## Billing cycle

1. `BillingEngine::advanceTo(t)` moves the clock in steps. At each step it
   finds subscriptions whose `current_period_end <= t`.
2. For each, it builds an invoice for the period that just ended (metered
   usage) and the period that starts (licensed, billed in advance), applies the
   coupon, tax and customer credit, finalizes it (assigning the next invoice
   number) and posts ledger entries.
3. It attempts payment. A failure schedules dunning retries (1, 3, 5, 7 days by
   default); after the last failure the subscription is canceled and the
   invoice marked uncollectible.
4. Revenue is posted to *deferred revenue* and recognized day by day by
   `Ledger::recognize`.

Period ends come from the billing anchor, not from the previous period end:
a subscription anchored on Jan 31 renews Feb 28 (or 29), Mar 31, Apr 30, ...

## Proration

Changing plan or quantity mid-period credits the unused part of the old price
and charges the remaining part of the new price, both measured in days of the
current period (a partly used day counts as remaining). Credits are negative invoice lines on the next
invoice (or an immediate invoice when `proration_behavior=always_invoice`).

## Ledger accounts

`cash`, `accounts_receivable`, `deferred_revenue`, `revenue`, `tax_payable`,
`customer_credit`, `refunds`. Each posting is validated to balance per currency.
`closePeriod(yyyy-mm)` rejects later postings dated in or before that month.

## REST API (summary)

```
POST/GET        /v1/customers, /v1/customers/{id}
POST/GET        /v1/plans, /v1/plans/{id}
POST/GET        /v1/subscriptions, /v1/subscriptions/{id}
POST            /v1/subscriptions/{id}/change | /cancel | /pause | /resume
POST            /v1/subscriptions/{id}/usage
GET             /v1/invoices?customer=, /v1/invoices/{id}
POST            /v1/invoices/{id}/pay | /void
POST            /v1/payments/{id}/refund
POST            /v1/coupons, /v1/tax_rates, /v1/fx_rates
GET             /v1/ledger/trial_balance?as_of=, /v1/ledger/entries
POST            /v1/ledger/close?period=YYYY-MM
POST            /v1/clock/advance {"to": "..."}; GET /v1/clock
GET             /v1/reports/mrr, /v1/health
```

`Idempotency-Key` headers are honored on every POST that moves money.

## Test plan

- money: parsing/formatting per exponent, each rounding mode, allocation sums.
- time: civil conversions, month add with clamping, ISO parsing, DST transitions.
- catalog: flat, graduated and volume tiers.
- billing: subscription lifecycle, trials, cancel at period end, coupon durations,
  tax inclusive/exclusive, invoice totals.
- ledger: balance enforcement, trial balance, revenue recognition, period close.
- payments: gateway outcomes, dunning schedule, refunds, idempotency.
- api: end-to-end through the router without sockets, plus one socket smoke test.

## Build

```
cmake -S . -B build && cmake --build build && ctest --test-dir build
```

Windows: open the folder in Visual Studio 2022 (CMake) or use
`cmake -S . -B build -G "Visual Studio 17 2022"`.
