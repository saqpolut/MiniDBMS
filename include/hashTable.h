#pragma once

#include "linkedList.h"
#include <cstdint>
#include <algorithm>
#include <cstddef>
#include <iomanip>
#include <sstream>
#include <string>
#include <mutex>
#include <nlohmann/json.hpp>

using json = nlohmann::json;

class HashMap{
public:
    struct Document{
        std::string key;
        json doc;

        static std::uint64_t nextId;
        static std::mutex idMutex;


        static std::string generateId() {
            std::lock_guard<std::mutex> lock(idMutex);
            std::stringstream ss;
            ss << "doc_" << std::setw(3) << std::setfill('0') << nextId++;
            return ss.str();
        }

        Document(const json& d) : key(generateId()), doc(d){
            doc["_id"] = key;
        }

        Document(const std::string& k, const json& d): key(k), doc(d){}

        explicit Document(const std::string& k): key(k), doc(){}

        bool operator==(const Document& other) const{
            return key == other.key;
        }

        static void updateIdFromFile(const std::string& id){
            if (id.rfind("doc_", 0) != 0){
                return;
            }
            try{
                std::uint64_t num = std::stoull(id.substr(4));
                std::lock_guard<std::mutex> lock(idMutex);
                nextId = std::max(nextId, num + 1);
            }catch (...) {}
        }

    };

    HashMap();
    ~HashMap();

    HashMap(const HashMap&) = delete;
    HashMap& operator=(const HashMap&) = delete;

    bool put(const std::string& key, const json& value);
    bool get(const std::string& key, json& value) const;
    bool remove(const std::string& key);
    LinkList<Document> items() const;

    size_t size() const;
    size_t capacity() const;
    double loadFactor() const;

private:
    LinkList<Document>* buckets;
    size_t bucketCount;
    size_t count;

    size_t hashKey(const std::string& key) const;
    void rehash();
};
