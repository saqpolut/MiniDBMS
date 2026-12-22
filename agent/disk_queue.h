#pragma once

#include <cstddef>
#include <string>
#include <nlohmann/json.hpp>

bool appendToDiskQueue(const std::string& path, const nlohmann::json& events, std::string& error);
bool peekDiskQueue(const std::string& path, std::size_t maxCount, nlohmann::json& result, std::string& error);
bool removeFromDiskQueue(const std::string& path, std::size_t count, std::string& error);