// Turns Request and Response into text for the pipe, and back.
//
//   Request:  v=1, cmd=..., then one key=value line per argument
//   Response: status, code, win32, ctime, message, an empty line, then the body
#pragma once
#include "common/types.h"

#include <string>
#include <vector>

constexpr size_t kMaxMessage = 64 * 1024;

// Returns ErrorCode::Ok, BadRequest or TooLarge. On failure, error says why.
ErrorCode encodeRequest(const Request& request, std::string& text, std::string& error);
ErrorCode decodeRequest(const std::string& text, Request& request, std::string& error);

// A long body is split into several frames. All but the last have status MORE.
std::vector<std::string> encodeResponse(const Response& response);
bool decodeResponse(const std::string& text, Response& response);
