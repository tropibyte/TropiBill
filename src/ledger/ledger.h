// Double-entry general ledger.
//
// Every financial event is a journal entry whose debits equal its credits in
// each currency. Account balances are kept per currency. Closing a period
// (a calendar month) makes all entries dated on or before its last day
// immutable: later postings into it are rejected.
#pragma once

#include <cstdint>
#include <map>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

#include "core/json.h"
#include "time/date.h"

namespace tbill {

enum class AccountType { Asset, Liability, Revenue, Expense, Equity };
const char* accountTypeName(AccountType t);

namespace accounts {
inline const char* const kCash = "cash";
inline const char* const kReceivable = "accounts_receivable";
inline const char* const kDeferredRevenue = "deferred_revenue";
inline const char* const kRevenue = "revenue";
inline const char* const kTaxPayable = "tax_payable";
inline const char* const kCustomerCredit = "customer_credit";
inline const char* const kRefunds = "refunds";
inline const char* const kBadDebt = "bad_debt";
inline const char* const kFxGainLoss = "fx_gain_loss";
}  // namespace accounts

struct JournalLine {
    std::string account;
    std::string currency;
    int64_t debit = 0;
    int64_t credit = 0;
};

struct JournalEntry {
    std::string id;
    Date date;
    std::string memo;
    std::string reference;  // invoice / payment id
    std::vector<JournalLine> lines;

    core::Value toJson() const;
    static JournalEntry fromJson(const core::Value& v);
};

class LedgerError : public std::runtime_error {
public:
    using std::runtime_error::runtime_error;
};

// Revenue deferred at invoicing and recognized evenly over a service period.
struct RecognitionSchedule {
    std::string reference;
    std::string currency;
    int64_t amount = 0;
    Date start;  // first service day
    Date end;    // exclusive
    int64_t recognized = 0;
};

class Ledger {
public:
    Ledger();

    void addAccount(const std::string& name, AccountType type);
    bool hasAccount(const std::string& name) const;
    AccountType accountType(const std::string& name) const;

    // Validates and posts; returns the entry id. Throws LedgerError.
    std::string post(JournalEntry entry);

    // Builders for the common two-line entry.
    std::string postSimple(const Date& date, const std::string& memo, const std::string& reference,
                           const std::string& debitAccount, const std::string& creditAccount,
                           const std::string& currency, int64_t amount);

    // Balance as debits minus credits (natural sign for assets/expenses).
    int64_t balance(const std::string& account, const std::string& currency,
                    std::optional<Date> asOf = std::nullopt) const;

    // Rows of (account, currency, debit total, credit total) up to asOf.
    core::Value trialBalance(std::optional<Date> asOf = std::nullopt) const;
    std::vector<JournalEntry> entries(const std::string& reference = {}) const;

    // Closes every month up to and including the one containing `lastDay`.
    void closeThrough(const Date& lastDay);
    std::optional<Date> closedThrough() const;

    void addSchedule(RecognitionSchedule s);
    // Recognizes deferred revenue earned up to (but not including) `asOf`;
    // returns the number of entries posted.
    int recognize(const Date& asOf);
    std::vector<RecognitionSchedule> schedules() const;

    core::Value toJson() const;
    void loadJson(const core::Value& v);

private:
    void validate(const JournalEntry& e) const;

    mutable std::mutex mu_;
    std::map<std::string, AccountType> accounts_;
    std::vector<JournalEntry> entries_;
    std::vector<RecognitionSchedule> schedules_;
    std::optional<Date> closedThrough_;
    uint64_t nextId_ = 1;
};

}  // namespace tbill
