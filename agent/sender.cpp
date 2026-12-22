#include "sender.h"
#include "common.h"
#include "../include/TcpProtocol.h"

#include <arpa/inet.h>
#include <cerrno>
#include <cstring>
#include <ctime>
#include <exception>
#include <iostream>
#include <string>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>

using json = nlohmann::json;

bool sendBatch(
    const std::string& host,
    int port,
    const std::string& database,
    const std::string& collection,
    const std::string& agentId,
    const json& events
){
    if (!events.is_array() || events.empty()){
        std::cerr << "Ошибка отправки: пакет должен содержать события\n";
        return false;
    }

    int socketFd = socket(AF_INET, SOCK_STREAM, 0);

    if (socketFd < 0){
        std::cerr << "Не удалось создать сокет: " << std::strerror(errno) << '\n';
        return false;
    }

    try{
        timeval timeout{};
        timeout.tv_sec = 10;

        if (setsockopt(socketFd, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout)) < 0 ||
            setsockopt(socketFd, SOL_SOCKET, SO_SNDTIMEO, &timeout, sizeof(timeout)) < 0){
            std::cerr << "Не удалось установить таймаут: " << std::strerror(errno) << '\n';
            close(socketFd);
            return false;
        }

        sockaddr_in serverAddress{};
        serverAddress.sin_family = AF_INET;
        serverAddress.sin_port = htons(static_cast<uint16_t>(port));

        if (inet_pton(AF_INET, host.c_str(), &serverAddress.sin_addr) != 1){
            std::cerr << "Неверный IPv4-адрес сервера: " << host << '\n';
            close(socketFd);
            return false;
        }

        if (connect(socketFd, reinterpret_cast<sockaddr*>(&serverAddress), sizeof(serverAddress)) < 0){
            std::cerr << "Не удалось подключиться к серверу: " << std::strerror(errno) << '\n';
            close(socketFd);
            return false;
        }

        const json packet = {
            {"agent_id", agentId},
            {"timestamp", utcNow()},
            {"events", events}
        };

        const json request = {
            {"database", database},
            {"collection", collection},
            {"operation", "insert"},
            {"data", json::array({packet})}
        };

        if (!sendMessage(socketFd, request.dump(-1, ' ', false, nlohmann::json::error_handler_t::replace))){
            std::cerr << "Не удалось отправить запрос\n";
            close(socketFd);
            return false;
        }

        std::string responseText;

        if (!receiveMessage(socketFd, responseText)){
            std::cerr << "Не удалось получить ответ сервера\n";
            close(socketFd);
            return false;
        }

        close(socketFd);

        const json response = json::parse(responseText);

        if (response.value("status", "") != "success" || response.value("count", 0) != 1){
            std::cerr << "Сервер не подтвердил вставку пакета:\n"
                      << response.dump(4, ' ', false, nlohmann::json::error_handler_t::replace) << '\n';
            return false;
        }

        std::cout << "Сервер подтвердил запись пакета. Событий: " << events.size() << '\n';
        return true;
    }catch (const std::exception& error){
        close(socketFd);
        std::cerr << "Ошибка отправки: " << error.what() << '\n';
        return false;
    }
}
