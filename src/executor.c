#include "executor.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdbool.h>


#ifdef _WIN32
#include <windows.h>
#include <direct.h>
#else
#include <unistd.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <dirent.h>
#endif

// Forward declarations of built-ins
static int ishell_cd(char **argv, int argc);
static int ishell_exit(char **argv, int argc);
static int ishell_help(char **argv, int argc);
static int ishell_ls(char **argv, int argc);
static int ishell_query(char **argv, int argc);
static int ishell_head(char **argv, int argc);
static int ishell_cat(char **argv, int argc);
static int ishell_echo(char **argv, int argc);
static int ishell_clear(char **argv, int argc);
static int ishell_test(char **argv, int argc);
static int ishell_mv(char **argv, int argc);
static int ishell_rm(char **argv, int argc);
static int ishell_alias(char **argv, int argc);
static int ishell_unset(char **argv, int argc);

// Structure for built-in commands
struct builtin {
    const char *name;
    int (*func)(char **, int);
};

static struct builtin builtins[] = {
    {"cd", ishell_cd},
    {"exit", ishell_exit},
    {"help", ishell_help},
    {"ls", ishell_ls},
    {"query", ishell_query},
    {"head", ishell_head},
    {"cat", ishell_cat},
    {"echo", ishell_echo},
    {"clear", ishell_clear},
    {"[", ishell_test},
    {"test", ishell_test},
    {"mv", ishell_mv},
    {"rm", ishell_rm},
    {"alias", ishell_alias},
    {"unset", ishell_unset},
};

static int num_builtins(void) {
    return sizeof(builtins) / sizeof(struct builtin);
}

// Built-in command implementations
static int ishell_cd(char **argv, int argc) {
    if (argc < 2) {
        // Change to user home directory
        const char *home = NULL;
#ifdef _WIN32
        home = getenv("USERPROFILE");
        if (home == NULL) {
            home = getenv("HOMEPATH");
        }
#else
        home = getenv("HOME");
#endif
        if (home == NULL) {
            fprintf(stderr, "ishell: cd: home directory not found\n");
            return 1;
        }
        argv[1] = (char *)home;
    }

#ifdef _WIN32
    if (!SetCurrentDirectoryA(argv[1])) {
        fprintf(stderr, "ishell: cd: %s: Directory not found or access denied\n", argv[1]);
        return 1;
    }
#else
    if (chdir(argv[1]) != 0) {
        perror("ishell: cd");
        return 1;
    }
#endif

    extern void set_shell_var(const char *name, const char *value);
    char new_cwd[4096];
#ifdef _WIN32
    if (GetCurrentDirectoryA(sizeof(new_cwd), new_cwd) > 0) {
        set_shell_var("PWD", new_cwd);
    }
#else
    if (getcwd(new_cwd, sizeof(new_cwd)) != NULL) {
        set_shell_var("PWD", new_cwd);
    }
#endif
    return 0;
}

static int ishell_exit(char **argv, int argc) {
    (void)argv;
    (void)argc;
    // Return a special code to tell the main loop to exit
    return -999;
}

static int ishell_help(char **argv, int argc) {
    (void)argv;
    (void)argc;
    printf("\n--- IShell ---\n");
    printf("Type program names and arguments, then hit enter.\n");
    printf("The following commands are built-in:\n");
    for (int i = 0; i < num_builtins(); i++) {
        printf("  %s\n", builtins[i].name);
    }
    printf("Use 'exit' to close the shell.\n\n");
    return 0;
}

static int ishell_ls(char **argv, int argc) {
#ifdef _WIN32
    char search_path[MAX_PATH];
    if (argc >= 2) {
        DWORD attrs = GetFileAttributesA(argv[1]);
        if (attrs == INVALID_FILE_ATTRIBUTES) {
            fprintf(stderr, "ishell: ls: %s: No such file or directory\n", argv[1]);
            return 1;
        }
        if (attrs & FILE_ATTRIBUTE_DIRECTORY) {
            size_t len = strlen(argv[1]);
            if (len > 0 && (argv[1][len - 1] == '/' || argv[1][len - 1] == '\\')) {
                snprintf(search_path, sizeof(search_path), "%s*", argv[1]);
            } else {
                snprintf(search_path, sizeof(search_path), "%s/*", argv[1]);
            }
        } else {
            strncpy(search_path, argv[1], sizeof(search_path) - 1);
            search_path[sizeof(search_path) - 1] = '\0';
        }
    } else {
        strcpy(search_path, "*");
    }

    WIN32_FIND_DATAA findData;
    HANDLE hFind = FindFirstFileA(search_path, &findData);
    if (hFind == INVALID_HANDLE_VALUE) {
        perror("ishell: ls failed");
        return 1;
    }
    do {
        // Hide hidden files
        if (findData.cFileName[0] != '.') {
            if (findData.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
                printf("%s/\n", findData.cFileName);
            } else {
                printf("%s\n", findData.cFileName);
            }
        }
    } while (FindNextFileA(hFind, &findData));
    FindClose(hFind);
#else
    const char *dir_path = ".";
    if (argc >= 2) {
        dir_path = argv[1];
    }
    DIR *dir = opendir(dir_path);
    if (dir == NULL) {
        perror("ishell: ls failed");
        return 1;
    }
    struct dirent *entry;
    while ((entry = readdir(dir)) != NULL) {
        if (entry->d_name[0] != '.') {
            printf("%s\n", entry->d_name);
        }
    }
    closedir(dir);
#endif
    return 0;
}


