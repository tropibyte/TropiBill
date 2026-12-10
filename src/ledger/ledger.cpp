#include "ledger/ledger.h"

#include <algorithm>
#include <set>

#include "core/strings.h"
#include "money/money.h"

namespace tbill {

using core::Value;

const char* accountTypeName(AccountType t) {
    switch (t) {
        case AccountType::Asset: return "asset";
        case AccountType::Liability: return "liability";
        case AccountType::Revenue: return "revenue";
        case AccountType::Expense: return "expense";
        case AccountType::Equity: return "equity";
    }
    return "asset";
}

static AccountType parseAccountType(const std::string& s) {
    for (AccountType t : {AccountType::Asset, AccountType::Liability, AccountType::Revenue, AccountType::Expense,
                          AccountType::Equity})
        if (s == accountTypeName(t)) return t;
    throw std::invalid_argument("unknown account type '" + s + "'");
}

Value JournalEntry::toJson() const {
    Value v = Value::object();
    v.set("id", id);
    v.set("date", date.toString());
    v.set("memo", memo);
    v.set("reference", reference);
    Value lv = Value::array();
    for (const JournalLine& l : lines) {
        lv.push(Value::object(
            {{"account", l.account}, {"currency", l.currency}, {"debit", l.debit}, {"credit", l.credit}}));
    }
    v.set("lines", lv);
    return v;
}

JournalEntry JournalEntry::fromJson(const Value& v) {
    JournalEntry e;
    e.id = v.getString("id");
    e.date = Date::parse(v.getString("date"));
    e.memo = v.getString("memo");
    e.reference = v.getString("reference");
    if (const Value* lv = v.find("lines")) {
        for (const Value& l : lv->asArray())
            e.lines.push_back({l.getString("account"), core::toUpper(l.getString("currency", "USD")), l.getInt("debit"),
                               l.getInt("credit")});
    }
    return e;
}

Ledger::Ledger() {
    accounts_[accounts::kCash] = AccountType::Asset;
    accounts_[accounts::kReceivable] = AccountType::Asset;
    accounts_[accounts::kDeferredRevenue] = AccountType::Liability;
    accounts_[accounts::kRevenue] = AccountType::Revenue;
    accounts_[accounts::kTaxPayable] = AccountType::Liability;
    accounts_[accounts::kCustomerCredit] = AccountType::Liability;
    accounts_[accounts::kRefunds] = AccountType::Expense;
    accounts_[accounts::kBadDebt] = AccountType::Expense;
    accounts_[accounts::kFxGainLoss] = AccountType::Expense;
}

void Ledger::addAccount(const std::string& name, AccountType type) {
    if (name.empty()) throw LedgerError("account name is required");
    std::lock_guard<std::mutex> lock(mu_);
    auto it = accounts_.find(name);
    if (it != accounts_.end() && it->second != type) throw LedgerError("account '" + name + "' exists with another type");
    accounts_[name] = type;
}

bool Ledger::hasAccount(const std::string& name) const {
    std::lock_guard<std::mutex> lock(mu_);
    return accounts_.count(name) != 0;
}

AccountType Ledger::accountType(const std::string& name) const {
    std::lock_guard<std::mutex> lock(mu_);
    auto it = accounts_.find(name);
    if (it == accounts_.end()) throw LedgerError("unknown account '" + name + "'");
    return it->second;
}

void Ledger::validate(const JournalEntry& e) const {
    if (e.lines.size() < 2) throw LedgerError("a journal entry needs at least two lines");
    if (closedThrough_ && e.date < *closedThrough_)
        throw LedgerError("period is closed: cannot post on " + e.date.toString());
    std::map<std::string, std::pair<int64_t, int64_t>> perCurrency;
    for (const JournalLine& l : e.lines) {
        if (!accounts_.count(l.account)) throw LedgerError("unknown account '" + l.account + "'");
        if (!findCurrency(l.currency)) throw LedgerError("unknown currency '" + l.currency + "'");
        if (l.debit < 0 || l.credit < 0) throw LedgerError("debits and credits must not be negative");
        if ((l.debit == 0) == (l.credit == 0)) throw LedgerError("each line needs exactly one of debit or credit");
        auto& totals = perCurrency[l.currency];
        totals.first += l.debit;
        totals.second += l.credit;
    }
    for (const auto& [cur, totals] : perCurrency) {
        if (totals.first != totals.second)
            throw LedgerError(core::format("entry does not balance in %s: debits %lld, credits %lld", cur.c_str(),
                                           static_cast<long long>(totals.first),
                                           static_cast<long long>(totals.second)));
    }
}

std::string Ledger::post(JournalEntry entry) {
    std::lock_guard<std::mutex> lock(mu_);
    validate(entry);
    entry.id = core::format("je_%06llu", static_cast<unsigned long long>(nextId_++));
    entries_.push_back(entry);
    return entry.id;
}

std::string Ledger::postSimple(const Date& date, const std::string& memo, const std::string& reference,
                               const std::string& debitAccount, const std::string& creditAccount,
                               const std::string& currency, int64_t amount) {
    if (amount == 0) return {};
    JournalEntry e;
    e.date = date;
    e.memo = memo;
    e.reference = reference;
    if (amount > 0) {
        e.lines.push_back({debitAccount, currency, amount, 0});
        e.lines.push_back({creditAccount, currency, 0, amount});
    } else {
        e.lines.push_back({creditAccount, currency, -amount, 0});
        e.lines.push_back({debitAccount, currency, 0, -amount});
    }
    return post(std::move(e));
}

int64_t Ledger::balance(const std::string& account, const std::string& currency, std::optional<Date> asOf) const {
    std::lock_guard<std::mutex> lock(mu_);
    int64_t b = 0;
    for (const JournalEntry& e : entries_) {
        if (asOf && e.date > *asOf) continue;
        for (const JournalLine& l : e.lines)
            if (l.account == account && l.currency == currency) b += l.debit - l.credit;
    }
    return b;
}

Value Ledger::trialBalance(std::optional<Date> asOf) const {
    std::lock_guard<std::mutex> lock(mu_);
    std::map<std::pair<std::string, std::string>, std::pair<int64_t, int64_t>> rows;
    for (const JournalEntry& e : entries_) {
        if (asOf && e.date > *asOf) continue;
        for (const JournalLine& l : e.lines) {
            auto& r = rows[{l.account, l.currency}];
            r.first += l.debit;
            r.second += l.credit;
        }
    }
    Value out = Value::object();
    Value arr = Value::array();
    std::map<std::string, std::pair<int64_t, int64_t>> totals;
    for (const auto& [key, r] : rows) {
        Value row = Value::object();
        row.set("account", key.first);
        row.set("type", accountTypeName(accounts_.at(key.first)));
        row.set("currency", key.second);
        row.set("debits", r.first);
        row.set("credits", r.second);
        row.set("balance", r.first - r.second);
        arr.push(row);
        totals[key.second].first += r.first;
        totals[key.second].second += r.second;
    }
    out.set("as_of", asOf ? Value(asOf->toString()) : Value());
    out.set("rows", arr);
    Value tv = Value::object();
    bool balanced = true;
    for (const auto& [cur, t] : totals) {
        tv.set(cur, Value::object({{"debits", t.first}, {"credits", t.second}}));
        if (t.first != t.second) balanced = false;
    }
    out.set("totals", tv);
    out.set("balanced", balanced);
    return out;
}

std::vector<JournalEntry> Ledger::entries(const std::string& reference) const {
    std::lock_guard<std::mutex> lock(mu_);
    if (reference.empty()) return entries_;
    std::vector<JournalEntry> out;
    for (const JournalEntry& e : entries_)
        if (e.reference == reference) out.push_back(e);
    return out;
}

void Ledger::closeThrough(const Date& lastDay) {
    std::lock_guard<std::mutex> lock(mu_);
    Date end = lastDay.endOfMonth();
    if (closedThrough_ && end < *closedThrough_) throw LedgerError("cannot reopen a closed period");
    closedThrough_ = end;
}

std::optional<Date> Ledger::closedThrough() const {
    std::lock_guard<std::mutex> lock(mu_);
    return closedThrough_;
}

void Ledger::addSchedule(RecognitionSchedule s) {
    if (s.end <= s.start) throw LedgerError("recognition schedule needs a non-empty period");
    std::lock_guard<std::mutex> lock(mu_);
    schedules_.push_back(std::move(s));
}

int Ledger::recognize(const Date& asOf) {
    std::vector<JournalEntry> toPost;
    {
        std::lock_guard<std::mutex> lock(mu_);
        for (RecognitionSchedule& s : schedules_) {
            if (s.recognized == s.amount) continue;
            int64_t total = daysBetween(s.start, s.end);
            int64_t elapsed = std::clamp<int64_t>(daysBetween(s.start, asOf), 0, total);
            int64_t earned = mulDiv(s.amount, elapsed, total, Rounding::HalfEven);
            int64_t delta = earned - s.recognized;
            if (delta == 0) continue;
            JournalEntry e;
            e.date = asOf.addDays(-1) < s.start ? s.start : asOf.addDays(-1);
            if (closedThrough_ && e.date <= *closedThrough_) e.date = closedThrough_->addDays(1);
            e.memo = "revenue recognition";
            e.reference = s.reference;
            if (delta > 0) {
                e.lines.push_back({accounts::kDeferredRevenue, s.currency, delta, 0});
                e.lines.push_back({accounts::kRevenue, s.currency, 0, delta});
            } else {
                e.lines.push_back({accounts::kRevenue, s.currency, -delta, 0});
                e.lines.push_back({accounts::kDeferredRevenue, s.currency, 0, -delta});
            }
            s.recognized = earned;
            toPost.push_back(std::move(e));
        }
    }
    for (JournalEntry& e : toPost) post(std::move(e));
    return static_cast<int>(toPost.size());
}

std::vector<RecognitionSchedule> Ledger::schedules() const {
    std::lock_guard<std::mutex> lock(mu_);
    return schedules_;
}

Value Ledger::toJson() const {
    std::lock_guard<std::mutex> lock(mu_);
    Value v = Value::object();
    Value acc = Value::object();
    for (const auto& [name, type] : accounts_) acc.set(name, accountTypeName(type));
    v.set("accounts", acc);
    Value ev = Value::array();
    for (const JournalEntry& e : entries_) ev.push(e.toJson());
    v.set("entries", ev);
    Value sv = Value::array();
    for (const RecognitionSchedule& s : schedules_) {
        sv.push(Value::object({{"reference", s.reference},
                               {"currency", s.currency},
                               {"amount", s.amount},
                               {"start", s.start.toString()},
                               {"end", s.end.toString()},
                               {"recognized", s.recognized}}));
    }
    v.set("schedules", sv);
    v.set("closed_through", closedThrough_ ? Value(closedThrough_->toString()) : Value());
    v.set("next_id", static_cast<long long>(nextId_));
    return v;
}

void Ledger::loadJson(const Value& v) {
    std::lock_guard<std::mutex> lock(mu_);
    if (const Value* acc = v.find("accounts"))
        for (const auto& [name, type] : acc->asObject()) accounts_[name] = parseAccountType(type.asString());
    entries_.clear();
    if (const Value* ev = v.find("entries"))
        for (const Value& e : ev->asArray()) entries_.push_back(JournalEntry::fromJson(e));
    schedules_.clear();
    if (const Value* sv = v.find("schedules")) {
        for (const Value& s : sv->asArray()) {
            RecognitionSchedule r;
            r.reference = s.getString("reference");
            r.currency = s.getString("currency");
            r.amount = s.getInt("amount");
            r.start = Date::parse(s.getString("start"));
            r.end = Date::parse(s.getString("end"));
            r.recognized = s.getInt("recognized");
            schedules_.push_back(r);
        }
    }
    std::string closed = v.getString("closed_through");
    closedThrough_ = closed.empty() ? std::nullopt : std::optional<Date>(Date::parse(closed));
    nextId_ = static_cast<uint64_t>(v.getInt("next_id", static_cast<int64_t>(entries_.size() + 1)));
}

}  // namespace tbill
