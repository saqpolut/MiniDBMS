#include "TcpServer.h"
#include "TcpProtocol.h"
#include "dbService.h"

#include <arpa/inet.h>
#include <cerrno>
#include <chrono>
#include <csignal>
#include <cstring>
#include <exception>
#include <iostream>
#include <poll.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>
#include <utility>

static volatile std::sig_atomic_t stopRequested = 0;

static void handleSignal(int){
    stopRequested = 1;
}

TcpServer::TcpServer(uint16_t port)
    : port_(port) {
}

TcpServer::~TcpServer(){
    stop();
}

bool TcpServer::prepare(std::string& error){
    if (listenSocket_ >= 0){
        return true;
    }

    listenSocket_ = socket(AF_INET, SOCK_STREAM, 0);

    if (listenSocket_ < 0){
        error = std::string("socket: ") + std::strerror(errno);
        return false;
    }

    int reuseAddress = 1;

    if (setsockopt(
            listenSocket_,
            SOL_SOCKET,
            SO_REUSEADDR,
            &reuseAddress,
            sizeof(reuseAddress)) < 0){
        error = std::string("setsockopt: ") + std::strerror(errno);
        stop();
        return false;
    }

    sockaddr_in address{};
    address.sin_family = AF_INET;
    address.sin_addr.s_addr = htonl(INADDR_ANY);
    address.sin_port = htons(port_);

    if (bind(
            listenSocket_,
            reinterpret_cast<sockaddr*>(&address),
            sizeof(address)) < 0){
        error = std::string("bind: ") + std::strerror(errno);
        stop();
        return false;
    }

    if (listen(listenSocket_, SOMAXCONN) < 0){
        error = std::string("listen: ") + std::strerror(errno);
        stop();
        return false;
    }
    return true;
}

void TcpServer::handleClient(int clientSocket){
    try{
        std::string requestText;

        while (receiveMessage(clientSocket, requestText)){
            json response;

            try {
                const json request = json::parse(requestText);
                response = processRequest(request);
            } catch (const std::exception& exception){
                response = json{
                    {"status", "error"},
                    {"message", std::string("Server error: ") + exception.what()},
                    {"data", json::array()},
                    {"count", 0}
                };
            }
            if (!sendMessage(clientSocket, response.dump())){
                break;
            }
        }
    }catch (const std::exception& exception){
        std::cerr << "Ошибка потока клиента: " << exception.what() << '\n';
    }catch (...){
        std::cerr << "Неизвестная ошибка потока клиента\n";
    }
    removeClient(clientSocket);
}

int TcpServer::run(){
    stopRequested = 0;

    if (std::signal(SIGINT, handleSignal) == SIG_ERR || std::signal(SIGTERM, handleSignal) == SIG_ERR){
        std::cerr << "Не удалось установить обработчик сигнала\n";
        return 1;
    }

    std::string startupError;

    if (!prepare(startupError)){
        std::cerr << startupError << '\n';
        return 1;
    }
    running_ = true;

    std::cout << "Сервер базы данных прослушивает порт " << port_ << '\n';

    bool failed = false;
    while (running_ && !stopRequested){
        reapWorkers();

        pollfd descriptor{};
        descriptor.fd = listenSocket_;
        descriptor.events = POLLIN;

        const int pollResult = poll(&descriptor, 1, 500);

        if (pollResult < 0){
            if (errno == EINTR){
                continue;
            }
            std::cerr << "poll: " << std::strerror(errno) << '\n';
            failed = true;
            break;
        }

        if (pollResult == 0){
            continue;
        }

        if (descriptor.revents & (POLLERR | POLLHUP | POLLNVAL)){
            std::cerr << "Ошибка слушающего сокета\n";
            failed = true;
            break;
        }

        if (!(descriptor.revents & POLLIN)){
            continue;
        }

        sockaddr_in clientAddress{};
        socklen_t addressSize = sizeof(clientAddress);

        const int clientSocket = accept(
            listenSocket_,
            reinterpret_cast<sockaddr*>(&clientAddress),
            &addressSize
        );

        if (clientSocket < 0){
            if (errno == EINTR){
                continue;
            }

            if (stopRequested){
                break;
            }
            std::cerr << "accept: " << std::strerror(errno) << '\n';
            failed = true;
            break;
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
            std::cerr << "Не удалось задать таймаут клиентского сокета: " << std::strerror(errno) << '\n';
            close(clientSocket);
            continue;
        }

        if (workerCount_ >= MAX_CLIENTS){
            close(clientSocket);
            continue;
        }

        bool registered = false;
        {
            std::lock_guard<std::mutex> lock(clientsMutex_);

            if (clientCount_ < MAX_CLIENTS){
                clients_[clientCount_] = clientSocket;
                ++clientCount_;
                registered = true;
            }
        }
        if (!registered){
            close(clientSocket);
            continue;
        }
        try{
            workers_[workerCount_] = std::async(
                std::launch::async, &TcpServer::handleClient, this, clientSocket);

            ++workerCount_;
        }catch (const std::exception& exception){
            std::cerr << "Не удалось запустить обработчик клиента: " << exception.what() << '\n';
            removeClient(clientSocket);
        }
    }
    stop();
    return failed ? 1 : 0;
}

void TcpServer::removeClient(int clientSocket){
    std::lock_guard<std::mutex> lock(clientsMutex_);

    for (std::size_t i = 0; i < clientCount_; ++i){
        if (clients_[i] == clientSocket){
            shutdown(clientSocket, SHUT_RDWR);
            close(clientSocket);

            clients_[i] = clients_[clientCount_ - 1];
            --clientCount_;
            return;
        }
    }
}

void TcpServer::reapWorkers(){
    std::size_t i = 0;

    while (i < workerCount_){
        if (!workers_[i].valid()){
            for (std::size_t j = i + 1; j < workerCount_; ++j){
                workers_[j - 1] = std::move(workers_[j]);
            }
            --workerCount_;
            continue;
        }

        if (workers_[i].wait_for(std::chrono::seconds(0))
            != std::future_status::ready){
            ++i;
            continue;
        }

        try{
            workers_[i].get();
        }catch (const std::exception& exception){
            std::cerr << "Ошибка потока клиента: " << exception.what() << '\n';
        }catch (...){
            std::cerr << "Неизвестная ошибка потока клиента\n";
        }

        for (std::size_t j = i + 1; j < workerCount_; ++j){
            workers_[j - 1] = std::move(workers_[j]);
        }
        --workerCount_;
    }
}

void TcpServer::stop(){
    running_ = false;
    if (listenSocket_ >= 0){
        close(listenSocket_);
        listenSocket_ = -1;
    }
    {
        std::lock_guard<std::mutex> lock(clientsMutex_);
        for (std::size_t i = 0; i < clientCount_; ++i){
            shutdown(clients_[i], SHUT_RDWR);
        }
    }
    for (std::size_t i = 0; i < workerCount_; ++i){
        if (!workers_[i].valid()){
            continue;
        }
        try{
            workers_[i].get();
        }catch (const std::exception& exception){
            std::cerr << "Ошибка потока клиента: " << exception.what() << '\n';
        }catch (...){
            std::cerr << "Неизвестная ошибка потока клиента\n";
        }
    }
    workerCount_ = 0;
    {
        std::lock_guard<std::mutex> lock(clientsMutex_);

        for (std::size_t i = 0; i < clientCount_; ++i){
            close(clients_[i]);
        }
        clientCount_ = 0;
    }
}