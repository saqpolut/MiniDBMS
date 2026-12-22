#include "TcpProtocol.h"
#include <cerrno>
#include <cstdint>
#include <arpa/inet.h>
#include <sys/socket.h>

static constexpr uint32_t MAX_MESSAGE_SIZE = 256 * 1024 * 1024;

bool receiveMessage(int socket, std::string& message){
    uint32_t networkSize = 0;
    char* sizeBytes = reinterpret_cast<char*>(&networkSize);
    std::size_t received = 0;

    while (received < sizeof(networkSize)){
        ssize_t result = recv(
            socket, 
            sizeBytes + received,
            sizeof(networkSize) - received,
            0
        );

        if (result == 0){
            return false;
        }

        if (result < 0){
            if (errno == EINTR){
                continue;
            }
            return false;
        }

        received += static_cast<std::size_t>(result);
    }

    const uint32_t size = ntohl(networkSize);

    if (size == 0 || size > MAX_MESSAGE_SIZE){
        return false;
    }

    message.resize(size);
    received = 0;

    while (received < size){
        ssize_t result = recv(
            socket,
            &message[0] + received,
            size - received,
            0
        );

        if (result == 0){
            return false;
        }

        if (result < 0){
            if (errno == EINTR){
                continue;
            }
            return false;
        }

        received += static_cast<std::size_t>(result);
    }
    return true;
}

bool sendMessage(int socket, const std::string& message){
    if (message.empty() || message.size() > MAX_MESSAGE_SIZE){
        return false;
    }

    const uint32_t networkSize = htonl(static_cast<uint32_t>(message.size()));

    const char* sizeBytes = reinterpret_cast<const char*>(&networkSize);
    std::size_t sent = 0;

    while (sent < sizeof(networkSize)){
        ssize_t result = send(
            socket,
            sizeBytes + sent,
            sizeof(networkSize) - sent,
            MSG_NOSIGNAL
        );

        if (result == 0){
            return false;
        }

        if (result < 0){
            if (errno == EINTR){
                continue;
            }
            return false;
        }

        sent += static_cast<std::size_t>(result);
    }

    const char* messageBytes = message.data();
    sent = 0;

    while (sent < message.size()){
        ssize_t result = send(
            socket,
            messageBytes + sent,
            message.size() - sent,
            MSG_NOSIGNAL
        );

        if (result == 0){
            return false;
        }

        if (result < 0){
            if (errno == EINTR){
                continue;
            }
            return false;
        }
        sent += static_cast<std::size_t>(result);
    }
    return true;
}
