# TropiBill REST API

All requests and responses are JSON. Amounts are integers in the currency's
minor unit unless they are sent as strings (`"29.00"`), which are parsed in the
relevant currency. Timestamps are ISO 8601 (`2026-01-31T00:00:00Z`).

Lists look like `{"object":"list","data":[...],"has_more":false}` and accept
`limit` (1-1000, default 100) and `starting_after=<id>`.

Errors look like `{"error":{"status":404,"error":"resource_missing","message":"..."}}`.

When `server.api_key` is set, send `Authorization: Bearer <key>` (except for
`/v1/health`).

## Clock

| Method | Path | Notes |
|---|---|---|
| GET | `/v1/clock` | current billing time |
| POST | `/v1/clock/advance` | `{"to": "<iso>"}`, `{"days": n}` or `{"seconds": n}`; runs renewals and retries |

## Customers

| Method | Path | Body |
|---|---|---|
| POST | `/v1/customers` | `name, email, currency, tax_region, time_zone, default_payment_token, metadata` |
| GET | `/v1/customers` | |
| GET | `/v1/customers/{id}` | |
| POST | `/v1/customers/{id}` | any of the create fields |
| POST | `/v1/customers/{id}/balance` | `amount` (positive grants credit), `memo` |

## Catalog

| Method | Path | Body |
|---|---|---|
| POST | `/v1/plans` | `id, product, nickname, currency, interval, interval_count, unit_amount, tiers_mode, tiers[{up_to, unit_amount, flat_amount}], trial_period_days, usage_type, aggregate_usage, tax_behavior` |
| GET | `/v1/plans`, `/v1/plans/{id}` | |
| GET | `/v1/plans/{id}/price?quantity=n` | price for a quantity |
| DELETE | `/v1/plans/{id}` | archives the plan |
| POST | `/v1/coupons` | `id, name, percent_off` or `amount_off + currency`, `duration`, `duration_in_months`, `max_redemptions` |
| GET | `/v1/coupons`, `/v1/coupons/{id}` | |
| POST | `/v1/tax_rates` | `id, display_name, region` (`US-GA`, `DE`, `*`), `percentage`, `inclusive` |
| GET | `/v1/tax_rates` | |
| POST | `/v1/fx_rates` | `from, to, rate, effective` |
| GET | `/v1/fx_rates` | |
| GET | `/v1/fx/convert?amount=&from=&to=&date=` | |

A region rate matches exactly first (`US-GA`), then by country (`US`), then `*`.

## Subscriptions

| Method | Path | Body |
|---|---|---|
| POST | `/v1/subscriptions` | `customer, plan, quantity, coupon, trial_period_days, anchor_day, default_payment_token, metadata` |
| GET | `/v1/subscriptions?customer=` | |
| GET | `/v1/subscriptions/{id}` | |
| POST | `/v1/subscriptions/{id}/change` | `plan, quantity, proration_behavior` (`create_prorations`, `none`, `always_invoice`) |
| POST | `/v1/subscriptions/{id}/cancel` | `at_period_end`, `prorate` (credit unused time) |
| POST | `/v1/subscriptions/{id}/pause`, `/resume` | |
| POST | `/v1/subscriptions/{id}/usage` | `quantity, timestamp, action` (`increment`/`set`), `idempotency_key` |
| GET | `/v1/subscriptions/{id}/usage` | records and the current-period total |
| GET | `/v1/subscriptions/{id}/pending` | proration lines waiting for the next invoice |

## Invoices and payments

| Method | Path | Body |
|---|---|---|
| POST | `/v1/invoices` | one-off invoice: `customer, lines[{description, amount, taxable, discountable}], coupon, auto_advance` |
| GET | `/v1/invoices?customer=&status=` | |
| GET | `/v1/invoices/{id}` | |
| POST | `/v1/invoices/{id}/pay` | `token` (optional); honors `Idempotency-Key` |
| POST | `/v1/invoices/{id}/void` | only open invoices without payments |
| GET | `/v1/invoices/{id}/payments` | |
| GET | `/v1/payments/{id}` | |
| POST | `/v1/payments/{id}/refund` | `amount` (default: the rest) |

## Ledger and reports

| Method | Path | Notes |
|---|---|---|
| GET | `/v1/ledger/trial_balance?as_of=YYYY-MM-DD` | rows per account and currency, totals, `balanced` |
| GET | `/v1/ledger/entries?reference=` | journal entries |
| GET | `/v1/ledger/balance?account=&currency=&as_of=` | |
| POST | `/v1/ledger/close` | `{"period": "YYYY-MM"}`; recognizes revenue through the month, then locks it |
| GET | `/v1/reports/mrr` | monthly recurring revenue by currency and in the reporting currency |
| GET | `/v1/time_zones` | supported zone names |
| GET | `/v1/settings`, `/v1/health` | |
