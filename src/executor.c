#include "executor.h"
#include "editor.h"
#include "regex_helper.h"
#include "ai.h"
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
static int ishell_vish(char **argv, int argc);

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
    {"vish", ishell_vish},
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


static char *read_all_stream(FILE *f, size_t *out_size) {
    size_t cap = 65536;
    char *buf = malloc(cap);
    if (!buf) return NULL;
    size_t len = 0;
    char chunk[8192];
    while (1) {
        size_t n = fread(chunk, 1, sizeof(chunk), f);
        if (n == 0) break;
        if (len + n >= cap) {
            cap = (len + n) * 2;
            char *new_buf = realloc(buf, cap);
            if (!new_buf) {
                free(buf);
                return NULL;
            }
            buf = new_buf;
        }
        memcpy(buf + len, chunk, n);
        len += n;
    }
    buf[len] = '\0';
    *out_size = len;
    return buf;
}

static char detect_delimiter(const char *data) {
    char candidates[] = {'\t', ',', ':', ';', '|', '-'};
    int num_candidates = sizeof(candidates) / sizeof(candidates[0]);
    int counts[6][5] = {{0}};
    int line_count = 0;
    
    const char *p = data;
    while (*p != '\0' && line_count < 5) {
        while (*p != '\0' && *p != '\n' && *p != '\r') {
            for (int i = 0; i < num_candidates; i++) {
                if (*p == candidates[i]) {
                    counts[i][line_count]++;
                }
            }
            p++;
        }
        line_count++;
        if (*p == '\r') p++;
        if (*p == '\n') p++;
    }
    
    if (line_count == 0) return ' ';
    
    for (int i = 0; i < num_candidates; i++) {
        bool valid = true;
        int first_count = counts[i][0];
        if (first_count == 0) continue;
        for (int j = 1; j < line_count; j++) {
            if (counts[i][j] != first_count) {
                valid = false;
                break;
            }
        }
        if (valid) {
            return candidates[i];
        }
    }
    return ' ';
}

static bool is_json_format(const char *data) {
    const char *p = data;
    while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') p++;
    return (*p == '{' || *p == '[');
}

static int split_fields(char *line, char delim, char **fields, int max_fields) {
    int count = 0;
    if (delim == ' ') {
        char *token = strtok(line, " \t");
        while (token != NULL && count < max_fields) {
            fields[count++] = token;
            token = strtok(NULL, " \t");
        }
    } else {
        char *p = line;
        fields[count++] = p;
        while (*p != '\0' && count < max_fields) {
            if (*p == delim) {
                *p = '\0';
                fields[count++] = p + 1;
            }
            p++;
        }
    }
    return count;
}

static bool match_pattern(const char *text, const char *pattern) {
    size_t pat_len = strlen(pattern);
    if (pat_len >= 2 && pattern[0] == '/' && pattern[pat_len - 1] == '/') {
        char *regex_pat = strdup(pattern + 1);
        regex_pat[pat_len - 2] = '\0';
        int match = match_regex(regex_pat, text);
        free(regex_pat);
        return (match == 1);
    } else {
        int t_len = (int)strlen(text);
        int p_len = (int)pat_len;
        if (p_len == 0) return true;
        for (int i = 0; i <= t_len - p_len; i++) {
            bool match = true;
            for (int j = 0; j < p_len; j++) {
                char c1 = text[i + j];
                char c2 = pattern[j];
                if (c1 >= 'A' && c1 <= 'Z') c1 += 32;
                if (c2 >= 'A' && c2 <= 'Z') c2 += 32;
                if (c1 != c2) {
                    match = false;
                    break;
                }
            }
            if (match) return true;
        }
        return false;
    }
}

