#include <string>
#include <vector>

#include "check.h"
#include "client/parser.h"

using Args = std::multimap<std::string, std::string>;

static bool parsesTo(const std::string& line, const std::string& cmd, const Args& args) {
    Request request;
    std::string error;
    bool ok = parseCommand(line, request, error) && request.cmd == cmd && request.args == args;
    if (!ok) std::printf("  input: %s  error: %s\n", line.c_str(), error.c_str());
    return ok;
}

// Invalid input must give a usage text and leave the caller's request unchanged.
static bool isRejected(const std::string& line) {
    Request request{"unchanged", {}};
    std::string error;
    bool ok = !parseCommand(line, request, error) && error.find("Usage: ") != std::string::npos &&
              request.cmd == "unchanged" && request.args.empty();
    if (!ok) std::printf("  input: %s  error: %s\n", line.c_str(), error.c_str());
    return ok;
}

static void testValid() {
    for (const char* cmd : {"ps", "tree", "jobs", "cpu", "mem", "monitor", "whoami", "start",
                            "status", "stop", "help", "exit"}) {
        CHECK(parsesTo(cmd, cmd, {}));
    }
    CHECK(parsesTo("info 1234", "info", {{"pid", "1234"}}));
    CHECK(parsesTo("suspend 8", "suspend", {{"pid", "8"}}));
    CHECK(parsesTo("resume 8", "resume", {{"pid", "8"}}));
    CHECK(parsesTo("kill 40", "kill", {{"pid", "40"}}));
    CHECK(parsesTo("kill 40 --yes", "kill", {{"pid", "40"}, {"yes", "1"}}));
    for (const char* level : {"idle", "below", "normal", "above", "high"}) {
        CHECK(parsesTo(std::string("priority 8 ") + level, "priority", {{"pid", "8"}, {"level", level}}));
    }
    CHECK(parsesTo("top", "top", {{"count", "10"}, {"sort", "cpu"}}));
    CHECK(parsesTo("top 5", "top", {{"count", "5"}, {"sort", "cpu"}}));
    CHECK(parsesTo("top mem", "top", {{"count", "10"}, {"sort", "mem"}}));
    CHECK(parsesTo("top 5 mem", "top", {{"count", "5"}, {"sort", "mem"}}));
    CHECK(parsesTo("monitor 30", "monitor", {{"seconds", "30"}}));
    CHECK(parsesTo("lab sched", "lab", {{"name", "sched"}}));
    CHECK(parsesTo("lab pagefault", "lab", {{"name", "pagefault"}}));
    CHECK(parsesTo("svc Spooler", "svc", {{"name", "Spooler"}}));
    CHECK(parsesTo("run x.exe b a", "run", {{"program", "x.exe"}, {"arg", "b"}, {"arg", "a"}}));
}

static void testInvalid() {
    CHECK(isRejected("kil 40"));
    CHECK(isRejected("KILL 40"));
    CHECK(isRejected(""));
    CHECK(isRejected("   "));
    CHECK(isRejected("ps 1"));
    CHECK(isRejected("info"));
    CHECK(isRejected("info 1 2"));
    CHECK(isRejected("kill"));
    CHECK(isRejected("kill --yes"));
    CHECK(isRejected("kill 40 --force"));
    CHECK(isRejected("kill 40 --yes 41"));
    CHECK(isRejected("priority 8"));
    CHECK(isRejected("priority 8 realtime"));
    CHECK(isRejected("top 5 disk"));
    CHECK(isRejected("top mem 5"));
    CHECK(isRejected("top cpu mem"));
    CHECK(isRejected("lab"));
    CHECK(isRejected("lab other"));
    CHECK(isRejected("svc"));
    CHECK(isRejected("svc \"\""));
    CHECK(isRejected("run"));
    CHECK(isRejected("run \"\""));
    CHECK(isRejected("run x.exe \"a\nb\""));
}

static void testBoundaries() {
    CHECK(parsesTo("info 0", "info", {{"pid", "0"}}));
    CHECK(parsesTo("info 0040", "info", {{"pid", "40"}}));
    CHECK(parsesTo("info 4294967295", "info", {{"pid", "4294967295"}}));
    CHECK(isRejected("info 4294967296"));
    CHECK(isRejected("info 18446744073709551617"));  // 2^64 + 1 must not wrap to 1
    CHECK(isRejected("info -1"));
    CHECK(isRejected("info +1"));
    CHECK(isRejected("info 0x10"));
    CHECK(isRejected("info 12a"));
    CHECK(isRejected("info \"\""));
    CHECK(isRejected("top 0"));
    CHECK(parsesTo("top 1", "top", {{"count", "1"}, {"sort", "cpu"}}));
    CHECK(parsesTo("top 100", "top", {{"count", "100"}, {"sort", "cpu"}}));
    CHECK(isRejected("top 101"));
    CHECK(isRejected("monitor 0"));
    CHECK(parsesTo("monitor 3600", "monitor", {{"seconds", "3600"}}));
    CHECK(isRejected("monitor 3601"));
}

static void testQuotes() {
    CHECK(parsesTo("  info \t 7  ", "info", {{"pid", "7"}}));
    CHECK(parsesTo("run \"C:\\My Files\\x.exe\" \"two words\" \"\" last", "run",
                   {{"program", "C:\\My Files\\x.exe"}, {"arg", "two words"}, {"arg", ""}, {"arg", "last"}}));
    CHECK(parsesTo("run x.exe --name=\"a b\"c", "run", {{"program", "x.exe"}, {"arg", "--name=a bc"}}));
    CHECK(isRejected("run \"x.exe"));

    // Shell characters have no meaning here: they stay ordinary text.
    CHECK(parsesTo("run x.exe & calc | more", "run",
                   {{"program", "x.exe"}, {"arg", "&"}, {"arg", "calc"}, {"arg", "|"}, {"arg", "more"}}));

    // Words that are already split are not split again.
    Request request;
    std::string error;
    CHECK(parseWords({"run", "my app.exe", "say \"hi\""}, request, error));
    CHECK(request.get("program") == "my app.exe");
    CHECK(request.get("arg") == "say \"hi\"");
}

static void testHelp() {
    std::string help = "\n" + helpText();
    for (const char* cmd : {"ps", "info", "tree", "run", "jobs", "kill", "suspend", "resume",
                            "priority", "cpu", "mem", "top", "monitor", "lab", "svc", "whoami",
                            "start", "status", "stop", "help", "exit"}) {
        CHECK(help.find(std::string("\n  ") + cmd + " ") != std::string::npos);
    }
}

int main() {
    testValid();
    testInvalid();
    testBoundaries();
    testQuotes();
    testHelp();
    return finish();
}
