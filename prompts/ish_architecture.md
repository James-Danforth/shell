# IShell (ish) Codebase Architecture

This file documents the internal C codebase architecture of the IShell project. Use this file to understand the files, modules, and execution flow of the shell.

---

## 1. Project Layout
- `CMakeLists.txt`: Build configuration using CMake (compiles into `ish` executable).
- `prompts/system_prompt.md`: The system prompt template loaded by the AI engine.
- `src/main.c`: Entry point and REPL loop.
- `src/parser.c` & `src/parser.h`: Command line parser.
- `src/executor.c` & `src/executor.h`: Command execution & builtins.
- `src/ai.c` & `src/ai.h`: AI agent & API query engine.

---

## 2. Component Breakdown

### A. Main REPL Loop & Startup (`src/main.c`)
- **Initialization**: Calls `init_default_variables` to populate default values (`ISH_VERSION`, `OS`, `USER`, `HOME`, `SHELL`, `PWD`, and default `GEMINI_*` AI settings).
- **RC File Sourcing**: Looks up and executes `~/.ishrc` line-by-line via `source_rc_file()` at entry to load user custom variables and functions.
- **Interactive Mode**: Runs a Read-Eval-Print Loop (REPL) using `read_line_with_autocomplete` to support tab completions.
- **Script Mode**: If an argument is provided (e.g. `ish.exe script.ish`), opens and runs the file command-by-command.
- **Loop & Conditional Handling**: Detects `for` loops and `if` statements, collects the lines of command blocks, and executes them (iteratively for loops, or conditionally based on condition execution status for if blocks).
- **Variable Storage**: Variables are stored globally in `shell_vars`. Supports scalars, array lists (flat lists representation), and key-value dictionaries. Value lists are cached and regenerated only when elements change.
- **Function Storage**: Shell functions declared via `name() { ... }` are saved in `shell_funcs` along with their body lines, and executed with dynamic positional parameter overrides `$1`-$`100` and `$#`.
- **Subshells Execution**: Subshell blocks wrapping commands in parentheses `( ... )` are intercepted, causing `ish` to back up all variables and CWD, execute the sub-commands, and restore the state, isolating subshell side effects.
- **Variable Substitution**: Calls `expand_variables()` to replace `$VAR`, `${VAR}`, arrays (`$arr[i]`), dicts (`$d['k']`), and special exit status `$?` / total parameters `$#` before parsing.
- **Diagnostics**: If a non-interactive script encounters an error (non-zero exit code), reads the aggregated run log and invokes `ai_query_diagnose()` to output a failure analysis.

### B. Command Parser (`src/parser.c`)
- Implements `parse_input(char *line, int *argc)`.
- Splits a raw command line into `argc` and `argv` arrays (tokens).
- Correctly parses double-quoted arguments (e.g., `"hello world"`) as single tokens and strips the quotes.

### C. Execution Engine (`src/executor.c`)
- Implements `execute_command(char **argv, int argc)`.
- **Built-in Dispatch**: Checks if the command is a built-in (`cd`, `exit`, `help`, `ls`, `query`, `head`, `cat`, `echo`, `clear`, `[`) and runs the corresponding C function directly in the shell process.
- **Dynamic PWD Updates**: The `cd` built-in updates the shell variable `PWD` in `shell_vars` to point to the new working directory on success.
- **External Commands**:
  - **Windows**: Uses `CreateProcessA` with process handles to execute utilities safely.
  - **Linux**: Uses `fork` and `execvp` to launch external utilities.
- Pipelines are parsed in `main.c` (using `split_pipeline` by `|`) and piped via temp files using `dup`/`dup2` redirections in `run_pipe_segment()`.

### D. AI Integration (`src/ai.c`)
- Implements the Gemini API agent loop:
  - `ai_init()`: Loads `GEMINI_API_KEY` (or `GOOGLE_API_KEY`) and model name. Checks memory variables first (via `get_shell_var`), then searches candidate configuration files (`.env`, `<exe_dir>/.env`, `~/.env`, `~/.ishrc`).
  - `ai_query()`: Executes the main agent loop.
  - **Context Gathering**: Automatically appends directory layout and relevant files to the initial user prompt.
  - **Subprocess Curl Invocation**: Securely calls `curl` as an external process via `execute_command()` rather than using the shell-vulnerable `system()`.
  - **Agent Loop**: If the AI response starts with `COMMAND: <cmd>`, the shell runs `<cmd>` automatically (requesting consent for write operations, provided that `AI_EDIT` is enabled), captures output, appends the result to history as an `Observation`, and queries the API again (up to 5 iterations). If the response is `ANSWER: <msg>`, it outputs the final answer and ends.
  - **Write Command Safety**: Intercepts write/edit commands and evaluates the value of `AI_EDIT` (0 = blocked, 1 = prompted for user confirmation, 2 = automatically executed). Defaults to `0` for read-only safety.
  - **Robust Parsing**: `extract_json_text()` parses the response JSON and decodes Unicode escape characters (like `\u003c` -> `<` and `\u003e` -> `>`).

---

## 3. Global Constants & Configuration (`src/ai.h`)
- `MAX_HISTORY`: 64 (maximum chat history turns).
- `MAX_API_KEY_LEN`: 256.
- `MAX_MODEL_NAME_LEN`: 128.
- Declares public shared utility functions like `set_shell_var()` and `get_shell_var()`.
