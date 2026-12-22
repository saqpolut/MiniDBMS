#include "config.h"
#include "monitor.h"

#include <iostream>
#include <string>

int main(int argc, char* argv[]){
    const std::string configPath = (argc > 1) ? argv[1] : "agent.yaml";

    try{
        const AgentConfig config = loadConfig(configPath);

        std::cout << "Конфигурация загружена: " << configPath << '\n';
        std::cout << "Сервер: " << config.host << ":" << config.port << '\n';
        std::cout << "База данных: " << config.database << '\n';
        std::cout << "Коллекция: " << config.collection << '\n';
        std::cout << "ID агента: " << config.agentId << '\n';
        std::cout << "Интервал: " << config.sendInterval << " с\n";
        std::cout << "Размер пакета: " << config.batchSize << '\n';
        std::cout << "Файл очереди: " << config.queuePath << '\n';
        std::cout << "Источников включено: " << config.sources.size() << '\n';
        std::cout << "Фильтр процессов: " << config.filters.excludeProcesses.size() << '\n';
        std::cout << "Фильтр подстрок: " << config.filters.excludeRawContains.size() << '\n';

        return monitorSources(config);
    }catch (const std::exception& error){
        std::cerr << "Ошибка конфигурации: " << error.what() << '\n';
        return 1;
    }
}
