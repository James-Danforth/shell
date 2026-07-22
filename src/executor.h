#ifndef EXECUTOR_H
#define EXECUTOR_H

/**
 * Executes a parsed command. First checks if it is a shell built-in command.
 * If not, spawns a child process to execute it on Windows or Linux.
 *
 * @param argv NULL-terminated array of arguments.
 * @param argc Number of arguments.
 * @return Exit status or execution code (0 for success, non-zero for error/exit).
 */
int execute_command(char **argv, int argc);

void set_shell_alias(const char *name, const char *value);
const char *get_shell_alias(const char *name);
void print_shell_aliases(void);
void unset_shell_var(const char *name);

#endif // EXECUTOR_H
