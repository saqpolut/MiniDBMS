#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>

#include <nlohmann/json.hpp>

#include "hashTable.h"
#include "query.h"
#include "dbService.h"

using namespace std;
using json = nlohmann::json;
namespace fs = std::filesystem;

int main(int argc, char* argv[]) {
    if (argc < 3) {
        cerr << "Ошибка: не указана база или команда" << endl;
        return 1;
    }

    string database = argv[1];
    string command = argv[2];

    if (command != "insert" && command != "find" && command != "delete") {
        cerr << "Ошибка: неизвестная команда \"" << command << "\"" << endl;
        cerr << "Доступные команды: insert, find, delete" << endl;
        return 1;
    }

    if (argc < 4) {
        if (command == "insert") {
            cerr << "Ошибка: не указан документ для вставки" << endl;
        } else if (command == "find") {
            cerr << "Ошибка: не указан запрос для поиска" << endl;
        } else {
            cerr << "Ошибка: не указан запрос для удаления" << endl;
        }
        return 1;
    }

    fs::create_directories(database);
    string filename = database + "/collection.json";

    HashMap db;

    if (!deserialization(db, filename)) {
        cerr << "Ошибка: не удалось прочитать файл базы данных" << endl;
        return 1;
    }


    try {
        json doc = json::parse(argv[3]);

        if (command == "insert") {
            if (!doc.is_object()) {
                cerr << "Ошибка: документ должен быть JSON-объектом" << endl;
                return 1;
            }

            if (doc.contains("_id")) {
                cerr << "Ошибка: поле _id добавляется автоматически, его нельзя задавать вручную" << endl;
                return 1;
            }

            HashMap::Document new_doc(doc);
            db.put(new_doc.key, new_doc.doc);
            
            if (!serialization(db, filename)) {
                cerr << "Ошибка: не удалось сохранить файл базы данных" << endl;
                return 1;
            }

        cout << "Document inserted successfully.\n";


        } else if (command == "find") {
            json res = findDoc(db, doc);

            if (res.empty()) {
                cout << "Document not found.\n";
            } else {
                if (res.size() == 1) {
                    cout << "Document founded: \n";
                } else {
                    cout << "Documents founded: \n";
                }
                cout << res.dump(4) << endl;
                cout << endl;
            }
        } else if (command == "delete") {
            json found = findDoc(db, doc);

            int count = 0;
            string ids = "";

            for (const auto& item : found) {
                string key = item["_id"].get<string>();
                db.remove(key);
                count++;
                ids += (ids.empty() ? "" : ", ") + key;
            }

            if (!serialization(db, filename)) {
                cerr << "Ошибка: не удалось сохранить файл базы данных" << endl;
                return 1;
            }


            if (count > 1) {
                cout << "Documents " << ids << " deleted successfully.\n";
            } else if (count == 1) {
                cout << "Document " << ids << " deleted successfully.\n";
            }
        }
    } catch (const json::exception& e) {
        cerr << "Ошибка: не удалось разобрать JSON - " << e.what() << endl;
        return 1;
    }

    return 0;
}
