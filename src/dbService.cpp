#include "dbService.h"
#include "query.h"

#include <condition_variable>
#include <exception>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <mutex>
#include <queue>
#include <string>
#include <system_error>

json processRequest(const json& request){
    static std::mutex queueMutex;
    static std::condition_variable queueCondition;
    static std::queue<std::size_t> requests;
    static std::size_t nextTicket = 0;
    static bool requestIsRunning = false;

    auto makeError = [](const std::string& message){
        return json{
            {"status", "error"},
            {"message", message},
            {"data", json::array()},
            {"count", 0}
        };
    };

    if (!request.is_object()
        || !request.contains("database")
        || !request["database"].is_string()
        || !request.contains("operation")
        || !request["operation"].is_string()){
        return makeError("В запросе нужны поля database и operation");
    }

    const std::string database = request["database"];
    const std::string operation = request["operation"];

    if (database.empty()){
        return makeError("Имя базы данных не должно быть пустым");
    }

    if (operation != "insert" && operation != "find"
        && operation != "delete" && operation != "update"){
        return makeError("Неизвестная операция");
    }

    std::string collection = "collection";

    if (request.contains("collection")){
        if (!request["collection"].is_string()){
            return makeError("Поле collection должно быть строкой");
        }
        collection = request["collection"];
    }

    if (operation == "insert"){
        if (!request.contains("data") || !request["data"].is_array()){
            return makeError("Для insert поле data должно быть массивом");
        }
    } else if (operation == "update"){
        if (!request.contains("query") || !request["query"].is_object()){
            return makeError("Для update поле query должно быть объектом");
        }
        if (!request.contains("data") || !request["data"].is_object()){
            return makeError("Для update поле data должно быть объектом");
        }
        if (request["data"].contains("_id")){
            return makeError("Нельзя изменять _id");
        }
    } else if (!request.contains("query") || !request["query"].is_object()){
        return makeError("Для find и delete поле query должно быть объектом");
    }

    std::size_t myTicket;

    {
        std::unique_lock<std::mutex> lock(queueMutex);
        myTicket = nextTicket++;
        requests.push(myTicket);

        queueCondition.wait(lock, [&](){
            return !requestIsRunning && !requests.empty() && requests.front() == myTicket;
        });

        requests.pop();
        requestIsRunning = true;
    }

    struct QueueGuard{
        std::mutex& mutex;
        std::condition_variable& condition;
        bool& running;

        ~QueueGuard(){
            {
                std::lock_guard<std::mutex> lock(mutex);
                running = false;
            }
            condition.notify_all();
        }
    } queueGuard{queueMutex, queueCondition, requestIsRunning};

    try {
        std::error_code error;
        std::filesystem::path databasePath = std::filesystem::absolute(database, error);

        if (error){
            return makeError("Не удалось определить путь базы данных");
        }

        databasePath = databasePath.lexically_normal();
        std::filesystem::create_directories(databasePath, error);

        if (error){
            return makeError("Не удалось создать папку базы данных");
        }

        const std::string filename = (databasePath / (collection + ".json")).string();

        HashMap db;

        if (!deserialization(db, filename)){
            return makeError("Не удалось прочитать базу данных");
        }

        if (operation == "insert"){
            const json& documents = request["data"];

            for (const auto& document : documents){
                if (!document.is_object() || document.contains("_id")){
                    return makeError("Документы должны быть объектами без _id");
                }

                HashMap::Document item(document);
                db.put(item.key, item.doc);
            }

            if (!serialization(db, filename)){
                return makeError("Не удалось сохранить базу данных");
            }

            return json{
                {"status", "success"},
                {"message", "Documents inserted"},
                {"data", json::array()},
                {"count", documents.size()}
            };
        }

        json found = findDoc(db, request["query"]);

        if (operation == "find"){
            return json{
                {"status", "success"},
                {"message", "Documents fetched"},
                {"data", found},
                {"count", found.size()}
            };
        }
        if (operation == "update"){
            std::size_t updated = 0;

            for (const auto& document : found){
                if (!document.contains("_id") || !document["_id"].is_string()){
                    continue;
                }
                const std::string id = document["_id"].get<std::string>();
                json updatedDocument = document;

                for (auto it = request["data"].begin(); it != request["data"].end(); ++it){
                    updatedDocument[it.key()] = it.value();
                }
                db.put(id, updatedDocument);
                ++updated;
            }
            if (updated > 0 && !serialization(db, filename)){
                return makeError("Не удалось сохранить базу данных");
            }
            return json{
                {"status", "success"},
                {"message", "Documents updated"},
                {"data", json::array()},
                {"count", updated}
            };
        }
        std::size_t deleted = 0;

        for (const auto& document : found){
            if (document.contains("_id") && document["_id"].is_string()){
                if (db.remove(document["_id"].get<std::string>())){
                    ++deleted;
                }
            }
        }
        if (deleted > 0 && !serialization(db, filename)){
            return makeError("Не удалось сохранить базу данных");
        }
        return json{
            {"status", "success"},
            {"message", "Documents deleted"},
            {"data", json::array()},
            {"count", deleted}
        };
    }catch (const std::exception& exception){
        return makeError(
            std::string("Ошибка обработки запроса: ") + exception.what()
        );
    }
}

