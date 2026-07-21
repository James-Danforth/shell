#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "parser.h"
#include "executor.h"
#include "ai.h"

#ifdef _WIN32
#include <windows.h>
#include <direct.h>
#include <conio.h>
#include <io.h>
#define getcwd _getcwd
#define PATH_MAX MAX_PATH
#define is_stdin_tty() _isatty(_fileno(stdin))
#else
#include <unistd.h>
#include <limits.h>
#include <termios.h>
#include <dirent.h>
#define is_stdin_tty() isatty(STDIN_FILENO)
#endif

#define MAX_LINE 4096

// Loop collection state
#define MAX_LOOP_LINES 100
static char *loop_lines[MAX_LOOP_LINES];
static int loop_lines_count = 0;
static char loop_var[128] = "";
static char *loop_items[256];
static int loop_items_count = 0;
static bool collecting_loop = false;
static bool script_has_failure = false;

// Conditional (if) collection state
static bool collecting_if = false;
static char *if_lines[MAX_LOOP_LINES];
static int if_lines_count = 0;
static char *else_lines[MAX_LOOP_LINES];
static int else_lines_count = 0;
static bool inside_else = false;
static char if_condition[MAX_LINE] = "";

#define MAX_MATCHES 128
static char *matches[MAX_MATCHES];
static int matches_count = 0;
static bool match_is_dir[MAX_MATCHES];

// Clean trailing newline characters from input
static void strip_newline(char *str) {
    size_t len = strlen(str);
    if (len > 0 && str[len - 1] == '\n') {
        str[len - 1] = '\0';
    }
    // Re-check for Windows carriage return \r
    len = strlen(str);
    if (len > 0 && str[len - 1] == '\r') {
        str[len - 1] = '\0';
    }
}

// Display current working directory as the shell prompt
static void print_prompt(void) {
    if (collecting_loop || collecting_if) {
        printf("> ");
        fflush(stdout);
        return;
    }
    char cwd[PATH_MAX];
    if (getcwd(cwd, sizeof(cwd)) != NULL) {
        // Extract the last folder name for a cleaner prompt, or show full path
        printf("[%s] ishell> ", cwd);
    } else {
        printf("ishell> ");
    }
    fflush(stdout);
}

struct shell_var {
    char *name;
    char *value;
};
#define MAX_VARS 100
static struct shell_var shell_vars[MAX_VARS];
static int shell_var_count = 0;

static void set_shell_var(const char *name, const char *value) {
    for (int i = 0; i < shell_var_count; i++) {
        if (strcmp(shell_vars[i].name, name) == 0) {
            free(shell_vars[i].value);
            shell_vars[i].value = strdup(value);
            return;
        }
    }
    if (shell_var_count < MAX_VARS) {
        shell_vars[shell_var_count].name = strdup(name);
        shell_vars[shell_var_count].value = strdup(value);
        shell_var_count++;
    }
}

static const char *get_shell_var(const char *name) {
    for (int i = 0; i < shell_var_count; i++) {
        if (strcmp(shell_vars[i].name, name) == 0) {
            return shell_vars[i].value;
        }
    }
    return getenv(name);
}

static char *expand_variables(const char *line) {
    size_t capacity = strlen(line) * 2 + 256;
    char *result = malloc(capacity);
    if (!result) return NULL;
    size_t dst = 0;

    for (size_t src = 0; line[src] != '\0'; ) {
        if (line[src] == '$') {
            src++;
            bool braces = false;
            if (line[src] == '{') {
                braces = true;
                src++;
            }

            char var_name[128];
            size_t name_len = 0;
            while (line[src] != '\0' && name_len < sizeof(var_name) - 1) {
                char c = line[src];
                if (braces) {
                    if (c == '}') {
                        src++; // consume '}'
                        break;
                    }
                } else {
                    if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_')) {
                        break;
                    }
                }
                var_name[name_len++] = c;
                src++;
            }
            var_name[name_len] = '\0';

            const char *val = get_shell_var(var_name);
            if (val != NULL) {
                size_t val_len = strlen(val);
                if (dst + val_len >= capacity - 1) {
                    capacity = dst + val_len + 256;
                    result = realloc(result, capacity);
                }
                strcpy(result + dst, val);
                dst += val_len;
            }
        } else {
            if (dst >= capacity - 1) {
                capacity *= 2;
                result = realloc(result, capacity);
            }
            result[dst++] = line[src++];
        }
    }
    result[dst] = '\0';
    return result;
}

