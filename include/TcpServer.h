#pragma once

#include <string>
#include <cstddef>
#include <cstdint>
#include <future>
#include <mutex>


class TcpServer{
public:
    explicit TcpServer(uint16_t port);
    ~TcpServer();

    TcpServer(const TcpServer&) = delete;
    TcpServer& operator=(const TcpServer&) = delete;

    bool prepare(std::string& error);
    int run();

private:
    static constexpr std::size_t MAX_CLIENTS = 128;

    uint16_t port_;
    int listenSocket_ = -1; //сокет не открыт
    bool running_ = false;

    std::mutex clientsMutex_;
    int clients_[MAX_CLIENTS]{};
    std::size_t clientCount_ = 0;

    std::future<void> workers_[MAX_CLIENTS];
    std::size_t workerCount_ = 0;

    void handleClient(int clientSocket);
    void reapWorkers();
    void removeClient(int clientSocket);
    void stop();
};
