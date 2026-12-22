#include "hashTable.h"

std::uint64_t HashMap::Document::nextId = 1;
std::mutex HashMap::Document::idMutex;

HashMap::HashMap(){
    buckets = new LinkList<Document>[16];
    bucketCount = 16;
    count = 0;
}

HashMap::~HashMap(){
    delete[] buckets;
    buckets = nullptr;
    bucketCount = 0;
    count = 0;
}

size_t HashMap::hashKey(const std::string& key) const{
    unsigned int hash = 0;
    for (unsigned char c : key){
        hash = hash * 31 + c;
    }
    return hash % bucketCount;
}

bool HashMap::put(const std::string& key, const json& value){
    size_t idx = hashKey(key);
    for (FNode<Document>* elem = buckets[idx].head; elem != nullptr; elem = elem->next){
        if (elem->data.key == key){
            elem->data.doc = value;
            return true;
        }
    }
    buckets[idx].push_front(Document(key, value));
    ++count;

    if (loadFactor() > 0.75){
        rehash();
    }

    return true;
}

bool HashMap::get(const std::string& key, json& value) const{
    size_t idx = hashKey(key);
    for (FNode<Document>* elem = buckets[idx].head; elem != nullptr; elem = elem->next) {
        if (elem->data.key == key) {
            value = elem->data.doc;
            return true;
        }
    }

    return false;
}

bool HashMap::remove(const std::string& key){
    size_t idx = hashKey(key);
    Document probe(key);

    if (!buckets[idx].removeValue(probe)){
        return false;
    }
    --count;
    return true;
}

LinkList<HashMap::Document> HashMap::items() const{
    LinkList<HashMap::Document> list;
    for (size_t i = 0; i < bucketCount; ++i){
        for (FNode<Document>* elem = buckets[i].head; elem != nullptr; elem = elem->next){
            list.push_front(elem->data);
        }
    }
    return list;
}

size_t HashMap::size() const{
    return count;
}

size_t HashMap::capacity() const{
    return bucketCount;
}

double HashMap::loadFactor() const{
    if (bucketCount == 0){
    return 0.0;
    }
    return (double)count / (double)bucketCount;
}

void HashMap::rehash(){
    size_t newBucketCount = bucketCount * 2;
    LinkList<Document>* newBuckets = new LinkList<Document>[newBucketCount];

    LinkList<Document>* oldBuckets = buckets;
    size_t oldBucketCount = bucketCount;

    buckets = newBuckets;
    bucketCount = newBucketCount;

    for (size_t i = 0; i < oldBucketCount; ++i){
        for (FNode<Document>* elem = oldBuckets[i].head; elem != nullptr; elem = elem->next){
            size_t idx = hashKey(elem->data.key);
            buckets[idx].push_front(elem->data);
        }
    }
    delete[] oldBuckets;
}