static void handle_variable_assignment(const char *name, const char *raw_value) {
    const char *start = raw_value;
    while (*start == ' ' || *start == '\t') start++;
    size_t len = strlen(start);
    while (len > 0 && (start[len - 1] == ' ' || start[len - 1] == '\t' || start[len - 1] == '\r' || start[len - 1] == '\n')) {
        len--;
    }
    
    char *val = malloc(len + 1);
    strncpy(val, start, len);
    val[len] = '\0';
    
    if (len >= 2 && ((val[0] == '"' && val[len - 1] == '"') || (val[0] == '\'' && val[len - 1] == '\''))) {
        memmove(val, val + 1, len - 2);
        val[len - 2] = '\0';
    }
    
    char *expanded = expand_variables(val);
    set_shell_var(name, expanded);
    free(expanded);
    free(val);
}

static bool parse_for_loop_start(const char *line) {
    const char *p = line;
    while (*p == ' ' || *p == '\t') p++;
    if (strncmp(p, "for ", 4) != 0) return false;
    p += 4;
    while (*p == ' ' || *p == '\t') p++;

    char var[128];
    int var_len = 0;
    while (*p != '\0' && *p != ' ' && *p != '\t') {
        var[var_len++] = *p++;
    }
    var[var_len] = '\0';
    if (var_len == 0) return false;

    while (*p == ' ' || *p == '\t') p++;
    if (strncmp(p, "in ", 3) != 0) return false;
    p += 3;
    while (*p == ' ' || *p == '\t') p++;

    loop_items_count = 0;
    strcpy(loop_var, var);

    char item_buf[512] = "";
    int item_len = 0;
    while (*p != '\0') {
        if (*p == ';') {
            p++;
            while (*p == ' ' || *p == '\t') p++;
            if (strncmp(p, "do", 2) == 0) {
                p += 2;
            }
            break;
        }
        if (strncmp(p, "do", 2) == 0) {
            char next = *(p + 2);
            if (next == '\0' || next == ' ' || next == '\t' || next == ';' || next == '\r' || next == '\n') {
                p += 2;
                break;
            }
        }

        if (*p == ' ' || *p == '\t') {
            if (item_len > 0) {
                item_buf[item_len] = '\0';
                loop_items[loop_items_count++] = strdup(item_buf);
                item_len = 0;
            }
        } else {
            item_buf[item_len++] = *p;
        }
        p++;
    }
    if (item_len > 0) {
        item_buf[item_len] = '\0';
        loop_items[loop_items_count++] = strdup(item_buf);
    }

    collecting_loop = true;
    loop_lines_count = 0;
    return true;
}

static bool parse_if_start(const char *line) {
    const char *p = line;
    while (*p == ' ' || *p == '\t') p++;
    if (strncmp(p, "if ", 3) != 0) return false;
    p += 3;
    while (*p == ' ' || *p == '\t') p++;

    char cond[MAX_LINE] = "";
    size_t cond_len = 0;
    while (*p != '\0') {
        if (*p == ';') {
            const char *next = p + 1;
            while (*next == ' ' || *next == '\t') next++;
            if (strncmp(next, "then", 4) == 0) {
                break;
            }
        }
        if (cond_len < sizeof(cond) - 1) {
            cond[cond_len++] = *p;
        }
        p++;
    }
    cond[cond_len] = '\0';

    // Trim trailing spaces
    while (cond_len > 0 && (cond[cond_len - 1] == ' ' || cond[cond_len - 1] == '\t')) {
        cond[--cond_len] = '\0';
    }

    strncpy(if_condition, cond, sizeof(if_condition) - 1);
    if_condition[sizeof(if_condition) - 1] = '\0';
    collecting_if = true;
    if_lines_count = 0;
    else_lines_count = 0;
    inside_else = false;
    return true;
}

static const char * get_temp_dir(void) {
    const char * tmp = getenv("TEMP");
    if (!tmp) tmp = getenv("TMP");
    if (!tmp) tmp = getenv("TMPDIR");
#ifdef _WIN32
    if (!tmp) tmp = ".";
#else
    if (!tmp) tmp = "/tmp";
#endif
    return tmp;
}

