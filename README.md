# CShell (Skeleton Version)

`cshell` is a fast, lightweight, and highly portable custom shell written in C. It is designed to compile on Windows and Linux and optimized for low latency and small binary footprint. This skeleton codebase is pre-configured with design plans and build pipelines for direct, embedded integration of `llama.cpp` using the C API (`llama.h`).

---

## Features

- **Cross-Platform Portability:** Compiles natively on Windows (using Win32 process spawning APIs) and Linux (using standard POSIX fork/exec calls).
- **Size and Speed Optimization:** 
  - Uses Link-Time Optimization (LTO) in CMake Release builds.
  - Formulated to compile into a single stripped release binary.
  - Zero redundant allocations during command parsing (tokenizes in-place).
- **Embedded AI Ready:** Hooks and architecture documentation are set up to support direct static linking of `libllama` for offline AI suggestions and interactive command help.

---

## Directory Structure

```text
shell/
├── CMakeLists.txt              # CMake build configuration
├── README.md                   # Setup and usage guide
├── .github/
│   └── workflows/
│       └── build.yml           # GitHub Actions CI pipeline
├── docs/
│   └── architecture.md         # Detailed design and llama.cpp embedding documentation
└── src/
    ├── main.c                  # Core REPL loop & AI invocation hooks
    ├── parser.h / parser.c     # Space and quote-aware command parsing
    └── executor.h / executor.c # Built-ins and cross-platform command execution
```

---

## Build Instructions

### Prerequisites
- [CMake](https://cmake.org/download/) (version 3.15 or newer)
- A C compiler:
  - **Windows:** MSVC (Visual Studio) or MinGW (GCC).
  - **Linux:** GCC or Clang.

### How to Compile Locally
Open your terminal (PowerShell/CMD on Windows, or bash/zsh on Linux) and run:

```bash
# Configure the build in Release mode (this optimizes for maximum speed & size reduction)
cmake -B build -DCMAKE_BUILD_TYPE=Release

# Build the executable
cmake --build build --config Release
```

The resulting binary will be located at:
- **Windows:** `build/Release/cshell.exe`
- **Linux:** `build/cshell`

---

## Running the Shell

To launch the shell:
```bash
# On Windows
./build/Release/cshell.exe

# On Linux
./build/cshell
```

### Supported Built-in Commands
- `cd [directory]`: Change the current working directory.
- `help`: Print built-in command menu.
- `exit`: Safely exit the shell.

---

## Future llama.cpp Integration

For details on how the C API linking is planned, check out the [architecture document](docs/architecture.md). Once weights are placed locally (e.g. GGUF models), `cshell` can be extended to support:
1. Shell command translation from natural language (prefixed with `?`).
2. Inline auto-completion suggestions.
