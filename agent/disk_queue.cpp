#include "disk_queue.h"

#include <cerrno>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <fcntl.h>
#include <filesystem>
#include <fstream>
#include <string>
#include <system_error>
#include <unistd.h>
#include <vector>

using json = nlohmann::json;

namespace {

std::string journalPath(const std::string& path){
    return path + ".journal";
}

std::string offsetPath(const std::string& path){
    return path + ".offset";
}

std::string offsetTmpPath(const std::string& path){
    return path + ".offset.tmp";
}

bool ensureParentDir(const std::string& path, std::string& error){
    std::filesystem::path parent = std::filesystem::path(path).parent_path();
    if (parent.empty()){
        parent = ".";
    }
    std::error_code ec;
    std::filesystem::create_directories(parent, ec);
    if (ec){
        error = "Не удалось создать каталог очереди: " + ec.message();
        return false;
    }
    return true;
}

bool syncFileDescriptor(int fd, std::string& error){
    if (fsync(fd) < 0){
        error = "Ошибка синхронизации файла очереди: " + std::string(std::strerror(errno));
        return false;
    }
    return true;
}

bool syncDirectory(const std::string& path, std::string& error){
    std::filesystem::path parent = std::filesystem::path(path).parent_path();
    if (parent.empty()){
        parent = ".";
    }
    int dirFd = open(parent.c_str(), O_RDONLY | O_DIRECTORY);
    if (dirFd < 0){
        error = "Не удалось открыть каталог очереди: " + std::string(std::strerror(errno));
        return false;
    }
    if (fsync(dirFd) < 0){
        const std::string message = "Ошибка синхронизации каталога очереди: " + std::string(std::strerror(errno));
        close(dirFd);
        error = message;
        return false;
    }
    close(dirFd);
    return true;
}

bool readOffset(const std::string& path, std::uint64_t& offset, std::string& error){
    offset = 0;
    std::error_code ec;
    const std::string offPath = offsetPath(path);
    if (!std::filesystem::exists(offPath, ec)){
        if (ec){
            error = "Не удалось проверить файл смещения очереди: " + ec.message();
            return false;
        }
        return true;
    }

    std::ifstream in(offPath, std::ios::binary);
    if (!in.is_open()){
        error = "Не удалось открыть файл смещения очереди: " + offPath;
        return false;
    }

    std::string token;
    in >> token;
    if (!in.good() && !in.eof()){
        error = "Не удалось прочитать файл смещения очереди: " + offPath;
        return false;
    }
    if (token.empty()){
        offset = 0;
        return true;
    }

    try{
        std::size_t idx = 0;
        unsigned long long value = std::stoull(token, &idx, 10);
        if (idx != token.size()){
            error = "Файл смещения очереди имеет неверный формат";
            return false;
        }
        offset = static_cast<std::uint64_t>(value);
    }catch (const std::exception&){
        error = "Файл смещения очереди имеет неверный формат";
        return false;
    }

    std::error_code sizeEc;
    const auto journalSize = std::filesystem::file_size(journalPath(path), sizeEc);
    if (!sizeEc && offset > static_cast<std::uint64_t>(journalSize)){
        error = "Смещение очереди выходит за пределы журнала";
        return false;
    }
    return true;
}

bool writeOffsetAtomic(const std::string& path, std::uint64_t offset, std::string& error){
    if (!ensureParentDir(path, error)){
        return false;
    }

    const std::string target = offsetPath(path);
    const std::string tmp = offsetTmpPath(path);

    int fd = open(tmp.c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
    if (fd < 0){
        error = "Не удалось создать временный файл смещения: " + std::string(std::strerror(errno));
        return false;
    }

    const std::string data = std::to_string(offset) + "\n";
    std::size_t written = 0;
    while (written < data.size()){
        const ssize_t result = write(fd, data.data() + written, data.size() - written);
        if (result < 0){
            if (errno == EINTR){
                continue;
            }
            error = "Ошибка записи файла смещения: " + std::string(std::strerror(errno));
            close(fd);
            unlink(tmp.c_str());
            return false;
        }
        if (result == 0){
            error = "Не удалось полностью записать файл смещения";
            close(fd);
            unlink(tmp.c_str());
            return false;
        }
        written += static_cast<std::size_t>(result);
    }

    if (!syncFileDescriptor(fd, error)){
        close(fd);
        unlink(tmp.c_str());
        return false;
    }

    if (close(fd) < 0){
        error = "Ошибка закрытия файла смещения: " + std::string(std::strerror(errno));
        unlink(tmp.c_str());
        return false;
    }

    if (std::rename(tmp.c_str(), target.c_str()) != 0){
        error = "Ошибка замены файла смещения: " + std::string(std::strerror(errno));
        unlink(tmp.c_str());
        return false;
    }

    if (!syncDirectory(target, error)){
        return false;
    }
    return true;
}

bool appendJsonLines(const std::string& journal, const std::vector<json>& events, std::string& error){
    if (events.empty()){
        return true;
    }
    if (!ensureParentDir(journal, error)){
        return false;
    }

    int fd = open(journal.c_str(), O_WRONLY | O_CREAT | O_APPEND | O_CLOEXEC, 0644);
    if (fd < 0){
        error = "Не удалось открыть файл очереди: " + journal;
        return false;
    }

    std::string buffer;
    buffer.reserve(1024);
    for (const auto& event : events){
        buffer += event.dump(-1, ' ', false, json::error_handler_t::replace);
        buffer += '\n';
    }

    std::size_t written = 0;
    while (written < buffer.size()){
        const ssize_t result = write(fd, buffer.data() + written, buffer.size() - written);
        if (result < 0){
            if (errno == EINTR){
                continue;
            }
            error = "Ошибка записи очереди: " + std::string(std::strerror(errno));
            close(fd);
            return false;
        }
        if (result == 0){
            error = "Не удалось полностью записать очередь";
            close(fd);
            return false;
        }
        written += static_cast<std::size_t>(result);
    }

    if (!syncFileDescriptor(fd, error)){
        close(fd);
        return false;
    }

    if (close(fd) < 0){
        error = "Ошибка закрытия файла очереди: " + std::string(std::strerror(errno));
        return false;
    }

    if (!syncDirectory(journal, error)){
        return false;
    }
    return true;
}

bool isLegacyArrayFile(const std::string& path, bool& isLegacy, std::string& error){
    isLegacy = false;
    std::error_code ec;
    if (!std::filesystem::exists(path, ec)){
        if (ec){
            error = "Не удалось проверить файл очереди: " + ec.message();
            return false;
        }
        return true;
    }

    std::ifstream in(path, std::ios::binary);
    if (!in.is_open()){
        error = "Не удалось открыть файл очереди: " + path;
        return false;
    }

    char ch = 0;
    while (in.get(ch)){
        if (ch == ' ' || ch == '\n' || ch == '\r' || ch == '\t'){
            continue;
        }
        isLegacy = (ch == '[');
        return true;
    }
    if (in.bad()){
        error = "Не удалось прочитать файл очереди: " + path;
        return false;
    }
    return true;
}

bool migrateLegacyArray(const std::string& path, std::string& error){
    const std::string journal = journalPath(path);
    const std::string offPath = offsetPath(path);

    std::error_code ec;
    const bool journalExists = std::filesystem::exists(journal, ec);
    if (ec){
        error = "Не удалось проверить журнал очереди: " + ec.message();
        return false;
    }
    const bool offsetExists = std::filesystem::exists(offPath, ec);
    if (ec){
        error = "Не удалось проверить файл смещения очереди: " + ec.message();
        return false;
    }
    if (journalExists || offsetExists){
        return true;
    }

    bool legacy = false;
    if (!isLegacyArrayFile(path, legacy, error)){
        return false;
    }
    if (!legacy){
        return true;
    }

    std::ifstream in(path, std::ios::binary);
    if (!in.is_open()){
        error = "Не удалось открыть файл очереди: " + path;
        return false;
    }

    json queue;
    try{
        in >> queue;
    }catch (const std::exception&){
        error = "Файл очереди должен содержать JSON-массив";
        return false;
    }

    if (!queue.is_array()){
        error = "Файл очереди должен содержать JSON-массив";
        return false;
    }

    for (const auto& event : queue){
        if (!event.is_object()){
            error = "Каждое событие очереди должно быть JSON-объектом";
            return false;
        }
    }

    const std::string tmpJournal = journal + ".migrating";
    std::error_code removeEc;
    std::filesystem::remove(tmpJournal, removeEc);

    std::vector<json> events;
    events.reserve(queue.size());
    for (const auto& event : queue){
        events.push_back(event);
    }
    if (!appendJsonLines(tmpJournal, events, error)){
        std::filesystem::remove(tmpJournal, removeEc);
        return false;
    }

    std::filesystem::rename(tmpJournal, journal, ec);
    if (ec){
        std::filesystem::remove(tmpJournal, removeEc);
        error = "Ошибка создания журнала очереди: " + ec.message();
        return false;
    }

    if (!syncDirectory(journal, error)){
        return false;
    }

    if (!writeOffsetAtomic(path, 0, error)){
        std::filesystem::remove(journal, removeEc);
        return false;
    }
    return true;
}

bool ensureQueueReady(const std::string& path, std::string& error){
    return migrateLegacyArray(path, error);
}

}

bool appendToDiskQueue(const std::string& path, const json& events, std::string& error){
    if (!events.is_array()){
        error = "Пакет для сохранения в очередь должен быть массивом";
        return false;
    }
    if (events.empty()){
        return true;
    }

    std::vector<json> items;
    items.reserve(events.size());
    for (const auto& event : events){
        if (!event.is_object()){
            error = "Каждое событие очереди должно быть JSON-объектом";
            return false;
        }
        items.push_back(event);
    }

    if (!ensureQueueReady(path, error)){
        return false;
    }

    return appendJsonLines(journalPath(path), items, error);
}

bool peekDiskQueue(const std::string& path, std::size_t maxCount, json& result, std::string& error){
    result = json::array();
    if (maxCount == 0){
        return true;
    }

    if (!ensureQueueReady(path, error)){
        return false;
    }

    std::uint64_t offset = 0;
    if (!readOffset(path, offset, error)){
        return false;
    }

    std::ifstream in(journalPath(path), std::ios::binary);
    if (!in.is_open()){
        std::error_code ec;
        if (!std::filesystem::exists(journalPath(path), ec) && !ec){
            return true;
        }
        if (ec){
            error = "Не удалось проверить журнал очереди: " + ec.message();
            return false;
        }
        error = "Не удалось открыть файл очереди: " + journalPath(path);
        return false;
    }

    in.seekg(static_cast<std::streamoff>(offset), std::ios::beg);
    if (!in.good()){
        error = "Не удалось перейти к смещению очереди";
        return false;
    }

    std::string line;
    std::size_t count = 0;
    while (count < maxCount && std::getline(in, line)){
        if (!line.empty() && line.back() == '\r'){
            line.pop_back();
        }
        if (line.empty()){
            continue;
        }
        try{
            json event = json::parse(line);
            if (!event.is_object()){
                error = "Каждое событие очереди должно быть JSON-объектом";
                return false;
            }
            result.push_back(std::move(event));
            ++count;
        }catch (const std::exception&){
            error = "Журнал очереди повреждён";
            return false;
        }
    }

    if (in.bad()){
        error = "Не удалось прочитать журнал очереди";
        return false;
    }

    return true;
}

bool removeFromDiskQueue(const std::string& path, std::size_t count, std::string& error){
    if (count == 0){
        return true;
    }

    if (!ensureQueueReady(path, error)){
        return false;
    }

    std::uint64_t offset = 0;
    if (!readOffset(path, offset, error)){
        return false;
    }

    std::ifstream in(journalPath(path), std::ios::binary);
    if (!in.is_open()){
        error = "Не удалось открыть файл очереди: " + journalPath(path);
        return false;
    }

    in.seekg(static_cast<std::streamoff>(offset), std::ios::beg);
    if (!in.good()){
        error = "Не удалось перейти к смещению очереди";
        return false;
    }

    std::string line;
    std::size_t removed = 0;
    while (removed < count && std::getline(in, line)){
        if (!line.empty() && line.back() == '\r'){
            line.pop_back();
        }
        if (line.empty()){
            continue;
        }
        ++removed;
    }

    if (in.bad()){
        error = "Не удалось прочитать журнал очереди";
        return false;
    }

    if (removed < count){
        error = "В очереди меньше событий, чем подтверждено для удаления";
        return false;
    }

    const std::streamoff pos = in.tellg();
    std::uint64_t newOffset = offset;
    if (pos < 0){
        std::error_code ec;
        const auto size = std::filesystem::file_size(journalPath(path), ec);
        if (ec){
            error = "Не удалось определить новый offset очереди";
            return false;
        }
        newOffset = static_cast<std::uint64_t>(size);
    } else {
        newOffset = static_cast<std::uint64_t>(pos);
    }

    return writeOffsetAtomic(path, newOffset, error);
}
