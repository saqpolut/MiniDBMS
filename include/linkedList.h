#pragma once
#include <string>
#include <cstddef>

template <typename T>
struct FNode {
    T data; 
    FNode<T>* next;
    FNode(const T& value) : data(value), next(nullptr) {}

};

template <typename T>
class LinkList {
public:
    FNode<T>* head;
    size_t count;

    LinkList(){
        head = nullptr; 
        count = 0;
    }

    ~LinkList(){
        clear();
    }

    LinkList(const LinkList&) = delete;
    LinkList& operator=(const LinkList&) = delete;

    LinkList(LinkList&& other) noexcept
        : head(other.head), count(other.count){
        other.head = nullptr;
        other.count = 0;
    }

    LinkList& operator=(LinkList&& other) noexcept{
        if (this != &other){
            clear();
            head = other.head;
            count = other.count;
            other.head = nullptr;
            other.count = 0;
        }
        return *this;
    }

    bool empty() const{
        return head == nullptr;
    }

    size_t size() const{
        return count;
    }

    void clear(){
        while (head != nullptr){
            FNode<T>* elem = head;
            head = head->next;
            delete elem;
        }
        count = 0;
    }

    void push_front(const T& value){
        FNode<T>* node = new FNode<T>(value);
        node->next = head;
        head = node;
        ++count;
    }

    bool removeValue(const T& value){
        FNode<T>* prev = nullptr;
        FNode<T>* curr = head;

        while (curr != nullptr){
            if (curr->data == value){
                if (prev == nullptr){
                    head = curr->next;
                }else{
                    prev->next = curr->next;
                }

                delete curr;
                --count;
                return true;
            }
            prev = curr;
            curr = curr->next;
        }
        return false;
    }
};