#pragma once

#include <string>
#include <nlohmann/json.hpp>

bool sendBatch(
    const std::string& host,
    int port,
    const std::string& database,
    const std::string& collection,
    const std::string& agentId,
    const nlohmann::json& events
);
