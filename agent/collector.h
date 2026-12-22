#pragma once

#include <ctime>
#include <string>
#include <nlohmann/json.hpp>

nlohmann::json parseSystemLog(const std::string& line, const std::string& source);
nlohmann::json parseBashHistoryCommand(const std::string& command, std::time_t timestamp);
nlohmann::json parseAuditLog(const std::string& line);
bool parseBashHistoryTimestamp(const std::string& line, std::time_t& timestamp);