static int ishell_query(char **argv, int argc) {
    if (argc < 2) {
        printf("Usage: query <pattern> [filename]\n");
        printf("   or: query <column_index> <pattern> [filename]\n");
        return 1;
    }

    bool first_is_numeric = true;
    for (size_t i = 0; i < strlen(argv[1]); i++) {
        if (argv[1][i] < '0' || argv[1][i] > '9') {
            first_is_numeric = false;
            break;
        }
    }

    int col_idx = -1;
    const char *pattern = NULL;
    const char *filename = NULL;

    if (argc == 2) {
        pattern = argv[1];
        filename = NULL;
    } else if (argc == 3) {
        if (first_is_numeric) {
            col_idx = atoi(argv[1]);
            pattern = argv[2];
            filename = NULL;
        } else {
            pattern = argv[1];
            filename = argv[2];
        }
    } else { // argc >= 4
        col_idx = atoi(argv[1]);
        pattern = argv[2];
        filename = argv[3];
    }

    FILE *f = stdin;
    if (filename != NULL) {
        f = fopen(filename, "r");
        if (f == NULL) {
            perror("ishell: query open file failed");
            return 1;
        }
    }

    char line[1024];
    int line_num = 0;
    int matches = 0;

    while (fgets(line, sizeof(line), f) != NULL) {
        line_num++;
        int len = (int)strlen(line);
        while (len > 0 && (line[len - 1] == '\r' || line[len - 1] == '\n')) {
            line[len - 1] = '\0';
            len--;
        }

        if (col_idx == -1) {
            // Case-insensitive substring match (grep-like)
            char *p = line;
            bool found = false;
            int pat_len = (int)strlen(pattern);
            if (pat_len == 0) {
                found = true;
            } else {
                for (int i = 0; i <= len - pat_len; i++) {
                    bool match = true;
                    for (int j = 0; j < pat_len; j++) {
                        char c1 = line[i + j];
                        char c2 = pattern[j];
                        if (c1 >= 'A' && c1 <= 'Z') c1 += 32;
                        if (c2 >= 'A' && c2 <= 'Z') c2 += 32;
                        if (c1 != c2) {
                            match = false;
                            break;
                        }
                    }
                    if (match) {
                        found = true;
                        break;
                    }
                }
            }

            if (found) {
                printf("%d: %s\n", line_num, line);
                matches++;
            }
        } else {
            // Case-insensitive column match (awk-like)
            // Duplicate the line to avoid mutating the original
#ifdef _WIN32
            char *line_dup = _strdup(line);
#else
            char *line_dup = strdup(line);
#endif
            if (line_dup == NULL) {
                if (filename != NULL) {
                    fclose(f);
                }
                return 1;
            }

            char *token = strtok(line_dup, " \t,");
            int curr_col = 0;
            char *col_val = NULL;
            while (token != NULL) {
                curr_col++;
                if (curr_col == col_idx) {
                    col_val = token;
                    break;
                }
                token = strtok(NULL, " \t,");
            }

            if (col_val != NULL) {
                bool found = false;
                int pat_len = (int)strlen(pattern);
                int val_len = (int)strlen(col_val);
                if (pat_len == 0) {
                    found = true;
                } else {
                    for (int i = 0; i <= val_len - pat_len; i++) {
                        bool match = true;
                        for (int j = 0; j < pat_len; j++) {
                            char c1 = col_val[i + j];
                            char c2 = pattern[j];
                            if (c1 >= 'A' && c1 <= 'Z') c1 += 32;
                            if (c2 >= 'A' && c2 <= 'Z') c2 += 32;
                            if (c1 != c2) {
                                match = false;
                                break;
                            }
                        }
                        if (match) {
                            found = true;
                            break;
                        }
                    }
                }

                if (found) {
                    printf("%d (col %d): %s\n", line_num, col_idx, line);
                    matches++;
                }
            }
            free(line_dup);
        }
    }

    if (filename != NULL) {
        fclose(f);
    }
    printf("Total matches: %d\n", matches);
    return (matches > 0) ? 0 : 1;
}