static void append_to_run_log(const char *cmd_line, int exit_code, const char *stdin_context, const char *stdout_context, const char *stderr_context) {
    char log_path[PATH_MAX];
    snprintf(log_path, sizeof(log_path), "%s/ish_script_run.log", get_temp_dir());
    
    FILE *f = fopen(log_path, "a");
    if (f != NULL) {
        fprintf(f, "==========================================\n");
        fprintf(f, "Command: %s\n", cmd_line);
        fprintf(f, "Exit Code: %d\n", exit_code);
        if (stdin_context != NULL && strlen(stdin_context) > 0) {
            fprintf(f, "Stdin/Input:\n---\n%s\n---\n", stdin_context);
        }
        if (stdout_context != NULL && strlen(stdout_context) > 0) {
            fprintf(f, "Stdout/Output:\n---\n%s\n---\n", stdout_context);
        }
        if (stderr_context != NULL && strlen(stderr_context) > 0) {
            fprintf(f, "Stderr/Error:\n---\n%s\n---\n", stderr_context);
        }
        fprintf(f, "==========================================\n\n");
        fclose(f);
    }
}

static int get_pid(void) {
#ifdef _WIN32
    return (int)GetCurrentProcessId();
#else
    return (int)getpid();
#endif
}

static char **split_pipeline(const char *line, int *count) {
    char **segments = malloc(sizeof(char *) * 32);
    *count = 0;
    
    size_t len = strlen(line);
    char *current = malloc(len + 1);
    size_t curr_idx = 0;
    
    bool in_double_quote = false;
    bool in_single_quote = false;
    
    for (size_t i = 0; i < len; i++) {
        char c = line[i];
        if (c == '"' && !in_single_quote) {
            in_double_quote = !in_double_quote;
            current[curr_idx++] = c;
        } else if (c == '\'' && !in_double_quote) {
            in_single_quote = !in_single_quote;
            current[curr_idx++] = c;
        } else if (c == '|' && !in_double_quote && !in_single_quote) {
            current[curr_idx] = '\0';
            segments[*count] = strdup(current);
            (*count)++;
            curr_idx = 0;
        } else {
            current[curr_idx++] = c;
        }
    }
    
    current[curr_idx] = '\0';
    segments[*count] = strdup(current);
    (*count)++;
    
    free(current);
    return segments;
}

static char *extract_ai_prompt(const char *segment) {
    const char *p = segment;
    while (*p == ' ' || *p == '\t') p++;
    if (*p == '?') p++;
    while (*p == ' ' || *p == '\t') p++;
    
    if (*p == '"') {
        p++;
        const char *end = strchr(p, '"');
        if (end != NULL) {
            size_t len = end - p;
            char *prompt = malloc(len + 1);
            strncpy(prompt, p, len);
            prompt[len] = '\0';
            return prompt;
        }
    }
    return strdup(p);
}

