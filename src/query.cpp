#include "query.h"

//i - позиция в тексте
//j  - позиция в шаблоне
static bool WildCards(const std::string& value, const std::string& query){
    size_t i = 0, j = 0;
    size_t last_pos = std::string::npos; //позиция %
    size_t match = 0; //сколько текста берёт %

    while (i < value.size()){
        if (j < query.size() && (query[j] == '_' || value[i] == query[j])){
            i++;
            j++;
        }else if (j < query.size() && query[j] == '%'){
            match = i;
            last_pos = j++;
        }else if (last_pos != std::string::npos){
            j = last_pos + 1;
            i = ++match;
        }else{
            return false;
        }
    }
    while (j < query.size() && query[j] == '%'){
        j++;
    }
    return j == query.size();
}

static bool Operator(const json& docField, const std::string& op, const json& queryField) {
    if (op == "$eq"){
        return docField == queryField;
    }

    if (op == "$gt" || op == "$lt"){
        if (docField.is_number() && queryField.is_number()){
            double a = docField.get<double>();
            double b = queryField.get<double>();
            return (op == "$gt") ? (a > b) : (a < b);
        }
        if (docField.is_string() && queryField.is_string()){
            std::string a = docField.get<std::string>();
            std::string b = queryField.get<std::string>();
            return (op == "$gt") ? (a > b) : (a < b);
        }
        return false;
    }

    if (op == "$like"){
        if (!docField.is_string() || !queryField.is_string()){
            return false;
        }
        return WildCards(docField.get<std::string>(),  queryField.get<std::string>());
    }

    if (op == "$in"){
        if (!queryField.is_array()){
            return false;
        }
        for (const auto& item : queryField){
            if (Operator(docField, "$eq", item)){
                return true;
            }
        }
        return false;
    }
    return false;
}

//проверяет условие для одного конкретного поля
static bool check(const json& docFieldValue, const json& queryFieldValue){
    if (!queryFieldValue.is_object()) {
        return Operator(docFieldValue, "$eq", queryFieldValue);
    }

    bool hasOperation = false;
    for (auto it = queryFieldValue.begin(); it != queryFieldValue.end(); it++){
        if (!it.key().empty() && it.key()[0] == '$'){
            hasOperation = true;
            break;
        }
    }

    if (!hasOperation){
        return docFieldValue == queryFieldValue;
    }

    for (auto it = queryFieldValue.begin(); it != queryFieldValue.end(); ++it){
        if (it.key().empty() || it.key()[0] != '$'){
            return false;
        }
        if (!Operator(docFieldValue, it.key(), it.value())){
            return false;
        }
    }
    return true;
}

bool matchesQuery(const json& doc, const json& query){
    if (!doc.is_object() || !query.is_object()){
        return false;
    }

    for (auto it = query.begin(); it != query.end(); it++){
        const std::string& field = it.key();
        const json& value = it.value();

        if (field == "$and"){
            if (!value.is_array()){
                return false;
            }
            for (const auto& object : value){
                if (!matchesQuery(doc, object)){
                    return false;
                }
            }
            continue;
        }

        if (field == "$or"){
            if (!value.is_array()){
                return false;
            }

            bool found = false;
            for (const auto& object : value){
                if (matchesQuery(doc, object)){
                    found = true;
                    break;
                }
            }
            if (!found) return false;
            continue;
        }
        //есть ли такой ключ в объекте
        if (!doc.contains(field)){
            return false;
        }
        if (!check(doc[field], value)){
            return false;
        }
    }
    return true;
}