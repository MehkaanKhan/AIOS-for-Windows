// Development tool: calls the modules directly, without parser or named pipe.
// Type a command and key=value arguments, for example:  info pid=1234
// Values cannot contain spaces here. Type exit to finish.
#include <cstdio>
#include <iostream>
#include <sstream>

#include "common/handle.h"
#include "monitor/monitor.h"
#include "process/process_manager.h"
#include "process/system_info.h"

int main() {
    Handle stopEvent(CreateEventW(nullptr, TRUE, FALSE, nullptr));
    ProcessManager process;
    SystemInfo systemInfo;
    Monitor monitor;
    IModule* modules[] = {&process, &systemInfo, &monitor};
    for (IModule* m : modules) m->start(stopEvent.get());

    Send print = [](const Response& r) {
        std::printf("[%s %s] %s", toString(r.status), toString(r.code), r.message.c_str());
        if (r.win32) std::printf(" (Windows error %lu)", r.win32);
        if (r.ctime) std::printf(" ctime=%llu", r.ctime);
        std::printf("\n%s", r.body.c_str());
        return true;
    };

    std::string line;
    while (std::cout << "dev> " << std::flush && std::getline(std::cin, line) && line != "exit") {
        std::istringstream in(line);
        Request request;
        std::string word;
        if (!(in >> request.cmd)) continue;
        while (in >> word) {
            size_t eq = word.find('=');
            if (eq == std::string::npos) std::printf("ignored '%s': use key=value\n", word.c_str());
            else request.args.emplace(word.substr(0, eq), word.substr(eq + 1));
        }
        bool found = false;
        for (IModule* m : modules) {
            if (m->canHandle(request)) {
                m->handle(request, print, stopEvent.get());
                found = true;
                break;
            }
        }
        if (!found) print(Response::error(ErrorCode::UnknownCommand, "No module handles " + request.cmd));
    }

    SetEvent(stopEvent.get());
    for (IModule* m : modules) m->stop();
}
