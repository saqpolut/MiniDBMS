#include "monitor.h"
#include "collector.h"
#include "disk_queue.h"
#include "batch_dispatcher.h"

#include <sys/inotify.h>
#include <sys/stat.h>
#include <poll.h>
#include <unistd.h>

#include <cerrno>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

struct SourceState{
    LogSource source;
    std::ifstream file;
    struct stat fileInfo{};
    int watch = -1;
    std::string positionPath;
    std::time_t bashTimestamp = 0;
    bool hasBashTimestamp = false;
};

static bool savePosition(const std::string& positionPath, const struct stat& fileInfo, std::streamoff position){
    const std::string tempPath = positionPath + ".tmp";
    std::ofstream out(tempPath, std::ios::trunc);

    if (!out.is_open()){
        std::cerr << "Не удалось открыть файл позиции: " << tempPath << '\n';
        return false;
    }

    out << fileInfo.st_dev << ' ' << fileInfo.st_ino << ' ' << position << '\n';
    out.close();

    if (!out){
        std::cerr << "Не удалось записать позицию: " << positionPath << '\n';
        return false;
    }

    if (std::rename(tempPath.c_str(), positionPath.c_str()) != 0){
        std::cerr << "Не удалось сохранить позицию: " << std::strerror(errno) << '\n';
        return false;
    }

    return true;
}

static std::string makePositionPath(const std::string& queuePath, const std::string& sourceName){
    if (sourceName == "syslog"){
        return queuePath + ".position";
    }
    return queuePath + ".position." + sourceName;
}

static nlohmann::json parseSourceLine(const std::string& sourceName, const std::string& line, std::time_t bashTimestamp){
    if (sourceName == "auditd"){
        return parseAuditLog(line);
    }

    if (sourceName == "bash_history"){
        return parseBashHistoryCommand(line, bashTimestamp);
    }

    return parseSystemLog(line, sourceName);
}

static bool openSource(SourceState& state){
    const std::string& path = state.source.path;

    if (stat(path.c_str(), &state.fileInfo) != 0){
        std::cerr << "Не удалось получить сведения о файле " << path << ": " << std::strerror(errno) << '\n';
        return false;
    }

    state.file.open(path);

    if (!state.file.is_open()){
        std::cerr << "Не удалось открыть источник: " << path << '\n';
        return false;
    }

    std::error_code positionError;
    const bool positionExists = std::filesystem::exists(state.positionPath, positionError);

    if (positionError){
        std::cerr << "Не удалось проверить файл позиции: " << positionError.message() << '\n';
        return false;
    }

    if (!positionExists){
        state.file.seekg(0, std::ios::end);
    }else{
        std::ifstream positionFile(state.positionPath);
        unsigned long long savedDevice = 0;
        unsigned long long savedInode = 0;
        std::streamoff savedPosition = 0;

        if (!(positionFile >> savedDevice >> savedInode >> savedPosition) || savedPosition < 0){
            std::cerr << "Не удалось прочитать позицию: " << state.positionPath << '\n';
            return false;
        }

        const bool sameFile =
            savedDevice == static_cast<unsigned long long>(state.fileInfo.st_dev) &&
            savedInode == static_cast<unsigned long long>(state.fileInfo.st_ino);

        if (sameFile && savedPosition <= state.fileInfo.st_size){
            state.file.seekg(savedPosition, std::ios::beg);
        }else{
            state.file.seekg(0, std::ios::beg);
        }
    }

    if (!state.file){
        std::cerr << "Не удалось установить позицию: " << path << '\n';
        return false;
    }

    const std::streampos position = state.file.tellg();

    if (position == std::streampos(-1)){
        std::cerr << "Не удалось определить позицию: " << path << '\n';
        return false;
    }

    return savePosition(state.positionPath, state.fileInfo, static_cast<std::streamoff>(position));
}

