#include "client/parser.h"

#include <algorithm>
#include <cstdio>

namespace {

using Words = std::vector<std::string>;

// Accepts decimal digits only: no sign, spaces or hexadecimal.
bool readNumber(const std::string& text, unsigned long long min, unsigned long long max,
                unsigned long long& value) {
    if (text.empty()) return false;
    value = 0;
    for (char c : text) {
        if (c < '0' || c > '9') return false;
        value = value * 10 + static_cast<unsigned long long>(c - '0');
        if (value > max) return false;  // checked per digit, so it cannot overflow
    }
    return value >= min;
}

bool addNumber(Request& r, const char* key, const char* label, const std::string& text,
               unsigned long long min, unsigned long long max, std::string& error) {
    unsigned long long value = 0;
    if (!readNumber(text, min, max, value)) {
        error = std::string(label) + " must be a number from " + std::to_string(min) + " to " +
                std::to_string(max) + ", not '" + text + "'";
        return false;
    }
    r.args.emplace(key, std::to_string(value));
    return true;
}

bool addChoice(Request& r, const char* key, const char* label, const std::string& text,
               const Words& choices, std::string& error) {
    if (std::find(choices.begin(), choices.end(), text) == choices.end()) {
        error = std::string(label) + " must be ";
        for (std::size_t i = 0; i < choices.size(); ++i) {
            if (i > 0) error += i + 1 == choices.size() ? " or " : ", ";
            error += choices[i];
        }
        error += ", not '" + text + "'";
        return false;
    }
    r.args.emplace(key, text);
    return true;
}

bool addText(Request& r, const char* key, const char* label, const std::string& text,
             std::string& error) {
    if (text.empty()) {
        error = std::string(label) + " must not be empty";
        return false;
    }
    r.args.emplace(key, text);
    return true;
}

// One reader per kind of argument list. `a` holds the words after the command name,
// and their number has already been checked against the table.

bool noArgs(const Words&, Request&, std::string&) { return true; }

bool pidArg(const Words& a, Request& r, std::string& error) {
    return addNumber(r, "pid", "PID", a[0], 0, 4294967295ULL, error);
}

bool killArgs(const Words& a, Request& r, std::string& error) {
    if (!pidArg(a, r, error)) return false;
    if (a.size() == 1) return true;
    if (a[1] != "--yes") {
        error = "Unknown option '" + a[1] + "'";
        return false;
    }
    r.args.emplace("yes", "1");
    return true;
}

bool priorityArgs(const Words& a, Request& r, std::string& error) {
    return pidArg(a, r, error) &&
           addChoice(r, "level", "LEVEL", a[1], {"idle", "below", "normal", "above", "high"}, error);
}

bool runArgs(const Words& a, Request& r, std::string& error) {
    if (!addText(r, "program", "PROGRAM", a[0], error)) return false;
    for (std::size_t i = 1; i < a.size(); ++i) r.args.emplace("arg", a[i]);
    return true;
}

// Both arguments are optional, but the count comes first: top 5 mem
bool topArgs(const Words& a, Request& r, std::string& error) {
    std::size_t next = 0;
    std::string count = "10", sort = "cpu";
    if (next < a.size() && (a.size() == 2 || (a[0] != "cpu" && a[0] != "mem"))) count = a[next++];
    if (next < a.size()) sort = a[next];
    return addNumber(r, "count", "COUNT", count, 1, 100, error) &&
           addChoice(r, "sort", "The sort key", sort, {"cpu", "mem"}, error);
}

bool monitorArgs(const Words& a, Request& r, std::string& error) {
    return a.empty() || addNumber(r, "seconds", "SECONDS", a[0], 1, 3600, error);
}

bool labArgs(const Words& a, Request& r, std::string& error) {
    return addChoice(r, "name", "The experiment", a[0], {"sched", "pagefault"}, error);
}

bool svcArgs(const Words& a, Request& r, std::string& error) {
    return addText(r, "name", "NAME", a[0], error);
}

constexpr std::size_t kAnyNumber = static_cast<std::size_t>(-1);

struct Command {
    const char* name;
    const char* args;
    const char* help;
    std::size_t minArgs;
    std::size_t maxArgs;
    bool (*read)(const Words& args, Request& request, std::string& error);
};

const Command kCommands[] = {
    {"ps", "", "List processes", 0, 0, noArgs},
    {"info", "PID", "Show details of one process", 1, 1, pidArg},
    {"tree", "", "Show processes under their parents", 0, 0, noArgs},
    {"run", "PROGRAM [ARG...]", "Start an .exe as a job", 1, kAnyNumber, runArgs},
    {"jobs", "", "Show the state and exit code of each job", 0, 0, noArgs},
    {"kill", "PID [--yes]", "Terminate a process (--yes: do not ask)", 1, 2, killArgs},
    {"suspend", "PID", "Pause a job", 1, 1, pidArg},
    {"resume", "PID", "Continue a paused job", 1, 1, pidArg},
    {"priority", "PID LEVEL", "Set to idle, below, normal, above or high", 2, 2, priorityArgs},
    {"cpu", "", "Show total CPU use", 0, 0, noArgs},
    {"mem", "", "Show physical memory and commit charge", 0, 0, noArgs},
    {"top", "[COUNT] [cpu|mem]", "Rank processes (default: 10 cpu)", 0, 2, topArgs},
    {"monitor", "[SECONDS]", "Show live updates (default: until Ctrl+C)", 0, 1, monitorArgs},
    {"lab", "sched|pagefault", "Run a scheduling or paging experiment", 1, 1, labArgs},
    {"svc", "NAME", "Show the state of a service", 1, 1, svcArgs},
    {"whoami", "", "Show the user and whether the worker is elevated", 0, 0, noArgs},
    {"dashboard", "", "Open the live full-screen view", 0, 0, noArgs},
    {"start", "", "Start the worker", 0, 0, noArgs},
    {"status", "", "Show information about the worker", 0, 0, noArgs},
    {"stop", "", "Stop the worker", 0, 0, noArgs},
    {"help", "", "Show this list", 0, 0, noArgs},
    {"exit", "", "Leave the prompt", 0, 0, noArgs},
};

std::string usage(const Command& c) {
    std::string text = c.name;
    if (*c.args) text += std::string(" ") + c.args;
    return text;
}

}  // namespace