static void query_json(const char *data, const char *arg1, const char *arg2, bool has_arg2) {
    const char *p = data;
    int total_matches = 0;
    
    while (*p != '\0') {
        while (*p != '\0' && *p != '{') p++;
        if (*p == '\0') break;
        
        const char *obj_start = p;
        p++;
        int depth = 1;
        while (*p != '\0' && depth > 0) {
            if (*p == '{') depth++;
            else if (*p == '}') depth--;
            p++;
        }
        
        size_t obj_len = p - obj_start;
        char *obj_str = malloc(obj_len + 1);
        memcpy(obj_str, obj_start, obj_len);
        obj_str[obj_len] = '\0';
        
        const char *scan = obj_str;
        bool obj_matched = false;
        char *projected_value = NULL;
        
        while (*scan != '\0') {
            while (*scan != '\0' && *scan != '"' && *scan != '\'') scan++;
            if (*scan == '\0') break;
            
            char quote = *scan;
            scan++;
            const char *key_start = scan;
            while (*scan != '\0' && *scan != quote) scan++;
            if (*scan == '\0') break;
            
            size_t key_len = scan - key_start;
            char *key = malloc(key_len + 1);
            memcpy(key, key_start, key_len);
            key[key_len] = '\0';
            scan++;
            
            while (*scan != '\0' && (*scan == ' ' || *scan == '\t')) scan++;
            if (*scan != ':') {
                free(key);
                continue;
            }
            scan++;
            
            while (*scan != '\0' && (*scan == ' ' || *scan == '\t' || *scan == '\r' || *scan == '\n')) scan++;
            if (*scan == '\0') {
                free(key);
                break;
            }
            
            char *value_str = NULL;
            if (*scan == '"' || *scan == '\'') {
                char val_quote = *scan;
                scan++;
                const char *val_start = scan;
                while (*scan != '\0' && *scan != val_quote) scan++;
                size_t val_len = scan - val_start;
                value_str = malloc(val_len + 1);
                memcpy(value_str, val_start, val_len);
                value_str[val_len] = '\0';
                if (*scan != '\0') scan++;
            } else {
                const char *val_start = scan;
                while (*scan != '\0' && *scan != ',' && *scan != '}' && *scan != ']' && *scan != '\r' && *scan != '\n') scan++;
                size_t val_len = scan - val_start;
                while (val_len > 0 && (val_start[val_len - 1] == ' ' || val_start[val_len - 1] == '\t')) val_len--;
                value_str = malloc(val_len + 1);
                memcpy(value_str, val_start, val_len);
                value_str[val_len] = '\0';
            }
            
            if (value_str != NULL) {
                if (has_arg2) {
                    if (strcmp(key, arg1) == 0 && match_pattern(value_str, arg2)) {
                        obj_matched = true;
                    }
                } else {
                    if (strcmp(key, arg1) == 0) {
                        projected_value = strdup(value_str);
                        obj_matched = true;
                    }
                    if (match_pattern(value_str, arg1)) {
                        obj_matched = true;
                    }
                }
                free(value_str);
            }
            free(key);
        }
        
        if (obj_matched) {
            total_matches++;
            if (!has_arg2 && projected_value != NULL) {
                printf("%s\n", projected_value);
            } else {
                printf("%s\n", obj_str);
            }
        }
        free(projected_value);
        free(obj_str);
    }
    
}

static void query_delimited(const char *data, char delim, const char *arg1, const char *arg2, bool has_arg2) {
    char *data_copy = strdup(data);
    char *line = strtok(data_copy, "\n");
    int line_num = 0;
    int matches = 0;
    
    char *headers[100] = {0};
    int header_count = 0;
    bool has_headers = false;
    char *line_dup_to_free = NULL;
    
    bool is_num = true;
    for (int i = 0; arg1[i] != '\0'; i++) {
        if (arg1[i] < '0' || arg1[i] > '9') {
            is_num = false;
            break;
        }
    }

    if (line != NULL && !is_num) {
        char *line_dup = strdup(line);
        header_count = split_fields(line_dup, delim, headers, 100);
        for (int i = 0; i < header_count; i++) {
            if (strcmp(headers[i], arg1) == 0) {
                has_headers = true;
                line_dup_to_free = line_dup;
                break;
            }
        }
        if (!has_headers) {
            free(line_dup);
        }
    }
    
    free(data_copy);
    data_copy = strdup(data);
    line = strtok(data_copy, "\n");
    
    int target_col_idx = -1;
    if (has_arg2) {
        if (is_num) {
            target_col_idx = atoi(arg1) - 1;
        } else if (has_headers) {
            for (int i = 0; i < header_count; i++) {
                if (strcmp(headers[i], arg1) == 0) {
                    target_col_idx = i;
                    break;
                }
            }
        }
    } else {
        if (is_num) {
            target_col_idx = atoi(arg1) - 1;
        } else if (has_headers) {
            for (int i = 0; i < header_count; i++) {
                if (strcmp(headers[i], arg1) == 0) {
                    target_col_idx = i;
                    break;
                }
            }
        }
    }
    
    bool projection_mode = (!has_arg2 && target_col_idx != -1);
    
    while (line != NULL) {
        line_num++;
        size_t rlen = strlen(line);
        if (rlen > 0 && line[rlen - 1] == '\r') {
            line[rlen - 1] = '\0';
        }
        
        if (has_headers && line_num == 1) {
            line = strtok(NULL, "\n");
            continue;
        }
        
        char *line_dup = strdup(line);
        char *fields[100] = {0};
        int field_count = split_fields(line_dup, delim, fields, 100);
        
        bool matched = false;
        char *projected_val = NULL;
        
        if (has_arg2) {
            if (target_col_idx >= 0 && target_col_idx < field_count) {
                if (match_pattern(fields[target_col_idx], arg2)) {
                    matched = true;
                }
            }
        } else if (projection_mode) {
            if (target_col_idx >= 0 && target_col_idx < field_count) {
                projected_val = strdup(fields[target_col_idx]);
                matched = true;
            }
        } else {
            if (match_pattern(line, arg1)) {
                matched = true;
            }
        }
        
        if (matched) {
            matches++;
            if (projection_mode && projected_val != NULL) {
                printf("%s\n", projected_val);
            } else {
                printf("%s\n", line);
            }
        }
        free(projected_val);
        free(line_dup);
        line = strtok(NULL, "\n");
    }
    
    if (line_dup_to_free != NULL) {
        free(line_dup_to_free);
    }
    free(data_copy);
}