static int run_pipe_segment(const char *segment, const char *in_file, const char *out_file, bool interactive, bool *ai_loaded) {
    int saved_stdin = -1;
    int saved_stdout = -1;
    int saved_stderr = -1;

    char stderr_path[PATH_MAX];
    snprintf(stderr_path, sizeof(stderr_path), "%s/ish_stderr_%d.txt", get_temp_dir(), get_pid());
    
    char stdout_path[PATH_MAX];
    snprintf(stdout_path, sizeof(stdout_path), "%s/ish_stdout_%d.txt", get_temp_dir(), get_pid());

    if (in_file != NULL) {
        saved_stdin = dup(0);
        FILE *f = fopen(in_file, "r");
        if (f != NULL) {
            dup2(fileno(f), 0);
            fclose(f);
        }
    }
    
    bool capture_stdout = (!interactive && out_file == NULL);
    if (out_file != NULL) {
        saved_stdout = dup(1);
        FILE *f = fopen(out_file, "w");
        if (f != NULL) {
            dup2(fileno(f), 1);
            fclose(f);
        }
    } else if (capture_stdout) {
        saved_stdout = dup(1);
        FILE *f = fopen(stdout_path, "w");
        if (f != NULL) {
            dup2(fileno(f), 1);
            fclose(f);
        }
    }

    bool capture_stderr = !interactive;
    if (capture_stderr) {
        saved_stderr = dup(2);
        FILE *f = fopen(stderr_path, "w");
        if (f != NULL) {
            dup2(fileno(f), 2);
            fclose(f);
        }
    }

    const char *trimmed = segment;
    while (*trimmed == ' ' || *trimmed == '\t') trimmed++;
    
    int status = EXIT_SUCCESS;
    if (trimmed[0] == '?') {
        char *prompt = extract_ai_prompt(trimmed);
        char *context = NULL;
        if (in_file != NULL) {
            FILE *inf = fopen(in_file, "r");
            if (inf != NULL) {
                fseek(inf, 0, SEEK_END);
                long sz = ftell(inf);
                fseek(inf, 0, SEEK_SET);
                context = malloc(sz + 1);
                if (context != NULL) {
                    size_t read_bytes = fread(context, 1, sz, inf);
                    context[read_bytes] = '\0';
                }
                fclose(inf);
            }
        }
        
        if (!(*ai_loaded)) {
            if (ai_init(NULL)) {
                *ai_loaded = true;
            } else {
                free(prompt);
                free(context);
                status = EXIT_FAILURE;
                goto cleanup;
            }
        }
        
        if (context != NULL) {
            ai_query_with_context(prompt, context);
            free(context);
        } else {
            ai_query(prompt);
        }
        free(prompt);
    } else {
        char *seg_copy = strdup(trimmed);
        int parsed_argc = 0;
        char **parsed_argv = parse_input(seg_copy, &parsed_argc);
        
        if (parsed_argv != NULL) {
            status = execute_command(parsed_argv, parsed_argc);
            free_parsed_input(parsed_argv, parsed_argc);
        }
        free(seg_copy);
    }
    
cleanup:
    if (saved_stdout != -1) {
        dup2(saved_stdout, 1);
        close(saved_stdout);
        saved_stdout = -1;
    }
    if (saved_stderr != -1) {
        dup2(saved_stderr, 2);
        close(saved_stderr);
        saved_stderr = -1;
    }
    if (saved_stdin != -1) {
        dup2(saved_stdin, 0);
        close(saved_stdin);
        saved_stdin = -1;
    }

    if (!interactive) {
        char *stdin_log = NULL;
        char *stdout_log = NULL;
        char *stderr_log = NULL;

        if (in_file != NULL) {
            FILE *inf = fopen(in_file, "r");
            if (inf != NULL) {
                fseek(inf, 0, SEEK_END);
                long sz = ftell(inf);
                fseek(inf, 0, SEEK_SET);
                stdin_log = malloc(sz + 1);
                if (stdin_log != NULL) {
                    size_t rb = fread(stdin_log, 1, sz, inf);
                    stdin_log[rb] = '\0';
                }
                fclose(inf);
            }
        }

        if (capture_stdout) {
            FILE *outf = fopen(stdout_path, "r");
            if (outf != NULL) {
                fseek(outf, 0, SEEK_END);
                long sz = ftell(outf);
                fseek(outf, 0, SEEK_SET);
                stdout_log = malloc(sz + 1);
                if (stdout_log != NULL) {
                    size_t rb = fread(stdout_log, 1, sz, outf);
                    stdout_log[rb] = '\0';
                    printf("%s", stdout_log);
                    fflush(stdout);
                }
                fclose(outf);
            }
            remove(stdout_path);
        }

        if (capture_stderr) {
            FILE *errf = fopen(stderr_path, "r");
            if (errf != NULL) {
                fseek(errf, 0, SEEK_END);
                long sz = ftell(errf);
                fseek(errf, 0, SEEK_SET);
                stderr_log = malloc(sz + 1);
                if (stderr_log != NULL) {
                    size_t rb = fread(stderr_log, 1, sz, errf);
                    stderr_log[rb] = '\0';
                    fprintf(stderr, "%s", stderr_log);
                    fflush(stderr);
                }
                fclose(errf);
            }
            remove(stderr_path);
        }

        append_to_run_log(trimmed, status, stdin_log, stdout_log, stderr_log);

        if (status != 0 && status != -999) {
            script_has_failure = true;
        }

        free(stdin_log);
        free(stdout_log);
        free(stderr_log);
    }
    
    return status;
}