bool tokenize(const std::string& line, Words& words, std::string& error) {
    words.clear();
    std::string word;
    bool inWord = false;  // separate from word.empty(), because "" is a valid empty word
    bool inQuotes = false;
    for (char c : line) {
        if (c == '"') {
            inQuotes = !inQuotes;
            inWord = true;
        } else if (!inQuotes && (c == ' ' || c == '\t')) {
            if (inWord) words.push_back(word);
            word.clear();
            inWord = false;
        } else {
            word += c;
            inWord = true;
        }
    }
    if (inQuotes) {
        error = "Missing closing double quote\nUsage: put a double quote on both sides of the text";
        return false;
    }
    if (inWord) words.push_back(word);
    return true;
}

bool parseWords(const Words& words, Request& request, std::string& error) {
    const char* const general = "\nUsage: COMMAND [ARGUMENTS]. Type help to list the commands.";
    if (words.empty()) {
        error = std::string("No command given") + general;
        return false;
    }
    for (const std::string& word : words) {
        // The message format is line based, so these could not be sent to the worker.
        if (std::any_of(word.begin(), word.end(), [](char c) { return (c >= 0 && c < 32) || c == 127; })) {
            error = std::string("Control characters are not allowed") + general;
            return false;
        }
    }

    const Command* command = std::find_if(std::begin(kCommands), std::end(kCommands),
                                          [&](const Command& c) { return words[0] == c.name; });
    if (command == std::end(kCommands)) {
        error = "Unknown command '" + words[0] + "'" + general;
        return false;
    }

    Words args(words.begin() + 1, words.end());
    Request result;  // the caller's request changes only if everything is valid
    result.cmd = command->name;
    bool valid = false;
    if (args.size() < command->minArgs) error = "Missing argument";
    else if (args.size() > command->maxArgs) error = "Too many arguments";
    else valid = command->read(args, result, error);

    if (!valid) {
        error += "\nUsage: " + usage(*command);
        return false;
    }
    request = std::move(result);
    return true;
}

bool parseCommand(const std::string& line, Request& request, std::string& error) {
    Words words;
    return tokenize(line, words, error) && parseWords(words, request, error);
}

std::string helpText() {
    std::string text;
    for (const Command& c : kCommands) {
        char line[128];
        std::snprintf(line, sizeof(line), "  %-24s %s\n", usage(c).c_str(), c.help);
        text += line;
    }
    return text;
}
