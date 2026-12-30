#include "monitor/monitor.h"

#include <algorithm>
#include <cstdio>
#include <vector>

namespace {

double toGiB(unsigned long long bytes) {
    return static_cast<double>(bytes) / (1024.0 * 1024.0 * 1024.0);
}

double percentOf(unsigned long long part, unsigned long long whole) {
    return whole == 0 ? 0 : 100.0 * static_cast<double>(part) / static_cast<double>(whole);
}

}  // namespace

void Monitor::start(HANDLE stopEvent) { sampler_.start(stopEvent); }

void Monitor::stop() { sampler_.stop(); }

bool Monitor::canHandle(const Request& request) const {
    const std::string& c = request.cmd;
    return c == "cpu" || c == "mem" || c == "top" || c == "monitor";
}

void Monitor::handle(const Request& request, const Send& send, HANDLE) {
    if (request.cmd == "cpu") send(cpu());
    else if (request.cmd == "mem") send(mem());
    // TODO (Abdullah): top and monitor, issue A3.
    else send(Response::error(ErrorCode::NotReady, request.cmd + " is not implemented yet"));
}

Response Monitor::notReady() const {
    DWORD error = sampler_.lastError();
    if (error != 0) return Response::error(ErrorCode::OsError, "Could not read CPU and memory values", error);
    return Response::error(ErrorCode::NotReady, "Not enough samples yet, try again in a second");
}

Response Monitor::cpu() const {
    std::vector<Sample> samples = sampler_.history();
    if (samples.size() < 2) return notReady();

    char message[64];
    std::snprintf(message, sizeof(message), "CPU: %.1f%%", cpuPercent(samples[1], samples[0]));

    // Averages over the history. With fewer samples the period is shorter.
    std::string body;
    for (std::size_t period : {std::size_t{10}, Sampler::kCapacity - 1}) {
        std::size_t age = std::min(period, samples.size() - 1);
        char line[64];
        std::snprintf(line, sizeof(line), "Average, last %2zu s: %5.1f%%\n", age,
                      cpuPercent(samples[age], samples[0]));
        body += line;
        if (age < period) break;  // the longer period would repeat the same line
    }
    return Response::ok(message, body);
}

Response Monitor::mem() const {
    std::vector<Sample> samples = sampler_.history();
    if (samples.empty()) return notReady();
    const Sample& s = samples[0];

    unsigned long long used = s.physicalTotal - s.physicalAvailable;
    char message[96];
    std::snprintf(message, sizeof(message), "Physical memory: %.1f of %.1f GB used (%.0f%%)",
                  toGiB(used), toGiB(s.physicalTotal), percentOf(used, s.physicalTotal));

    char body[256];
    std::snprintf(body, sizeof(body),
                  "%-10s %9s %9s %9s\n"
                  "%-10s %6.1f GB %6.1f GB %6.1f GB\n"
                  "%-10s %6.1f GB %6.1f GB %6.1f GB\n",
                  "", "Used", "Free", "Total",
                  "Physical", toGiB(used), toGiB(s.physicalAvailable), toGiB(s.physicalTotal),
                  "Commit", toGiB(s.commitUsed), toGiB(s.commitLimit - s.commitUsed), toGiB(s.commitLimit));
    return Response::ok(message, body);
}
