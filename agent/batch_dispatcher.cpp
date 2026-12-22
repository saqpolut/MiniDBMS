#include "batch_dispatcher.h"

#include "disk_queue.h"
#include "sender.h"

#include <exception>
#include <nlohmann/json.hpp>

DispatchResult dispatchBatch(
    const std::string& queuePath,
    const std::string& host,
    int port,
    const std::string& database,
    const std::string& collection,
    const std::string& agentId,
    std::size_t batchSize,
    std::string& error
){
    error.clear();

    try{
        nlohmann::json batch;

        if (!peekDiskQueue(queuePath, batchSize, batch, error)){
            return DispatchResult::QueueError;
        }

        if (batch.empty()){
            return DispatchResult::Empty;
        }

        if (!sendBatch(host, port, database, collection, agentId, batch)){
            error = "Подтверждение отправки не получено; события оставлены в очереди";
            return DispatchResult::SendFailed;
        }

        if (!removeFromDiskQueue(queuePath, batch.size(), error)){
            error = "Сервер подтвердил пакет, но возникла ошибка при удалении событий из очереди: " + error;
            return DispatchResult::QueueError;
        }

        return DispatchResult::Sent;
    }catch (const std::exception& exception){
        error = std::string("Ошибка подготовки или отправки пакета: ") + exception.what();
        return DispatchResult::QueueError;
    }
}
