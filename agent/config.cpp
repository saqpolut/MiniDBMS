#include "config.h"

#include <set>
#include <stdexcept>
#include <string>

static std::vector<std::string> readFilterList(const YAML::Node& filtersNode, const std::string& key){
    std::vector<std::string> values;
    const YAML::Node listNode = filtersNode[key];

    if (!listNode){
        return values;
    }

    if (!listNode.IsSequence()){
        throw std::runtime_error("Настройка filters." + key + " должна быть списком строк");
    }

    for (const auto& item : listNode){
        if (!item.IsScalar()){
            throw std::runtime_error("Элемент filters." + key + " должен быть строкой");
        }

        const std::string value = item.as<std::string>();

        if (value.empty()){
            throw std::runtime_error("Элемент filters." + key + " не должен быть пустым");
        }

        values.push_back(value);
    }

    return values;
}

static EventFilters parseEventFilters(const YAML::Node& root){
    EventFilters filters;
    const YAML::Node filtersNode = root["filters"];

    if (!filtersNode){
        return filters;
    }

    if (!filtersNode.IsMap()){
        throw std::runtime_error("Раздел filters должен быть объектом");
    }

    for (const auto& item : filtersNode){
        const std::string key = item.first.as<std::string>();

        if (key != "exclude_processes" && key != "exclude_raw_contains"){
            throw std::runtime_error("Неизвестная настройка filters: " + key);
        }
    }

    filters.excludeProcesses = readFilterList(filtersNode, "exclude_processes");
    filters.excludeRawContains = readFilterList(filtersNode, "exclude_raw_contains");

    return filters;
}

static bool isSupportedSource(const std::string& name){
    return name == "syslog" || name == "auth" || name == "auditd" || name == "bash_history";
}

static std::vector<LogSource> readSources(const YAML::Node& root){
    const YAML::Node sourcesNode = root["sources"];

    if (!sourcesNode || !sourcesNode.IsMap()){
        throw std::runtime_error("Раздел sources отсутствует или не является объектом");
    }

    std::vector<LogSource> sources;
    std::set<std::string> names;
    std::set<std::string> paths;

    for (const auto& item : sourcesNode){
        const std::string name = item.first.as<std::string>();

        if (!item.second["enabled"].as<bool>()){
            continue;
        }

        const std::string path = item.second["path"].as<std::string>();

        if (path.empty()){
            throw std::runtime_error("Путь источника " + name + " пустой");
        }

        if (!isSupportedSource(name)){
            throw std::runtime_error("Неизвестный источник: " + name);
        }

        if (!names.insert(name).second){
            throw std::runtime_error("Повторяется имя источника: " + name);
        }

        if (!paths.insert(path).second){
            throw std::runtime_error("Повторяется путь источника: " + path);
        }

        sources.push_back({name, path});
    }

    if (sources.empty()){
        throw std::runtime_error("Нет включённых источников");
    }

    return sources;
}

AgentConfig loadConfig(const std::string& path){
    const YAML::Node root = YAML::LoadFile(path);

    AgentConfig config;
    config.host = root["server"]["host"].as<std::string>();
    config.port = root["server"]["port"].as<int>();
    config.database = root["database"]["name"].as<std::string>();
    config.collection = root["database"]["collection"].as<std::string>();

    const YAML::Node logging = root["logging"];

    if (!logging || !logging.IsMap()){
        throw std::runtime_error("Раздел logging отсутствует или не является объектом");
    }

    config.agentId = logging["agent_id"].as<std::string>();
    config.sendInterval = logging["send_interval"].as<int>();
    config.batchSize = logging["batch_size"].as<int>();
    config.queuePath = logging["queue_path"].as<std::string>();

    if (config.host.empty() || config.database.empty() || config.collection.empty()){
        throw std::runtime_error("Адрес сервера, имя базы и коллекции не должны быть пустыми");
    }

    if (config.port < 1 || config.port > 65535){
        throw std::runtime_error("Порт должен быть от 1 до 65535");
    }

    if (config.agentId.empty()){
        throw std::runtime_error("agent_id не должен быть пустым");
    }

    if (config.sendInterval < 1){
        throw std::runtime_error("send_interval должен быть не меньше 1 секунды");
    }

    if (config.batchSize < 1 || config.batchSize > MAX_BATCH_SIZE){
        throw std::runtime_error("batch_size должен быть от 1 до 100");
    }

    if (config.queuePath.empty()){
        throw std::runtime_error("queue_path не должен быть пустым");
    }

    config.sources = readSources(root);
    config.filters = parseEventFilters(root);

    return config;
}

bool shouldExcludeEvent(const nlohmann::json& event, const EventFilters& filters){
    const auto process = event.find("process");

    if (process != event.end() && process->is_string()){
        const std::string value = process->get<std::string>();

        for (const auto& excluded : filters.excludeProcesses){
            if (value == excluded){
                return true;
            }
        }
    }

    const auto rawLog = event.find("raw_log");

    if (rawLog != event.end() && rawLog->is_string()){
        const std::string value = rawLog->get<std::string>();

        for (const auto& pattern : filters.excludeRawContains){
            if (value.find(pattern) != std::string::npos){
                return true;
            }
        }
    }

    return false;
}
