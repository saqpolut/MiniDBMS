#include "common.h"

#include <algorithm>
#include <cctype>


nlohmann::json makeEvent(const std::string& source, const std::string& rawLog){
    return {
        {"timestamp", nullptr},
        {"hostname", nullptr},
        {"source", source},
        {"event_type", nullptr},
        {"severity", nullptr},
        {"user", nullptr},
        {"process", nullptr},
        {"command", nullptr},
        {"raw_log", rawLog}
    };
}

std::string formatUtcTime(std::time_t value){
    std::tm utc{};

    if (gmtime_r(&value, &utc) == nullptr){
        return {};
    }

    char buffer[32];

    if (std::strftime(buffer, sizeof(buffer), "%Y-%m-%dT%H:%M:%SZ", &utc) == 0){
        return {};
    }

    return buffer;
}

std::string utcNow(){
    return formatUtcTime(std::time(nullptr));
}

std::string trim(const std::string& value){
    const std::size_t first = value.find_first_not_of(" \t\r\n");

    if (first == std::string::npos){
        return {};
    }

    const std::size_t last = value.find_last_not_of(" \t\r\n");
    return value.substr(first, last - first + 1);
}

std::string toLower(std::string value){
    std::transform(value.begin(), value.end(), value.begin(), [](unsigned char character){
        return static_cast<char>(std::tolower(character));
    });
    return value;
}
