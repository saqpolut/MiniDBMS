#pragma once
#include <string>
#include <nlohmann/json.hpp>

using json = nlohmann::json;

bool matchesQuery(const json& doc, const json& query);