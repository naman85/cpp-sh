# `cpp-sh` — Custom Unix Shell in Modern C++20

![CI](https://github.com/naman85/cpp-sh/actions/workflows/ci.yml/badge.svg)

A modular, object-oriented Unix shell for Linux written in Modern C++20 featuring RAII file descriptor management, strict POSIX signal handling, raw-mode line editing with history, pipelines, command chaining, stderr/fd redirection, wildcard globbing, and foreground/background job control.

## Directory Structure

```text
.
├── .github/workflows/ci.yml   # GitHub Actions CI (Release + ASan/UBSan)
├── CMakeLists.txt
├── demo.tape                  # VHS script to record docs/demo.gif
├── README.md
├── include/
│   └── cppsh/
│       ├── command.hpp        # Command, Pipeline, CommandList AST structures
│       ├── executor.hpp       # Built-ins, fork/execvp, pipelines, redirection
│       ├── job_manager.hpp    # Job table & process-group state tracking
│       ├── line_editor.hpp    # termios raw-mode line editor & history
│       ├── parser.hpp         # Lexer, globbing & recursive-descent parser
│       ├── shell.hpp          # Top-level REPL controller
│       ├── signal_handler.hpp # sigaction(), SigChldGuard, async SIGCHLD queue
│       └── unique_fd.hpp      # RAII POSIX file descriptor wrapper
├── src/
│   ├── executor.cpp
│   ├── job_manager.cpp
│   ├── line_editor.cpp
│   ├── main.cpp
│   ├── parser.cpp
│   ├── shell.cpp
│   ├── signal_handler.cpp
│   └── unique_fd.cpp
└── tests/
    ├── integration_test.sh    # Automated functional & syntax test suite
    └── pty_test.py            # Interactive PTY signal, job control & line-editor tests
```

## Features

- **Modern C++20 & Strict Warnings**: Built with `-std=c++20 -Wall -Wextra -Wpedantic -Wshadow -Wconversion -Wsign-conversion`. Explicit `std::` in all headers (`.hpp`); `using namespace std;` in `.cpp` implementation files.
- **Interactive Line Editor (`LineEditor`)**:
  - POSIX `termios` raw mode with RAII restoration
  - `Up`/`Down` arrow command history (persisted to `~/.cppsh_history`)
  - `Left`/`Right`, `Home`/`End`, `Ctrl+A`/`Ctrl+E`, `Backspace`, `Delete`, `Ctrl+U`, `Ctrl+K`, `Ctrl+L`
- **Lexer & Parser**:
  - Single quotes (`'...'`, literal) and double quotes (`"..."`, variable expansion & escapes)
  - Backslash escaping outside quotes and `#` line comments
  - Environment & special variable expansion (`$VAR`, `${VAR}`, `$?`, `$$`)
  - Leading tilde expansion (`~`, `~/...`) and unquoted wildcard globbing (`*`, `?`, `[...]`)
  - Command chaining with short-circuit evaluation (`&&`, `||`, `;`)
  - I/O and descriptor redirection (`<`, `>`, `>>`, `2>`, `2>>`, `2>&1`, `1>&2`, etc.)
  - Multi-stage pipelines (`|`) and background execution (`&`)
- **RAII File Descriptors (`UniqueFd`)**:
  - Non-copyable, movable wrapper around POSIX fds
  - `pipe()` wrapped with `FD_CLOEXEC` to prevent descriptor leaks across `execvp()`
  - Safe `dup2()` / `open()` helpers retrying on `EINTR`; `close()` called once per POSIX/Linux semantics
- **Built-in Commands**:
  - `cd [dir | -]` (updates `PWD` and `OLDPWD`), `pwd`, `exit [code]`, `export [KEY=VALUE | KEY]`, `jobs`, `fg [%id | %+ | %% | %-]`, `bg [%id | %+ | %% | %-]`
  - Standalone foreground built-ins run in the parent process (saving/restoring redirected fds via `UniqueFd`); built-ins inside pipelines run in a child process so parent state is never mutated.
- **Signal & Job Control**:
  - `sigaction()` for `SIGINT`, `SIGTSTP`, `SIGTTIN`, `SIGTTOU`, `SIGQUIT`, and `SIGCHLD`
  - Race-free process group setup via `setpgid()` and terminal handoff via `tcsetpgrp()` (performed before restoring child `SIGTTOU` to `SIG_DFL`)
  - Async-signal-safe `SIGCHLD` reaping into a fixed-size `volatile sig_atomic_t` ring buffer
  - `SigChldGuard` (RAII `sigprocmask`) eliminates `fork()`/`waitpid()` races

## Build & Run (Linux / WSL)

### With CMake
```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j
./build/cpp-sh
```

### Direct `g++` Build
```bash
g++ -std=c++20 -O2 -Wall -Wextra -Wpedantic -Wshadow -Wconversion -Wsign-conversion \
    -Iinclude src/*.cpp -o build/cpp-sh
./build/cpp-sh
```

### With AddressSanitizer + UndefinedBehaviorSanitizer
```bash
cmake -S . -B build-san -DCMAKE_BUILD_TYPE=Debug -DCPPSH_ENABLE_SANITIZERS=ON
cmake --build build-san -j
```

## Run Tests
```bash
chmod +x tests/integration_test.sh tests/pty_test.py
./tests/integration_test.sh ./build/cpp-sh
python3 ./tests/pty_test.py ./build/cpp-sh
```

## Publish to GitHub & Record Demo GIF

```bash
git init -b main
git add .
git commit -m "feat: complete cpp-sh custom Unix shell in C++20"
git remote add origin https://github.com/<your-username>/cpp-sh.git
git push -u origin main
```

Update `<your-username>` in the CI badge at the top of this README after pushing. To generate an animated terminal demo GIF using [VHS](https://github.com/charmbracelet/vhs):
```bash
vhs demo.tape   # outputs docs/demo.gif
```
