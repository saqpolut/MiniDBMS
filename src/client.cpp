#include "TcpProtocol.h"
#include <nlohmann/json.hpp>
#include <netdb.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>
#include <cctype>
#include <cerrno>
#include <cstdint>
#include <cstring>
#include <iostream>
#include <string>

using json = nlohmann::json;

static std::string clear(const std::string& text){
    const std::string whitespace = " \t\r\n";
    const std::size_t firstSymbol = text.find_first_not_of(whitespace);

    if (firstSymbol == std::string::npos){
        return "";
    }
    const std::size_t lastSymbol = text.find_last_not_of(whitespace);
    return text.substr(firstSymbol, lastSymbol - firstSymbol + 1);
}

static std::string toUpper(std::string text){
    for (char& ch : text){
        ch = static_cast<char>(
            std::toupper(static_cast<unsigned char>(ch))
        );
    }
    return text;
}

static std::string fixQuotes(const std::string& text){
    std::string result;
    bool inSingleQuotes = false;
    bool inDoubleQuotes = false;
    bool escaped = false;

    for (std::size_t i = 0; i < text.size(); ++i) {
        const char ch = text[i];

        if (escaped) {
            result.push_back(ch);
            escaped = false;
            continue;
        }

        if ((inSingleQuotes || inDoubleQuotes) && ch == '\\') {
            if (inSingleQuotes && i + 1 < text.size() && text[i + 1] == '\''){
                 result.push_back('\'');
                ++i;
                continue;
            }

            result.push_back(ch);
            escaped = true;
            continue;
        }

        if (inSingleQuotes){
            if (ch == '\''){
                result.push_back('"');
                inSingleQuotes = false;
            }else if (ch == '"'){
                result += "\\\"";
            }else{
                result.push_back(ch);
            }
            continue;
        }

        if (inDoubleQuotes){
            result.push_back(ch);

            if (ch == '"'){
                inDoubleQuotes = false;
            }
            continue;
        }

        if (ch == '\''){
            result.push_back('"');
            inSingleQuotes = true;
        }else{
            result.push_back(ch);

            if (ch == '"'){
                inDoubleQuotes = true;
            }
        }
    }
    return result;
}

static bool buildRequest(const std::string& line, const std::string& database, json& request, std::string& error){
    const std::string command = clear(line);

    const std::size_t operationEnd = command.find_first_of(" \t");

    if (operationEnd == std::string::npos){
        error = "Используй: INSERT|FIND|DELETE collection {JSON}";
        return false;
    }

    const std::string operation = toUpper(command.substr(0, operationEnd));
    if (operation != "INSERT" && operation != "FIND" && operation != "DELETE"){
        error = "Неизвестаня команада. Используй INSERT, FIND или DELETE";
        return false;
    }

    const std::string arguments = clear(command.substr(operationEnd + 1));
    const std::size_t objectStart = arguments.find_first_of("{[");

    if (objectStart == std::string::npos){
        error = "После имени коллекции требуется JSON-объект";
        return false;
    }

    const std::string collection = clear(arguments.substr(0, objectStart));
    const std::string jsonText = clear(arguments.substr(objectStart));

    if (collection.empty()){
        error = "Не указано имя коллекции";
        return false;
    }
    json body;

    try{
        body = json::parse(fixQuotes(jsonText));
    }catch(const json::exception& e){
        error = std::string("Некорректная команда JSON: ") + e.what();
        return false;
    }

    request = {{"database", database}, {"collection", collection}};

    if (operation == "INSERT"){
        if (body.is_object()){
            request["operation"] = "insert";
            request["data"] = json::array({body});
            return true;
        }

        if (body.is_array()){
            for (const auto& document : body){
                if (!document.is_object()){
                    error = "Команда INSERT принимает JSON-объект или массив объектов";
                    return false;
                }
            }

            request["operation"] = "insert";
            request["data"] = body;
            return true;
        }
        error = "Команда INSERT принимает JSON-объект или массив объектов";
        return false;
    }

    if (!body.is_object()){
        error = "Команды FIND и DELETE требуют JSON-объект запроса";
        return false;
    }

    request["operation"] = operation == "FIND" ? "find" : "delete";
    request["query"] = body;

    return true;
}

static bool parsePort(const std::string& text, std::uint16_t& port){
    try{
        std::size_t readChars = 0;
        const std::uint64_t value = std::stoull(text, &readChars);

        if (readChars != text.size() || value == 0 || value > 65535){
            return false;
        }

        port = static_cast<std::uint16_t>(value);
        return true;
    }catch (const std::exception&){
        return false;
    }
}

static void printUsage(const char* programName){
    std::cerr << "Usage: " 
            << programName << " --host HOST --port PORT --database DB\n" << "       "
            << programName << " --host HOST --port PORT --database DB" << " --command \"FIND users {}\"\n" << "       "
            << programName << " --help\n";
}