static int execute_line(char *line, bool interactive, bool *ai_loaded) {
    strip_newline(line);
    
    if (strlen(line) == 0 || line[0] == '#') {
        return EXIT_SUCCESS;
    }

    char *expanded = expand_variables(line);
    if (expanded == NULL) {
        return EXIT_FAILURE;
    }

    char *trimmed = expanded;
    while (*trimmed == ' ' || *trimmed == '\t') trimmed++;
    if (strlen(trimmed) == 0 || trimmed[0] == '#') {
        free(expanded);
        return EXIT_SUCCESS;
    }

    int seg_count = 0;
    char **segments = split_pipeline(trimmed, &seg_count);
    
    if (seg_count > 1) {
        int status = EXIT_SUCCESS;
        char temp_files[32][PATH_MAX];
        for (int i = 0; i < seg_count - 1; i++) {
            snprintf(temp_files[i], PATH_MAX, "%s/ish_pipe_%d_%d.txt", get_temp_dir(), get_pid(), i);
        }
        
        for (int i = 0; i < seg_count; i++) {
            const char *in_file = (i > 0) ? temp_files[i - 1] : NULL;
            const char *out_file = (i < seg_count - 1) ? temp_files[i] : NULL;
            
            status = run_pipe_segment(segments[i], in_file, out_file, interactive, ai_loaded);
            if (status == -999) {
                break;
            }
        }
        
        for (int i = 0; i < seg_count - 1; i++) {
            remove(temp_files[i]);
        }
        
        for (int i = 0; i < seg_count; i++) {
            free(segments[i]);
        }
        free(segments);
        free(expanded);
        return status;
    }
    
    for (int i = 0; i < seg_count; i++) {
        free(segments[i]);
    }
    free(segments);

    bool is_assignment = false;
    char *eq = strchr(trimmed, '=');
    if (eq != NULL) {
        char *p = trimmed;
        if (p < eq && ((*p >= 'a' && *p <= 'z') || (*p >= 'A' && *p <= 'Z') || *p == '_')) {
            is_assignment = true;
            p++;
            while (p < eq) {
                if (!((*p >= 'a' && *p <= 'z') || (*p >= 'A' && *p <= 'Z') || (*p >= '0' && *p <= '9') || *p == '_')) {
                    is_assignment = false;
                    break;
                }
                p++;
            }
        }
    }

    if (is_assignment) {
        *eq = '\0';
        handle_variable_assignment(trimmed, eq + 1);
        if (!interactive) {
            char assignment_msg[MAX_LINE];
            snprintf(assignment_msg, sizeof(assignment_msg), "Variable Assignment: %s = %s", trimmed, eq + 1);
            append_to_run_log(assignment_msg, 0, NULL, NULL, NULL);
        }
        free(expanded);
        return EXIT_SUCCESS;
    }

    int status = run_pipe_segment(trimmed, NULL, NULL, interactive, ai_loaded);
    free(expanded);
    return status;
}

static void find_completions(const char *prefix, bool is_first_word) {
    for (int i = 0; i < matches_count; i++) {
        free(matches[i]);
    }
    matches_count = 0;

    if (is_first_word) {
        const char *builtins_list[] = {"cd", "exit", "help", "ls", "query", "head", "cat", "echo", "clear"};
        int num_builtins = sizeof(builtins_list) / sizeof(builtins_list[0]);
        for (int i = 0; i < num_builtins; i++) {
            if (strncmp(builtins_list[i], prefix, strlen(prefix)) == 0) {
                if (matches_count < MAX_MATCHES) {
                    matches[matches_count] = strdup(builtins_list[i]);
                    match_is_dir[matches_count] = false;
                    matches_count++;
                }
            }
        }
    }

    #ifdef _WIN32
    WIN32_FIND_DATAA findData;
    HANDLE hFind = FindFirstFileA("*", &findData);
    if (hFind != INVALID_HANDLE_VALUE) {
        do {
            if (strcmp(findData.cFileName, ".") == 0 || strcmp(findData.cFileName, "..") == 0) {
                continue;
            }
            if (strncmp(findData.cFileName, prefix, strlen(prefix)) == 0) {
                if (matches_count < MAX_MATCHES) {
                    matches[matches_count] = strdup(findData.cFileName);
                    match_is_dir[matches_count] = (findData.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) ? true : false;
                    matches_count++;
                }
            }
        } while (FindNextFileA(hFind, &findData));
        FindClose(hFind);
    }
    #else
    DIR *dir = opendir(".");
    if (dir != NULL) {
        struct dirent *entry;
        while ((entry = readdir(dir)) != NULL) {
            if (strcmp(entry->d_name, ".") == 0 || strcmp(entry->d_name, "..") == 0) {
                continue;
            }
            if (strncmp(entry->d_name, prefix, strlen(prefix)) == 0) {
                if (matches_count < MAX_MATCHES) {
                    matches[matches_count] = strdup(entry->d_name);
                    bool is_d = false;
                    #ifdef DT_DIR
                    if (entry->d_type == DT_DIR) {
                        is_d = true;
                    }
                    #endif
                    match_is_dir[matches_count] = is_d;
                    matches_count++;
                }
            }
        }
        closedir(dir);
    }
    #endif
}

