// Payments: a deterministic simulated card gateway and a payment service with
// idempotency keys.
//
// Test tokens:
//   tok_visa, tok_mastercard   always succeed
//   tok_decline                card_declined
//   tok_insufficient           insufficient_funds
//   tok_expired                expired_card
//   tok_timeout                the charge is captured but the gateway answers
//                              processing_error (as when a response is lost)
//   tok_fail_<n>               the first n charges fail, later ones succeed
#pragma once

#include <cstdint>
#include <map>
#include <mutex>
#include <string>
#include <vector>

#include "core/json.h"
#include "time/date.h"

namespace tbill {

enum class ChargeOutcome { Succeeded, Declined, InsufficientFunds, ExpiredCard, ProcessingError };
const char* outcomeCode(ChargeOutcome o);

struct GatewayResult {
    ChargeOutcome outcome = ChargeOutcome::Succeeded;
    std::string reference;  // set when money moved
    std::string message;
};

struct Capture {
    std::string reference;
    std::string token;
    int64_t amount = 0;
    std::string currency;
    int64_t refunded = 0;
};

class Gateway {
public:
    GatewayResult charge(const std::string& token, int64_t amount, const std::string& currency);
    GatewayResult refund(const std::string& reference, int64_t amount);

    std::vector<Capture> captures() const;
    int64_t capturedTotal(const std::string& currency) const;
    void reset();

    core::Value toJson() const;
    void loadJson(const core::Value& v);

private:
    mutable std::mutex mu_;
    std::vector<Capture> captures_;
    std::map<std::string, int> attemptsByToken_;
    uint64_t nextRef_ = 1;
};

enum class PaymentStatus { Succeeded, Failed, Refunded, PartiallyRefunded };
const char* paymentStatusName(PaymentStatus s);

struct Payment {
    std::string id;
    std::string invoiceId;
    std::string customerId;
    int64_t amount = 0;
    std::string currency;
    PaymentStatus status = PaymentStatus::Failed;
    std::string failureCode;
    std::string failureMessage;
    std::string gatewayReference;
    std::string idempotencyKey;
    int64_t amountRefunded = 0;
    Instant created = 0;

    bool succeeded() const { return status != PaymentStatus::Failed; }
    core::Value toJson() const;
    static Payment fromJson(const core::Value& v);
};

struct ChargeRequest {
    std::string invoiceId;
    std::string customerId;
    std::string token;
    int64_t amount = 0;
    std::string currency;
    std::string idempotencyKey;  // optional
};

class PaymentService {
public:
    explicit PaymentService(Gateway& gateway) : gateway_(gateway) {}

    // Charges the card. A request repeated with the same idempotency key
    // returns the first request's payment instead of charging again.
    Payment charge(const ChargeRequest& req, Instant now);
    // Refunds part or all of a successful payment.
    Payment refund(const std::string& paymentId, int64_t amount, Instant now);

    Payment get(const std::string& id) const;  // throws std::out_of_range
    std::vector<Payment> forInvoice(const std::string& invoiceId) const;
    std::vector<Payment> all() const;

    core::Value toJson() const;
    void loadJson(const core::Value& v);

private:
    Gateway& gateway_;
    mutable std::mutex mu_;
    std::map<std::string, Payment> payments_;
    std::map<std::string, std::string> idempotency_;  // key -> payment id
    uint64_t nextId_ = 1;
};

}  // namespace tbill
