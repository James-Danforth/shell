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
    if (collecting_loop) {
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

static int execute_line(char *line, bool interactive, bool *ai_loaded) {
    strip_newline(line);
    
    if (strlen(line) == 0 || line[0] == '#') {
        return EXIT_SUCCESS;
    }

    // Expand variables first!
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
        free(expanded);
        return EXIT_SUCCESS;
    }

    // Intercept AI queries prefixed with '?' (variables are already expanded!)
    if (trimmed[0] == '?') {
        if (!(*ai_loaded)) {
            if (ai_init(NULL)) {
                *ai_loaded = true;
            } else {
                free(expanded);
                return EXIT_FAILURE;
            }
        }
        ai_query(&trimmed[1]);
        free(expanded);
        return EXIT_SUCCESS;
    }

    int parsed_argc = 0;
    char **parsed_argv = parse_input(trimmed, &parsed_argc);
    int status = EXIT_SUCCESS;

    if (parsed_argv != NULL) {
        status = execute_command(parsed_argv, parsed_argc);
        free_parsed_input(parsed_argv, parsed_argc);
    }
    
    free(expanded);
    return status;
}

static void find_completions(const char *prefix, bool is_first_word) {
    for (int i = 0; i < matches_count; i++) {
        free(matches[i]);
    }
    matches_count = 0;

    if (is_first_word) {
        const char *builtins_list[] = {"cd", "exit", "help", "ls", "query", "head", "cat", "echo"};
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
    (void)old_len;
    printf("\r");
    for (int i = 0; i < 120; i++) putchar(' ');
    printf("\r");
    print_prompt();
    printf("%s", buf);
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
                    redraw_line(buf, len);
                } else if (matches_count > 1) {
                    int common_len = get_common_prefix_len();
                    if (common_len > (int)strlen(prefix)) {
                        size_t start_idx = (last_space == -1) ? 0 : last_space + 1;
                        if (start_idx + common_len < max_len - 2) {
                            strncpy(buf + start_idx, matches[0], common_len);
                            len = start_idx + common_len;
                            buf[len] = '\0';
                        }
                        redraw_line(buf, len);
                    } else {
                        printf("\n");
                        for (int i = 0; i < matches_count; i++) {
                            printf("%s%s  ", matches[i], match_is_dir[i] ? "/" : "");
                        }
                        printf("\n");
                        redraw_line(buf, len);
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

        // Skip empty lines or comments (including shebang '#!') if NOT collecting loop
        if (!collecting_loop && (strlen(line) == 0 || line[0] == '#')) {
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

        // Check for loop start (variables inside the 'for' list are expanded first!)
        char *expanded_start = expand_variables(line);
        if (parse_for_loop_start(expanded_start)) {
            free(expanded_start);
            continue;
        }
        free(expanded_start);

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
