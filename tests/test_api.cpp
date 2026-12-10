#include "api/api.h"
#include "test.h"

using namespace tbill;
using core::Value;

namespace {
struct Fixture {
    BillingEngine engine{EngineSettings{}, Date(2026, 5, 10).atUtc()};
    core::Router router;
    int mutations = 0;
    Fixture() {
        ApiOptions o;
        o.onMutation = [this] { ++mutations; };
        registerRoutes(router, engine, o);
    }
    Value call(const std::string& method, const std::string& path, const std::string& body = {}, int expect = 0,
               std::map<std::string, std::string> headers = {}) {
        core::Response r = router.call(method, path, body, headers);
        if (expect) CHECK_EQ(r.status, expect);
        return Value::parse(r.body);
    }
};
}  // namespace

TEST(api, end_to_end) {
    Fixture f;
    CHECK_EQ(f.call("GET", "/v1/health").getString("status"), std::string("ok"));
    Value cus = f.call("POST", "/v1/customers",
                       R"({"name":"Grace","email":"g@example.com","currency":"usd","default_payment_token":"tok_visa"})", 201);
    std::string id = cus.getString("id");
    f.call("POST", "/v1/plans", R"({"id":"team","currency":"USD","unit_amount":"49.00","nickname":"Team"})", 201);
    Value sub = f.call("POST", "/v1/subscriptions", R"({"customer":")" + id + R"(","plan":"team","quantity":3})", 201);
    CHECK_EQ(sub.getString("status"), std::string("active"));
    Value invoices = f.call("GET", "/v1/invoices?customer=" + id, {}, 200);
    REQUIRE(invoices.at("data").size() == 1);
    CHECK_EQ(invoices.at("data")[0].getInt("total"), int64_t(14700));
    CHECK_EQ(invoices.at("data")[0].getString("status"), std::string("paid"));
    Value adv = f.call("POST", "/v1/clock/advance", R"({"days":31})", 200);
    CHECK_EQ(adv.getInt("events"), int64_t(1));
    CHECK_EQ(f.call("GET", "/v1/invoices?customer=" + id).at("data").size(), size_t(2));
    Value tb = f.call("GET", "/v1/ledger/trial_balance", {}, 200);
    CHECK(tb.getBool("balanced"));
    CHECK(f.mutations >= 4);
    Value price = f.call("GET", "/v1/plans/team/price?quantity=2", {}, 200);
    CHECK_EQ(price.at("price").getInt("amount"), int64_t(9800));
}

TEST(api, errors_and_pagination) {
    Fixture f;
    f.call("GET", "/v1/customers/cus_missing", {}, 404);
    f.call("POST", "/v1/customers", "{not json", 400);
    f.call("POST", "/v1/plans", R"({"id":"p","currency":"???"})", 400);
    f.call("DELETE", "/v1/customers", {}, 405);
    for (int i = 0; i < 5; ++i) f.call("POST", "/v1/customers", R"({"name":"c"})", 201);
    Value page = f.call("GET", "/v1/customers?limit=2", {}, 200);
    CHECK_EQ(page.at("data").size(), size_t(2));
    CHECK(page.getBool("has_more"));
    std::string last = page.at("data")[1].getString("id");
    Value next = f.call("GET", "/v1/customers?limit=10&starting_after=" + last, {}, 200);
    CHECK_EQ(next.at("data").size(), size_t(3));
    CHECK(!next.getBool("has_more"));
}

TEST(api, ledger_close_and_fx) {
    Fixture f;
    f.call("POST", "/v1/ledger/close", R"({"period":"2026-04"})", 200);
    f.call("POST", "/v1/ledger/close", R"({"period":"2026-05"})", 409);
    f.call("POST", "/v1/fx_rates", R"({"from":"EUR","to":"USD","rate":"1.25","effective":"2026-01-01"})", 201);
    Value conv = f.call("GET", "/v1/fx/convert?amount=10&from=EUR&to=USD", {}, 200);
    CHECK_EQ(conv.at("to").getInt("amount"), int64_t(1250));
}

TEST(api, api_key_required) {
    BillingEngine engine;
    core::Router router;
    ApiOptions o;
    o.apiKey = "sekret";
    registerRoutes(router, engine, o);
    CHECK_EQ(router.call("GET", "/v1/customers").status, 401);
    CHECK_EQ(router.call("GET", "/v1/customers", {}, {{"Authorization", "Bearer sekret"}}).status, 200);
    CHECK_EQ(router.call("GET", "/v1/health").status, 200);
}
