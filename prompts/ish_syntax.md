# IShell (ish) Scripting & Syntax Reference

This file documents the syntax and capabilities of the `ish` scripting language. Use this file to understand how to write `ish` scripts or how to code syntax for the shell.

---

## 1. Comments
Lines starting with `#` are treated as comments and are ignored by the parser.
```bash
# This is a comment
echo "Hello World"
```

## 2. Variables
Variables are local to the shell session and can be set or expanded.

### Variable Assignment
Assign a value using `NAME=value` (no spaces around the `=` sign). Quotes (single or double) around the value are optional but recommended if the value contains spaces.
```bash
TARGET_DIR="src"
MESSAGE='Hello World'
```

### Variable Expansion
Expand a variable using `$NAME` or `${NAME}`. Variables are expanded before execution.
```bash
ls $TARGET_DIR
echo "The message is: ${MESSAGE}"
```

---

## 3. Pipelines
Commands can be chained together in a pipeline using the pipe operator (`|`). The standard output of the left command is directed into the standard input of the right command.
```bash
ls | query "status"
```

---

## 4. File Redirection
`ish` supports standard output and input file redirection using `>`, `>>`, and `<`:
- `>`: Overwrite stdout to a file (creates the file if it doesn't exist).
  ```bash
  echo "hello" > list.txt
  ```
- `>>`: Append stdout to a file.
  ```bash
  echo "next line" >> list.txt
  ```
- `<`: Redirect stdin from a file.
  ```bash
  cat < list.txt
  ```

---

## 5. For Loops
Loops allow repeating commands over a list of items.
### Syntax
```bash
for <variable> in <item1> <item2> ...; do
    <command1>
    <command2>
done
```
*Note: The `do` can be on the same line (separated by a semicolon) or on the next line.*

### Example
```bash
for file in scripts/test.ish scripts/test_pipeline.ish; do
    echo "Checking file: $file"
    cat $file | query "test"
done
```

---

## 6. Conditional Statements (If/Else)
`ish` supports bash-style conditional statements using `if`, `then`, `else`, and `fi`.

### Syntax
```bash
if <condition>; then
    <commands_if_true>
else
    <commands_if_false>
fi
```
*Note: The `then` can be on the same line (separated by a semicolon) or on the next line. The `else` block is optional.*

### Built-in `[` (test) Command
`ish` provides a built-in `[` (test) command for checking conditions portably across Windows and Linux:
- `[ -d <path> ]`: Returns success if the path is an existing directory.
- `[ -f <path> ]`: Returns success if the path is an existing file.
- `[ <string1> = <string2> ]`: Returns success if the strings are equal.
- `[ <string1> != <string2> ]`: Returns success if the strings are not equal.

### Example
```bash
if [ -d "src" ]; then
    echo "src folder found!"
else
    echo "src folder is missing!"
fi
```

---

## 7. Built-in Commands
The shell includes several built-in commands that run directly in the shell process:
- `cd [dir]`: Change current working directory.
- `ls [dir]`: List directory contents (built-in implementation for portability).
- `cat <file>`: Print the contents of a file.
- `head <file>`: Print the first 10 lines of a file.
- `query <pattern> [file]`: Case-insensitive substring matching (grep-like).
- `query <col_idx> <pattern> [file]`: Case-insensitive matching on a specific whitespace/comma-delimited column (awk-like).
- `echo [text]`: Print text.
- `[`: Portable conditional test command.
- `clear`: Clears the terminal screen (cross-platform).
- `mv <src> <dest>`: Rename or move a file (cross-platform builtin).
- `rm <file>`: Delete a file (cross-platform builtin).
- `alias [name=val]`: Define or display command aliases.
- `unset <var>`: Delete a shell/environment variable.
- `vish <file>`: Open the built-in terminal text editor with inline '??' AI capabilities.
- `help`: Print the help menu.
- `exit`: Exits the shell.

---

## 8. AI Commands & Queries
The shell is AI-capable. You can trigger AI queries in two ways:

### Interactive / Inline Query
Prefix a line with `?` to query the AI assistant.
```bash
?How do I compile a C program on Windows?
```

### Piped Context Query
Pipe command outputs or file contents directly into the AI to ask questions about that context.
```bash
cat scripts/status.ish | ? "Give a one sentence summary of this script"
```

---

## 9. Functions
`ish` supports standard Bash-style function declarations. You can define reusable blocks of commands:
```bash
my_function() {
    echo "Running function with arguments: $1 and $2"
    echo "Total arguments: $#"
}

my_function hello world
```
- Parameters: Arguments are accessed inside the function using positional parameters `$1`, `$2`, etc.
- Total Arguments: `$#` contains the number of arguments passed.

---

## 10. Arrays & Dictionaries
Dynamic array and dictionary structures are natively supported.

### Python-like Arrays
You can define arrays and assign values to specific indices, including sparse indices:
```bash
my_arr = ["first", "second", "third"]
echo "Whole array: $my_arr"
echo "Index 0: $my_arr[0]"

# Sparse array assignment
my_arr[5] = "sparse_item"
echo "Index 5: $my_arr[5]"
```

### Python-like Dictionaries
You can define key-value maps and lookup/update values by keys:
```bash
my_dict = {"name": "ish", "type": "shell"}
echo "Whole dict: $my_dict"
echo "Name key: $my_dict['name']"

my_dict["version"] = "v3"
echo "Added key: $my_dict['version']"
```

---

## 11. Command Substitution
Allows the output of a command to be captured and substituted inline:
```bash
FILES=$(ls)
echo "Files in directory: $FILES"
```

---

## 12. Exit Status (`$?`)
The exit code of the last executed command or pipeline is stored in the special variable `$?`.
- Success yields `0`.
- Failure yields non-zero (typically `1` or cmd-specific exit codes).
```bash
ls
echo "Status of successful command: $?"

invalid_cmd
echo "Status of failed command: $?"
```

---

## 13. Subshells
Group commands inside `( ... )` to isolate changes (like variable assignments or working directories) from the parent session:
```bash
(cd src; temp_var="hello"; echo "Subshell PWD: $PWD")
echo "Parent PWD is unchanged: $PWD"
echo "Parent var is empty: $temp_var"
```

---

## 14. Shell Startup & `.ishrc` Configuration
At startup, `ish` populates several default variables:
- `ISH_VERSION`: The current shell version.
- `OS`: Current operating system (`Windows_NT` or `Linux`).
- `USER` / `USERNAME`: Current user.
- `HOME`: User home directory.
- `SHELL`: Path to the `ish` executable.
- `PWD`: Current working directory (updates dynamically on `cd`).
- `AI_EDIT`: Toggles whether the AI agent is allowed to execute write/edit/compile commands:
  - `0` (Default): Disabled / Read-only safety mode. All AI write commands are blocked.
  - `1`: Enabled with confirmation. The shell prompts the user for y/n consent before executing write/edit commands.
  - `2`: Automatically execute write commands without prompting, but prompt for deletes/moves.
  - `3`: Automatically run all write/edit/delete commands without prompting.
- `AI_OUTPUT`: Toggles whether command outputs executed by the AI are printed to the terminal screen:
  - `0` (Default): Shows command execution prompts, execution headers, and outputs.
  - `1`: Suppresses command printing, execution headers, and command outputs, showing only the final AI responses (unless a user prompt is required for consent).

It then automatically loads and executes configurations defined in the user's home directory inside **`~/.ishrc`** (e.g. `C:\Users\jpdan\.ishrc` or `/home/username/.ishrc`), allowing users to persist custom aliases, variables, or functions.

---

## 15. The 'query' Command
The built-in `query` command is the standard utility for data searching, column extraction, and row filtering in `ish`. It replaces external tools like `grep`, `awk`, or `jq` and supports CSV/TSV, JSON/Python dicts, and general text.

### Modes
1. **Grep Mode (1 argument)**:
   `query <pattern> [file]`
   - Searches the entire line or JSON object/values for `<pattern>` case-insensitively and prints matching lines/objects.
2. **Projection Mode (1 column/key argument)**:
   `query <key_or_col_idx> [file]`
   - Extracts and prints *only* the values of the requested column/key for all records (e.g., `query name users.csv`).
3. **Filter Mode (2 arguments)**:
   `query <key_or_col_idx> <pattern> [file]`
   - Filters the records where the specified column/key value matches `<pattern>`.

### Delimiter & Format Auto-Detection
- Delimiters (`,`, `:`, `-`, `\t`, `;`, `|`) are auto-detected by scanning character pattern consistency.
- Input formats (JSON/Dicts vs. Delimited text) are auto-detected.
- Headers are auto-mapped when filtering by column names.

### Regular Expressions
- If a pattern is wrapped in forward slashes (e.g., `/^John/` or `/[0-9]+/`), it is evaluated using standard ECMAScript regular expressions case-insensitively.

### Pipeline Chaining
- Since `query` supports `stdin`, you can chain queries together (e.g., `query city "New York" test_data/users.csv | query name` to extract names of New York users).

---

## 16. Command Chaining
Commands can be chained together using standard logical control operators `&&` (execute next command if previous succeeded), `||` (execute next command if previous failed), and `;` (execute next command unconditionally).
- **`&&` (AND)**: Run the right-hand command only if the left-hand command returns an exit status of `0`.
  ```bash
  mkdir build && cd build
  ```
- **`||` (OR)**: Run the right-hand command only if the left-hand command returns a non-zero exit status.
  ```bash
  [ -d "logs" ] || mkdir logs
  ```
- **`;` (Semicolon)**: Run the right-hand command unconditionally regardless of the exit status of the left-hand command.
  ```bash
  echo "Command starts"; ls; echo "Command ends"
  ```
- **Operator Precedence**: Evaluation flows left-to-right (left-associative), with the execution of each segment depending on the exit status of the chain immediately preceding it. Quotes (single or double) will correctly isolate operators.

