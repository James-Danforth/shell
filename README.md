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

## AI Model Setup & Usage

`cshell` is fully AI-capable and loads model weights on demand when you perform your first query.

### 1. Download Model Weights
You can use any GGUF format model. For fast CPU generation, a small instruction-tuned model is recommended:
- **Recommended Model:** [Qwen-2.5-0.5B-Instruct-GGUF](https://huggingface.co/Qwen/Qwen2.5-0.5B-Instruct-GGUF) (or similar 0.5B to 1.5B model).
- Download the GGUF file (e.g., `qwen2.5-0.5b-instruct-q8_0.gguf`).

### 2. Configure Model Path
By default, `cshell` searches for a file named `model.gguf` in your current working directory.
- Either **rename** your downloaded GGUF file to `model.gguf` and place it in the directory from which you run `cshell`.
- Or **define** the environment variable `CSHELL_MODEL` pointing to the absolute path of your GGUF file:
  - **Windows (PowerShell):** `$env:CSHELL_MODEL="C:\path\to\model.gguf"`
  - **Linux (Bash):** `export CSHELL_MODEL="/path/to/model.gguf"`

### 3. Query the AI
Start `cshell` and prefix your prompt with `?` to stream responses directly in the terminal:
```text
[C:\Users] cshell> ?How do I find processes listening on port 8080 in Windows?

[AI Assistant]:
You can open PowerShell or Command Prompt and run:
netstat -ano | findstr :8080

This will display the PID of the process using that port.
```