static int get_common_prefix_len(void) {
    if (matches_count == 0) return 0;
    int common_len = 0;
    while (1) {
        char c = matches[0][common_len];
        if (c == '\0') break;
        bool match = true;
        for (int i = 1; i < matches_count; i++) {
            if (matches[i][common_len] != c) {
                match = false;
                break;
            }
        }
        if (!match) break;
        common_len++;
    }
    return common_len;
}

static void redraw_line(const char *buf, int old_len) {
    printf("\r");
    print_prompt();
    printf("%s", buf);
    int new_len = (int)strlen(buf);
    if (old_len > new_len) {
        for (int i = 0; i < old_len - new_len; i++) {
            putchar(' ');
        }
        for (int i = 0; i < old_len - new_len; i++) {
            putchar('\b');
        }
    }
    fflush(stdout);
}

#ifdef _WIN32
static int read_char(void) {
    int ch = _getch();
    if (ch == 0 || ch == 0xE0) {
        _getch();
        return 0;
    }
    return ch;
}
#else
static struct termios orig_termios;
static bool raw_mode_enabled = false;

static void disable_raw_mode(void) {
    if (raw_mode_enabled) {
        tcsetattr(STDIN_FILENO, TCSAFLUSH, &orig_termios);
        raw_mode_enabled = false;
    }
}

static void enable_raw_mode(void) {
    if (!raw_mode_enabled) {
        tcgetattr(STDIN_FILENO, &orig_termios);
        struct termios raw = orig_termios;
        raw.c_lflag &= ~(ECHO | ICANON);
        tcsetattr(STDIN_FILENO, TCSAFLUSH, &raw);
        raw_mode_enabled = true;
    }
}

static int read_char(void) {
    enable_raw_mode();
    char ch;
    ssize_t n = read(STDIN_FILENO, &ch, 1);
    disable_raw_mode();
    if (n <= 0) return 0;
    return (int)ch;
}
#endif

