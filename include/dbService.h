#pragma once

#include <string>

#include <nlohmann/json.hpp>
#include "hashTable.h"

using json = nlohmann::json;

json findDoc(const HashMap& db, const json& query);
bool serialization(const HashMap& db, const std::string& filename);
bool deserialization(HashMap& db, const std::string& filename);
json processRequest(const json& request);