static int ishell_head(char **argv, int argc) {
    if (argc < 2) {
        printf("Usage: head <filename>\n");
        return 1;
    }
    FILE *f = fopen(argv[1], "r");
    if (f == NULL) {
        perror("ishell: head failed to open file");
        return 1;
    }
    char line[512];
    int count = 0;
    while (fgets(line, sizeof(line), f) != NULL && count < 10) {
        printf("%s", line);
        count++;
    }
    fclose(f);
    return 0;
}

static int ishell_cat(char **argv, int argc) {
    if (argc < 2) {
        printf("Usage: cat <filename>\n");
        return 1;
    }
    FILE *f = fopen(argv[1], "r");
    if (f == NULL) {
        perror("ishell: cat failed to open file");
        return 1;
    }
    char line[512];
    while (fgets(line, sizeof(line), f) != NULL) {
        printf("%s", line);
    }
    fclose(f);
    return 0;
}

static int ishell_echo(char **argv, int argc) {
    for (int i = 1; i < argc; i++) {
        char *arg = argv[i];
        size_t len = strlen(arg);
        if (len >= 2 && arg[0] == '"' && arg[len - 1] == '"') {
            for (size_t j = 1; j < len - 1; j++) {
                putchar(arg[j]);
            }
        } else {
            printf("%s", arg);
        }
        if (i < argc - 1) {
            printf(" ");
        }
    }
    printf("\n");
    return 0;
}