static bool readAvailableLines(SourceState& state, const std::string& queuePath, const EventFilters& filters){
    state.file.clear();

    while (true){
        const std::streampos lineStart = state.file.tellg();

        if (lineStart == std::streampos(-1)){
            std::cerr << "Не удалось определить позицию в " << state.source.path << '\n';
            return false;
        }

        std::string line;

        if (!std::getline(state.file, line)){
            if (state.file.bad()){
                std::cerr << "Ошибка чтения: " << state.source.path << '\n';
                return false;
            }

            state.file.clear();
            state.file.seekg(lineStart);
            return static_cast<bool>(state.file);
        }

        if (state.file.eof()){
            state.file.clear();
            state.file.seekg(lineStart);
            return static_cast<bool>(state.file);
        }

        const std::streampos nextPosition = state.file.tellg();

        if (nextPosition == std::streampos(-1)){
            std::cerr << "Не удалось определить новую позицию: " << state.source.path << '\n';
            return false;
        }

        if (!line.empty()){
            std::time_t bashTimestamp = 0;

            if (state.source.name == "bash_history" && parseBashHistoryTimestamp(line, bashTimestamp)){
                state.bashTimestamp = bashTimestamp;
                state.hasBashTimestamp = true;
            }else{
                const nlohmann::json event = parseSourceLine(
                    state.source.name,
                    line,
                    state.hasBashTimestamp ? state.bashTimestamp : 0
                );

                if (!shouldExcludeEvent(event, filters)){
                    std::cout << "\nНовое событие из " << state.source.name << ":\n"
                              << event.dump(4, ' ', false, nlohmann::json::error_handler_t::replace) << std::endl;
                    std::string error;
                    const nlohmann::json events = nlohmann::json::array({event});

                    if (!appendToDiskQueue(queuePath, events, error)){
                        std::cerr << "Ошибка записи в очередь: " << error << '\n';
                        return false;
                    }
                }
            }
        }

        if (!savePosition(state.positionPath, state.fileInfo, static_cast<std::streamoff>(nextPosition))){
            return false;
        }
    }
}

static bool updateSource(SourceState& state, int inotifyFd, uint32_t watchMask, const std::string& queuePath, const EventFilters& filters){
    struct stat pathInfo{};

    if (stat(state.source.path.c_str(), &pathInfo) != 0){
        if (errno == ENOENT){
            return readAvailableLines(state, queuePath, filters);
        }

        std::cerr << "Не удалось проверить " << state.source.path << ": " << std::strerror(errno) << '\n';
        return false;
    }

    const bool replaced = pathInfo.st_dev != state.fileInfo.st_dev || pathInfo.st_ino != state.fileInfo.st_ino;

    if (replaced){
        if (!readAvailableLines(state, queuePath, filters)){
            return false;
        }

        std::ifstream newFile(state.source.path);

        if (!newFile.is_open()){
            std::cerr << "Не удалось открыть новый файл: " << state.source.path << '\n';
            return false;
        }

        const int newWatch = inotify_add_watch(inotifyFd, state.source.path.c_str(), watchMask);

        if (newWatch == -1){
            std::cerr << "Не удалось наблюдать за новым файлом: " << std::strerror(errno) << '\n';
            return false;
        }

        if (state.watch != -1 && state.watch != newWatch){
            inotify_rm_watch(inotifyFd, state.watch);
        }

        state.watch = newWatch;
        state.file = std::move(newFile);
        state.fileInfo = pathInfo;

        std::cout << "\nОбнаружена замена файла источника " << state.source.name << ": " << state.source.path << '\n';

        if (!savePosition(state.positionPath, state.fileInfo, 0)){
            return false;
        }

        return readAvailableLines(state, queuePath, filters);
    }

    state.file.clear();
    const std::streampos currentPosition = state.file.tellg();

    if (currentPosition == std::streampos(-1)){
        std::cerr << "Не удалось определить позицию: " << state.source.path << '\n';
        return false;
    }

    if (static_cast<std::streamoff>(currentPosition) > pathInfo.st_size){
        std::cout << "\nФайл стал короче, читаем с начала: " << state.source.path << '\n';
        state.file.clear();
        state.file.seekg(0, std::ios::beg);

        if (!state.file){
            std::cerr << "Не удалось перейти в начало файла\n";
            return false;
        }

        if (!savePosition(state.positionPath, state.fileInfo, 0)){
            return false;
        }
    }

    return readAvailableLines(state, queuePath, filters);
}

static void closeWatches(const std::vector<SourceState>& states, int inotifyFd){
    for (const auto& state : states){
        if (state.watch != -1){
            inotify_rm_watch(inotifyFd, state.watch);
        }
    }
    close(inotifyFd);
}

