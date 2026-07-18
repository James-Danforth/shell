# CShell - Architecture & AI Integration Design

This document details the software architecture of `cshell` and outlines how the embedded `llama.cpp` AI engine will be integrated, optimized, and built.

---

## 1. Interactive Shell Core

The shell operates on a standard **REPL** (Read-Eval-Print Loop) design pattern:

```mermaid
graph TD
    A[Start cshell] --> B[Print Prompt]
    B --> C[Read User Input Line]
    C --> D[Parse/Tokenize Line]
    D --> E{Is Built-in?}
    E -- Yes --> F[Execute Built-in cd/exit/help]
    E -- No --> G[Execute External Command]
    F --> H[Loop/Next Iteration]
    G --> H
    H --> B
```

### Components:
- **Parser (`src/parser.c`)**: Extracts space-delimited arguments from the input string into a standard array of strings (`char *argv[]`), respecting double quotes to handle paths with spaces (e.g., `cd "C:\Program Files"`).
- **Executor (`src/executor.c`)**: Decides if a command is a shell built-in (runs directly inside the process context, like `cd` or `exit`) or an external program (spawns a child process).
- **REPL Loop (`src/main.c`)**: Drives the input reading cycle, command matching, and terminal initialization.

---

## 2. Cross-Platform Portability

To support **Windows** and **Linux**, the shell uses conditionally compiled process-spawning mechanisms in `src/executor.c`.

### Spawning Processes on Linux (POSIX):
We use standard system calls:
- `fork()` to clone the current shell process.
- `execvp()` in the child process to load and run the requested program from the PATH.
- `waitpid()` in the parent process to wait for the child process to finish before returning to the prompt.

### Spawning Processes on Windows (Win32):
We use the Win32 API:
- `CreateProcessA()` to spawn a child process natively.
- `WaitForSingleObject()` to wait for the child process to exit.
- `CloseHandle()` to free the process and thread handles.
- Arguments are merged into a single command-line string (since Windows process spawning expects a single string rather than an array of pointers).

---

## 3. Embedded AI Integration (`llama.cpp`)

To integrate AI capabilities without spawning a separate server or process, we link with `llama.cpp` directly via its C API (`llama.h`).

### Dynamic vs Static Linking:
- **Static Linking (Recommended for self-contained build):** Linking `libllama.a` directly. The final executable size will be ~15-20MB but contains all inference logic with no external dynamic dependencies.
- **Dynamic Linking:** Linking `libllama.dll` (Windows) / `libllama.so` (Linux). The shell executable remains very small (~50KB), but requires distributing the companion shared library with it.

### Core `llama.h` Flow:
When the user triggers AI features (e.g. typing a prompt prefixed with `?` or tab-completing), the shell uses the following API sequence:

1. **Initialization:**
   - Load the GGUF model: `llama_model_params model_params = llama_model_default_params();` followed by `llama_model * model = llama_load_model_from_file("model.gguf", model_params);`
   - Create execution context: `llama_context_params ctx_params = llama_context_default_params();` and `llama_context * ctx = llama_new_context_with_model(model, ctx_params);`

2. **Inference (Tokenization & Decoding Loop):**
   - Convert prompt text to tokens: `llama_tokenize(model, prompt, prompt_len, tokens_list, max_tokens, true, true);`
   - Run inference:
     - Push tokens to batch: `llama_batch_add(batch, token, pos, seq_ids, true);`
     - Decode batch: `llama_decode(ctx, batch);`
     - Sample next token: `llama_token new_token = llama_sample_token(ctx, ...);`
     - Convert token to characters and print dynamically.

3. **Shutdown:**
   - Clean up: `llama_free(ctx);` and `llama_free_model(model);`

---

## 4. Size and Speed Optimization Strategies

Because this application runs as an interactive shell, latency must be minimized and binary sizes kept lean:

### Memory Footprint & Speed:
- **On-Demand Loading:** Load the GGUF model weights into RAM *only* when the AI features are called for the first time, or keep a background thread that lazily loads the model in the background after startup.
- **Hardware Acceleration:** Compile `llama.cpp` using local vector extension backends:
  - **Linux/macOS/Windows (CPU):** Compile with AVX2 or AVX-512 flags enabled.
  - **GPU Acceleration (Optional):** Link with Vulkan (portable across Windows/Linux) or CUDA.
- **LTO (Link-Time Optimization):** Allows cross-file optimization, standard in CMake Release builds.

### Binary Pruning:
- Disabling compilation of examples, tests, and standard CLI binaries when compiling `llama.cpp` (i.e. setting `LLAMA_BUILD_EXAMPLES=OFF`).
- Stripping debug symbols in release builds.
