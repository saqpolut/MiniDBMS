#include "collector.h"
#include "common.h"

#include <pwd.h>
#include <unistd.h>

#include <cctype>
#include <cerrno>
#include <cstdlib>
#include <ctime>
#include <regex>
#include <set>
#include <string>

static const std::string& localHostname(){
    static const std::string hostname = []{
        char buffer[256] = {};

        if (gethostname(buffer, sizeof(buffer) - 1) == 0){
            return trim(std::string(buffer));
        }
        return std::string();
    }();

    return hostname;
}

static std::string currentUserName(){
    const struct passwd* account = getpwuid(geteuid());

    if (account != nullptr && account->pw_name != nullptr){
        return account->pw_name;
    }

    const char* environmentUser = std::getenv("USER");
    return environmentUser != nullptr ? environmentUser : std::string();
}

static void setNullableString(nlohmann::json& event, const char* field, const std::string& value){
    event[field] = value.empty() ? nlohmann::json(nullptr) : nlohmann::json(value);
}

static bool isLeapYear(int year){
    return (year % 4 == 0 && year % 100 != 0) || year % 400 == 0;
}

static int daysInMonth(int year, int month){
    static const int days[] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};

    if (month < 1 || month > 12){
        return 0;
    }

    if (month == 2 && isLeapYear(year)){
        return 29;
    }

    return days[month - 1];
}

static bool makeUtcTimestamp(int year, int month, int day, int hour, int minute, int second, long offsetSeconds, std::string& result){
    if (month < 1 || month > 12 || day < 1 || day > daysInMonth(year, month) ||
        hour < 0 || hour > 23 || minute < 0 || minute > 59 || second < 0 || second > 59){
        return false;
    }

    std::tm value{};
    value.tm_year = year - 1900;
    value.tm_mon = month - 1;
    value.tm_mday = day;
    value.tm_hour = hour;
    value.tm_min = minute;
    value.tm_sec = second;
    value.tm_isdst = 0;

    errno = 0;
    const std::time_t utc = timegm(&value);

    if (utc == static_cast<std::time_t>(-1) && errno != 0){
        return false;
    }

    result = formatUtcTime(utc - offsetSeconds);
    return !result.empty();
}

static bool parseIsoTimestamp(const std::string& text, std::string& result){
    static const std::regex pattern(
        R"(^([0-9]{4})-([0-9]{2})-([0-9]{2})T([0-9]{2}):([0-9]{2}):([0-9]{2})(?:\.[0-9]+)?(Z|[+-][0-9]{2}:[0-9]{2})$)"
    );

    std::smatch parts;

    if (!std::regex_match(text, parts, pattern)){
        return false;
    }

    const int year = std::stoi(parts[1].str());
    const int month = std::stoi(parts[2].str());
    const int day = std::stoi(parts[3].str());
    const int hour = std::stoi(parts[4].str());
    const int minute = std::stoi(parts[5].str());
    const int second = std::stoi(parts[6].str());
    const std::string zone = parts[7].str();
    long offsetSeconds = 0;

    if (zone != "Z"){
        const int sign = (zone[0] == '-') ? -1 : 1;
        const int offsetHour = std::stoi(zone.substr(1, 2));
        const int offsetMinute = std::stoi(zone.substr(4, 2));

        if (offsetHour > 23 || offsetMinute > 59){
            return false;
        }

        offsetSeconds = sign * (offsetHour * 3600L + offsetMinute * 60L);
    }

    return makeUtcTimestamp(year, month, day, hour, minute, second, offsetSeconds, result);
}

static bool parseClassicTimestamp(const std::string& text, std::string& result){
    static const std::regex pattern(
        R"(^(Jan|Feb|Mar|Apr|May|Jun|Jul|Aug|Sep|Oct|Nov|Dec)\s+([0-9]{1,2})\s+([0-9]{2}):([0-9]{2}):([0-9]{2})$)"
    );

    static const char* months[] = {
        "Jan", "Feb", "Mar", "Apr", "May", "Jun",
        "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"
    };

    std::smatch parts;

    if (!std::regex_match(text, parts, pattern)){
        return false;
    }

    int month = 0;

    for (int i = 0; i < 12; ++i){
        if (parts[1].str() == months[i]){
            month = i + 1;
            break;
        }
    }

    if (month == 0){
        return false;
    }

    const int day = std::stoi(parts[2].str());
    const int hour = std::stoi(parts[3].str());
    const int minute = std::stoi(parts[4].str());
    const int second = std::stoi(parts[5].str());

    if (hour > 23 || minute > 59 || second > 59){
        return false;
    }

    const std::time_t now = std::time(nullptr);
    std::tm localNow{};

    if (localtime_r(&now, &localNow) == nullptr){
        return false;
    }

    int year = localNow.tm_year + 1900;

    if (day < 1 || day > daysInMonth(year, month)){
        return false;
    }

    std::tm value{};
    value.tm_year = year - 1900;
    value.tm_mon = month - 1;
    value.tm_mday = day;
    value.tm_hour = hour;
    value.tm_min = minute;
    value.tm_sec = second;
    value.tm_isdst = -1;

    errno = 0;
    std::time_t epoch = std::mktime(&value);

    if (epoch == static_cast<std::time_t>(-1) && errno != 0){
        return false;
    }

    if (epoch > now + 86400){
        --year;

        if (day > daysInMonth(year, month)){
            return false;
        }

        value.tm_year = year - 1900;
        value.tm_mday = day;
        value.tm_isdst = -1;

        errno = 0;
        epoch = std::mktime(&value);

        if (epoch == static_cast<std::time_t>(-1) && errno != 0){
            return false;
        }
    }

    result = formatUtcTime(epoch);
    return !result.empty();
}

