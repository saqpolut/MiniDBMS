#pragma once

#include <ctime>
#include <string>
#include <nlohmann/json.hpp>

std::string formatUtcTime(std::time_t value);
std::string utcNow();
std::string trim(const std::string& value);
std::string toLower(std::string value);
nlohmann::json makeEvent(const std::string& source, const std::string& rawLog);