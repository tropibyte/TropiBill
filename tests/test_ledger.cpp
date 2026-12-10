#include "ledger/ledger.h"
#include "test.h"

using namespace tbill;

TEST(ledger, balanced_entries_only) {
    Ledger l;
    JournalEntry e;
    e.date = Date(2026, 1, 5);
    e.lines = {{accounts::kCash, "USD", 100, 0}, {accounts::kRevenue, "USD", 0, 90}};
    CHECK_THROWS(l.post(e));
    e.lines[1].credit = 100;
    CHECK(!l.post(e).empty());
    JournalEntry mixed;
    mixed.date = Date(2026, 1, 5);
    mixed.lines = {{accounts::kCash, "USD", 100, 0}, {accounts::kRevenue, "EUR", 0, 100}};
    CHECK_THROWS(l.post(mixed));
    JournalEntry unknown;
    unknown.date = Date(2026, 1, 5);
    unknown.lines = {{"nope", "USD", 1, 0}, {accounts::kRevenue, "USD", 0, 1}};
    CHECK_THROWS(l.post(unknown));
    JournalEntry both;
    both.date = Date(2026, 1, 5);
    both.lines = {{accounts::kCash, "USD", 1, 1}, {accounts::kRevenue, "USD", 0, 0}};
    CHECK_THROWS(l.post(both));
}

TEST(ledger, balances_and_trial_balance) {
    Ledger l;
    l.postSimple(Date(2026, 1, 5), "sale", "in_1", accounts::kReceivable, accounts::kRevenue, "USD", 5000);
    l.postSimple(Date(2026, 1, 6), "pay", "in_1", accounts::kCash, accounts::kReceivable, "USD", 5000);
    l.postSimple(Date(2026, 2, 1), "sale", "in_2", accounts::kReceivable, accounts::kRevenue, "EUR", 700);
    CHECK_EQ(l.balance(accounts::kCash, "USD"), int64_t(5000));
    CHECK_EQ(l.balance(accounts::kReceivable, "USD"), int64_t(0));
    CHECK_EQ(l.balance(accounts::kRevenue, "USD"), int64_t(-5000));
    CHECK_EQ(l.balance(accounts::kReceivable, "EUR", Date(2026, 1, 31)), int64_t(0));
    core::Value tb = l.trialBalance();
    CHECK(tb.getBool("balanced"));
    CHECK_EQ(tb.at("rows").size(), size_t(5));
    CHECK_EQ(l.entries("in_1").size(), size_t(2));
    // a negative amount swaps the sides
    l.postSimple(Date(2026, 2, 2), "reverse", "in_2", accounts::kReceivable, accounts::kRevenue, "EUR", -700);
    CHECK_EQ(l.balance(accounts::kReceivable, "EUR"), int64_t(0));
}

TEST(ledger, period_close) {
    Ledger l;
    l.postSimple(Date(2026, 1, 10), "x", "r", accounts::kCash, accounts::kRevenue, "USD", 100);
    l.closeThrough(Date(2026, 1, 1));
    CHECK_EQ(l.closedThrough()->toString(), std::string("2026-01-31"));
    CHECK_THROWS(l.postSimple(Date(2026, 1, 15), "late", "r", accounts::kCash, accounts::kRevenue, "USD", 1));
    CHECK_THROWS(l.postSimple(Date(2025, 12, 31), "late", "r", accounts::kCash, accounts::kRevenue, "USD", 1));
    CHECK(!l.postSimple(Date(2026, 2, 1), "ok", "r", accounts::kCash, accounts::kRevenue, "USD", 1).empty());
    CHECK_THROWS(l.closeThrough(Date(2025, 11, 1)));
}

TEST(ledger, revenue_recognition) {
    Ledger l;
    l.postSimple(Date(2026, 4, 1), "invoice", "in_1", accounts::kReceivable, accounts::kDeferredRevenue, "USD", 3000);
    RecognitionSchedule s;
    s.reference = "in_1";
    s.currency = "USD";
    s.amount = 3000;
    s.start = Date(2026, 4, 1);
    s.end = Date(2026, 5, 1);
    l.addSchedule(s);
    CHECK_EQ(l.recognize(Date(2026, 4, 11)), 1);
    CHECK_EQ(l.balance(accounts::kRevenue, "USD"), int64_t(-1000));
    CHECK_EQ(l.recognize(Date(2026, 4, 11)), 0);
    l.recognize(Date(2026, 6, 1));
    CHECK_EQ(l.balance(accounts::kRevenue, "USD"), int64_t(-3000));
    CHECK_EQ(l.balance(accounts::kDeferredRevenue, "USD"), int64_t(0));
    Ledger copy;
    copy.loadJson(l.toJson());
    CHECK_EQ(copy.balance(accounts::kRevenue, "USD"), int64_t(-3000));
    CHECK_EQ(copy.entries().size(), l.entries().size());
}
