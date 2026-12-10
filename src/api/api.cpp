#include "api/api.h"

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <memory>
#include <sstream>

#include "core/strings.h"

namespace tbill {

using core::HttpError;
using core::Request;
using core::Response;
using core::Value;

namespace {

template <typename T>
Value listOf(const std::vector<T>& items, const Request& req) {
    int64_t limit = core::parseInt(req.queryParam("limit", "100")).value_or(100);
    limit = std::clamp<int64_t>(limit, 1, 1000);
    std::string after = req.queryParam("starting_after");
    Value data = Value::array();
    bool started = after.empty();
    bool more = false;
    for (const T& item : items) {
        Value j = item.toJson();
        if (!started) {
            if (j.getString("id") == after) started = true;
            continue;
        }
        if (static_cast<int64_t>(data.size()) == limit) {
            more = true;
            break;
        }
        data.push(std::move(j));
    }
    return Value::object({{"object", "list"}, {"data", data}, {"has_more", more}});
}

int64_t amountField(const Value& body, const char* key, const std::string& currencyCode) {
    const Value* v = body.find(key);
    if (!v) throw std::invalid_argument(std::string("'") + key + "' is required");
    if (v->isString()) return Money::parse(v->asString(), currencyCode).minor();
    return v->asInt();
}

Instant instantField(const Value& body, const char* key) {
    const Value* v = body.find(key);
    if (!v) throw std::invalid_argument(std::string("'") + key + "' is required");
    if (v->isNumber()) return v->asInt();
    return parseInstant(v->asString());
}

}  // namespace

void registerRoutes(core::Router& r, BillingEngine& e, ApiOptions options) {
    auto opts = std::make_shared<ApiOptions>(std::move(options));
    // Wraps a handler: checks the API key and persists after mutations.
    auto wrap = [opts](bool mutates, std::function<Response(Request&)> fn) {
        return [opts, mutates, fn](Request& req) -> Response {
            if (!opts->apiKey.empty() && req.header("authorization") != "Bearer " + opts->apiKey)
                throw HttpError(401, "missing or invalid API key", "unauthorized");
            Response resp = fn(req);
            if (mutates && resp.status < 400 && opts->onMutation) opts->onMutation();
            return resp;
        };
    };
    auto json = [](const Value& v, int status = 200) { return Response::json(v, status); };

    r.get("/v1/health", [&e](Request&) {
        return Response::json(Value::object({{"status", "ok"}, {"clock", formatInstant(e.now())}}));
    });
    r.get("/v1/settings", wrap(false, [&e, json](Request&) { return json(e.settings().toJson()); }));

    // ---- clock
    r.get("/v1/clock", wrap(false, [&e, json](Request&) {
        return json(Value::object({{"now", formatInstant(e.now())}}));
    }));
    r.post("/v1/clock/advance", wrap(true, [&e, json](Request& req) {
        Value b = req.jsonBody();
        Instant to;
        if (b.has("to")) to = instantField(b, "to");
        else if (b.has("days")) to = e.now() + b.getInt("days") * kSecondsPerDay;
        else if (b.has("seconds")) to = e.now() + b.getInt("seconds");
        else throw std::invalid_argument("give 'to', 'days' or 'seconds'");
        int events = e.advanceTo(to);
        return json(Value::object({{"now", formatInstant(e.now())}, {"events", events}}));
    }));

    // ---- customers
    r.post("/v1/customers", wrap(true, [&e, json](Request& req) { return json(e.createCustomer(req.jsonBody()).toJson(), 201); }));
    r.get("/v1/customers", wrap(false, [&e, json](Request& req) { return json(listOf(e.listCustomers(), req)); }));
    r.get("/v1/customers/{id}", wrap(false, [&e, json](Request& req) { return json(e.getCustomer(req.param("id")).toJson()); }));
    r.post("/v1/customers/{id}", wrap(true, [&e, json](Request& req) {
        return json(e.updateCustomer(req.param("id"), req.jsonBody()).toJson());
    }));
    r.post("/v1/customers/{id}/balance", wrap(true, [&e, json](Request& req) {
        Value b = req.jsonBody();
        Customer c = e.getCustomer(req.param("id"));
        return json(e.adjustCredit(c.id, amountField(b, "amount", c.currency), b.getString("memo")).toJson());
    }));

    // ---- catalog
    r.post("/v1/plans", wrap(true, [&e, json](Request& req) { return json(e.createPlan(req.jsonBody()).toJson(), 201); }));
    r.get("/v1/plans", wrap(false, [&e, json](Request& req) { return json(listOf(e.listPlans(), req)); }));
    r.get("/v1/plans/{id}", wrap(false, [&e, json](Request& req) { return json(e.getPlan(req.param("id")).toJson()); }));
    r.del("/v1/plans/{id}", wrap(true, [&e, json](Request& req) { return json(e.archivePlan(req.param("id")).toJson()); }));
    r.get("/v1/plans/{id}/price", wrap(false, [&e, json](Request& req) {
        Plan p = e.getPlan(req.param("id"));
        int64_t qty = core::parseInt(req.queryParam("quantity", "1")).value_or(1);
        return json(Value::object({{"plan", p.id}, {"quantity", qty}, {"price", p.priceFor(qty).toJson()}}));
    }));
    r.post("/v1/coupons", wrap(true, [&e, json](Request& req) { return json(e.createCoupon(req.jsonBody()).toJson(), 201); }));
    r.get("/v1/coupons", wrap(false, [&e, json](Request& req) { return json(listOf(e.listCoupons(), req)); }));
    r.get("/v1/coupons/{id}", wrap(false, [&e, json](Request& req) { return json(e.getCoupon(req.param("id")).toJson()); }));
    r.post("/v1/tax_rates", wrap(true, [&e, json](Request& req) { return json(e.createTaxRate(req.jsonBody()).toJson(), 201); }));
    r.get("/v1/tax_rates", wrap(false, [&e, json](Request& req) { return json(listOf(e.listTaxRates(), req)); }));

    // ---- FX
    r.post("/v1/fx_rates", wrap(true, [&e, json](Request& req) {
        Value b = req.jsonBody();
        const Value* rate = b.find("rate");
        if (!rate) throw std::invalid_argument("'rate' is required");
        int64_t r9 = rate->isString() ? parseRate(rate->asString()) : parseRate(core::format("%.9f", rate->asNumber()));
        Date eff = b.has("effective") ? Date::parse(b.getString("effective")) : Date::ofInstant(e.now());
        e.fx().setRate(b.getString("from"), b.getString("to"), eff, r9);
        FxRate out{core::toUpper(b.getString("from")), core::toUpper(b.getString("to")), eff, r9};
        return json(out.toJson(), 201);
    }));
    r.get("/v1/fx_rates", wrap(false, [&e, json](Request&) { return json(e.fx().toJson()); }));
    r.get("/v1/fx/convert", wrap(false, [&e, json](Request& req) {
        std::string from = req.queryParam("from"), to = req.queryParam("to");
        Money amount = Money::parse(req.queryParam("amount", "0"), from);
        Date asOf = req.hasQueryParam("date") ? Date::parse(req.queryParam("date")) : Date::ofInstant(e.now());
        Money out = e.fx().convert(amount, to, asOf, e.settings().rounding);
        return json(Value::object({{"from", amount.toJson()}, {"to", out.toJson()}, {"date", asOf.toString()}}));
    }));

    // ---- subscriptions
    r.post("/v1/subscriptions", wrap(true, [&e, json](Request& req) {
        return json(e.createSubscription(req.jsonBody()).toJson(), 201);
    }));
    r.get("/v1/subscriptions", wrap(false, [&e, json](Request& req) {
        return json(listOf(e.listSubscriptions(req.queryParam("customer")), req));
    }));
    r.get("/v1/subscriptions/{id}", wrap(false, [&e, json](Request& req) {
        return json(e.getSubscription(req.param("id")).toJson());
    }));
    r.post("/v1/subscriptions/{id}/change", wrap(true, [&e, json](Request& req) {
        return json(e.changeSubscription(req.param("id"), req.jsonBody()).toJson());
    }));
    r.post("/v1/subscriptions/{id}/cancel", wrap(true, [&e, json](Request& req) {
        Value b = req.jsonBody();
        return json(e.cancelSubscription(req.param("id"), b.getBool("at_period_end", false), b.getBool("prorate", false)).toJson());
    }));
    r.post("/v1/subscriptions/{id}/pause", wrap(true, [&e, json](Request& req) {
        return json(e.pauseSubscription(req.param("id")).toJson());
    }));
    r.post("/v1/subscriptions/{id}/resume", wrap(true, [&e, json](Request& req) {
        return json(e.resumeSubscription(req.param("id")).toJson());
    }));
    r.post("/v1/subscriptions/{id}/usage", wrap(true, [&e, json](Request& req) {
        Value b = req.jsonBody();
        if (!b.has("idempotency_key") && !req.header("idempotency-key").empty())
            b.set("idempotency_key", req.header("idempotency-key"));
        return json(e.reportUsage(req.param("id"), b).toJson(), 201);
    }));
    r.get("/v1/subscriptions/{id}/usage", wrap(false, [&e, json](Request& req) {
        Subscription s = e.getSubscription(req.param("id"));
        Plan p = e.getPlan(s.planId);
        Value records = Value::array();
        for (const UsageRecord& u : e.usageFor(s.id)) records.push(u.toJson());
        int64_t total = aggregateUsage(e.usageFor(s.id), s.currentPeriodStart, s.currentPeriodEnd, p.aggregate);
        return json(Value::object({{"subscription", s.id},
                                   {"aggregate_usage", aggregateName(p.aggregate)},
                                   {"current_period_total", total},
                                   {"records", records}}));
    }));
    r.get("/v1/subscriptions/{id}/pending", wrap(false, [&e, json](Request& req) {
        Subscription s = e.getSubscription(req.param("id"));
        std::string cur = e.getCustomer(s.customerId).currency;
        Value lines = Value::array();
        for (const InvoiceLine& l : e.pendingLines(s.id)) lines.push(l.toJson(cur));
        return json(Value::object({{"subscription", s.id}, {"lines", lines}}));
    }));

    // ---- invoices and payments
    r.post("/v1/invoices", wrap(true, [&e, json](Request& req) { return json(e.createInvoice(req.jsonBody()).toJson(), 201); }));
    r.get("/v1/invoices", wrap(false, [&e, json](Request& req) {
        return json(listOf(e.listInvoices(req.queryParam("customer"), req.queryParam("status")), req));
    }));
    r.get("/v1/invoices/{id}", wrap(false, [&e, json](Request& req) { return json(e.getInvoice(req.param("id")).toJson()); }));
    r.post("/v1/invoices/{id}/pay", wrap(true, [&e, json](Request& req) {
        Value b = req.jsonBody();
        return json(e.payInvoice(req.param("id"), b.getString("token"), req.header("idempotency-key")).toJson());
    }));
    r.post("/v1/invoices/{id}/void", wrap(true, [&e, json](Request& req) { return json(e.voidInvoice(req.param("id")).toJson()); }));
    r.get("/v1/invoices/{id}/payments", wrap(false, [&e, json](Request& req) {
        Value data = Value::array();
        for (const Payment& p : e.payments().forInvoice(req.param("id"))) data.push(p.toJson());
        return json(Value::object({{"object", "list"}, {"data", data}, {"has_more", false}}));
    }));
    r.get("/v1/payments/{id}", wrap(false, [&e, json](Request& req) { return json(e.payments().get(req.param("id")).toJson()); }));
    r.post("/v1/payments/{id}/refund", wrap(true, [&e, json](Request& req) {
        Value b = req.jsonBody();
        Payment p = e.payments().get(req.param("id"));
        int64_t amount = b.has("amount") ? amountField(b, "amount", p.currency) : 0;
        return json(e.refundPayment(p.id, amount).toJson());
    }));

    // ---- ledger and reports
    r.get("/v1/ledger/trial_balance", wrap(false, [&e, json](Request& req) {
        std::optional<Date> asOf;
        if (req.hasQueryParam("as_of")) asOf = Date::parse(req.queryParam("as_of"));
        return json(e.ledger().trialBalance(asOf));
    }));
    r.get("/v1/ledger/entries", wrap(false, [&e, json](Request& req) {
        Value data = Value::array();
        for (const JournalEntry& je : e.ledger().entries(req.queryParam("reference"))) data.push(je.toJson());
        return json(Value::object({{"object", "list"}, {"data", data}, {"has_more", false}}));
    }));
    r.get("/v1/ledger/balance", wrap(false, [&e, json](Request& req) {
        std::string account = req.queryParam("account"), cur = core::toUpper(req.queryParam("currency", "USD"));
        if (!e.ledger().hasAccount(account)) throw HttpError(404, "no such account: " + account, "resource_missing");
        std::optional<Date> asOf;
        if (req.hasQueryParam("as_of")) asOf = Date::parse(req.queryParam("as_of"));
        return json(Value::object({{"account", account},
                                   {"balance", Money(e.ledger().balance(account, cur, asOf), cur).toJson()}}));
    }));
    r.post("/v1/ledger/close", wrap(true, [&e, json](Request& req) {
        Value b = req.jsonBody();
        std::string period = b.getString("period");
        if (period.size() != 7) throw std::invalid_argument("period must be YYYY-MM");
        Date first = Date::parse(period + "-01");
        if (first.endOfMonth() >= Date::ofInstant(e.now())) throw HttpError(409, "cannot close a period that has not ended");
        e.ledger().recognize(first.endOfMonth().addDays(1));
        e.ledger().closeThrough(first);
        return json(Value::object({{"closed_through", e.ledger().closedThrough()->toString()}}));
    }));
    r.get("/v1/reports/mrr", wrap(false, [&e, json](Request&) { return json(e.mrrReport()); }));
    r.get("/v1/time_zones", wrap(false, [json](Request&) {
        Value arr = Value::array();
        for (const std::string& n : TimeZone::names()) arr.push(n);
        return json(arr);
    }));
}

bool saveSnapshot(const BillingEngine& engine, const std::string& path, std::string* error) {
    namespace fs = std::filesystem;
    std::string tmp = path + ".tmp";
    {
        std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
        if (!out) {
            if (error) *error = "cannot write " + tmp;
            return false;
        }
        out << engine.snapshot().dump(1) << '\n';
        if (!out.good()) {
            if (error) *error = "write failed for " + tmp;
            return false;
        }
    }
    std::error_code ec;
    fs::rename(tmp, path, ec);
    if (ec) {
        fs::remove(path, ec);
        fs::rename(tmp, path, ec);
    }
    if (ec) {
        if (error) *error = "cannot replace " + path + ": " + ec.message();
        return false;
    }
    return true;
}

bool loadSnapshot(BillingEngine& engine, const std::string& path, std::string* error) {
    std::ifstream in(path, std::ios::binary);
    if (!in) {
        if (error) *error = "cannot open " + path;
        return false;
    }
    std::stringstream ss;
    ss << in.rdbuf();
    try {
        engine.restore(Value::parse(ss.str()));
    } catch (const std::exception& ex) {
        if (error) *error = std::string("cannot load snapshot: ") + ex.what();
        return false;
    }
    return true;
}

}  // namespace tbill