int monitorSources(const AgentConfig& config){
    const int inotifyFd = inotify_init1(IN_NONBLOCK);

    if (inotifyFd == -1){
        std::cerr << "Ошибка inotify_init1: " << std::strerror(errno) << '\n';
        return 1;
    }

    const uint32_t watchMask = IN_MODIFY | IN_ATTRIB | IN_MOVE_SELF | IN_DELETE_SELF;
    std::vector<SourceState> states;
    states.reserve(config.sources.size());

    for (const auto& source : config.sources){
        SourceState state;
        state.source = source;
        state.positionPath = makePositionPath(config.queuePath, source.name);

        if (!openSource(state)){
            closeWatches(states, inotifyFd);
            return 1;
        }

        state.watch = inotify_add_watch(inotifyFd, source.path.c_str(), watchMask);

        if (state.watch == -1){
            std::cerr << "Не удалось наблюдать за " << source.path << ": " << std::strerror(errno) << '\n';
            closeWatches(states, inotifyFd);
            return 1;
        }

        std::cout << "Наблюдение за " << source.name << ": " << source.path << '\n'
                  << "Файл позиции: " << state.positionPath << '\n';
        states.push_back(std::move(state));
    }

    std::cout << "\nДля остановки нажми Ctrl+C\n";

    using Clock = std::chrono::steady_clock;
    auto nextSend = Clock::now() + std::chrono::seconds(config.sendInterval);
    alignas(inotify_event) char buffer[4096];

    while (true){
        const auto now = Clock::now();
        int timeoutMs = 0;

        if (now < nextSend){
            const auto remaining = std::chrono::ceil<std::chrono::milliseconds>(nextSend - now);
            const auto maxTimeout = std::numeric_limits<int>::max();
            timeoutMs = remaining.count() > maxTimeout ? maxTimeout : static_cast<int>(remaining.count());
        }
        timeoutMs = std::min(timeoutMs, 1000);

        pollfd descriptor{};
        descriptor.fd = inotifyFd;
        descriptor.events = POLLIN;

        const int pollResult = poll(&descriptor, 1, timeoutMs);

        if (pollResult < 0){
            if (errno == EINTR){
                continue;
            }

            std::cerr << "Ошибка poll: " << std::strerror(errno) << '\n';
            closeWatches(states, inotifyFd);
            return 1;
        }

        if (descriptor.revents & (POLLERR | POLLHUP | POLLNVAL)){
            std::cerr << "Ошибка наблюдения через inotify\n";
            closeWatches(states, inotifyFd);
            return 1;
        }

        if (descriptor.revents & POLLIN){
            while (true){
                const ssize_t count = read(inotifyFd, buffer, sizeof(buffer));

                if (count > 0){
                    continue;
                }

                if (count < 0 && errno == EINTR){
                    continue;
                }

                if (count < 0 && errno != EAGAIN){
                    std::cerr << "Ошибка read: " << std::strerror(errno) << '\n';
                    closeWatches(states, inotifyFd);
                    return 1;
                }
                break;
            }
        }

        for (auto& state : states){
            if (!updateSource(state, inotifyFd, watchMask, config.queuePath, config.filters)){
                closeWatches(states, inotifyFd);
                return 1;
            }
        }

        if (Clock::now() >= nextSend){
            std::string error;
            const DispatchResult result = dispatchBatch(
                config.queuePath,
                config.host,
                config.port,
                config.database,
                config.collection,
                config.agentId,
                static_cast<std::size_t>(config.batchSize),
                error
            );

            if (result == DispatchResult::Sent){
                std::cout << "Пакет удалён из очереди после подтверждения\n";
            }else if (result == DispatchResult::SendFailed){
                std::cerr << "Отправка не удалась: " << error << '\n'
                          << "Повторим попытку через " << config.sendInterval << " с\n";
            }else if (result == DispatchResult::QueueError){
                std::cerr << "Ошибка очереди: " << error << '\n'
                          << "Агент остановлен; проверь состояние очереди.\n";
                closeWatches(states, inotifyFd);
                return 1;
            }

            nextSend = Clock::now() + std::chrono::seconds(config.sendInterval);
        }
    }
}
