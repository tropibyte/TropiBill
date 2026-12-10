#include "payments/payments.h"

#include <stdexcept>

#include "core/strings.h"

namespace tbill {

using core::Value;

const char* outcomeCode(ChargeOutcome o) {
    switch (o) {
        case ChargeOutcome::Succeeded: return "succeeded";
        case ChargeOutcome::Declined: return "card_declined";
        case ChargeOutcome::InsufficientFunds: return "insufficient_funds";
        case ChargeOutcome::ExpiredCard: return "expired_card";
        case ChargeOutcome::ProcessingError: return "processing_error";
    }
    return "processing_error";
}

// ------------------------------------------------------------------- Gateway

GatewayResult Gateway::charge(const std::string& token, int64_t amount, const std::string& currency) {
    std::lock_guard<std::mutex> lock(mu_);
    GatewayResult r;
    if (amount <= 0) {
        r.outcome = ChargeOutcome::ProcessingError;
        r.message = "amount must be positive";
        return r;
    }
    int attempt = ++attemptsByToken_[token];
    auto capture = [&] {
        Capture c;
        c.reference = core::format("ch_%08llu", static_cast<unsigned long long>(nextRef_++));
        c.token = token;
        c.amount = amount;
        c.currency = currency;
        captures_.push_back(c);
        return c.reference;
    };
    if (token == "tok_visa" || token == "tok_mastercard" || token == "tok_amex") {
        r.reference = capture();
    } else if (token == "tok_decline") {
        r.outcome = ChargeOutcome::Declined;
        r.message = "Your card was declined.";
    } else if (token == "tok_insufficient") {
        r.outcome = ChargeOutcome::InsufficientFunds;
        r.message = "Your card has insufficient funds.";
    } else if (token == "tok_expired") {
        r.outcome = ChargeOutcome::ExpiredCard;
        r.message = "Your card has expired.";
    } else if (token == "tok_timeout") {
        capture();  // money moved, but the caller never learns the reference
        r.outcome = ChargeOutcome::ProcessingError;
        r.message = "The gateway did not respond in time.";
    } else if (core::startsWith(token, "tok_fail_")) {
        auto n = core::parseInt(token.substr(9));
        if (n && attempt <= *n) {
            r.outcome = ChargeOutcome::Declined;
            r.message = "Your card was declined.";
        } else {
            r.reference = capture();
        }
    } else {
        r.outcome = ChargeOutcome::Declined;
        r.message = "Unknown card token.";
    }
    return r;
}

GatewayResult Gateway::refund(const std::string& reference, int64_t amount) {
    std::lock_guard<std::mutex> lock(mu_);
    GatewayResult r;
    for (Capture& c : captures_) {
        if (c.reference != reference) continue;
        if (amount <= 0 || c.refunded + amount > c.amount) {
            r.outcome = ChargeOutcome::ProcessingError;
            r.message = "refund exceeds the captured amount";
            return r;
        }
        c.refunded += amount;
        r.reference = core::format("re_%08llu", static_cast<unsigned long long>(nextRef_++));
        return r;
    }
    r.outcome = ChargeOutcome::ProcessingError;
    r.message = "no such charge";
    return r;
}

std::vector<Capture> Gateway::captures() const {
    std::lock_guard<std::mutex> lock(mu_);
    return captures_;
}

int64_t Gateway::capturedTotal(const std::string& currency) const {
    std::lock_guard<std::mutex> lock(mu_);
    int64_t t = 0;
    for (const Capture& c : captures_)
        if (c.currency == currency) t += c.amount - c.refunded;
    return t;
}

void Gateway::reset() {
    std::lock_guard<std::mutex> lock(mu_);
    captures_.clear();
    attemptsByToken_.clear();
}

Value Gateway::toJson() const {
    std::lock_guard<std::mutex> lock(mu_);
    Value caps = Value::array();
    for (const Capture& c : captures_)
        caps.push(Value::object({{"reference", c.reference},
                                 {"token", c.token},
                                 {"amount", c.amount},
                                 {"currency", c.currency},
                                 {"refunded", c.refunded}}));
    Value attempts = Value::object();
    for (const auto& [tok, n] : attemptsByToken_) attempts.set(tok, n);
    return Value::object({{"captures", caps}, {"attempts", attempts}, {"next_ref", static_cast<long long>(nextRef_)}});
}

void Gateway::loadJson(const Value& v) {
    std::lock_guard<std::mutex> lock(mu_);
    captures_.clear();
    if (const Value* caps = v.find("captures")) {
        for (const Value& c : caps->asArray())
            captures_.push_back({c.getString("reference"), c.getString("token"), c.getInt("amount"),
                                 c.getString("currency"), c.getInt("refunded")});
    }
    attemptsByToken_.clear();
    if (const Value* a = v.find("attempts"))
        for (const auto& [tok, n] : a->asObject()) attemptsByToken_[tok] = static_cast<int>(n.asInt());
    nextRef_ = static_cast<uint64_t>(v.getInt("next_ref", 1));
}

// ------------------------------------------------------------------- Payment

const char* paymentStatusName(PaymentStatus s) {
    switch (s) {
        case PaymentStatus::Succeeded: return "succeeded";
        case PaymentStatus::Failed: return "failed";
        case PaymentStatus::Refunded: return "refunded";
        case PaymentStatus::PartiallyRefunded: return "partially_refunded";
    }
    return "failed";
}

static PaymentStatus parsePaymentStatus(const std::string& s) {
    for (PaymentStatus st : {PaymentStatus::Succeeded, PaymentStatus::Failed, PaymentStatus::Refunded,
                             PaymentStatus::PartiallyRefunded})
        if (s == paymentStatusName(st)) return st;
    throw std::invalid_argument("unknown payment status '" + s + "'");
}

Value Payment::toJson() const {
    Value v = Value::object();
    v.set("id", id);
    v.set("object", "payment");
    v.set("invoice", invoiceId);
    v.set("customer", customerId);
    v.set("amount", amount);
    v.set("currency", currency);
    v.set("status", paymentStatusName(status));
    v.set("failure_code", failureCode.empty() ? Value() : Value(failureCode));
    v.set("failure_message", failureMessage.empty() ? Value() : Value(failureMessage));
    v.set("gateway_reference", gatewayReference.empty() ? Value() : Value(gatewayReference));
    v.set("idempotency_key", idempotencyKey.empty() ? Value() : Value(idempotencyKey));
    v.set("amount_refunded", amountRefunded);
    v.set("created", formatInstant(created));
    return v;
}

Payment Payment::fromJson(const Value& v) {
    Payment p;
    p.id = v.getString("id");
    p.invoiceId = v.getString("invoice");
    p.customerId = v.getString("customer");
    p.amount = v.getInt("amount");
    p.currency = v.getString("currency");
    p.status = parsePaymentStatus(v.getString("status", "failed"));
    p.failureCode = v.getString("failure_code");
    p.failureMessage = v.getString("failure_message");
    p.gatewayReference = v.getString("gateway_reference");
    p.idempotencyKey = v.getString("idempotency_key");
    p.amountRefunded = v.getInt("amount_refunded");
    std::string created = v.getString("created");
    p.created = created.empty() ? 0 : parseInstant(created);
    return p;
}

// ------------------------------------------------------------ PaymentService

Payment PaymentService::charge(const ChargeRequest& req, Instant now) {
    std::lock_guard<std::mutex> lock(mu_);
    if (!req.idempotencyKey.empty()) {
        auto it = idempotency_.find(req.idempotencyKey);
        if (it != idempotency_.end()) {
            const Payment& prior = payments_.at(it->second);
            if (prior.invoiceId != req.invoiceId || prior.amount != req.amount)
                throw std::invalid_argument("idempotency key reused with different parameters");
            return prior;
        }
    }
    Payment p;
    p.id = core::format("pay_%06llu", static_cast<unsigned long long>(nextId_++));
    p.invoiceId = req.invoiceId;
    p.customerId = req.customerId;
    p.amount = req.amount;
    p.currency = req.currency;
    p.idempotencyKey = req.idempotencyKey;
    p.created = now;
    GatewayResult r = gateway_.charge(req.token, req.amount, req.currency);
    if (r.outcome == ChargeOutcome::Succeeded) {
        p.status = PaymentStatus::Succeeded;
        p.gatewayReference = r.reference;
    } else {
        p.status = PaymentStatus::Failed;
        p.failureCode = outcomeCode(r.outcome);
        p.failureMessage = r.message;
    }
    payments_[p.id] = p;
    if (!req.idempotencyKey.empty() && p.status == PaymentStatus::Succeeded) idempotency_[req.idempotencyKey] = p.id;
    return p;
}

Payment PaymentService::refund(const std::string& paymentId, int64_t amount, Instant now) {
    std::lock_guard<std::mutex> lock(mu_);
    auto it = payments_.find(paymentId);
    if (it == payments_.end()) throw std::out_of_range("no payment " + paymentId);
    Payment& p = it->second;
    if (!p.succeeded()) throw std::invalid_argument("only successful payments can be refunded");
    if (amount <= 0) amount = p.amount - p.amountRefunded;
    if (amount <= 0 || p.amountRefunded + amount > p.amount)
        throw std::invalid_argument("refund exceeds the refundable amount");
    GatewayResult r = gateway_.refund(p.gatewayReference, amount);
    if (r.outcome != ChargeOutcome::Succeeded) throw std::runtime_error("gateway refused the refund: " + r.message);
    p.amountRefunded += amount;
    p.status = p.amountRefunded == p.amount ? PaymentStatus::Refunded : PaymentStatus::PartiallyRefunded;
    (void)now;
    return p;
}

Payment PaymentService::get(const std::string& id) const {
    std::lock_guard<std::mutex> lock(mu_);
    auto it = payments_.find(id);
    if (it == payments_.end()) throw std::out_of_range("no payment " + id);
    return it->second;
}

std::vector<Payment> PaymentService::forInvoice(const std::string& invoiceId) const {
    std::lock_guard<std::mutex> lock(mu_);
    std::vector<Payment> out;
    for (const auto& [id, p] : payments_)
        if (p.invoiceId == invoiceId) out.push_back(p);
    return out;
}

std::vector<Payment> PaymentService::all() const {
    std::lock_guard<std::mutex> lock(mu_);
    std::vector<Payment> out;
    for (const auto& [id, p] : payments_) out.push_back(p);
    return out;
}

Value PaymentService::toJson() const {
    std::lock_guard<std::mutex> lock(mu_);
    Value arr = Value::array();
    for (const auto& [id, p] : payments_) arr.push(p.toJson());
    Value keys = Value::object();
    for (const auto& [k, id] : idempotency_) keys.set(k, id);
    return Value::object({{"payments", arr}, {"idempotency", keys}, {"next_id", static_cast<long long>(nextId_)}});
}

void PaymentService::loadJson(const Value& v) {
    std::lock_guard<std::mutex> lock(mu_);
    payments_.clear();
    idempotency_.clear();
    if (const Value* arr = v.find("payments"))
        for (const Value& p : arr->asArray()) {
            Payment pay = Payment::fromJson(p);
            payments_[pay.id] = pay;
        }
    if (const Value* keys = v.find("idempotency"))
        for (const auto& [k, id] : keys->asObject()) idempotency_[k] = id.asString();
    nextId_ = static_cast<uint64_t>(v.getInt("next_id", static_cast<int64_t>(payments_.size() + 1)));
}

}  // namespace tbill