json findDoc(const HashMap& db, const json& query){
    if (!query.is_object()){
        std::cerr << "Запрос (условие поиска) должен быть JSON-объектом" << std::endl;
        return json::array();
    }

    json result = json::array();
    LinkList<HashMap::Document> items = db.items();

    for (FNode<HashMap::Document>* elem = items.head; elem != nullptr; elem = elem->next){
        if (matchesQuery(elem->data.doc, query)){
            result.push_back(elem->data.doc);
        }
    }
    return result;
}

bool serialization(const HashMap& db, const std::string& filename){
    const std::string content = findDoc(db, json::object()).dump(4);

    const std::filesystem::path targetPath(filename);
    const std::filesystem::path tempPath = targetPath.string() + ".tmp";

    std::ofstream file(tempPath, std::ios::binary | std::ios::trunc);

    if (!file.is_open()){
        std::cerr << "Файл " << tempPath.string() << " не удаётся открыть для записи\n";
        return false;
    }
    file << content;
    file.flush();

    if (!file.good()){
        std::cerr << "Ошибка записи в файл " << tempPath.string() << '\n';
        file.close();

        std::error_code ignored;
        std::filesystem::remove(tempPath, ignored);
        return false;
    }
    file.close();

    if (file.fail()){
        std::cerr << "Ошибка при закрытии файла " << tempPath.string() << '\n';

        std::error_code ignored;
        std::filesystem::remove(tempPath, ignored);
        return false;
    }

    std::error_code ec;
    std::filesystem::rename(tempPath, targetPath, ec);

    if (ec){
        std::cerr << "Ошибка замены файла " << filename << ": " << ec.message() << '\n';

        std::error_code ignored;
        std::filesystem::remove(tempPath, ignored);
        return false;
    }

    return true;
}

bool deserialization(HashMap& db, const std::string& filename){
    std::ifstream file(filename);

    if (!file.is_open()){
        std::error_code ec;
        const bool fileExists = std::filesystem::exists(filename, ec);

        if (ec){
            std::cerr << "Не удалось проверить файл " << filename << ": " << ec.message() << '\n';
            return false;
        }

        if (!fileExists){
            return true;
        }
        std::cerr << "Файл " << filename << " существует, но не удаётся открыть\n";
        return false;
    }

    if (file.peek() == EOF){
        return !file.bad();
    }

    json documents;

    try {
        file >> documents;
    } catch (const json::exception& error){
        std::cerr << "Ошибка при чтении JSON из " << filename << ": " << error.what() << '\n';
        return false;
    }

    if (!documents.is_array()){
        std::cerr << "Файл базы данных должен содержать JSON-массив: " << filename << '\n';
        return false;
    }

    for (const auto& doc : documents){
        if (!doc.is_object() || !doc.contains("_id") || !doc["_id"].is_string()){
            std::cerr << "Неверный формат документа в файле " << filename << '\n';
            return false;
        }

        const std::string id = doc["_id"].get<std::string>();
        db.put(id, doc);
        HashMap::Document::updateIdFromFile(id);
    }
    return true;
}