static int ishell_query(char **argv, int argc) {
    if (argc < 2) {
        printf("Usage: query <pattern> [filename]\n");
        printf("   or: query <col_or_key> [filename]\n");
        printf("   or: query <col_or_key> <pattern> [filename]\n");
        return 1;
    }

    const char *arg1 = argv[1];
    const char *arg2 = NULL;
    const char *filename = NULL;

    if (argc == 2) {
        filename = NULL;
    } else if (argc == 3) {
        // Could be (pattern, file) or (col/key, file) or (col/key, pattern)
        // Check if argv[2] is a file on disk
        FILE *test_f = fopen(argv[2], "r");
        if (test_f != NULL) {
            fclose(test_f);
            filename = argv[2];
        } else {
            arg2 = argv[2];
            filename = NULL;
        }
    } else { // argc >= 4
        arg2 = argv[2];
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

    size_t data_size = 0;
    char *data = read_all_stream(f, &data_size);
    if (filename != NULL) {
        fclose(f);
    }

    if (data == NULL) {
        fprintf(stderr, "ishell: query failed to read input data\n");
        return 1;
    }

    if (is_json_format(data)) {
        query_json(data, arg1, arg2, arg2 != NULL);
    } else {
        char delim = detect_delimiter(data);
        query_delimited(data, delim, arg1, arg2, arg2 != NULL);
    }

    free(data);
    return 0;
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
    printf("\033[2J\033[3J\033[H");
    fflush(stdout);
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



// Helper to construct a single command line string from argv
static char *reconstruct_cmdline(char **argv, int argc) {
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

// Main entry point for execution
int execute_command(char **argv, int argc) {
    if (argv == NULL || argc == 0) {
        return 0;
    }

    int result = 0;
    bool found_builtin = false;

    // 1. Check for built-in commands
    for (int i = 0; i < num_builtins(); i++) {
        if (strcmp(argv[0], builtins[i].name) == 0) {
            result = builtins[i].func(argv, argc);
            found_builtin = true;
            break;
        }
    }

    if (!found_builtin) {
        // 2. Launch external process
#ifdef _WIN32
        char *cmdline = reconstruct_cmdline(argv, argc);
        if (cmdline == NULL) {
            fprintf(stderr, "ishell: memory allocation failed for command string\n");
            return 1;
        }

        STARTUPINFOA si;
        PROCESS_INFORMATION pi;
        ZeroMemory(&si, sizeof(si));
        si.cb = sizeof(si);
        ZeroMemory(&pi, sizeof(pi));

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
            result = 1;
        } else {
            // Parent process
            int status;
            waitpid(pid, &status, 0);
            if (WIFEXITED(status)) {
                result = WEXITSTATUS(status);
            } else {
                result = 1;
            }
        }
#endif
    }

    return result;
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

static int ishell_vish(char **argv, int argc) {
    if (argc < 2) {
        fprintf(stderr, "ishell vish: missing filename\nTry 'vish <filename>'\n");
        return 1;
    }
    return launch_editor(argv[1]);
}
