# AIOS for Windows

A command-line tool that manages processes and monitors CPU and memory through the Win32 API. A client (`aios.exe`) and a background worker (`aiosd.exe`) run as separate processes and communicate over a named pipe.

Operating Systems Lab project OS-A-02, Section A.

**OS areas covered:** process management, inter-process communication (named pipes) and resource monitoring.

## Team and roles

| Member | ID | Role |
|---|---|---|
| Mehkaan Khan (leader) | F2024-0130 | IPC, threads and worker |
| Muhammad Baidar Bukhat | F2024-0713 | Process management |
| Muhammad Abdullah | F2024-0150 | Resource monitoring and command parser |

## Tasks

### Mehkaan: IPC, threads and worker

- [ ] CMake project and shared types (`src/common`)
- [ ] Named pipe server and client (`src/ipc`)
- [ ] Message format, size limit and error codes
- [ ] Multiple clients at once, one thread per client
- [ ] Worker commands: `start`, `status`, `stop` (`src/worker`)
- [ ] Logger thread with a bounded queue
- [ ] Demonstration commands: `svc`, `whoami`
- [ ] Tests for this area

### Baidar: process management

- [ ] `ps`, `info` and `tree` (`src/process`)
- [ ] `run` and `jobs`
- [ ] `kill` with confirmation and a safety check for system processes
- [ ] `suspend` and `resume`
- [ ] `priority`
- [ ] `lab sched`: priority scheduling and starvation experiment
- [ ] Tests for this area

### Abdullah: resource monitoring and parser

- [ ] Command parser, interactive prompt and `help` (`src/client`)
- [ ] Sampler thread and ring buffer (`src/monitor`)
- [ ] `cpu` and `mem`
- [ ] `top` and `monitor`
- [ ] `lab pagefault`: demand paging experiment
- [ ] Tests for this area

### Everyone

- [ ] Review each other's pull requests
- [ ] Integration testing
- [ ] Demo

## Tools

C++17, Win32 API and CMake, using Visual Studio 2022 with the **Desktop development with C++** workload. No other libraries.

## How we work

1. Get the latest code: `git switch main`, then `git pull`.
2. Create a branch for one task: `git switch -c process/kill-command`.
3. Commit in small steps from your own account.
4. Push the branch: `git push -u origin process/kill-command`.
5. Open a pull request and ask another member to review it.
6. Merge after the review, then tick the task above.