static char *read_line_with_autocomplete(char *buf, size_t max_len) {
    size_t len = 0;
    buf[0] = '\0';

    while (len < max_len - 1) {
        int ch = read_char();
        if (ch <= 0) {
            continue;
        }

        if (ch == 8 || ch == 127) {
            if (len > 0) {
                len--;
                buf[len] = '\0';
                printf("\b \b");
                fflush(stdout);
            }
            continue;
        }

        if (ch == '\r' || ch == '\n') {
            buf[len] = '\0';
            printf("\n");
            fflush(stdout);
            
            for (int i = 0; i < matches_count; i++) {
                free(matches[i]);
            }
            matches_count = 0;
            return buf;
        }

        if (ch == 3) {
            printf("^C\n");
            fflush(stdout);
            buf[0] = '\0';
            
            for (int i = 0; i < matches_count; i++) {
                free(matches[i]);
            }
            matches_count = 0;
            return buf;
        }

        if (ch == '\t') {
            int last_space = -1;
            for (int i = (int)len - 1; i >= 0; i--) {
                if (buf[i] == ' ' || buf[i] == '\t') {
                    last_space = i;
                    break;
                }
            }
            const char *prefix = (last_space == -1) ? buf : &buf[last_space + 1];
            bool is_first_word = (last_space == -1);

            if (strlen(prefix) > 0) {
                int prev_len = (int)len;
                find_completions(prefix, is_first_word);
                if (matches_count == 1) {
                    size_t prefix_len = strlen(prefix);
                    size_t start_idx = (last_space == -1) ? 0 : last_space + 1;
                    size_t match_len = strlen(matches[0]);
                    if (start_idx + match_len < max_len - 2) {
                        strcpy(buf + start_idx, matches[0]);
                        len = start_idx + match_len;
                        if (match_is_dir[0]) {
                            buf[len++] = '/';
                        } else {
                            buf[len++] = ' ';
                        }
                        buf[len] = '\0';
                    }
                    redraw_line(buf, prev_len);
                } else if (matches_count > 1) {
                    int common_len = get_common_prefix_len();
                    if (common_len > (int)strlen(prefix)) {
                        size_t start_idx = (last_space == -1) ? 0 : last_space + 1;
                        if (start_idx + common_len < max_len - 2) {
                            strncpy(buf + start_idx, matches[0], common_len);
                            len = start_idx + common_len;
                            buf[len] = '\0';
                        }
                        redraw_line(buf, prev_len);
                    } else {
                        printf("\n");
                        for (int i = 0; i < matches_count; i++) {
                            printf("%s%s  ", matches[i], match_is_dir[i] ? "/" : "");
                        }
                        printf("\n");
                        redraw_line(buf, 0);
                    }
                }
            }
            continue;
        }

        if (ch >= 32 && ch < 127) {
            buf[len++] = (char)ch;
            buf[len] = '\0';
            putchar(ch);
            fflush(stdout);
        }
    }

    buf[len] = '\0';
    for (int i = 0; i < matches_count; i++) {
        free(matches[i]);
    }
    matches_count = 0;
    return buf;
}

