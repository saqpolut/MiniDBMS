#pragma once

#include <nlohmann/json.hpp>
#include <yaml-cpp/yaml.h>
#include <string>
#include <vector>

struct LogSource{
    std::string name;
    std::string path;
};

struct EventFilters{
    std::vector<std::string> excludeProcesses;
    std::vector<std::string> excludeRawContains;
};

struct AgentConfig{
    std::string host;
    int port = 0;

    std::string database;
    std::string collection;

    std::string agentId;
    int sendInterval = 0;
    int batchSize = 0;
    std::string queuePath;

    std::vector<LogSource> sources;
    EventFilters filters;
};

constexpr int MAX_BATCH_SIZE = 100;

AgentConfig loadConfig(const std::string& path);
bool shouldExcludeEvent(const nlohmann::json& event, const EventFilters& filters);