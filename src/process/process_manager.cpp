#include "process/process_manager.h"

#include "process/control.h"
#include "process/lab_sched.h"
#include "process/process_list.h"
#include "process/terminate.h"

void ProcessManager::stop() { resumeAllJobs(jobs_); }

bool ProcessManager::canHandle(const Request& request) const {
    const std::string& c = request.cmd;
    return c == "ps" || c == "info" || c == "tree" || c == "run" || c == "jobs" || c == "kill" ||
           c == "suspend" || c == "resume" || c == "priority" ||
           (c == "lab" && request.get("name") == "sched");
}

namespace {

Response ps() {
    std::vector<ProcessEntry> list = listProcesses();
    if (list.empty()) return Response::error(ErrorCode::OsError, "Could not read the process list", GetLastError());
    std::string message = std::to_string(list.size()) + " processes";
    return Response::ok(message, formatPs(std::move(list)));
}

Response info(const Request& request) {
    DWORD pid = 0;
    if (!parsePid(request.get("pid"), pid)) return Response::error(ErrorCode::BadRequest, "info needs pid=NUMBER");
    std::optional<ProcessDetails> details = processDetails(pid);
    if (!details) return Response::error(ErrorCode::NotFound, "No process with PID " + std::to_string(pid));
    return Response::ok(details->entry.name + " (" + std::to_string(pid) + ")", formatInfo(*details));
}

Response tree(const Request& request) {
    DWORD root = 0;
    std::string pidText = request.get("pid");
    if (!pidText.empty() && !parsePid(pidText, root)) {
        return Response::error(ErrorCode::BadRequest, "tree takes an optional pid=NUMBER");
    }
    std::vector<ProcessEntry> list = listProcesses();
    std::string body = formatTree(list, root);
    if (body.empty()) return Response::error(ErrorCode::NotFound, "No process with PID " + std::to_string(root));
    return Response::ok(root ? "Process tree under " + std::to_string(root) : "Process tree", body);
}

Response run(JobTable& jobs, const Request& request) {
    std::string program = request.get("program");
    if (program.empty()) return Response::error(ErrorCode::BadRequest, "run needs program=NAME, then arg=... in order");
    std::vector<std::string> args;
    auto range = request.args.equal_range("arg");  // a multimap keeps repeated keys in order
    for (auto it = range.first; it != range.second; ++it) args.push_back(it->second);
    return jobs.run(program, args);
}

Response jobsList(JobTable& jobs) {
    std::vector<JobView> list = jobs.list();
    if (list.empty()) return Response::ok("No jobs yet. Start one with run.");
    return Response::ok(std::to_string(list.size()) + " jobs", formatJobs(list));
}

}  // namespace

void ProcessManager::handle(const Request& request, const Send& send, HANDLE stopEvent) {
    const std::string& c = request.cmd;
    if (c == "ps") send(ps());
    else if (c == "info") send(info(request));
    else if (c == "tree") send(tree(request));
    else if (c == "run") send(run(jobs_, request));
    else if (c == "jobs") send(jobsList(jobs_));
    else if (c == "kill") send(killProcess(request));
    else if (c == "suspend") send(suspendJob(jobs_, request));
    else if (c == "resume") send(resumeJob(jobs_, request));
    else if (c == "priority") send(setPriority(request));
    else if (c == "lab") send(labSched(send, stopEvent));
    else send(Response::error(ErrorCode::UnknownCommand, "No process command " + c));
}
