#pragma once

#include <cstddef>
#include <string>

enum class DispatchResult{
    Empty,       //очередь пуста
    Sent,        //пакет подтверждён и удалён из очереди
    SendFailed,  //подтверждение не получено
    QueueError   //ошибка работы с очередью
};

DispatchResult dispatchBatch(
    const std::string& queuePath,
    const std::string& host,
    int port,
    const std::string& database,
    const std::string& collection,
    const std::string& agentId,
    std::size_t batchSize,
    std::string& error
);
