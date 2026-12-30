#include "monitor/monitor.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <vector>

namespace {

double toGiB(unsigned long long bytes) {
    return static_cast<double>(bytes) / (1024.0 * 1024.0 * 1024.0);
}

double percentOf(unsigned long long part, unsigned long long whole) {
    return whole == 0 ? 0 : 100.0 * static_cast<double>(part) / static_cast<double>(whole);
}

double toMiB(unsigned long long bytes) { return static_cast<double>(bytes) / (1024.0 * 1024.0); }

unsigned processorCount() {
    return std::max(1UL, GetActiveProcessorCount(ALL_PROCESSOR_GROUPS));
}

// Reads a number that the parser has checked. The pipe can also deliver requests that
// did not come from our client, so out-of-range values are rejected again here.
bool readNumber(const std::string& text, unsigned long min, unsigned long max, unsigned long& value) {
    if (text.empty() || text.size() > 9 ||
        text.find_first_not_of("0123456789") != std::string::npos) return false;
    value = std::strtoul(text.c_str(), nullptr, 10);
    return value >= min && value <= max;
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
    else if (request.cmd == "top") send(top(request));
    else if (request.cmd == "monitor") stream(request, send);
    else send(Response::error(ErrorCode::UnknownCommand, "Unknown command " + request.cmd));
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

Response Monitor::top(const Request& request) const {
    unsigned long count = 0;
    std::string sort = request.get("sort", "cpu");
    if (!readNumber(request.get("count", "10"), 1, 100, count) || (sort != "cpu" && sort != "mem")) {
        return Response::error(ErrorCode::BadRequest, "top needs a count from 1 to 100, and cpu or mem");
    }
    Sampler::Snapshot older, newer;
    if (!sampler_.latestProcesses(older, newer)) return notReady();
    std::vector<ProcessUsage> ranked = rankProcesses(*older, *newer, processorCount(),
                                                     sort == "cpu" ? SortKey::Cpu : SortKey::Memory);

    char line[128];
    std::snprintf(line, sizeof(line), "%10s %7s %12s %12s %12s  %s\n", "PID", "CPU %", "Working MB",
                  "Private MB", "Page faults", "Name");
    std::string body = line;
    for (std::size_t i = 0; i < ranked.size() && i < count; ++i) {
        const ProcessSample& p = ranked[i].process;
        char cpu[16] = "-";
        if (ranked[i].cpu) std::snprintf(cpu, sizeof(cpu), "%.1f", *ranked[i].cpu);
        if (p.readable) {
            std::snprintf(line, sizeof(line), "%10lu %7s %12.1f %12.1f %12lu  ", p.pid, cpu,
                          toMiB(p.workingSet), toMiB(p.privateBytes), p.pageFaults);
        } else {
            std::snprintf(line, sizeof(line), "%10lu %7s %12s %12s %12s  ", p.pid, "-", "-", "-", "-");
        }
        body += line + p.name + "\n";
    }
    auto hidden = std::count_if(ranked.begin(), ranked.end(),
                                [](const ProcessUsage& u) { return !u.process.readable; });
    body += std::to_string(hidden) + " of " + std::to_string(ranked.size()) +
            " processes could not be opened. They come last and are shown as -.\n"
            "Page faults are soft and hard faults together.\n";
    return Response::ok(sort == "cpu" ? "Processes by CPU use" : "Processes by working set", body);
}

// Sends one frame per sample. Without a duration it ends when the client leaves.
void Monitor::stream(const Request& request, const Send& send) const {
    unsigned long seconds = 0;  // 0: no limit
    std::string text = request.get("seconds");
    if (!text.empty() && !readNumber(text, 1, 3600, seconds)) {
        send(Response::error(ErrorCode::BadRequest, "monitor needs a number of seconds from 1 to 3600"));
        return;
    }
    unsigned long long seen = sampler_.round();
    if (sampler_.history().size() < 2) {
        send(notReady());
        return;
    }
    for (unsigned long sent = 1;; ++sent) {
        if (!sampler_.waitForNext(seen)) {
            send(Response::error(ErrorCode::ShuttingDown, "The worker is stopping"));
            return;
        }
        std::vector<Sample> samples = sampler_.history();
        Sampler::Snapshot older, newer;
        if (sampler_.lastError() != 0 || !sampler_.latestProcesses(older, newer)) {
            send(notReady());
            return;
        }
        const Sample& s = samples[0];
        unsigned long long used = s.physicalTotal - s.physicalAvailable;
        char line[128];
        std::snprintf(line, sizeof(line), "CPU %5.1f%%   Memory %.1f of %.1f GB (%.0f%%)",
                      cpuPercent(samples[1], s), toGiB(used), toGiB(s.physicalTotal),
                      percentOf(used, s.physicalTotal));
        Response update = Response::ok(line);

        std::vector<ProcessUsage> ranked = rankProcesses(*older, *newer, processorCount(), SortKey::Cpu);
        if (!ranked.empty() && ranked[0].cpu) {
            std::snprintf(line, sizeof(line), " %.1f%%", *ranked[0].cpu);
            update.message += "   Busiest: " + ranked[0].process.name + " (PID " +
                              std::to_string(ranked[0].process.pid) + ")" + line;
        }
        bool last = seconds != 0 && sent == seconds;
        if (!last) update.status = Status::More;
        if (!send(update) || last) return;
    }
}
