# AIOS for Windows

A command-line tool that manages processes and monitors CPU and memory through the Win32 API. A client (`aios.exe`) and a background worker (`aiosd.exe`) run as separate processes and communicate over a named pipe.

Operating Systems Lab project OS-A-02, Section A.

**OS areas covered:** process management, inter-process communication (named pipes) and resource monitoring.

## Team and roles

| Member | ID | Role | Core OS concepts |
|---|---|---|---|
| Mehkaan Khan (leader) | F2024-0130 | IPC, threads and worker | Named pipes, multithreading, semaphore, producer-consumer |
| Muhammad Baidar Bukhat | F2024-0713 | Process management and protection | Process creation, states and termination, priority scheduling, starvation, access rights |
| Muhammad Abdullah | F2024-0150 | CPU and memory monitoring, command parser | CPU time, virtual memory, demand paging, critical section |

## Tasks

Each numbered task is one branch and one pull request.

### Mehkaan: IPC, threads and worker

- [ ] Shared base: CMake project and `src/common`
- [ ] M1: message format, size limit and error replies (`src/ipc`)
- [ ] M2: named pipe server and client, one thread per client, semaphore for client slots
- [ ] M3: worker process with `start`, `status` and `stop` (`src/worker`)
- [ ] M4: logger thread with a bounded queue

### Baidar: process management and protection

- [ ] B1: `ps`, `info`, `tree`, `svc` and `whoami` (`src/process`)
- [ ] B2: `run` and `jobs`, with a job table protected by a mutex
- [ ] B3: `kill` with confirmation and a safety check for system processes
- [ ] B4: `suspend`, `resume`, `priority` and `lab sched` (priority scheduling and starvation experiment)

### Abdullah: CPU and memory monitoring, parser

- [ ] A1: sampler thread, ring buffer protected by a mutex, `cpu` and `mem` (`src/monitor`)
- [ ] A2: command parser and `help` (`src/client`)
- [ ] A3: `top`, `monitor` and `lab pagefault` (demand paging experiment)
- [ ] A4: interactive prompt, confirmation and output

### Everyone

- [ ] Write unit tests in the same pull request as the code
- [ ] Review each other's pull requests
- [ ] Integration testing
- [ ] Demo

## Tools

C++17, Win32 API and CMake, using Visual Studio 2022 with the **Desktop development with C++** workload. No other libraries.

## Build and test

Open **x64 Native Tools Command Prompt for VS 2022**, go to the project folder and run:

```text
cmake -S . -B build -G "Visual Studio 17 2022" -A x64
cmake --build build --config Debug
ctest --test-dir build -C Debug --output-on-failure
```

## Run

| Program | What it is |
|---|---|
| `aios-ui.exe` | The command centre: a window that shows the processes of the PC and follows each command, step by step |
| `aios.exe` | The command line. `aios help` lists the commands and `aios dashboard` opens the live view in the terminal |

Both start the worker when needed. The steps they replay are recorded inside the worker, with real times.

`build\Debug\aios_dev.exe` runs the process and monitor modules directly, without the named pipe. Example: `info pid=1234`.

Tests may start, suspend or terminate only `test_child.exe`, never another process.

## How we work

1. Get the latest code: `git switch main`, then `git pull`.
2. Create a branch for one task: `git switch -c process/kill-command`.
3. Commit in small steps from your own account.
4. Push the branch: `git push -u origin process/kill-command`.
5. Open a pull request and ask another member to review it.
6. Merge after the review, then tick the task above.