int main(int argc, char **argv) {
    setbuf(stdout, NULL);
    FILE *input = stdin;
    bool interactive = true;

    if (argc > 1) {
        // Run in script mode
        input = fopen(argv[1], "r");
        if (input == NULL) {
            fprintf(stderr, "ishell: cannot open script file '%s': ", argv[1]);
            perror("");
            return EXIT_FAILURE;
        }
        interactive = false;
    } else {
        if (!is_stdin_tty()) {
            interactive = false;
        }
    }

    char line[MAX_LINE];
    bool ai_loaded = false;
    int last_status = EXIT_SUCCESS;

    if (interactive) {
        printf("==========================================\n");
        printf(" Welcome to IShell (AI-Capable Version)  \n");
        printf(" Portability: Windows & Linux             \n");
        printf(" Prefix queries with '?' to ask AI.       \n");
        printf(" Type 'help' to see built-in commands.    \n");
        printf("==========================================\n\n");
    }

    // REPL Loop (Read-Eval-Print Loop)
    while (1) {
        if (interactive) {
            print_prompt();
            if (read_line_with_autocomplete(line, sizeof(line)) == NULL) {
                break;
            }
        } else {
            // Read line of input
            if (fgets(line, sizeof(line), input) == NULL) {
                break;
            }
        }

        strip_newline(line);

        // Skip empty lines or comments (including shebang '#!') if NOT collecting loop and NOT collecting if
        if (!collecting_loop && !collecting_if && (strlen(line) == 0 || line[0] == '#')) {
            continue;
        }

        // If collecting loop
        if (collecting_loop) {
            char *trimmed = line;
            while (*trimmed == ' ' || *trimmed == '\t') trimmed++;
            
            // Check for done
            if (strcmp(trimmed, "done") == 0) {
                collecting_loop = false;
                
                // Run the loop!
                for (int i = 0; i < loop_items_count; i++) {
                    set_shell_var(loop_var, loop_items[i]);
                    for (int j = 0; j < loop_lines_count; j++) {
                        char *line_copy = strdup(loop_lines[j]);
                        int status = execute_line(line_copy, interactive, &ai_loaded);
                        free(line_copy);
                        
                        if (status == -999) {
                            last_status = EXIT_SUCCESS;
                            // Need to break out of loop execution completely
                            i = loop_items_count;
                            break;
                        }
                    }
                }
                
                // Clean up loop items and lines
                for (int i = 0; i < loop_items_count; i++) {
                    free(loop_items[i]);
                }
                loop_items_count = 0;
                for (int j = 0; j < loop_lines_count; j++) {
                    free(loop_lines[j]);
                }
                loop_lines_count = 0;
                continue;
            }

            // Skip do command on its own line
            if (strcmp(trimmed, "do") == 0) {
                continue;
            }

            // Save line to loop_lines
            if (loop_lines_count < MAX_LOOP_LINES) {
                loop_lines[loop_lines_count++] = strdup(line);
            }
            continue;
        }

        // If collecting conditional block
        if (collecting_if) {
            char *trimmed = line;
            while (*trimmed == ' ' || *trimmed == '\t') trimmed++;

            if (strcmp(trimmed, "fi") == 0) {
                collecting_if = false;

                // Evaluate condition by executing it
                char *expanded_cond = expand_variables(if_condition);
                int cond_status = execute_line(expanded_cond, interactive, &ai_loaded);
                free(expanded_cond);

                // Run corresponding block
                if (cond_status == 0) {
                    for (int j = 0; j < if_lines_count; j++) {
                        char *line_copy = strdup(if_lines[j]);
                        int status = execute_line(line_copy, interactive, &ai_loaded);
                        free(line_copy);
                        if (status == -999) {
                            last_status = EXIT_SUCCESS;
                            break;
                        }
                    }
                } else {
                    for (int j = 0; j < else_lines_count; j++) {
                        char *line_copy = strdup(else_lines[j]);
                        int status = execute_line(line_copy, interactive, &ai_loaded);
                        free(line_copy);
                        if (status == -999) {
                            last_status = EXIT_SUCCESS;
                            break;
                        }
                    }
                }

                // Clean up blocks
                for (int j = 0; j < if_lines_count; j++) {
                    free(if_lines[j]);
                }
                if_lines_count = 0;
                for (int j = 0; j < else_lines_count; j++) {
                    free(else_lines[j]);
                }
                else_lines_count = 0;
                continue;
            }

            if (strcmp(trimmed, "then") == 0) {
                continue;
            }

            if (strcmp(trimmed, "else") == 0) {
                inside_else = true;
                continue;
            }

            // Save line to appropriate block
            if (inside_else) {
                if (else_lines_count < MAX_LOOP_LINES) {
                    else_lines[else_lines_count++] = strdup(line);
                }
            } else {
                if (if_lines_count < MAX_LOOP_LINES) {
                    if_lines[if_lines_count++] = strdup(line);
                }
            }
            continue;
        }

        // Check for loop start (variables inside the 'for' list are expanded first!)
        char *expanded_start = expand_variables(line);
        if (parse_for_loop_start(expanded_start)) {
            free(expanded_start);
            continue;
        }
        free(expanded_start);

        // Check for if statement start (variables inside the condition are expanded first!)
        char *expanded_if_start = expand_variables(line);
        if (parse_if_start(expanded_if_start)) {
            free(expanded_if_start);
            continue;
        }
        free(expanded_if_start);

        // Execute normal command line
        int status = execute_line(line, interactive, &ai_loaded);
        last_status = status;

        if (status == -999) {
            if (interactive) {
                printf("Exiting ishell...\n");
            }
            last_status = EXIT_SUCCESS;
            break;
        }
    }

    if (!interactive) {
        fclose(input);
        
        char log_path[PATH_MAX];
        snprintf(log_path, sizeof(log_path), "%s/ish_script_run.log", get_temp_dir());
        
        if (script_has_failure) {
            FILE *lf = fopen(log_path, "r");
            if (lf != NULL) {
                fseek(lf, 0, SEEK_END);
                long sz = ftell(lf);
                fseek(lf, 0, SEEK_SET);
                char *log_content = malloc(sz + 1);
                if (log_content != NULL) {
                    size_t rb = fread(log_content, 1, sz, lf);
                    log_content[rb] = '\0';
                    
                    printf("\n[IShell Auto-Diagnostics]: Analyzing command failure...\n");
                    if (!ai_loaded) {
                        if (ai_init(NULL)) {
                            ai_loaded = true;
                        }
                    }
                    if (ai_loaded) {
                        ai_query_diagnose(log_content);
                    }
                    free(log_content);
                }
                fclose(lf);
            }
        }
        remove(log_path);
    }

    // Clean up AI model resources if they were loaded
    if (ai_loaded) {
        ai_cleanup();
    }

    // Clean up variables table
    for (int i = 0; i < shell_var_count; i++) {
        free(shell_vars[i].name);
        free(shell_vars[i].value);
    }

    return last_status;
}
