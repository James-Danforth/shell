# IShell (Intelligent Shell)

`ishell` is a fast, lightweight, and highly portable custom shell written in C, integrated with the Google Gemini Cloud API for instant, intelligent ReAct command auditing and scripting. It is designed to compile on Windows and Linux and optimized for low latency and small binary footprint.

---

## Features

- **Cross-Platform Portability:** Compiles natively on Windows (using Win32 process spawning APIs) and Linux (using standard POSIX fork/exec calls).
- **Size and Speed Optimization:** 
  - Uses Link-Time Optimization (LTO) in CMake Release builds.
  - Formulated to compile into a single stripped release binary.
  - Zero redundant allocations during command parsing (tokenizes in-place).
- **Decoupled Gemini Cloud AI**: Instantly answers queries and evaluates tasks using `gemini-1.5-flash` in <2 seconds.

---

## Directory Structure

```text
shell/
├── CMakeLists.txt              # CMake build configuration
├── README.md                   # Setup and usage guide
├── .env                        # Local API configuration (untracked)
├── .github/
│   └── workflows/
│       └── build.yml           # GitHub Actions CI pipeline
├── docs/
│   └── architecture.md         # Detailed design documentation
├── prompts/
│   ├── system_prompt.md        # Base AI system instructions
│   ├── ish_syntax.md           # Reference for 'ish' scripting syntax
│   └── ish_architecture.md     # Reference for codebase C architecture
├── scripts/
│   └── *.ish                   # Shell scripts for testing and review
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
Open your terminal and run:

```bash
# Configure the build in Release mode (this optimizes for maximum speed & size reduction)
cmake -B build -DCMAKE_BUILD_TYPE=Release

# Build the executable
cmake --build build --config Release
```

The resulting binary will be located at:
- **Windows:** `build/Release/ish.exe`
- **Linux:** `build/ish`

---

## Running the Shell

To launch the shell:
```bash
# On Windows
./build/Release/ish.exe

# On Linux
./build/ish
```

### Supported Built-in Commands
- `cd [directory]`: Change the current working directory.
- `help`: Print built-in command menu.
- `exit`: Safely exit the shell.

---

## AI Setup & Usage

`ishell` is fully AI-capable and uses the Google Gemini API to execute and analyze requests.

### 1. Configure API Key
Create a `.env` file in the root folder of `ishell` and add your API key:
```ini
GOOGLE_API=your_gemini_api_key_here
```
*(You can also set the `GEMINI_API_KEY` environment variable directly.)*

### 2. Query the AI
Start `ish` and prefix your prompt with `?` to stream responses directly in the terminal:
```text
[C:\Users] ishell> ?How do I find processes listening on port 8080 in Windows?

[AI Assistant]:
You can open PowerShell or Command Prompt and run:
netstat -ano | findstr :8080

This will display the PID of the process using that port.
```
