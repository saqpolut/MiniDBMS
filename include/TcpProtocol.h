#pragma once

#include <string>

bool receiveMessage(int socket, std::string& message);
bool sendMessage(int socket, const std::string& message);
