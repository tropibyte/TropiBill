// tbilld: the TropiBill server.
//
//   tbilld [--config=tropibill.conf] [--server.port=8420] [--storage.data_dir=data]
//
// The billing clock follows the wall clock unless clock.mode = manual, in
// which case it only moves through POST /v1/clock/advance.
#include <atomic>
#include <chrono>
#include <csignal>
#include <cstdio>
#include <filesystem>
#include <mutex>
#include <thread>

#include "api/api.h"
#include "core/config.h"
#include "core/log.h"
#include "core/strings.h"

using namespace tbill;

namespace {
std::atomic<bool> g_stop{false};
void onSignal(int) { g_stop = true; }

Instant wallClock() {
    return std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch()).count();
}
}  // namespace

int main(int argc, char** argv) {
    core::Config cfg;
    std::string configPath = "tropibill.conf";
    for (int i = 1; i < argc; ++i) {
        std::string a = argv[i];
        if (core::startsWith(a, "--config=")) configPath = a.substr(9);
        if (a == "--help" || a == "-h") {
            std::printf("usage: tbilld [--config=FILE] [--section.key=value ...]\n");
            return 0;
        }
    }
    std::string err;
    if (std::filesystem::exists(configPath) && !cfg.loadFile(configPath, &err)) {
        std::fprintf(stderr, "%s\n", err.c_str());
        return 1;
    }
    cfg.applyArgs(argc, argv);

    core::LogLevel level;
    if (core::parseLogLevel(cfg.getString("log.level", "info"), level)) core::setLogLevel(level);

    EngineSettings settings;
    settings.rounding = parseRounding(cfg.getString("billing.rounding", "half_even"));
    settings.invoicePrefix = cfg.getString("billing.invoice_prefix", "TB");
    settings.reportingCurrency = core::toUpper(cfg.getString("billing.reporting_currency", "USD"));
    settings.daysUntilDue = static_cast<int>(cfg.getInt("billing.days_until_due", 0));
    std::string dunning = cfg.getString("dunning.retry_days", "1,3,5,7");
    settings.dunningDays.clear();
    for (const std::string& d : core::split(dunning, ',', true)) settings.dunningDays.push_back(static_cast<int>(core::parseInt(d).value_or(1)));
    settings.finalAction = cfg.getString("dunning.final_action", "cancel") == "leave_past_due" ? FinalDunningAction::LeavePastDue
                                                                                              : FinalDunningAction::Cancel;
    bool manualClock = cfg.getString("clock.mode", "wall") == "manual";
    Instant start = manualClock && cfg.has("clock.start") ? parseInstant(cfg.getString("clock.start")) : wallClock();

    BillingEngine engine(settings, start);
    std::string dataDir = cfg.getString("storage.data_dir", "data");
    std::filesystem::create_directories(dataDir);
    std::string snapshotPath = (std::filesystem::path(dataDir) / "tropibill.json").string();
    if (std::filesystem::exists(snapshotPath)) {
        if (!loadSnapshot(engine, snapshotPath, &err)) {
            core::logError("tbilld", err);
            return 1;
        }
        core::logInfo("tbilld", "loaded " + snapshotPath);
    }

    std::mutex saveMu;
    ApiOptions api;
    api.apiKey = cfg.getString("server.api_key");
    api.onMutation = [&] {
        std::lock_guard<std::mutex> lock(saveMu);
        std::string e;
        if (!saveSnapshot(engine, snapshotPath, &e)) core::logError("tbilld", e);
    };
    core::Router router;
    registerRoutes(router, engine, api);

    core::ServerOptions so;
    so.host = cfg.getString("server.host", "127.0.0.1");
    so.port = static_cast<uint16_t>(cfg.getInt("server.port", 8420));
    so.threads = static_cast<int>(cfg.getInt("server.threads", 4));
    so.serverName = "tbilld";
    core::Server server(router, so);
    if (!server.start(&err)) {
        core::logError("tbilld", err);
        return 1;
    }
    core::logInfo("tbilld", core::format("listening on %s:%u (clock %s)", so.host.c_str(), server.port(),
                                         manualClock ? "manual" : "wall"));
    std::signal(SIGINT, onSignal);
    std::signal(SIGTERM, onSignal);
    while (!g_stop) {
        std::this_thread::sleep_for(std::chrono::seconds(1));
        if (!manualClock) {
            Instant t = wallClock();
            if (t > engine.now() && engine.advanceTo(t) > 0) api.onMutation();
        }
    }
    server.stop();
    api.onMutation();
    core::logInfo("tbilld", "stopped");
    return 0;
}
