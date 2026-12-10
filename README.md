# TropiBill

TropiBill is a subscription billing engine with a double-entry ledger, written in C++20 with no third-party dependencies. It runs as a single server (`tbilld`) with a JSON REST API. It handles plans, trials, upgrades and downgrades with proration, metered usage, coupons, sales tax and VAT, multiple currencies, invoices, card payments with retries, refunds, revenue recognition and month-end close.

## Features

- **Money done in integers.** Amounts are kept in each currency's minor unit (JPY 0 decimals, USD 2, BHD 3). Five rounding modes are available: half-even (the default), half-up, half-down, up and down. Multiplication is exact even when the intermediate product needs 128 bits.
- **Calendars that hold up.** Billing anchors survive short months (Jan 31 → Feb 28 → Mar 31). Timestamps are UTC, and invoice dates use the customer's time zone. US, EU and Australian daylight-saving rules are built in.
- **Pricing models.** Plans can be flat per-unit, graduated tiers or volume tiers. Usage can be licensed (billed in advance) or metered (billed in arrears, aggregated by sum, max or last value). Billing intervals are daily, weekly, monthly or yearly, with any interval count.
- **Subscriptions.** You can start trials, change plans or quantities with prorations (added to the next invoice or invoiced at once), cancel immediately or at period end, and pause or resume.
- **Invoices.** Invoices have sequential numbers and can carry coupons (percent or amount off; once, repeating or forever) and tax-exclusive or tax-inclusive rates by region. Customer credit balances are supported, and invoices can be voided.
- **Payments.** A deterministic simulated card gateway is included, and money-moving POSTs accept idempotency keys. Failed payments are retried on a configurable dunning schedule; when the retries run out, the invoice is written off and the subscription is canceled or left past due. Partial and full refunds are supported.
- **Ledger.** Every event posts a balanced journal entry per currency. Revenue is deferred and recognized day by day. The ledger provides a trial balance, account balances and a month-end close that locks earlier periods.
- **FX.** Exchange rates are dated, with inverse and base-currency triangulation. The MRR report is given in a reporting currency.
- **Operations.** State is saved to an atomic JSON snapshot after every change. An optional API key can be required. The billing clock can be set to manual for testing.

## Build

You need CMake 3.16+ and a C++20 compiler (MSVC 2022, GCC 11+ or Clang 14+).

```
cmake -S . -B build
cmake --build build
ctest --test-dir build --output-on-failure
```

On Windows, open the folder in Visual Studio 2022 (it reads `CMakeLists.txt`), or run:

```
cmake -S . -B build -G "Visual Studio 17 2022"
cmake --build build --config Release
ctest --test-dir build -C Release
```

The build options are `TB_BUILD_TESTS`, `TB_BUILD_TOOLS`, `TB_SANITIZE` (ASan + UBSan, GCC/Clang) and `TB_WARNINGS_AS_ERRORS`.

## Run

```
build/tbilld --config=config/tropibill.conf --clock.mode=manual --clock.start=2026-01-01T00:00:00Z
```

Then use the API (or the `tbill` client):

```
curl -s localhost:8420/v1/customers -d '{"name":"Ada","email":"ada@example.com","currency":"USD","default_payment_token":"tok_visa"}'
curl -s localhost:8420/v1/plans -d '{"id":"pro","currency":"USD","unit_amount":"29.00","nickname":"Pro"}'
curl -s localhost:8420/v1/subscriptions -d '{"customer":"cus_000001","plan":"pro"}'
curl -s localhost:8420/v1/clock/advance -d '{"days":45}'
curl -s localhost:8420/v1/invoices?customer=cus_000001
build/tbill trial-balance
```

See [docs/api.md](docs/api.md) for every endpoint and [docs/architecture.md](docs/architecture.md) for the design.

### Test card tokens

| Token | Result |
|---|---|
| `tok_visa`, `tok_mastercard`, `tok_amex` | succeeds |
| `tok_decline` | `card_declined` |
| `tok_insufficient` | `insufficient_funds` |
| `tok_expired` | `expired_card` |
| `tok_timeout` | captured, but the gateway reports `processing_error` |
| `tok_fail_<n>` | first *n* charges fail, later ones succeed |

## Layout

```
src/core      JSON, HTTP server/client, config, logging
src/money     currencies, Money, rounding, FX
src/time      dates, instants, time zones
src/catalog   plans and tiers
src/billing   customers, coupons, tax, subscriptions, invoices, calculations
src/ledger    double-entry ledger and revenue recognition
src/payments  simulated gateway, payments, refunds
src/engine    BillingEngine (orchestration, clock, dunning, snapshots)
src/api       REST routes
tools         tbilld (server), tbill (client)
tests         unit and integration tests
```

## License

MIT. See [LICENSE](LICENSE).