static int ishell_clear(char **argv, int argc) {
    (void)argv;
    (void)argc;
#ifdef _WIN32
    HANDLE hStdOut = CreateFileA("CONOUT$", GENERIC_READ | GENERIC_WRITE, FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
    if (hStdOut != INVALID_HANDLE_VALUE) {
        COORD coord = {0, 0};
        DWORD count;
        CONSOLE_SCREEN_BUFFER_INFO csbi;
        if (GetConsoleScreenBufferInfo(hStdOut, &csbi)) {
            FillConsoleOutputCharacterA(hStdOut, ' ', csbi.dwSize.X * csbi.dwSize.Y, coord, &count);
            FillConsoleOutputAttribute(hStdOut, csbi.wAttributes, csbi.dwSize.X * csbi.dwSize.Y, coord, &count);
            SetConsoleCursorPosition(hStdOut, coord);
        }
        CloseHandle(hStdOut);
    }
#else
    printf("\033[2J\033[H");
    fflush(stdout);
#endif
    return 0;
}

static int ishell_test(char **argv, int argc) {
    int last = argc;
    if (strcmp(argv[0], "[") == 0) {
        if (argc < 2 || strcmp(argv[argc - 1], "]") != 0) {
            fprintf(stderr, "ishell: [: missing ']'\n");
            return 1;
        }
        last = argc - 1;
    }

    if (last == 3 && strcmp(argv[1], "-d") == 0) {
#ifdef _WIN32
        DWORD attrs = GetFileAttributesA(argv[2]);
        if (attrs != INVALID_FILE_ATTRIBUTES && (attrs & FILE_ATTRIBUTE_DIRECTORY)) {
            return 0;
        }
#else
        DIR *dir = opendir(argv[2]);
        if (dir != NULL) {
            closedir(dir);
            return 0;
        }
#endif
        return 1;
    }

    if (last == 3 && strcmp(argv[1], "-f") == 0) {
        FILE *f = fopen(argv[2], "r");
        if (f != NULL) {
            fclose(f);
            return 0;
        }
        return 1;
    }

    if (last == 4 && strcmp(argv[2], "=") == 0) {
        if (strcmp(argv[1], argv[3]) == 0) {
            return 0;
        }
        return 1;
    }

    if (last == 4 && strcmp(argv[2], "!=") == 0) {
        if (strcmp(argv[1], argv[3]) != 0) {
            return 0;
        }
        return 1;
    }

    return 1;
}



#ifdef _WIN32
// Helper to construct a single Windows command line string from argv
static char *build_windows_cmdline(char **argv, int argc) {
    // Determine required length
    size_t total_len = 0;
    for (int i = 0; i < argc; i++) {
        total_len += strlen(argv[i]) + 3; // add space for quotes and spaces
    }
    total_len += 1; // null terminator

    char *cmdline = malloc(total_len * sizeof(char));
    if (cmdline == NULL) {
        return NULL;
    }

    cmdline[0] = '\0';
    for (int i = 0; i < argc; i++) {
        // Simple quoting check: if the argument contains space, wrap it in double quotes
        bool has_space = (strchr(argv[i], ' ') != NULL || strchr(argv[i], '\t') != NULL);
        if (has_space) {
            strcat(cmdline, "\"");
        }
        strcat(cmdline, argv[i]);
        if (has_space) {
            strcat(cmdline, "\"");
        }
        if (i < argc - 1) {
            strcat(cmdline, " ");
        }
    }
    return cmdline;
}
#endif

// Main entry point for execution
int execute_command(char **argv, int argc) {
    if (argv == NULL || argc == 0) {
        return 0;
    }

    // 1. Check for built-in commands
    for (int i = 0; i < num_builtins(); i++) {
        if (strcmp(argv[0], builtins[i].name) == 0) {
            return builtins[i].func(argv, argc);
        }
    }

    // 2. Launch external process
#ifdef _WIN32
    char *cmdline = build_windows_cmdline(argv, argc);
    if (cmdline == NULL) {
        fprintf(stderr, "ishell: memory allocation failed for command string\n");
        return 1;
    }

    STARTUPINFOA si;
    PROCESS_INFORMATION pi;
    ZeroMemory(&si, sizeof(si));
    si.cb = sizeof(si);
    ZeroMemory(&pi, sizeof(pi));

    int result = 0;
    // CreateProcessA may modify the cmdline string, so passing a mutable char pointer
    if (CreateProcessA(NULL, cmdline, NULL, NULL, TRUE, 0, NULL, NULL, &si, &pi)) {
        // Wait for child process to finish
        WaitForSingleObject(pi.hProcess, INFINITE);
        
        DWORD exit_code;
        if (GetExitCodeProcess(pi.hProcess, &exit_code)) {
            result = (int)exit_code;
        } else {
            result = 1;
        }
        
        // Clean up process handles
        CloseHandle(pi.hProcess);
        CloseHandle(pi.hThread);
    } else {
        DWORD err = GetLastError();
        if (err == ERROR_FILE_NOT_FOUND) {
            fprintf(stderr, "ishell: command not found: %s\n", argv[0]);
        } else {
            fprintf(stderr, "ishell: failed to execute process (Error %lu)\n", err);
        }
        result = 1;
    }

    free(cmdline);
    return result;

#else
    pid_t pid = fork();
    if (pid == 0) {
        // Child process
        if (execvp(argv[0], argv) == -1) {
            fprintf(stderr, "ishell: command not found or execution failed: %s\n", argv[0]);
        }
        exit(EXIT_FAILURE);
    } else if (pid < 0) {
        // fork error
        perror("ishell fork failed");
        return 1;
    } else {
        // Parent process
        int status;
        waitpid(pid, &status, 0);
        if (WIFEXITED(status)) {
            return WEXITSTATUS(status);
        }
        return 1;
    }
#endif
}

static int ishell_mv(char **argv, int argc) {
    if (argc < 3) {
        fprintf(stderr, "ishell mv: missing file operand\nTry 'mv <source> <destination>'\n");
        return 1;
    }
    if (rename(argv[1], argv[2]) != 0) {
        perror("ishell mv error");
        return 1;
    }
    return 0;
}

static int ishell_rm(char **argv, int argc) {
    if (argc < 2) {
        fprintf(stderr, "ishell rm: missing file operand\nTry 'rm <file>'\n");
        return 1;
    }
    for (int i = 1; i < argc; i++) {
        if (remove(argv[i]) != 0) {
            fprintf(stderr, "ishell rm: cannot remove '%s': ", argv[i]);
            perror("");
            return 1;
        }
    }
    return 0;
}

static int ishell_alias(char **argv, int argc) {
    if (argc == 1) {
        print_shell_aliases();
        return 0;
    }
    
    for (int i = 1; i < argc; i++) {
        char *arg = argv[i];
        char *eq = strchr(arg, '=');
        if (eq == NULL) {
            fprintf(stderr, "ishell alias: invalid syntax '%s'\nTry 'alias name=value'\n", arg);
            return 1;
        }
        *eq = '\0';
        char *key = arg;
        char *val = eq + 1;
        if (*val == '"' || *val == '\'') {
            val++;
        }
        size_t val_len = strlen(val);
        if (val_len > 0 && (val[val_len - 1] == '"' || val[val_len - 1] == '\'')) {
            val[val_len - 1] = '\0';
        }
        set_shell_alias(key, val);
        *eq = '=';
    }
    return 0;
}

static int ishell_unset(char **argv, int argc) {
    if (argc < 2) {
        fprintf(stderr, "ishell unset: missing variable name\nTry 'unset VAR_NAME'\n");
        return 1;
    }
    for (int i = 1; i < argc; i++) {
        unset_shell_var(argv[i]);
    }
    return 0;
}
