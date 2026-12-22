#include "TcpServer.h"

#include <cerrno>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <functional>
#include <iostream>
#include <string>
#include <csignal>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

static void printUsage(const char* program){
    std::cerr << "Usage: " << program << " [port]\n" << "       " << program << " [--port 8080] [--daemon] [--log file] [--pid file]\n";
}

static bool parsePort(const std::string& text, uint16_t& port){
    char* end = nullptr;
    const uint64_t value = std::strtoull(text.c_str(), &end, 10);

    if (!end || *end != '\0' || value == 0 || value > 65535){
        return false;
    }
    port = static_cast<uint16_t>(value);
    return true;
}

static bool writeStatus(int fd, const std::string& message){
    std::size_t sent = 0;

    while (sent < message.size()){
        ssize_t result = write(fd, message.data() + sent, message.size() - sent);
        if (result < 0){
            if (errno == EINTR){
                continue;
            }
            return false;
        }
        if (result == 0){
            return false;
        }
        sent += static_cast<std::size_t>(result);
    }
    return true;
}

static void removePidFile(const std::string& pidPath, pid_t pid) {
    if (pidPath.empty()){
        return;
    }
    FILE* pidFile = fopen(pidPath.c_str(), "r");

    if (!pidFile){
        return;
    }

    long storedPid = 0;
    const bool belongsToProcess = std::fscanf(pidFile, "%ld", &storedPid) == 1 && storedPid == static_cast<long>(pid);
    std::fclose(pidFile);

    if (belongsToProcess){
        unlink(pidPath.c_str());
    }
}

static int daemonize(const std::string& logPath, const std::string& pidPath,
    const std::function<bool(std::string&)>& startupCheck, std::string& error){
    int statusPipe[2];

    if (pipe(statusPipe) < 0){
        error = std::strerror(errno);
        return -1;
    }

    const pid_t child = fork();
    if (child < 0){
        error = std::strerror(errno);
        close(statusPipe[0]);
        close(statusPipe[1]);
        return -1;
    }

    if (child > 0){
        close(statusPipe[1]);

        char buffer[512] = {0};
        const ssize_t received = read(statusPipe[0], buffer, sizeof(buffer) - 1);
        close(statusPipe[0]);
        waitpid(child, nullptr, 0);

        if (received <= 0){
            error = "Демон не подтвердил запуск";
            return -1;
        }

        buffer[received] = '\0';
        if (buffer[0] != '0') {
            error = buffer + 1;
            return -1;
        }
        return 0;
    }

    close(statusPipe[0]);

    if (setsid() < 0){
        error = std::string("setsid: ") + std::strerror(errno);
        writeStatus(statusPipe[1], "1" + error);
        close(statusPipe[1]);
        _exit(1);
    }

    signal(SIGHUP, SIG_IGN);

    const pid_t grandchild = fork();

    if (grandchild < 0){
        error = std::string("fork: ") + std::strerror(errno);
        writeStatus(statusPipe[1], "1" + error);
        close(statusPipe[1]);
        _exit(1);
    }

    if (grandchild > 0){
        close(statusPipe[1]);
        _exit(0);
    }

    const int logFd = open(logPath.c_str(), O_WRONLY | O_CREAT | O_APPEND, 0644);

    if (logFd < 0){
        error = std::string("log: ") + std::strerror(errno);
        writeStatus(statusPipe[1], "1" + error);
        close(statusPipe[1]);
        _exit(1);
    }

    const int nullFd = open("/dev/null", O_RDONLY);

    if (nullFd >= 0){
        dup2(nullFd, STDIN_FILENO);
        close(nullFd);
    }

    if (dup2(logFd, STDOUT_FILENO) < 0 || dup2(logFd, STDERR_FILENO) < 0){
        error = std::string("dup2: ") + std::strerror(errno);
        writeStatus(statusPipe[1], "1" + error);
        close(statusPipe[1]);
        _exit(1);
    }

    if (logFd > STDERR_FILENO){
        close(logFd);
    }

    FILE* pidFile = fopen(pidPath.c_str(), "w");

    if (!pidFile){
        error = std::string("pid: ") + std::strerror(errno);
        writeStatus(statusPipe[1], "1" + error);
        close(statusPipe[1]);
        _exit(1);
    }

    const pid_t daemonPid = getpid();
    std::fprintf(pidFile, "%ld\n", static_cast<long>(daemonPid));
    std::fclose(pidFile);

    std::string startupError;

    if (startupCheck && !startupCheck(startupError)){
        error = startupError.empty() ? "Не удалось запустить сервер" : startupError;
        std::cerr << error << '\n';
        removePidFile(pidPath, daemonPid);
        writeStatus(statusPipe[1], "1" + error);
        close(statusPipe[1]);
        _exit(1);
    }

    if (!writeStatus(statusPipe[1], "0")){
        error = "Не удалось подтвердить запуск демона";
        std::cerr << error << '\n';
        removePidFile(pidPath, daemonPid);
        close(statusPipe[1]);
        _exit(1);
    }
    close(statusPipe[1]);
    return 1;
}

int main(int argc, char* argv[]){
    uint16_t port = 8080;
    bool daemonMode = false;
    std::string logPath = "minidbms_server.log";
    std::string pidPath = "minidbms_server.pid";

    for (int i = 1; i < argc; ++i) {
        const std::string option = argv[i];

        if (option == "--help" || option == "-h"){
            printUsage(argv[0]);
            return 0;
        }

        if (option == "--daemon" || option == "-d"){
            daemonMode = true;
            continue;
        }

        if (option.rfind("--", 0) == 0){
            if (i + 1 >= argc) {
                std::cerr << "Отсутствует значение после " << option << '\n';
                printUsage(argv[0]);
                return 1;
            }

            const std::string value = argv[++i];

            if (option == "--port") {
                if (!parsePort(value, port)) {
                    std::cerr << "Порт должен быть числом от 1 до 65535\n";
                    return 1;
                }
            } else if (option == "--log") {
                logPath = value;
            } else if (option == "--pid") {
                pidPath = value;
            } else {
                std::cerr << "Неизвестная операция: " << option << '\n';
                printUsage(argv[0]);
                return 1;
            }
            continue;
        }

        if (!parsePort(option, port)){
            std::cerr << "Некоректный порт: " << option << '\n';
            printUsage(argv[0]);
            return 1;
        }
    }

    TcpServer server(port);

    if (daemonMode){
        std::string error;
        const int result = daemonize(logPath, pidPath, [&server](std::string& startupError){
                if (server.prepare(startupError)){
                    return true;
                }
                std::cerr << startupError << '\n';
                return false;
            },
            error
        );

        if (result < 0){
            std::cerr << "Невозможно запустить фоновый процесс: " << error << '\n';
            return 1;
        }

        if (result == 0){
            return 0;
        }
    }

    const int result = server.run();

    if (daemonMode){
        removePidFile(pidPath, getpid());
    }
    return result;
}