static bool contains(const std::string& text, const char* fragment){
    return text.find(fragment) != std::string::npos;
}

static bool containsFailure(const std::string& line){
    static const std::regex failurePattern(
        R"(\b(?:res|result)=(?:failed|no|denied)\b|\bsuccess=(?:no|0)\b|authentication failure|Failed password|a password is required|Permission denied|Access denied)",
        std::regex::icase
    );

    return std::regex_search(line, failurePattern);
}

static std::string classifySystemEvent(const std::string& lowerLine, const std::string& source, bool failure){
    if (failure && (source == "auth" || contains(lowerLine, "authentication failure") || contains(lowerLine, "failed password"))){
        return "auth_failure";
    }

    if (source == "auth"){
        if (contains(lowerLine, "command=")){
            return "sudo_command";
        }

        if (contains(lowerLine, "session opened")){
            return "session_open";
        }

        if (contains(lowerLine, "session closed")){
            return "session_close";
        }

        if (contains(lowerLine, "accepted ")){
            return "user_login";
        }

        return "auth_event";
    }

    if (contains(lowerLine, "session opened")){
        return "session_open";
    }

    if (contains(lowerLine, "session closed")){
        return "session_close";
    }

    if (contains(lowerLine, "starting ") || contains(lowerLine, "started ")){
        return "service_start";
    }

    if (contains(lowerLine, "stopping ") || contains(lowerLine, "stopped ") || contains(lowerLine, "deactivated successfully")){
        return "service_stop";
    }

    if (contains(lowerLine, "warning") || contains(lowerLine, "error") || contains(lowerLine, "failed") || contains(lowerLine, "denied")){
        return "system_warning";
    }

    return "system_message";
}

static std::string severityForEvent(const std::string& eventType, bool failure){
    static const std::set<std::string> lowEvents = {
        "service_start", "service_stop", "session_open", "session_close",
        "system_warning", "syscall", "execve", "proctitle",
        "user_acct", "user_start", "user_end",
        "cred_acq", "cred_refr", "cred_disp"
    };

    if (failure || eventType == "auth_failure"){
        return "high";
    }

    if (eventType == "sudo_command" || eventType == "user_cmd" ||  eventType == "user_login" || eventType == "login"){
        return "medium";
    }

    if (lowEvents.count(eventType) != 0){
        return "low";
    }

    return "info";
}

static bool isHexString(const std::string& value){
    if (value.size() < 4 || (value.size() % 2) != 0){
        return false;
    }

    for (unsigned char character : value){
        if (!std::isxdigit(character)){
            return false;
        }
    }

    return true;
}

static std::string decodeAuditHex(const std::string& hex){
    std::string decoded;
    decoded.reserve(hex.size() / 2);

    for (std::size_t i = 0; i + 1 < hex.size(); i += 2){
        const int value = std::stoi(hex.substr(i, 2), nullptr, 16);

        if (value == 0){
            if (!decoded.empty() && decoded.back() != ' '){
                decoded.push_back(' ');
            }
        }else{
            decoded.push_back(static_cast<char>(value));
        }
    }

    return trim(decoded);
}

static bool extractAuditField(const std::string& line, const std::regex& pattern, std::string& value, bool decodeHex){
    std::smatch match;

    if (!std::regex_search(line, match, pattern)){
        return false;
    }

    value = match[1].str();

    if (value.size() >= 2 && value.front() == '"' && value.back() == '"'){
        value = value.substr(1, value.size() - 2);
    }

    if (decodeHex && isHexString(value)){
        value = decodeAuditHex(value);
    }

    value = trim(value);
    return !value.empty();
}

static bool isUnsetUser(const std::string& value){
    return value.empty() || value == "unset" || value == "unknown" || value == "?" || value == "(null)" || value == "4294967295";
}

