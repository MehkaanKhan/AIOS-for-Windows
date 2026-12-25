// aios.exe: reads commands, sends them to the worker and prints the replies.
#include <windows.h>

#include <atomic>
#include <cstdio>
#include <iostream>
#include <string>
#include <vector>

#include "client/parser.h"
#include "common/handle.h"
#include "common/types.h"
#include "ipc/pipe_client.h"
#include "monitor/lab_pagefault.h"

namespace {

enum ExitCode { kSuccess = 0, kFailed = 1, kSyntaxError = 2, kNoWorker = 3, kCancelled = 4 };

// Set by the Ctrl+C handler, which Windows runs on its own thread.
std::atomic<bool> requestActive{false};
std::atomic<bool> interrupted{false};
UINT originalCodePage = 0;

BOOL WINAPI onConsoleEvent(DWORD event) {
    // The first Ctrl+C ends the request. The next one, or one at the prompt, ends the program.
    if (event == CTRL_C_EVENT && requestActive && !interrupted.exchange(true)) return TRUE;
    SetConsoleOutputCP(originalCodePage);
    return FALSE;
}

std::string toUtf8(const std::wstring& text) {
    if (text.empty()) return "";
    int length = static_cast<int>(text.size());
    int size = WideCharToMultiByte(CP_UTF8, 0, text.data(), length, nullptr, 0, nullptr, nullptr);
    std::string result(static_cast<std::size_t>(size), '\0');
    WideCharToMultiByte(CP_UTF8, 0, text.data(), length, result.data(), size, nullptr, nullptr);
    return result;
}

// Reads one line as UTF-8. Returns false at the end of the input.
bool readLine(std::string& line) {
    HANDLE input = GetStdHandle(STD_INPUT_HANDLE);
    DWORD mode = 0;
    if (!GetConsoleMode(input, &mode)) {  // a file or a pipe
        if (!std::getline(std::cin, line)) return false;
        if (!line.empty() && line.back() == '\r') line.pop_back();
        return true;
    }
    std::wstring text;
    while (text.empty() || text.back() != L'\n') {
        wchar_t part[512];
        DWORD count = 0;
        if (!ReadConsoleW(input, part, 512, &count, nullptr) || count == 0) return false;
        text.append(part, count);
    }
    while (!text.empty() && (text.back() == L'\n' || text.back() == L'\r')) text.pop_back();
    if (!text.empty() && text[0] == 26) return false;  // Ctrl+Z
    line = toUtf8(text);
    return true;
}

void print(const Response& r) {
    if (r.status == Status::Err) {
        std::fflush(stdout);
        std::fprintf(stderr, "%s: %s", toString(r.code), r.message.c_str());
        if (r.win32 != 0) std::fprintf(stderr, " (Windows error %lu)", r.win32);
        std::fputc('\n', stderr);
        if (r.code == ErrorCode::WorkerUnavailable) std::fputs("Start the worker with: aios start\n", stderr);
        if (!r.body.empty()) std::fputs(r.body.c_str(), stderr);
        return;
    }
    if (!r.message.empty()) std::printf("%s\n", r.message.c_str());
    if (!r.body.empty()) {
        std::fputs(r.body.c_str(), stdout);
        if (r.body.back() != '\n') std::fputc('\n', stdout);
    }
    std::fflush(stdout);  // so that live updates also appear at once in a pipe
}

int exitCodeFor(const Response& r) {
    if (r.status != Status::Err) return kSuccess;
    if (r.code == ErrorCode::WorkerUnavailable) return kNoWorker;
    if (r.code == ErrorCode::BadSyntax) return kSyntaxError;
    return kFailed;
}

// Sends the request and prints every frame except CONFIRM, which the caller must answer.
// Returns the last frame.
Response exchange(const Request& request) {
    Response last = Response::error(ErrorCode::OsError, "The worker closed the connection without an answer");
    bool answered = false;
    interrupted = false;
    requestActive = true;
    sendRequest(request, [&](const Response& r) {
        if (interrupted) return false;  // closes the pipe, which ends the request in the worker
        last = r;
        answered = true;
        if (r.status != Status::Confirm) print(r);
        return true;
    });
    requestActive = false;
    if (!interrupted && (!answered || last.status == Status::More)) {
        last = Response::error(ErrorCode::OsError, "The worker closed the connection before the answer was complete");
        print(last);
    }
    return last;
}

bool askUser(const std::string& question) {
    std::printf("%s [y/N] ", question.c_str());
    std::fflush(stdout);
    std::string answer;
    if (!readLine(answer)) std::fputc('\n', stdout);  // no input counts as no
    return answer == "y" || answer == "Y" || answer == "yes";
}

int runOnWorker(Request request) {
    Response reply = exchange(request);
    if (!interrupted && reply.status == Status::Confirm) {
        if (request.get("yes") != "1" && !askUser(reply.message)) {
            std::puts("Cancelled, nothing was changed");
            return kCancelled;
        }
        // The creation time lets the worker check that the PID is still the same process.
        request.args.emplace("ctime", std::to_string(reply.ctime));
        request.args.emplace("confirm", "1");
        reply = exchange(request);
        if (!interrupted && reply.status == Status::Confirm) {
            reply = Response::error(ErrorCode::BadRequest, "The worker did not accept the confirmation");
            print(reply);
        }
    }
    // Ctrl+C is the normal way to end monitor.
    if (interrupted) return request.cmd == "monitor" ? kSuccess : kCancelled;
    return exitCodeFor(reply);
}

bool workerIsRunning() {
    bool running = false;
    sendRequest({"status", {}}, [&](const Response& r) {
        running = r.code != ErrorCode::WorkerUnavailable;
        return true;
    });
    return running;
}

// Launches aiosd.exe from the folder of aios.exe and waits until it answers.
Response startWorker() {
    if (workerIsRunning()) return Response::ok("The worker is already running");

    std::wstring path(32768, L'\0');  // the longest path Windows allows
    path.resize(GetModuleFileNameW(nullptr, path.data(), static_cast<DWORD>(path.size())));
    path = path.substr(0, path.find_last_of(L'\\') + 1) + L"aiosd.exe";
    std::wstring command = L"\"" + path + L"\"";

    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    PROCESS_INFORMATION info{};
    // Without our console, the worker outlives this terminal and does not receive its Ctrl+C.
    if (!CreateProcessW(path.c_str(), command.data(), nullptr, nullptr, FALSE, DETACHED_PROCESS, nullptr,
                        nullptr, &startup, &info)) {
        DWORD error = GetLastError();
        return Response::error(error == ERROR_FILE_NOT_FOUND ? ErrorCode::NotFound : ErrorCode::OsError,
                               "Could not start aiosd.exe from the folder of aios.exe", error);
    }
    Handle process(info.hProcess);
    Handle thread(info.hThread);
    ULONGLONG end = GetTickCount64() + 5000;
    while (GetTickCount64() < end) {
        // This wait is the delay between attempts, and notices a worker that failed to start.
        bool exited = WaitForSingleObject(process.get(), 100) == WAIT_OBJECT_0;
        if (workerIsRunning()) {
            return Response::ok(exited ? "The worker is already running"
                                       : "Worker started, PID " + std::to_string(info.dwProcessId));
        }
        if (exited) return Response::error(ErrorCode::WorkerUnavailable, "aiosd.exe ended during start-up");
    }
    return Response::error(ErrorCode::Timeout, "The worker did not answer within 5 seconds");
}

int runCommand(const Request& request) {
    Response reply;
    if (request.cmd == "exit") return kSuccess;
    if (request.cmd == "help") reply = Response::ok("Commands:", helpText());
    else if (request.cmd == "start") reply = startWorker();
    else if (request.cmd == "lab" && request.get("name") == "pagefault") reply = labPageFault();
    else return runOnWorker(request);
    print(reply);
    return exitCodeFor(reply);
}

int syntaxError(const std::string& error) {
    print(Response::error(ErrorCode::BadSyntax, error));
    return kSyntaxError;
}

int runPrompt() {
    std::puts("AIOS for Windows. Type help for the commands, exit to leave.");
    std::string line;
    while (std::printf("aios> "), std::fflush(stdout), readLine(line)) {
        if (line.find_first_not_of(" \t") == std::string::npos) continue;
        Request request;
        std::string error;
        if (!parseCommand(line, request, error)) syntaxError(error);
        else if (request.cmd == "exit") return kSuccess;
        else runCommand(request);
    }
    std::puts("");
    return kSuccess;
}

int runSingle(const std::vector<std::string>& words) {
    Request request;
    std::string error;
    return parseWords(words, request, error) ? runCommand(request) : syntaxError(error);
}

}  // namespace

int wmain(int argc, wchar_t** argv) {
    originalCodePage = GetConsoleOutputCP();
    SetConsoleOutputCP(CP_UTF8);  // process names can contain any character
    SetConsoleCtrlHandler(onConsoleEvent, TRUE);

    std::vector<std::string> words;
    for (int i = 1; i < argc; ++i) words.push_back(toUtf8(argv[i]));
    int code = words.empty() ? runPrompt() : runSingle(words);

    std::fflush(stdout);
    SetConsoleOutputCP(originalCodePage);
    return code;
}