static int connectToServer(const std::string& host, const std::string& port){
    addrinfo critetias{};
    critetias.ai_family = AF_UNSPEC;
    critetias.ai_socktype = SOCK_STREAM;

    addrinfo* addresses = nullptr;
    const int lookupResult = getaddrinfo(host.c_str(), port.c_str(), &critetias, &addresses);

    if (lookupResult != 0){
        std::cerr << "Не удалось определить адрес хоста '" << host << "': " << gai_strerror(lookupResult) << '\n';
        return -1;
    }

    int connectedSocket = -1;
    int lastError = 0;

    for (addrinfo* address = addresses; address != nullptr; address = address->ai_next){
        const int candidate = socket(address->ai_family, address->ai_socktype, address->ai_protocol);
        
        if (candidate < 0){
            lastError = errno;
            continue;
        }

        if (connect(candidate, address->ai_addr, address->ai_addrlen) == 0){
            connectedSocket = candidate;
            break;
        }

        lastError = errno;
        close(candidate);
    }

    freeaddrinfo(addresses);
    if (connectedSocket < 0){
        std::cerr << "Не удалось подключиться к " << host << ':' << port << ": " << std::strerror(lastError) << '\n';
    }
    return connectedSocket;
}

int main(int argc, char* argv[]){
    std::string host;
    std::string portText;
    std::string database;
    std::string commandText;

    bool hasHost = false;
    bool hasPort = false;
    bool hasDatabase = false;
    bool hasCommand = false;

    for (int i = 1; i < argc; ++i){
        const std::string option = argv[i];

        if (option == "--help" || option == "-h"){
            printUsage(argv[0]);
            return 0;
        }

        if (i + 1 >= argc){
            std::cerr << "Отсутствует значение после " << option << '\n';
            printUsage(argv[0]);
            return 1;
        }

        const std::string value = argv[++i];

        if (option == "--host"){
            host = value;
            hasHost = true;
        }else if (option == "--port"){
            portText = value;
            hasPort = true;
        }else if (option == "--database"){
            database = value;
            hasDatabase = true;
        }else if (option == "--command" || option == "-c"){
            commandText = value;
            hasCommand = true;
        }else{
            std::cerr << "Неизвестная операция: " << option << '\n';
            printUsage(argv[0]);
            return 1;
        }
    }

    if (!hasHost || !hasPort || !hasDatabase || host.empty() || database.empty()){
        printUsage(argv[0]);
        return 1;
    }

    std::uint16_t port = 0;

    if (!parsePort(portText, port)){
        std::cerr << "Порт должен быть числом от 1 до 65535\n";
        return 1;
    }

    json oneShotRequest;

    if (hasCommand){
        std::string error;

        if (!buildRequest(commandText, database, oneShotRequest, error)){
            std::cerr << error << '\n';
            return 1;
        }
    }

    const int clientSocket = connectToServer(host, portText);
    if (clientSocket < 0){
        return 1;
    }

    timeval socketTimeout{};
    socketTimeout.tv_sec = 30;
    socketTimeout.tv_usec = 0;

    if (setsockopt(
            clientSocket,
            SOL_SOCKET,
            SO_RCVTIMEO,
            &socketTimeout,
            sizeof(socketTimeout)) < 0 ||
        setsockopt(
            clientSocket,
            SOL_SOCKET,
            SO_SNDTIMEO,
            &socketTimeout,
            sizeof(socketTimeout)) < 0){
        std::cerr << "Невозможно задать время ожидания для сокета: " << std::strerror(errno) << '\n';
        close(clientSocket);
        return 1;
    }

    if (hasCommand){
        if (!sendMessage(clientSocket, oneShotRequest.dump())){
            std::cerr << "Не удалось отправить запрос\n";
            shutdown(clientSocket, SHUT_RDWR);
            close(clientSocket);
            return 1;
        }

        std::string response;

        if (!receiveMessage(clientSocket, response)){
            std::cerr << "Не удалось получить ответ " << "(соединение разорвано или истекло время ожидания)\n";
            shutdown(clientSocket, SHUT_RDWR);
            close(clientSocket);
            return 1;
        }

        std::cout << response << '\n';
        shutdown(clientSocket, SHUT_RDWR);
        close(clientSocket);
        return 0;
    }

    std::cout << "Подключено к " << host << ':' << port << '\n'
              << "Команды:\n"
              << "  INSERT users {'name':'Alice', 'age':25}\n"
              << "  FIND users {'age':{'$gt':20}}\n"
              << "  DELETE users {'name':'Alice'}\n"
              << "Type exit to quit.\n";

    std::string line;

    while (std::cout << "> " && std::getline(std::cin, line)){
        line = clear(line);

        if (line == "exit" || line == "EXIT"){
            break;
        }

        if (line.empty()){
            continue;
        }
        json request;
        std::string error;

        if (!buildRequest(line, database, request, error)){
            std::cerr << error << '\n';
            continue;
        }

        if (!sendMessage(clientSocket, request.dump())){
            std::cerr << "Не удалось отправить запрос\n";
            break;
        }
        std::string response;
        if (!receiveMessage(clientSocket, response)){
            std::cerr << "Не удалось получить ответ " << "(соединение разорвано или истекло время ожидания)\n";
            break;
        }

        std::cout << response << '\n';
    }

    shutdown(clientSocket, SHUT_RDWR);
    close(clientSocket);
    return 0;
}