static std::string resolveNumericUser(const std::string& text){
    if (isUnsetUser(text)){
        return {};
    }

    try{
        const unsigned long uid = std::stoul(text);

        if (uid == 4294967295UL){
            return {};
        }

        const struct passwd* account = getpwuid(static_cast<uid_t>(uid));

        if (account != nullptr && account->pw_name != nullptr){
            return account->pw_name;
        }
    }catch(const std::exception&){
    }

    return text;
}

static std::string auditUser(const std::string& line){
    static const std::regex quotedPatterns[] = {
        std::regex(R"rx((?:^|[^A-Za-z0-9_-])AUID="([^"]*)")rx"),
        std::regex(R"rx((?:^|[^A-Za-z0-9_-])acct="([^"]*)")rx"),
        std::regex(R"rx((?:^|[^A-Za-z0-9_-])UID="([^"]*)")rx")
    };

    static const std::regex numericPatterns[] = {
        std::regex(R"((?:^|[^A-Za-z0-9_-])auid=([0-9]+))"),
        std::regex(R"((?:^|[^A-Za-z0-9_-])uid=([0-9]+))")
    };

    std::smatch match;

    for (const auto& pattern : quotedPatterns){
        if (std::regex_search(line, match, pattern)){
            const std::string value = trim(match[1].str());

            if (!isUnsetUser(value)){
                return value;
            }
        }
    }

    for (const auto& pattern : numericPatterns){
        if (std::regex_search(line, match, pattern)){
            const std::string value = resolveNumericUser(match[1].str());

            if (!value.empty()){
                return value;
            }
        }
    }
    return {};
}

static std::string auditProcess(const std::string& line){
    static const std::regex commPattern(R"rx((?:^|[^A-Za-z0-9_-])comm="([^"]*)")rx");
    static const std::regex exePattern(R"rx((?:^|[^A-Za-z0-9_-])exe="([^"]*)")rx");

    std::smatch match;

    if (std::regex_search(line, match, commPattern)){
        const std::string value = trim(match[1].str());

        if (!value.empty() && value != "(null)" && value != "?"){
            return value;
        }
    }

    if (std::regex_search(line, match, exePattern)){
        std::string value = trim(match[1].str());
        const std::size_t slash = value.find_last_of('/');

        if (slash != std::string::npos){
            value = value.substr(slash + 1);
        }

        if (!value.empty() && value != "(null)" && value != "?"){
            return value;
        }
    }

    return {};
}

static std::string auditCommand(const std::string& line){
    static const std::regex cmdPattern(R"((?:^|[^A-Za-z0-9_-])cmd=("[^"]*"|[^\s'"]+))");
    static const std::regex proctitlePattern(R"((?:^|[^A-Za-z0-9_-])proctitle=("[^"]*"|[^\s'"]+))");

    std::string value;

    if (extractAuditField(line, cmdPattern, value, true)){
        return value;
    }

    if (extractAuditField(line, proctitlePattern, value, true)){
        return value;
    }

    return {};
}

static std::string auditHostname(const std::string& line){
    static const std::regex hostPattern(R"((?:^|[^A-Za-z0-9_-])hostname=([^\s'"]+))");

    std::smatch match;

    if (std::regex_search(line, match, hostPattern)){
        const std::string value = trim(match[1].str());

        if (!value.empty() && value != "?" && value != "(null)" && value != "unknown"){
            return value;
        }
    }

    return localHostname();
}

static void extractAuthFields(const std::string& line, std::string& user, std::string& command){
    static const std::regex sudoCommandPattern(
        R"(sudo(?:\[[0-9]+\])?:\s+([^\s:()]+)\s*:\s.*?COMMAND=(.+)$)"
    );

    static const std::regex userPatterns[] = {
        std::regex(R"(session (?:opened|closed) for user [^\s(]+(?:\(uid=[0-9]+\))? by ([^\s(]+)\(uid=)"),
        std::regex(R"(session (?:opened|closed) for user ([^\s(]+))"),
        std::regex(R"(Accepted \S+ for ([^\s]+))"),
        std::regex(R"(Failed \S+ for (?:invalid user )?([^\s]+))"),
        std::regex(R"(\blogname=([^\s;]+))"),
        std::regex(R"(\buser=([^\s;]+))")
    };

    std::smatch match;

    if (std::regex_search(line, match, sudoCommandPattern)){
        user = trim(match[1].str());
        command = trim(match[2].str());
        return;
    }

    for (const auto& pattern : userPatterns){
        if (std::regex_search(line, match, pattern)){
            user = trim(match[1].str());
            break;
        }
    }

    if (command.empty()){
        static const std::regex commandPattern(R"(COMMAND=(.+)$)");

        if (std::regex_search(line, match, commandPattern)){
            command = trim(match[1].str());
        }
    }
}

nlohmann::json parseSystemLog(const std::string& line, const std::string& source){
    nlohmann::json event = makeEvent(source, line);

    static const std::regex classicPattern(
        R"(^((?:Jan|Feb|Mar|Apr|May|Jun|Jul|Aug|Sep|Oct|Nov|Dec)\s+[0-9]{1,2}\s+[0-9]{2}:[0-9]{2}:[0-9]{2})\s+(\S+)\s+([^\s\[:]+)(?:\[([0-9]+)\])?:\s*(.*)$)"
    );

    static const std::regex isoPattern(
        R"(^([0-9]{4}-[0-9]{2}-[0-9]{2}T\S+)\s+(\S+)\s+([^\s\[:]+)(?:\[([0-9]+)\])?:\s*(.*)$)"
    );

    std::smatch parts;
    std::string timestamp;
    std::string hostname = localHostname();
    std::string process;

    if (std::regex_match(line, parts, isoPattern)){
        hostname = parts[2].str();
        process = parts[3].str();

        if (!parseIsoTimestamp(parts[1].str(), timestamp)){
            timestamp = utcNow();
        }
    }else if (std::regex_match(line, parts, classicPattern)){
        hostname = parts[2].str();
        process = parts[3].str();

        if (!parseClassicTimestamp(parts[1].str(), timestamp)){
            timestamp = utcNow();
        }
    }else{
        timestamp = utcNow();
    }

    const bool failure = containsFailure(line);
    const std::string eventType = classifySystemEvent(toLower(line), source, failure);

    setNullableString(event, "timestamp", timestamp);
    setNullableString(event, "hostname", hostname);
    event["event_type"] = eventType;
    event["severity"] = severityForEvent(eventType, failure);
    setNullableString(event, "process", trim(process));

    if (source == "auth"){
        std::string user;
        std::string command;

        extractAuthFields(line, user, command);

        setNullableString(event, "user", user);
        setNullableString(event, "command", command);
    }
    return event;
}

bool parseBashHistoryTimestamp(const std::string& line, std::time_t& timestamp){
    if (line.size() < 2 || line.size() > 13 || line.front() != '#'){
        return false;
    }

    for (std::size_t i = 1; i < line.size(); ++i){
        if (!std::isdigit(static_cast<unsigned char>(line[i]))){
            return false;
        }
    }

    try{
        const long long value = std::stoll(line.substr(1));

        if (value <= 0){
            return false;
        }

        timestamp = static_cast<std::time_t>(value);
        return true;
    }catch(const std::exception&){
        return false;
    }
}

nlohmann::json parseBashHistoryCommand(const std::string& command, std::time_t timestamp){
    nlohmann::json event = makeEvent("bash_history", command);

    std::string formattedTimestamp;

    if (timestamp > 0){
        formattedTimestamp = formatUtcTime(timestamp);
    }

    if (formattedTimestamp.empty()){
        formattedTimestamp = utcNow();
    }

    setNullableString(event, "timestamp", formattedTimestamp);
    setNullableString(event, "hostname", localHostname());
    setNullableString(event, "user", currentUserName());
    setNullableString(event, "command", command);

    event["event_type"] = "shell_history";
    event["severity"] = "info";
    event["process"] = "bash";

    return event;
}

nlohmann::json parseAuditLog(const std::string& line){
    nlohmann::json event = makeEvent("auditd", line);

    static const std::regex auditTimePattern(
        R"(msg=audit\(([0-9]+)(?:\.[0-9]+)?:[0-9]+\))"
    );

    static const std::regex typePattern(R"((?:^|\s)type=([A-Z0-9_]+))");

    std::smatch match;
    std::string timestamp = utcNow();
    std::string eventType = "audit_event";

    if (std::regex_search(line, match, auditTimePattern)){
        const std::string epochText = match[1].str();

        if (epochText.size() <= 12){
            try{
                const std::string formatted = formatUtcTime(
                    static_cast<std::time_t>(std::stoll(epochText))
                );

                if (!formatted.empty()){
                    timestamp = formatted;
                }
            }catch(const std::exception&){
            }
        }
    }

    if (std::regex_search(line, match, typePattern)){
        eventType = toLower(match[1].str());
    }

    const bool failure = containsFailure(line);

    setNullableString(event, "timestamp", timestamp);
    setNullableString(event, "hostname", auditHostname(line));

    event["event_type"] = eventType;
    event["severity"] = severityForEvent(eventType, failure);

    setNullableString(event, "user", auditUser(line));
    setNullableString(event, "process", auditProcess(line));
    setNullableString(event, "command", auditCommand(line));

    return event;
}
