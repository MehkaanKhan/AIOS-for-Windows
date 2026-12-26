#include "ipc/message.h"

#include <algorithm>
#include <charconv>

namespace {

bool isControl(char c) {
    unsigned char u = static_cast<unsigned char>(c);
    return u < 0x20 || u == 0x7F;
}

bool hasControl(const std::string& s) { return std::any_of(s.begin(), s.end(), isControl); }

bool isUtf8(const std::string& s) {
    return s.empty() || MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, s.data(),
                                            static_cast<int>(s.size()), nullptr, 0) > 0;
}

bool isKey(const std::string& key) {
    return !key.empty() && std::all_of(key.begin(), key.end(), [](char c) {
        return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_';
    });
}

// Reads the next line and moves pos past it. Returns false at the end of the text.
bool nextLine(const std::string& text, size_t& pos, std::string& line) {
    if (pos >= text.size()) return false;
    size_t end = text.find('\n', pos);
    if (end == std::string::npos) end = text.size();
    line = text.substr(pos, end - pos);
    pos = end + 1;
    return true;
}

bool splitLine(const std::string& line, std::string& key, std::string& value) {
    size_t eq = line.find('=');
    if (eq == std::string::npos) return false;
    key = line.substr(0, eq);
    value = line.substr(eq + 1);
    return isKey(key) && !hasControl(value);
}

template <typename T>
bool parseNumber(const std::string& s, T& value) {
    auto result = std::from_chars(s.data(), s.data() + s.size(), value);
    return result.ec == std::errc() && result.ptr == s.data() + s.size();
}

bool parseStatus(const std::string& s, Status& status) {
    for (Status x : {Status::Ok, Status::Err, Status::Confirm, Status::More}) {
        if (s == toString(x)) {
            status = x;
            return true;
        }
    }
    return false;
}

bool parseCode(const std::string& s, ErrorCode& code) {
    for (int i = 0; i <= static_cast<int>(ErrorCode::OsError); ++i) {
        if (s == toString(static_cast<ErrorCode>(i))) {
            code = static_cast<ErrorCode>(i);
            return true;
        }
    }
    return false;
}

// Moves a cut position back so that it does not split a UTF-8 character.
size_t characterStart(const std::string& s, size_t pos) {
    while (pos > 0 && pos < s.size() && (static_cast<unsigned char>(s[pos]) & 0xC0) == 0x80) --pos;
    return pos;
}

}  // namespace

ErrorCode encodeRequest(const Request& request, std::string& text, std::string& error) {
    if (request.cmd.empty() || hasControl(request.cmd) || !isUtf8(request.cmd)) {
        error = "The command name is not valid";
        return ErrorCode::BadRequest;
    }
    text = "v=1\ncmd=" + request.cmd + "\n";
    for (const auto& [key, value] : request.args) {
        if (!isKey(key) || key == "v" || key == "cmd" || hasControl(value) || !isUtf8(value)) {
            error = "The argument '" + key + "' is not valid";
            return ErrorCode::BadRequest;
        }
        text += key + "=" + value + "\n";
    }
    if (text.size() > kMaxMessage) {
        error = "The request is larger than 64 KiB";
        return ErrorCode::TooLarge;
    }
    return ErrorCode::Ok;
}

ErrorCode decodeRequest(const std::string& text, Request& request, std::string& error) {
    if (text.size() > kMaxMessage) {
        error = "The request is larger than 64 KiB";
        return ErrorCode::TooLarge;
    }
    Request result;
    size_t pos = 0;
    std::string line, key, value;
    if (!isUtf8(text) || !nextLine(text, pos, line) || line != "v=1") {
        error = "The request must be UTF-8 text that starts with v=1";
        return ErrorCode::BadRequest;
    }
    while (nextLine(text, pos, line)) {
        if (!splitLine(line, key, value) || key == "v" || (key == "cmd" && !result.cmd.empty())) {
            error = "The request contains an invalid line";
            return ErrorCode::BadRequest;
        }
        if (key == "cmd") result.cmd = value;
        else result.args.emplace(key, value);
    }
    if (result.cmd.empty()) {
        error = "The request has no command";
        return ErrorCode::BadRequest;
    }
    request = std::move(result);
    return ErrorCode::Ok;
}

std::vector<std::string> encodeResponse(const Response& response) {
    // The message must stay on one line, and must leave room for the body.
    std::string message = response.message.substr(0, characterStart(response.message, 1024));
    std::replace_if(message.begin(), message.end(), isControl, ' ');

    auto header = [&](Status status) {
        return std::string("status=") + toString(status) + "\ncode=" + toString(response.code) +
               "\nwin32=" + std::to_string(response.win32) +
               "\nctime=" + std::to_string(response.ctime) + "\nmessage=" + message + "\n\n";
    };
    const size_t room = kMaxMessage - header(Status::Confirm).size();

    std::vector<std::string> frames;
    size_t pos = 0;
    while (response.body.size() - pos > room) {
        // Prefer to cut after a complete line.
        size_t cut = response.body.rfind('\n', pos + room - 1);
        cut = cut == std::string::npos || cut < pos ? characterStart(response.body, pos + room)
                                                    : cut + 1;
        if (cut <= pos) cut = pos + room;  // the body is not valid UTF-8
        frames.push_back(header(Status::More) + response.body.substr(pos, cut - pos));
        pos = cut;
    }
    frames.push_back(header(response.status) + response.body.substr(pos));
    return frames;
}

bool decodeResponse(const std::string& text, Response& response) {
    Response result;
    size_t pos = 0;
    std::string line, key, value;
    bool hasStatus = false, hasCode = false;
    while (nextLine(text, pos, line)) {
        if (line.empty()) {  // end of the header
            if (pos < text.size()) result.body = text.substr(pos);
            if (!hasStatus || !hasCode) return false;
            response = std::move(result);
            return true;
        }
        if (!splitLine(line, key, value)) return false;
        bool valid = true;
        if (key == "status") valid = hasStatus = parseStatus(value, result.status);
        else if (key == "code") valid = hasCode = parseCode(value, result.code);
        else if (key == "win32") valid = parseNumber(value, result.win32);
        else if (key == "ctime") valid = parseNumber(value, result.ctime);
        else if (key == "message") result.message = value;
        if (!valid) return false;
    }
    return false;
}
