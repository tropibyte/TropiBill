// REST API for TropiBill.
#pragma once

#include <functional>
#include <string>

#include "core/http.h"
#include "engine/engine.h"

namespace tbill {

struct ApiOptions {
    // Called after every request that changed state (to persist a snapshot).
    std::function<void()> onMutation;
    // When non-empty, every request must send "Authorization: Bearer <key>".
    std::string apiKey;
};

void registerRoutes(core::Router& router, BillingEngine& engine, ApiOptions options = {});

// Saves/loads engine snapshots atomically (write to a temp file, then rename).
bool saveSnapshot(const BillingEngine& engine, const std::string& path, std::string* error = nullptr);
bool loadSnapshot(BillingEngine& engine, const std::string& path, std::string* error = nullptr);

}  // namespace tbill
