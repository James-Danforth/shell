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

## 4. For Loops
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

## 5. Conditional Statements (If/Else)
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

## 6. Built-in Commands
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
- `help`: Print the help menu.
- `exit`: Exits the shell.

---

## 7. AI Commands & Queries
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
