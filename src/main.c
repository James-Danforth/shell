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
#include <sys/ioctl.h>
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

#include <stdbool.h>

enum var_type {
    VAR_SCALAR,
    VAR_ARRAY,
    VAR_DICT
};

struct sub_var {
    char *key;
    char *value;
};

struct shell_var {
    char *name;
    enum var_type type;
    char *value; // For scalar or cached formatted representation of ARRAY/DICT
    struct sub_var *elements; // Dynamic array for ARRAY and DICT
    int element_count;
    int element_capacity;
};

#define MAX_VARS 100
static struct shell_var shell_vars[MAX_VARS];
static int shell_var_count = 0;

struct shell_func {
    char *name;
    char **lines;
    int line_count;
};
#define MAX_FUNCS 50
static struct shell_func shell_funcs[MAX_FUNCS];
static int shell_func_count = 0;

struct shell_alias {
    char *name;
    char *value;
};
#define MAX_ALIASES 100
static struct shell_alias shell_aliases[MAX_ALIASES];
static int shell_alias_count = 0;

void set_shell_alias(const char *name, const char *value) {
    for (int i = 0; i < shell_alias_count; i++) {
        if (strcmp(shell_aliases[i].name, name) == 0) {
            free(shell_aliases[i].value);
            shell_aliases[i].value = strdup(value);
            return;
        }
    }
    if (shell_alias_count < MAX_ALIASES) {
        shell_aliases[shell_alias_count].name = strdup(name);
        shell_aliases[shell_alias_count].value = strdup(value);
        shell_alias_count++;
    }
}

const char *get_shell_alias(const char *name) {
    for (int i = 0; i < shell_alias_count; i++) {
        if (strcmp(shell_aliases[i].name, name) == 0) {
            return shell_aliases[i].value;
        }
    }
    return NULL;
}

void print_shell_aliases(void) {
    for (int i = 0; i < shell_alias_count; i++) {
        printf("alias %s='%s'\n", shell_aliases[i].name, shell_aliases[i].value);
    }
}

void unset_shell_var(const char *name) {
    for (int i = 0; i < shell_var_count; i++) {
        if (strcmp(shell_vars[i].name, name) == 0) {
            free(shell_vars[i].name);
            free(shell_vars[i].value);
            for (int j = 0; j < shell_vars[i].element_count; j++) {
                free(shell_vars[i].elements[j].key);
                free(shell_vars[i].elements[j].value);
            }
            free(shell_vars[i].elements);
            
            for (int j = i + 1; j < shell_var_count; j++) {
                shell_vars[j - 1] = shell_vars[j];
            }
            shell_var_count--;
            return;
        }
    }
}

static char func_name_being_defined[128] = "";
static bool collecting_func = false;
static char *func_lines[MAX_LOOP_LINES];
static int func_lines_count = 0;

static bool collecting_write_file = false;
static char *write_file_path = NULL;
static char *write_file_lines[1000];
static int write_file_lines_count = 0;

// Forward declarations
static char *expand_variables(const char *line);
int execute_line(char *line, bool interactive, bool *ai_loaded);
static char *execute_and_capture(const char *cmd);
static const char *get_temp_dir(void);
static int get_pid(void);
static bool parse_func_start(const char *line, char *func_name_out);

static void set_shell_var_type(const char *name, enum var_type type) {
    for (int i = 0; i < shell_var_count; i++) {
        if (strcmp(shell_vars[i].name, name) == 0) {
            free(shell_vars[i].value);
            shell_vars[i].value = NULL;
            for (int j = 0; j < shell_vars[i].element_count; j++) {
                free(shell_vars[i].elements[j].key);
                free(shell_vars[i].elements[j].value);
            }
            free(shell_vars[i].elements);
            shell_vars[i].elements = NULL;
            shell_vars[i].element_count = 0;
            shell_vars[i].element_capacity = 0;
            shell_vars[i].type = type;
            return;
        }
    }
    if (shell_var_count < MAX_VARS) {
        shell_vars[shell_var_count].name = strdup(name);
        shell_vars[shell_var_count].type = type;
        shell_vars[shell_var_count].value = NULL;
        shell_vars[shell_var_count].elements = NULL;
        shell_vars[shell_var_count].element_count = 0;
        shell_vars[shell_var_count].element_capacity = 0;
        shell_var_count++;
    }
}

static void set_shell_var_element(const char *name, const char *key, const char *value) {
    int var_idx = -1;
    for (int i = 0; i < shell_var_count; i++) {
        if (strcmp(shell_vars[i].name, name) == 0) {
            var_idx = i;
            break;
        }
    }
    if (var_idx == -1) {
        bool is_num = true;
        for (int i = 0; key[i] != '\0'; i++) {
            if (key[i] < '0' || key[i] > '9') is_num = false;
        }
        set_shell_var_type(name, is_num ? VAR_ARRAY : VAR_DICT);
        var_idx = shell_var_count - 1;
    }
    
    struct shell_var *v = &shell_vars[var_idx];
    
    // Invalidate cached value
    free(v->value);
    v->value = NULL;

    for (int j = 0; j < v->element_count; j++) {
        if (strcmp(v->elements[j].key, key) == 0) {
            free(v->elements[j].value);
            v->elements[j].value = strdup(value);
            return;
        }
    }
    
    if (v->element_count >= v->element_capacity) {
        v->element_capacity = v->element_capacity == 0 ? 8 : v->element_capacity * 2;
        v->elements = realloc(v->elements, v->element_capacity * sizeof(struct sub_var));
    }
    v->elements[v->element_count].key = strdup(key);
    v->elements[v->element_count].value = strdup(value);
    v->element_count++;
}

void set_shell_var(const char *name, const char *value) {
    if (strcmp(name, "AI_EDIT") == 0 || strcmp(name, "AI_OUTPUT") == 0 || strcmp(name, "ISH_AUTO_DIAGNOSE") == 0) {
#ifdef _WIN32
        _putenv_s(name, value);
#else
        setenv(name, value, 1);
#endif
    }

    for (int i = 0; i < shell_var_count; i++) {
        if (strcmp(shell_vars[i].name, name) == 0) {
            free(shell_vars[i].value);
            for (int j = 0; j < shell_vars[i].element_count; j++) {
                free(shell_vars[i].elements[j].key);
                free(shell_vars[i].elements[j].value);
            }
            free(shell_vars[i].elements);
            shell_vars[i].elements = NULL;
            shell_vars[i].element_count = 0;
            shell_vars[i].element_capacity = 0;
            shell_vars[i].type = VAR_SCALAR;
            shell_vars[i].value = strdup(value);
            return;
        }
    }
    if (shell_var_count < MAX_VARS) {
        shell_vars[shell_var_count].name = strdup(name);
        shell_vars[shell_var_count].type = VAR_SCALAR;
        shell_vars[shell_var_count].value = strdup(value);
        shell_vars[shell_var_count].elements = NULL;
        shell_vars[shell_var_count].element_count = 0;
        shell_vars[shell_var_count].element_capacity = 0;
        shell_var_count++;
    }
}

static const char *get_shell_var_element(const char *name, const char *key) {
    for (int i = 0; i < shell_var_count; i++) {
        if (strcmp(shell_vars[i].name, name) == 0) {
            if (shell_vars[i].type == VAR_SCALAR) {
                return shell_vars[i].value;
            }
            for (int j = 0; j < shell_vars[i].element_count; j++) {
                if (strcmp(shell_vars[i].elements[j].key, key) == 0) {
                    return shell_vars[i].elements[j].value;
                }
            }
            return ""; // Sparse array/missing key default
        }
    }
    return NULL;
}

static char *format_var_all(struct shell_var *v) {
    if (v->type == VAR_SCALAR) {
        return strdup(v->value ? v->value : "");
    }
    
    size_t cap = 256;
    char *res = malloc(cap);
    res[0] = '\0';
    size_t len = 0;
    
    if (v->type == VAR_ARRAY) {
        // Sort elements numerically by key
        for (int i = 0; i < v->element_count - 1; i++) {
            for (int j = i + 1; j < v->element_count; j++) {
                if (atoi(v->elements[i].key) > atoi(v->elements[j].key)) {
                    struct sub_var tmp = v->elements[i];
                    v->elements[i] = v->elements[j];
                    v->elements[j] = tmp;
                }
            }
        }
        
        for (int i = 0; i < v->element_count; i++) {
            size_t val_len = strlen(v->elements[i].value);
            if (len + val_len + 2 >= cap) {
                cap = len + val_len + 256;
                res = realloc(res, cap);
            }
            if (len > 0) {
                res[len++] = ' ';
            }
            strcpy(res + len, v->elements[i].value);
            len += val_len;
        }
    } else if (v->type == VAR_DICT) {
        for (int i = 0; i < v->element_count; i++) {
            size_t pair_len = strlen(v->elements[i].key) + 1 + strlen(v->elements[i].value);
            if (len + pair_len + 2 >= cap) {
                cap = len + pair_len + 256;
                res = realloc(res, cap);
            }
            if (len > 0) {
                res[len++] = ' ';
            }
            sprintf(res + len, "%s=%s", v->elements[i].key, v->elements[i].value);
            len += pair_len;
        }
    }
    res[len] = '\0';
    return res;
}

const char *get_shell_var(const char *name) {
    for (int i = 0; i < shell_var_count; i++) {
        if (strcmp(shell_vars[i].name, name) == 0) {
            if (shell_vars[i].type == VAR_SCALAR) {
                return shell_vars[i].value;
            }
            free(shell_vars[i].value);
            shell_vars[i].value = format_var_all(&shell_vars[i]);
            return shell_vars[i].value;
        }
    }
    return getenv(name);
}

static void parse_array_literal(const char *name, const char *rhs) {
    set_shell_var_type(name, VAR_ARRAY);
    const char *p = rhs;
    while (*p == ' ' || *p == '\t' || *p == '[') p++;
    int index = 0;
    while (*p != '\0' && *p != ']') {
        while (*p == ' ' || *p == '\t' || *p == ',') p++;
        if (*p == ']' || *p == '\0') break;
        char val_buf[4096];
        int val_len = 0;
        bool in_q = false;
        char q_char = '\0';
        while (*p != '\0') {
            if (!in_q && (*p == '"' || *p == '\'')) {
                in_q = true;
                q_char = *p;
                p++;
                continue;
            }
            if (in_q && *p == q_char) {
                in_q = false;
                p++;
                break;
            }
            if (!in_q && (*p == ',' || *p == ']')) {
                break;
            }
            if (val_len < sizeof(val_buf) - 1) {
                val_buf[val_len++] = *p;
            }
            p++;
        }
        val_buf[val_len] = '\0';
        
        char *trimmed_val = val_buf;
        while (*trimmed_val == ' ' || *trimmed_val == '\t') trimmed_val++;
        int tv_len = (int)strlen(trimmed_val);
        while (tv_len > 0 && (trimmed_val[tv_len - 1] == ' ' || trimmed_val[tv_len - 1] == '\t')) {
            trimmed_val[--tv_len] = '\0';
        }
        
        char idx_str[16];
        snprintf(idx_str, sizeof(idx_str), "%d", index++);
        set_shell_var_element(name, idx_str, trimmed_val);
        while (*p == ' ' || *p == '\t') p++;
        if (*p == ',') p++;
    }
}

static void parse_dict_literal(const char *name, const char *rhs) {
    set_shell_var_type(name, VAR_DICT);
    const char *p = rhs;
    while (*p == ' ' || *p == '\t' || *p == '{') p++;
    while (*p != '\0' && *p != '}') {
        while (*p == ' ' || *p == '\t' || *p == ',') p++;
        if (*p == '}' || *p == '\0') break;
        
        char key_buf[256];
        int key_len = 0;
        bool in_q = false;
        char q_char = '\0';
        while (*p != '\0') {
            if (!in_q && (*p == '"' || *p == '\'')) {
                in_q = true;
                q_char = *p;
                p++;
                continue;
            }
            if (in_q && *p == q_char) {
                in_q = false;
                p++;
                break;
            }
            if (!in_q && *p == ':') {
                break;
            }
            if (key_len < sizeof(key_buf) - 1) {
                key_buf[key_len++] = *p;
            }
            p++;
        }
        key_buf[key_len] = '\0';
        
        while (*p == ' ' || *p == '\t') p++;
        if (*p == ':') p++;
        while (*p == ' ' || *p == '\t') p++;
        
        char val_buf[4096];
        int val_len = 0;
        in_q = false;
        q_char = '\0';
        while (*p != '\0') {
            if (!in_q && (*p == '"' || *p == '\'')) {
                in_q = true;
                q_char = *p;
                p++;
                continue;
            }
            if (in_q && *p == q_char) {
                in_q = false;
                p++;
                break;
            }
            if (!in_q && (*p == ',' || *p == '}')) {
                break;
            }
            if (val_len < sizeof(val_buf) - 1) {
                val_buf[val_len++] = *p;
            }
            p++;
        }
        val_buf[val_len] = '\0';
        
        char *trimmed_key = key_buf;
        while (*trimmed_key == ' ' || *trimmed_key == '\t') trimmed_key++;
        int tk_len = (int)strlen(trimmed_key);
        while (tk_len > 0 && (trimmed_key[tk_len - 1] == ' ' || trimmed_key[tk_len - 1] == '\t')) {
            trimmed_key[--tk_len] = '\0';
        }
        
        char *trimmed_val = val_buf;
        while (*trimmed_val == ' ' || *trimmed_val == '\t') trimmed_val++;
        int tv_len = (int)strlen(trimmed_val);
        while (tv_len > 0 && (trimmed_val[tv_len - 1] == ' ' || trimmed_val[tv_len - 1] == '\t')) {
            trimmed_val[--tv_len] = '\0';
        }
        
        set_shell_var_element(name, trimmed_key, trimmed_val);
        while (*p == ' ' || *p == '\t') p++;
        if (*p == ',') p++;
    }
}

static bool parse_lhs(const char *lhs_raw, char *var_name_out, char *key_out) {
    const char *p = lhs_raw;
    while (*p == ' ' || *p == '\t') p++;
    int var_len = 0;
    if (!((*p >= 'a' && *p <= 'z') || (*p >= 'A' && *p <= 'Z') || *p == '_')) {
        return false;
    }
    while ((*p >= 'a' && *p <= 'z') || (*p >= 'A' && *p <= 'Z') || (*p >= '0' && *p <= '9') || *p == '_') {
        if (var_len < 127) {
            var_name_out[var_len++] = *p;
        }
        p++;
    }
    var_name_out[var_len] = '\0';
    
    while (*p == ' ' || *p == '\t') p++;
    if (*p == '[') {
        p++;
        while (*p == ' ' || *p == '\t') p++;
        int key_len = 0;
        bool in_q = false;
        char q_char = '\0';
        while (*p != '\0') {
            if (!in_q && (*p == '"' || *p == '\'')) {
                in_q = true;
                q_char = *p;
                p++;
                continue;
            }
            if (in_q && *p == q_char) {
                in_q = false;
                p++;
                continue;
            }
            if (!in_q && *p == ']') {
                break;
            }
            if (key_len < 127) {
                key_out[key_len++] = *p;
            }
            p++;
        }
        key_out[key_len] = '\0';
        if (*p != ']') return false;
        p++;
    } else {
        key_out[0] = '\0';
    }
    while (*p == ' ' || *p == '\t') p++;
    return (*p == '\0');
}

static void handle_variable_assignment(const char *lhs, const char *rhs) {
    char var_name[128];
    char key_name[128];
    if (!parse_lhs(lhs, var_name, key_name)) {
        return;
    }
    
    const char *start = rhs;
    while (*start == ' ' || *start == '\t') start++;
    size_t len = strlen(start);
    while (len > 0 && (start[len - 1] == ' ' || start[len - 1] == '\t' || start[len - 1] == '\r' || start[len - 1] == '\n')) {
        len--;
    }
    
    char *val = malloc(len + 1);
    strncpy(val, start, len);
    val[len] = '\0';
    
    if (val[0] == '[') {
        parse_array_literal(var_name, val);
    } else if (val[0] == '{') {
        parse_dict_literal(var_name, val);
    } else {
        if (len >= 2 && ((val[0] == '"' && val[len - 1] == '"') || (val[0] == '\'' && val[len - 1] == '\''))) {
            memmove(val, val + 1, len - 2);
            val[len - 2] = '\0';
        }
        char *expanded = expand_variables(val);
        if (key_name[0] != '\0') {
            char *expanded_key = expand_variables(key_name);
            set_shell_var_element(var_name, expanded_key, expanded);
            free(expanded_key);
        } else {
            set_shell_var(var_name, expanded);
        }
        free(expanded);
    }
    free(val);
}

static void set_shell_func(const char *name, char **lines, int line_count) {
    for (int i = 0; i < shell_func_count; i++) {
        if (strcmp(shell_funcs[i].name, name) == 0) {
            for (int j = 0; j < shell_funcs[i].line_count; j++) {
                free(shell_funcs[i].lines[j]);
            }
            free(shell_funcs[i].lines);
            shell_funcs[i].lines = malloc(line_count * sizeof(char *));
            for (int j = 0; j < line_count; j++) {
                shell_funcs[i].lines[j] = strdup(lines[j]);
            }
            shell_funcs[i].line_count = line_count;
            return;
        }
    }
    if (shell_func_count < MAX_FUNCS) {
        shell_funcs[shell_func_count].name = strdup(name);
        shell_funcs[shell_func_count].lines = malloc(line_count * sizeof(char *));
        for (int j = 0; j < line_count; j++) {
            shell_funcs[shell_func_count].lines[j] = strdup(lines[j]);
        }
        shell_funcs[shell_func_count].line_count = line_count;
        shell_func_count++;
    }
}

static struct shell_func *get_shell_func(const char *name) {
    for (int i = 0; i < shell_func_count; i++) {
        if (strcmp(shell_funcs[i].name, name) == 0) {
            return &shell_funcs[i];
        }
    }
    return NULL;
}

static bool is_shell_func(const char *name) {
    return get_shell_func(name) != NULL;
}

static bool parse_func_start(const char *line, char *func_name_out) {
    const char *p = line;
    while (*p == ' ' || *p == '\t') p++;
    int len = 0;
    while ((*p >= 'a' && *p <= 'z') || (*p >= 'A' && *p <= 'Z') || (*p >= '0' && *p <= '9') || *p == '_') {
        if (len < 127) {
            func_name_out[len++] = *p;
        }
        p++;
    }
    func_name_out[len] = '\0';
    if (len == 0) return false;
    
    while (*p == ' ' || *p == '\t') p++;
    if (*p != '(') return false;
    p++;
    while (*p == ' ' || *p == '\t') p++;
    if (*p != ')') return false;
    p++;
    
    while (*p == ' ' || *p == '\t') p++;
    if (*p == '{') {
        return true;
    }
    if (*p == '\0') {
        return true;
    }
    return false;
}

static char *execute_and_capture(const char *cmd) {
    char saved_cwd[PATH_MAX] = "";
    if (getcwd(saved_cwd, sizeof(saved_cwd)) == NULL) {
        saved_cwd[0] = '\0';
    }

    char out_path[PATH_MAX];
    snprintf(out_path, sizeof(out_path), "%s/ish_sub_%d.txt", get_temp_dir(), get_pid());
    
    int saved_stdout = dup(1);
    FILE *outf = fopen(out_path, "w");
    if (outf != NULL) {
        dup2(fileno(outf), 1);
        fclose(outf);
    }
    
    char *cmd_copy = strdup(cmd);
    bool sub_ai_loaded = false;
    execute_line(cmd_copy, false, &sub_ai_loaded);
    free(cmd_copy);
    
    if (saved_stdout != -1) {
        dup2(saved_stdout, 1);
        close(saved_stdout);
    }

    if (strlen(saved_cwd) > 0) {
        #ifdef _WIN32
        SetCurrentDirectoryA(saved_cwd);
        #else
        (void)chdir(saved_cwd);
        #endif
    }
    
    char *captured = NULL;
    FILE *readf = fopen(out_path, "r");
    if (readf != NULL) {
        fseek(readf, 0, SEEK_END);
        long sz = ftell(readf);
        fseek(readf, 0, SEEK_SET);
        captured = malloc(sz + 1);
        if (captured) {
            size_t rb = fread(captured, 1, sz, readf);
            captured[rb] = '\0';
        }
        fclose(readf);
    }
    remove(out_path);
    
    if (captured) {
        size_t len = strlen(captured);
        while (len > 0 && (captured[len - 1] == '\n' || captured[len - 1] == '\r')) {
            captured[--len] = '\0';
        }
    } else {
        captured = strdup("");
    }
    return captured;
}

static char *expand_variables(const char *line) {
    size_t capacity = strlen(line) * 2 + 256;
    char *result = malloc(capacity);
    if (!result) return NULL;
    size_t dst = 0;

    bool in_single_quote = false;
    bool in_double_quote = false;

    for (size_t src = 0; line[src] != '\0'; ) {
        if (line[src] == '"' && !in_single_quote) {
            in_double_quote = !in_double_quote;
            if (dst >= capacity - 1) {
                capacity *= 2;
                result = realloc(result, capacity);
            }
            result[dst++] = line[src++];
            continue;
        }
        if (line[src] == '\'' && !in_double_quote) {
            in_single_quote = !in_single_quote;
            if (dst >= capacity - 1) {
                capacity *= 2;
                result = realloc(result, capacity);
            }
            result[dst++] = line[src++];
            continue;
        }

        if (line[src] == '\\' && line[src + 1] == '$') {
            src++; // skip backslash
            if (dst >= capacity - 1) {
                capacity *= 2;
                result = realloc(result, capacity);
            }
            result[dst++] = line[src++];
            continue;
        }

        if (!in_single_quote && line[src] == '$' && line[src + 1] == '(') {
            src += 2;
            int start_idx = src;
            int depth = 1;
            while (line[src] != '\0') {
                if (line[src] == '(') depth++;
                else if (line[src] == ')') {
                    depth--;
                    if (depth == 0) {
                        break;
                    }
                }
                src++;
            }
            int cmd_len = src - start_idx;
            char *cmd = malloc(cmd_len + 1);
            strncpy(cmd, line + start_idx, cmd_len);
            cmd[cmd_len] = '\0';
            if (line[src] == ')') {
                src++;
            }
            
            char *captured = execute_and_capture(cmd);
            free(cmd);
            if (captured) {
                size_t cap_len = strlen(captured);
                if (dst + cap_len >= capacity - 1) {
                    capacity = dst + cap_len + 256;
                    result = realloc(result, capacity);
                }
                strcpy(result + dst, captured);
                dst += cap_len;
                free(captured);
            }
        } else if (!in_single_quote && line[src] == '$') {
            src++;
            bool braces = false;
            if (line[src] == '{') {
                braces = true;
                src++;
            }

            char var_name[128];
            size_t name_len = 0;
            if (line[src] == '?' || line[src] == '#') {
                var_name[name_len++] = line[src++];
                if (braces && line[src] == '}') {
                    src++;
                }
            } else {
                while (line[src] != '\0' && name_len < sizeof(var_name) - 1) {
                    char c = line[src];
                    if (braces) {
                        if (c == '}') {
                            src++;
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
            }
            var_name[name_len] = '\0';

            char key_buf[128] = "";
            bool has_key = false;
            if (line[src] == '[') {
                src++;
                int key_len = 0;
                bool in_q = false;
                char q_char = '\0';
                while (line[src] != '\0' && key_len < sizeof(key_buf) - 1) {
                    char c = line[src];
                    if (!in_q && (c == '"' || c == '\'')) {
                        in_q = true;
                        q_char = c;
                        src++;
                        continue;
                    }
                    if (in_q && c == q_char) {
                        in_q = false;
                        src++;
                        continue;
                    }
                    if (!in_q && c == ']') {
                        src++;
                        has_key = true;
                        break;
                    }
                    key_buf[key_len++] = c;
                    src++;
                }
                key_buf[key_len] = '\0';
            }

            char *expanded_key = NULL;
            if (has_key) {
                expanded_key = expand_variables(key_buf);
            }

            const char *val = NULL;
            char *allocated_val = NULL;
            if (has_key && expanded_key) {
                val = get_shell_var_element(var_name, expanded_key);
            } else {
                for (int i = 0; i < shell_var_count; i++) {
                    if (strcmp(shell_vars[i].name, var_name) == 0) {
                        allocated_val = format_var_all(&shell_vars[i]);
                        val = allocated_val;
                        break;
                    }
                }
                if (!val) {
                    val = getenv(var_name);
                }
            }

            if (val != NULL) {
                size_t val_len = strlen(val);
                if (dst + val_len >= capacity - 1) {
                    capacity = dst + val_len + 256;
                    result = realloc(result, capacity);
                }
                strcpy(result + dst, val);
                dst += val_len;
            }
            if (allocated_val) {
                free(allocated_val);
            }
            if (expanded_key) {
                free(expanded_key);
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

static int execute_shell_func(const char *name, char **argv, int argc, bool interactive, bool *ai_loaded) {
    struct shell_func *f = get_shell_func(name);
    if (!f) return EXIT_FAILURE;
    
    int old_argc = 0;
    const char *old_argc_val = get_shell_var("#");
    if (old_argc_val) {
        old_argc = atoi(old_argc_val);
    }
    char *old_args[100];
    for (int i = 1; i <= old_argc && i < 100; i++) {
        char name_buf[16];
        snprintf(name_buf, sizeof(name_buf), "%d", i);
        const char *val = get_shell_var(name_buf);
        old_args[i] = val ? strdup(val) : NULL;
    }
    
    char num_buf[16];
    snprintf(num_buf, sizeof(num_buf), "%d", argc - 1);
    set_shell_var("#", num_buf);
    for (int i = 1; i < argc && i < 100; i++) {
        snprintf(num_buf, sizeof(num_buf), "%d", i);
        set_shell_var(num_buf, argv[i]);
    }
    for (int i = argc; i <= old_argc && i < 100; i++) {
        snprintf(num_buf, sizeof(num_buf), "%d", i);
        set_shell_var(num_buf, "");
    }
    
    int status = EXIT_SUCCESS;
    for (int j = 0; j < f->line_count; j++) {
        char *line_copy = strdup(f->lines[j]);
        status = execute_line(line_copy, interactive, ai_loaded);
        free(line_copy);
        if (status == -999) {
            break;
        }
    }
    
    snprintf(num_buf, sizeof(num_buf), "%d", old_argc);
    set_shell_var("#", num_buf);
    for (int i = 1; i <= old_argc && i < 100; i++) {
        snprintf(num_buf, sizeof(num_buf), "%d", i);
        if (old_args[i]) {
            set_shell_var(num_buf, old_args[i]);
            free(old_args[i]);
        } else {
            set_shell_var(num_buf, "");
        }
    }
    for (int i = old_argc + 1; i < argc && i < 100; i++) {
        snprintf(num_buf, sizeof(num_buf), "%d", i);
        set_shell_var(num_buf, "");
    }
    
    return status;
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
    bool in_ai_query = false;
    
    for (size_t i = 0; i < len; i++) {
        char c = line[i];
        if (c == '?' && !in_double_quote && !in_single_quote) {
            bool at_segment_start = true;
            for (size_t k = 0; k < curr_idx; k++) {
                if (current[k] != ' ' && current[k] != '\t') {
                    at_segment_start = false;
                    break;
                }
            }
            if (at_segment_start) {
                in_ai_query = true;
            }
        }
        
        if (c == '"' && !in_single_quote && !in_ai_query) {
            in_double_quote = !in_double_quote;
            current[curr_idx++] = c;
        } else if (c == '\'' && !in_double_quote && !in_ai_query) {
            in_single_quote = !in_single_quote;
            current[curr_idx++] = c;
        } else if (c == '|' && !in_double_quote && !in_single_quote && !in_ai_query) {
            current[curr_idx] = '\0';
            segments[*count] = strdup(current);
            (*count)++;
            curr_idx = 0;
            in_ai_query = false;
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

static char *expand_alias(const char *segment) {
    const char *p = segment;
    while (*p == ' ' || *p == '\t') p++;
    if (*p == '\0') return NULL;
    
    size_t len = 0;
    while (p[len] != '\0' && p[len] != ' ' && p[len] != '\t' && p[len] != '=' && p[len] != '(' && p[len] != ')') {
        len++;
    }
    if (len == 0) return NULL;
    
    char *first_word = malloc(len + 1);
    if (!first_word) return NULL;
    strncpy(first_word, p, len);
    first_word[len] = '\0';
    
    const char *alias_val = get_shell_alias(first_word);
    free(first_word);
    
    if (alias_val != NULL) {
        size_t alias_len = strlen(alias_val);
        size_t rest_len = strlen(p + len);
        char *expanded = malloc(alias_len + rest_len + (p - segment) + 1);
        if (expanded != NULL) {
            size_t leading_spaces = p - segment;
            strncpy(expanded, segment, leading_spaces);
            strcpy(expanded + leading_spaces, alias_val);
            strcat(expanded, p + len);
            return expanded;
        }
    }
    return NULL;
}

static int run_pipe_segment(const char *segment, const char *in_file, const char *out_file, bool interactive, bool *ai_loaded) {
    char *expanded_seg = expand_alias(segment);
    const char *actual_segment = expanded_seg ? expanded_seg : segment;

    int saved_stdin = -1;
    int saved_stdout = -1;
    int saved_stderr = -1;

    const char *trimmed = actual_segment;
    while (*trimmed == ' ' || *trimmed == '\t') trimmed++;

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
    
    bool capture_stdout = (out_file == NULL && trimmed[0] != '?');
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

    bool capture_stderr = (trimmed[0] != '?');
    if (capture_stderr) {
        saved_stderr = dup(2);
        FILE *f = fopen(stderr_path, "w");
        if (f != NULL) {
            dup2(fileno(f), 2);
            fclose(f);
        }
    }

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
            char *redir_out = NULL;
            bool append_out = false;
            char *redir_in = NULL;
            
            int new_argc = 0;
            char **new_argv = malloc((parsed_argc + 1) * sizeof(char *));
            
            for (int i = 0; i < parsed_argc; i++) {
                if (strcmp(parsed_argv[i], ">") == 0) {
                    if (i + 1 < parsed_argc) {
                        redir_out = parsed_argv[i + 1];
                        append_out = false;
                        i++;
                    }
                } else if (strcmp(parsed_argv[i], ">>") == 0) {
                    if (i + 1 < parsed_argc) {
                        redir_out = parsed_argv[i + 1];
                        append_out = true;
                        i++;
                    }
                } else if (strcmp(parsed_argv[i], "<") == 0) {
                    if (i + 1 < parsed_argc) {
                        redir_in = parsed_argv[i + 1];
                        i++;
                    }
                } else {
                    new_argv[new_argc++] = parsed_argv[i];
                }
            }
            new_argv[new_argc] = NULL;

            int original_stdin = -1;
            int original_stdout = -1;
            FILE *file_in = NULL;
            FILE *file_out = NULL;

            if (redir_in != NULL) {
                original_stdin = dup(0);
                file_in = fopen(redir_in, "r");
                if (file_in != NULL) {
                    dup2(fileno(file_in), 0);
                } else {
                    perror("ishell: open input file failed");
                    status = EXIT_FAILURE;
                }
            }

            if (status != EXIT_FAILURE && redir_out != NULL) {
                original_stdout = dup(1);
                file_out = fopen(redir_out, append_out ? "a" : "w");
                if (file_out != NULL) {
                    dup2(fileno(file_out), 1);
                } else {
                    perror("ishell: open output file failed");
                    status = EXIT_FAILURE;
                }
            }

            if (status != EXIT_FAILURE && new_argc > 0) {
                if (is_shell_func(new_argv[0])) {
                    status = execute_shell_func(new_argv[0], new_argv, new_argc, interactive, ai_loaded);
                } else {
                    status = execute_command(new_argv, new_argc);
                }
            }

            if (file_in != NULL) {
                fclose(file_in);
                if (original_stdin != -1) {
                    dup2(original_stdin, 0);
                    close(original_stdin);
                }
            }

            if (file_out != NULL) {
                fclose(file_out);
                if (original_stdout != -1) {
                    dup2(original_stdout, 1);
                    close(original_stdout);
                }
            }

            free(new_argv);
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

    {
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

        if (!interactive) {
            append_to_run_log(trimmed, status, stdin_log, stdout_log, stderr_log);
            if (status != 0 && status != -999) {
                script_has_failure = true;
            }
        }
        
        append_to_session_log(trimmed, status, stdout_log, stderr_log);

        free(stdin_log);
        free(stdout_log);
        free(stderr_log);

        if (interactive && status != 0 && status != -999) {
            status = handle_command_failure(trimmed, status);
        }
    }
    
    if (expanded_seg) free(expanded_seg);
    return status;
}

static void backup_shell_vars(struct shell_var *backup, int *count) {
    *count = shell_var_count;
    for (int i = 0; i < shell_var_count; i++) {
        backup[i].name = strdup(shell_vars[i].name);
        backup[i].type = shell_vars[i].type;
        if (shell_vars[i].value) {
            backup[i].value = strdup(shell_vars[i].value);
        } else {
            backup[i].value = NULL;
        }
        backup[i].element_count = shell_vars[i].element_count;
        backup[i].element_capacity = shell_vars[i].element_count;
        if (shell_vars[i].element_count > 0) {
            backup[i].elements = malloc(shell_vars[i].element_count * sizeof(struct sub_var));
            for (int j = 0; j < shell_vars[i].element_count; j++) {
                backup[i].elements[j].key = strdup(shell_vars[i].elements[j].key);
                backup[i].elements[j].value = strdup(shell_vars[i].elements[j].value);
            }
        } else {
            backup[i].elements = NULL;
        }
    }
}

static void restore_shell_vars(struct shell_var *backup, int count) {
    for (int i = 0; i < shell_var_count; i++) {
        free(shell_vars[i].name);
        free(shell_vars[i].value);
        for (int j = 0; j < shell_vars[i].element_count; j++) {
            free(shell_vars[i].elements[j].key);
            free(shell_vars[i].elements[j].value);
        }
        free(shell_vars[i].elements);
    }
    shell_var_count = count;
    for (int i = 0; i < count; i++) {
        shell_vars[i] = backup[i];
    }
}

static int execute_subshell(const char *subshell_content, bool interactive, bool *ai_loaded) {
    char saved_cwd[PATH_MAX] = "";
    if (getcwd(saved_cwd, sizeof(saved_cwd)) == NULL) {
        saved_cwd[0] = '\0';
    }
    
    struct shell_var backup_vars[MAX_VARS];
    int backup_count = 0;
    backup_shell_vars(backup_vars, &backup_count);
    
    int status = EXIT_SUCCESS;
    char *content_copy = strdup(subshell_content);
    status = execute_line(content_copy, interactive, ai_loaded);
    free(content_copy);
    
    if (strlen(saved_cwd) > 0) {
        #ifdef _WIN32
        SetCurrentDirectoryA(saved_cwd);
        #else
        (void)chdir(saved_cwd);
        #endif
    }
    restore_shell_vars(backup_vars, backup_count);
    
    return status;
}

static char **split_chain(const char *line, int *count, int *ops) {
    char **segments = malloc(sizeof(char *) * 64);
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
        } else if (!in_double_quote && !in_single_quote) {
            if (c == '&' && i + 1 < len && line[i + 1] == '&') {
                current[curr_idx] = '\0';
                segments[*count] = strdup(current);
                ops[*count] = 1; // &&
                (*count)++;
                curr_idx = 0;
                i++; // skip second &
            } else if (c == '|' && i + 1 < len && line[i + 1] == '|') {
                current[curr_idx] = '\0';
                segments[*count] = strdup(current);
                ops[*count] = 2; // ||
                (*count)++;
                curr_idx = 0;
                i++; // skip second |
            } else if (c == ';') {
                current[curr_idx] = '\0';
                segments[*count] = strdup(current);
                ops[*count] = 3; // ;
                (*count)++;
                curr_idx = 0;
            } else {
                current[curr_idx++] = c;
            }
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

int execute_line(char *line, bool interactive, bool *ai_loaded) {
    if (line == NULL) return EXIT_SUCCESS;

    if (strchr(line, '\n') != NULL) {
        int status = EXIT_SUCCESS;
        char *start = line;
        char *newline;
        while ((newline = strchr(start, '\n')) != NULL) {
            *newline = '\0';
            status = execute_line(start, interactive, ai_loaded);
            if (status == -999) {
                break;
            }
            start = newline + 1;
        }
        if (status != -999 && *start != '\0') {
            status = execute_line(start, interactive, ai_loaded);
        }
        return status;
    }

    if (collecting_write_file) {
        char *trimmed = line;
        while (*trimmed == ' ' || *trimmed == '\t') trimmed++;
        
        size_t line_len = strlen(line);
        if (line_len > 0 && line[line_len - 1] == '\r') {
            line[line_len - 1] = '\0';
        }
        
        trimmed = line;
        while (*trimmed == ' ' || *trimmed == '\t') trimmed++;
        if (strcmp(trimmed, "write_file_end") == 0) {
            collecting_write_file = false;
            FILE *f = fopen(write_file_path, "w");
            if (f != NULL) {
                for (int i = 0; i < write_file_lines_count; i++) {
                    fputs(write_file_lines[i], f);
                    fputs("\n", f);
                    free(write_file_lines[i]);
                }
                fclose(f);
                printf("[ishell] Successfully wrote file '%s'\n", write_file_path);
            } else {
                fprintf(stderr, "write_file: failed to open file '%s' for writing\n", write_file_path);
                for (int i = 0; i < write_file_lines_count; i++) {
                    free(write_file_lines[i]);
                }
            }
            free(write_file_path);
            write_file_path = NULL;
            write_file_lines_count = 0;
            return EXIT_SUCCESS;
        }
        if (write_file_lines_count < 1000) {
            write_file_lines[write_file_lines_count++] = strdup(line);
        }
        return EXIT_SUCCESS;
    }

    char *trimmed_write = line;
    while (*trimmed_write == ' ' || *trimmed_write == '\t') trimmed_write++;
    if (strncmp(trimmed_write, "write_file ", 11) == 0) {
        collecting_write_file = true;
        write_file_path = strdup(trimmed_write + 11);
        char *p_end = write_file_path + strlen(write_file_path) - 1;
        while (p_end >= write_file_path && (*p_end == ' ' || *p_end == '\t' || *p_end == '\r' || *p_end == '\n')) {
            *p_end = '\0';
            p_end--;
        }
        write_file_lines_count = 0;
        return EXIT_SUCCESS;
    }

    strip_newline(line);
    
    if (strlen(line) == 0 || line[0] == '#') {
        return EXIT_SUCCESS;
    }

    char *trimmed_pre = line;
    while (*trimmed_pre == ' ' || *trimmed_pre == '\t') trimmed_pre++;

    // AI Query triggers
    if (trimmed_pre[0] == '?') {
        char *prompt = NULL;
        char *post_cmd = NULL;

        // Check for ?? bookends
        if (strncmp(trimmed_pre, "??", 2) == 0) {
            char *closing = strstr(trimmed_pre + 2, "??");
            if (closing != NULL) {
                size_t p_len = closing - (trimmed_pre + 2);
                prompt = malloc(p_len + 1);
                strncpy(prompt, trimmed_pre + 2, p_len);
                prompt[p_len] = '\0';
                
                post_cmd = strdup(closing + 2);
            }
        }

        if (prompt == NULL) {
            if (strncmp(trimmed_pre, "??", 2) == 0) {
                prompt = strdup(trimmed_pre + 2);
            } else {
                prompt = strdup(trimmed_pre + 1);
            }
        }

        if (!(*ai_loaded)) {
            if (ai_init(NULL)) {
                *ai_loaded = true;
            } else {
                free(prompt);
                free(post_cmd);
                return EXIT_FAILURE;
            }
        }

        ai_query(prompt);
        free(prompt);

        int status = EXIT_SUCCESS;
        if (post_cmd != NULL) {
            char *trimmed_post = post_cmd;
            while (*trimmed_post == ' ' || *trimmed_post == '\t') trimmed_post++;
            if (strlen(trimmed_post) > 0) {
                status = execute_line(trimmed_post, interactive, ai_loaded);
            }
            free(post_cmd);
        }
        return status;
    }

    size_t len_pre = strlen(trimmed_pre);
    if (len_pre >= 2 && trimmed_pre[0] == '(' && trimmed_pre[len_pre - 1] == ')') {
        char *sub_content = malloc(len_pre - 1);
        strncpy(sub_content, trimmed_pre + 1, len_pre - 2);
        sub_content[len_pre - 2] = '\0';
        
        int status = execute_subshell(sub_content, interactive, ai_loaded);
        free(sub_content);
        return status;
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

    int chain_count = 0;
    int ops[64];
    char **chain_segs = split_chain(trimmed, &chain_count, ops);
    if (chain_count > 1) {
        int last_status = EXIT_SUCCESS;
        for (int i = 0; i < chain_count; i++) {
            char *seg = chain_segs[i];
            while (*seg == ' ' || *seg == '\t') seg++;
            size_t seg_len = strlen(seg);
            while (seg_len > 0 && (seg[seg_len - 1] == ' ' || seg[seg_len - 1] == '\t')) {
                seg[--seg_len] = '\0';
            }
            
            if (strlen(seg) == 0) {
                continue;
            }

            if (i > 0) {
                int prev_op = ops[i - 1];
                if (prev_op == 1 && last_status != 0) {
                    continue;
                }
                if (prev_op == 2 && last_status == 0) {
                    continue;
                }
            }

            last_status = execute_line(seg, interactive, ai_loaded);
            if (last_status == -999) {
                break;
            }
        }

        for (int i = 0; i < chain_count; i++) {
            free(chain_segs[i]);
        }
        free(chain_segs);
        free(expanded);
        return last_status;
    }

    for (int i = 0; i < chain_count; i++) {
        free(chain_segs[i]);
    }
    free(chain_segs);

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
        char status_str[16];
        snprintf(status_str, sizeof(status_str), "%d", status);
        set_shell_var("?", status_str);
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
        *eq = '\0';
        char var_name[128];
        char key_name[128];
        if (parse_lhs(trimmed, var_name, key_name)) {
            is_assignment = true;
        }
        *eq = '=';
    }

    if (is_assignment) {
        *eq = '\0';
        handle_variable_assignment(trimmed, eq + 1);
        if (!interactive) {
            char assignment_msg[MAX_LINE];
            snprintf(assignment_msg, sizeof(assignment_msg), "Variable Assignment: %s = %s", trimmed, eq + 1);
            append_to_run_log(assignment_msg, 0, NULL, NULL, NULL);
        }
        append_to_session_log(trimmed, 0, NULL, NULL);
        set_shell_var("?", "0");
        free(expanded);
        return EXIT_SUCCESS;
    }

    int status = run_pipe_segment(trimmed, NULL, NULL, interactive, ai_loaded);
    char status_str[16];
    snprintf(status_str, sizeof(status_str), "%d", status);
    set_shell_var("?", status_str);
    free(expanded);
    return status;
}

static void find_completions(const char *prefix, bool is_first_word) {
    for (int i = 0; i < matches_count; i++) {
        free(matches[i]);
    }
    matches_count = 0;

    if (is_first_word) {
        const char *builtins_list[] = {"cd", "exit", "help", "ls", "query", "head", "cat", "echo", "clear", "mv", "rm", "alias", "unset", "vish"};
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

    char dir_path[PATH_MAX] = "";
    const char *file_prefix = prefix;
    const char *last_slash = strrchr(prefix, '/');
    const char *last_backslash = strrchr(prefix, '\\');
    const char *slash = (last_slash > last_backslash) ? last_slash : last_backslash;

    if (slash != NULL) {
        size_t dir_len = slash - prefix + 1;
        strncpy(dir_path, prefix, dir_len);
        dir_path[dir_len] = '\0';
        file_prefix = slash + 1;
    }

    #ifdef _WIN32
    char search_pattern[PATH_MAX];
    if (strlen(dir_path) > 0) {
        snprintf(search_pattern, sizeof(search_pattern), "%s*", dir_path);
    } else {
        strcpy(search_pattern, "*");
    }

    WIN32_FIND_DATAA findData;
    HANDLE hFind = FindFirstFileA(search_pattern, &findData);
    if (hFind != INVALID_HANDLE_VALUE) {
        do {
            if (strcmp(findData.cFileName, ".") == 0 || strcmp(findData.cFileName, "..") == 0) {
                continue;
            }
            if (strncmp(findData.cFileName, file_prefix, strlen(file_prefix)) == 0) {
                if (matches_count < MAX_MATCHES) {
                    char full_match[PATH_MAX];
                    snprintf(full_match, sizeof(full_match), "%s%s", dir_path, findData.cFileName);
                    matches[matches_count] = strdup(full_match);
                    match_is_dir[matches_count] = (findData.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) ? true : false;
                    matches_count++;
                }
            }
        } while (FindNextFileA(hFind, &findData));
        FindClose(hFind);
    }
    #else
    const char *open_path = (strlen(dir_path) > 0) ? dir_path : ".";
    char clean_open_path[PATH_MAX];
    strcpy(clean_open_path, open_path);
    size_t clean_len = strlen(clean_open_path);
    if (clean_len > 1 && (clean_open_path[clean_len - 1] == '/' || clean_open_path[clean_len - 1] == '\\')) {
        clean_open_path[clean_len - 1] = '\0';
    }

    DIR *dir = opendir(clean_open_path);
    if (dir != NULL) {
        struct dirent *entry;
        while ((entry = readdir(dir)) != NULL) {
            if (strcmp(entry->d_name, ".") == 0 || strcmp(entry->d_name, "..") == 0) {
                continue;
            }
            if (strncmp(entry->d_name, file_prefix, strlen(file_prefix)) == 0) {
                if (matches_count < MAX_MATCHES) {
                    char full_match[PATH_MAX];
                    snprintf(full_match, sizeof(full_match), "%s%s", dir_path, entry->d_name);
                    matches[matches_count] = strdup(full_match);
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

static void get_terminal_width(int *cols) {
    *cols = 80;
#ifdef _WIN32
    HANDLE hCon = CreateFileA("CONOUT$", GENERIC_READ | GENERIC_WRITE, FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
    if (hCon != INVALID_HANDLE_VALUE) {
        CONSOLE_SCREEN_BUFFER_INFO csbi;
        if (GetConsoleScreenBufferInfo(hCon, &csbi)) {
            *cols = csbi.srWindow.Right - csbi.srWindow.Left + 1;
        }
        CloseHandle(hCon);
    } else {
        CONSOLE_SCREEN_BUFFER_INFO csbi;
        if (GetConsoleScreenBufferInfo(GetStdHandle(STD_OUTPUT_HANDLE), &csbi)) {
            *cols = csbi.srWindow.Right - csbi.srWindow.Left + 1;
        }
    }
#else
    struct winsize w;
    if (ioctl(STDOUT_FILENO, TIOCGWINSZ, &w) == 0) {
        *cols = w.ws_col;
    } else if (ioctl(STDERR_FILENO, TIOCGWINSZ, &w) == 0) {
        *cols = w.ws_col;
    } else if (ioctl(STDIN_FILENO, TIOCGWINSZ, &w) == 0) {
        *cols = w.ws_col;
    }
#endif
}

static size_t get_prompt_len(void) {
    if (collecting_loop || collecting_if) {
        return 2;
    }
    char cwd[PATH_MAX];
    if (getcwd(cwd, sizeof(cwd)) != NULL) {
        return strlen(cwd) + 11;
    }
    return 8;
}

static void redraw_line_wrapped(const char *buf, size_t cursor_pos, size_t old_cursor_pos, size_t old_len) {
    int cols = 80;
    get_terminal_width(&cols);
    if (cols <= 0) cols = 80;

    printf("\x1b[?25l"); // Hide cursor

    size_t prompt_len = get_prompt_len();
    
    int old_cur_offset = (int)(prompt_len + old_cursor_pos);
    int old_row = (old_cur_offset > 0) ? (old_cur_offset - 1) / cols : 0;
    
    for (int i = 0; i < old_row; i++) {
        printf("\x1b[A");
    }
    printf("\r");

    print_prompt();
    printf("%s", buf);
    
    printf("\x1b[J");

    int total_len = (int)(prompt_len + strlen(buf));
    int target_offset = (int)(prompt_len + cursor_pos);
    
    int total_row = (total_len > 0) ? (total_len - 1) / cols : 0;
    int target_row = (target_offset > 0) ? (target_offset - 1) / cols : 0;
    int target_col = target_offset - (target_row * cols);

    int rows_up = total_row - target_row;
    for (int i = 0; i < rows_up; i++) {
        printf("\x1b[A");
    }
    
    printf("\r");
    if (target_col > 0) {
        printf("\x1b[%dC", target_col);
    }
    
    printf("\x1b[?25h"); // Show cursor
    fflush(stdout);
}

static void redraw_line(const char *buf, int old_len) {
    redraw_line_wrapped(buf, strlen(buf), old_len, old_len);
}

#define KEY_UP 1001
#define KEY_DOWN 1002
#define MAX_HISTORY_LINES 100

static char *cmd_history[MAX_HISTORY_LINES];
static int cmd_history_count = 0;

struct session_log_entry {
    char *cmd;
    int status;
    char *stdout_log;
    char *stderr_log;
};
#define MAX_SESSION_LOGS 20
static struct session_log_entry session_logs[MAX_SESSION_LOGS];
static int session_logs_count = 0;

void append_to_session_log(const char *cmd, int status, const char *stdout_log, const char *stderr_log) {
    if (session_logs_count >= MAX_SESSION_LOGS) {
        free(session_logs[0].cmd);
        free(session_logs[0].stdout_log);
        free(session_logs[0].stderr_log);
        for (int i = 1; i < session_logs_count; i++) {
            session_logs[i - 1] = session_logs[i];
        }
        session_logs_count--;
    }
    session_logs[session_logs_count].cmd = strdup(cmd);
    session_logs[session_logs_count].status = status;
    session_logs[session_logs_count].stdout_log = stdout_log ? strdup(stdout_log) : strdup("");
    session_logs[session_logs_count].stderr_log = stderr_log ? strdup(stderr_log) : strdup("");
    session_logs_count++;
}

char *get_session_log_string(void) {
    size_t cap = 16384;
    char *res = malloc(cap);
    if (!res) return NULL;
    res[0] = '\0';
    size_t len = 0;
    
    for (int i = 0; i < session_logs_count; i++) {
        char entry[8192];
        snprintf(entry, sizeof(entry), 
                 "Command: %s\nExit Code: %d\nStdout:\n%s\nStderr:\n%s\n---\n",
                 session_logs[i].cmd, 
                 session_logs[i].status, 
                 session_logs[i].stdout_log, 
                 session_logs[i].stderr_log);
        size_t entry_len = strlen(entry);
        if (len + entry_len >= cap - 1) {
            cap *= 2;
            res = realloc(res, cap);
            if (!res) return NULL;
        }
        strcpy(res + len, entry);
        len += entry_len;
    }
    return res;
}

static void get_history_file_path(char *path, size_t max_len) {
#ifdef _WIN32
    const char *homedrive = getenv("HOMEDRIVE");
    const char *homepath = getenv("HOMEPATH");
    if (homedrive && homepath) {
        snprintf(path, max_len, "%s%s/.ish_history", homedrive, homepath);
    } else {
        const char *userprofile = getenv("USERPROFILE");
        if (userprofile) {
            snprintf(path, max_len, "%s/.ish_history", userprofile);
        } else {
            snprintf(path, max_len, ".ish_history");
        }
    }
#else
    const char *home = getenv("HOME");
    if (home) {
        snprintf(path, max_len, "%s/.ish_history", home);
    } else {
        snprintf(path, max_len, ".ish_history");
    }
#endif
}

static void save_cmd_history(void) {
    char path[PATH_MAX];
    get_history_file_path(path, sizeof(path));
    FILE *f = fopen(path, "w");
    if (!f) return;
    for (int i = 0; i < cmd_history_count; i++) {
        fprintf(f, "%s\n", cmd_history[i]);
    }
    fclose(f);
}

static void add_to_cmd_history(const char *line) {
    if (strlen(line) == 0) return;
    if (cmd_history_count > 0 && strcmp(cmd_history[cmd_history_count - 1], line) == 0) {
        return;
    }
    if (cmd_history_count >= MAX_HISTORY_LINES) {
        free(cmd_history[0]);
        for (int i = 1; i < cmd_history_count; i++) {
            cmd_history[i - 1] = cmd_history[i];
        }
        cmd_history_count--;
    }
    cmd_history[cmd_history_count++] = strdup(line);
    save_cmd_history();
}

static void load_cmd_history(void) {
    char path[PATH_MAX];
    get_history_file_path(path, sizeof(path));
    FILE *f = fopen(path, "r");
    if (!f) return;
    char line[4096];
    while (fgets(line, sizeof(line), f) != NULL) {
        size_t len = strlen(line);
        while (len > 0 && (line[len - 1] == '\n' || line[len - 1] == '\r')) {
            line[len - 1] = '\0';
            len--;
        }
        if (len > 0) {
            // Add directly to array to avoid re-saving during load
            if (cmd_history_count >= MAX_HISTORY_LINES) {
                free(cmd_history[0]);
                for (int i = 1; i < cmd_history_count; i++) {
                    cmd_history[i - 1] = cmd_history[i];
                }
                cmd_history_count--;
            }
            cmd_history[cmd_history_count++] = strdup(line);
        }
    }
    fclose(f);
}

#define KEY_LEFT 1003
#define KEY_RIGHT 1004

#ifdef _WIN32
static int read_char(void) {
    int ch = _getch();
    if (ch == 0 || ch == 0xE0) {
        int code = _getch();
        if (code == 72) return KEY_UP;
        if (code == 80) return KEY_DOWN;
        if (code == 75) return KEY_LEFT;
        if (code == 77) return KEY_RIGHT;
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
    if (n <= 0) {
        disable_raw_mode();
        return 0;
    }
    if (ch == 27) { // Escape
        char seq[2];
        if (read(STDIN_FILENO, &seq[0], 1) > 0 && read(STDIN_FILENO, &seq[1], 1) > 0) {
            if (seq[0] == '[') {
                if (seq[1] == 'A') {
                    disable_raw_mode();
                    return KEY_UP;
                }
                if (seq[1] == 'B') {
                    disable_raw_mode();
                    return KEY_DOWN;
                }
                if (seq[1] == 'C') {
                    disable_raw_mode();
                    return KEY_RIGHT;
                }
                if (seq[1] == 'D') {
                    disable_raw_mode();
                    return KEY_LEFT;
                }
            }
        }
    }
    disable_raw_mode();
    return (int)ch;
}
#endif

static char *read_line_with_autocomplete(char *buf, size_t max_len) {
    size_t len = 0;
    size_t cursor_pos = 0;
    buf[0] = '\0';
    int history_index = cmd_history_count;

    while (len < max_len - 1) {
        int ch = read_char();
        if (ch <= 0) {
            continue;
        }

        if (ch == KEY_UP) {
            if (history_index > 0) {
                int old_len = (int)len;
                history_index--;
                strncpy(buf, cmd_history[history_index], max_len - 1);
                buf[max_len - 1] = '\0';
                len = strlen(buf);
                cursor_pos = len;
                redraw_line(buf, old_len);
            }
            continue;
        }

        if (ch == KEY_DOWN) {
            int old_len = (int)len;
            if (history_index < cmd_history_count - 1) {
                history_index++;
                strncpy(buf, cmd_history[history_index], max_len - 1);
                buf[max_len - 1] = '\0';
                len = strlen(buf);
                cursor_pos = len;
                redraw_line(buf, old_len);
            } else if (history_index == cmd_history_count - 1) {
                history_index++;
                buf[0] = '\0';
                len = 0;
                cursor_pos = 0;
                redraw_line(buf, old_len);
            }
            continue;
        }

        if (ch == KEY_LEFT) {
            if (cursor_pos > 0) {
                size_t old_cursor_pos = cursor_pos;
                cursor_pos--;
                redraw_line_wrapped(buf, cursor_pos, old_cursor_pos, len);
            }
            continue;
        }

        if (ch == KEY_RIGHT) {
            if (cursor_pos < len) {
                size_t old_cursor_pos = cursor_pos;
                cursor_pos++;
                redraw_line_wrapped(buf, cursor_pos, old_cursor_pos, len);
            }
            continue;
        }

        if (ch == 8 || ch == 127) {
            if (cursor_pos > 0) {
                size_t old_cursor_pos = cursor_pos;
                size_t old_len = len;
                for (size_t i = cursor_pos - 1; i < len; i++) {
                    buf[i] = buf[i + 1];
                }
                len--;
                cursor_pos--;
                redraw_line_wrapped(buf, cursor_pos, old_cursor_pos, old_len);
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
                        cursor_pos = len;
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
                            cursor_pos = len;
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
            if (len < max_len - 1) {
                size_t old_cursor_pos = cursor_pos;
                size_t old_len = len;
                for (size_t i = len + 1; i > cursor_pos; i--) {
                    buf[i] = buf[i - 1];
                }
                buf[cursor_pos] = (char)ch;
                len++;
                buf[len] = '\0';
                cursor_pos++;
                redraw_line_wrapped(buf, cursor_pos, old_cursor_pos, old_len);
            }
        }
    }

    buf[len] = '\0';
    for (int i = 0; i < matches_count; i++) {
        free(matches[i]);
    }
    matches_count = 0;
    return buf;
}

static void get_home_dir(char *buf, size_t max_len) {
    const char *home = NULL;
#ifdef _WIN32
    home = getenv("USERPROFILE");
    if (home == NULL) {
        home = getenv("HOMEPATH");
    }
#else
    home = getenv("HOME");
#endif
    if (home != NULL) {
        strncpy(buf, home, max_len - 1);
        buf[max_len - 1] = '\0';
    } else {
        strcpy(buf, ".");
    }
}

static void init_default_variables(int argc, char **argv) {
    set_shell_var("ISH_VERSION", "2.0.0");
#ifdef _WIN32
    set_shell_var("OS", "Windows_NT");
#else
    set_shell_var("OS", "Linux");
#endif

    const char *user = NULL;
#ifdef _WIN32
    user = getenv("USERNAME");
#else
    user = getenv("USER");
#endif
    if (user != NULL) {
        set_shell_var("USER", user);
        set_shell_var("USERNAME", user);
    }

    char exe_path[PATH_MAX];
#ifdef _WIN32
    GetModuleFileNameA(NULL, exe_path, sizeof(exe_path));
#else
    ssize_t len = readlink("/proc/self/exe", exe_path, sizeof(exe_path) - 1);
    if (len != -1) {
        exe_path[len] = '\0';
    } else {
        strcpy(exe_path, argv[0]);
    }
#endif
    set_shell_var("SHELL", exe_path);

    char home_dir[PATH_MAX];
    get_home_dir(home_dir, sizeof(home_dir));
    set_shell_var("HOME", home_dir);

    char cwd[PATH_MAX];
    if (getcwd(cwd, sizeof(cwd)) != NULL) {
        set_shell_var("PWD", cwd);
    }

    set_shell_var("GEMINI_MODEL", "gemini-1.5-flash");
    set_shell_var("GEMINI_TEMPERATURE", "0.7");
    set_shell_var("GEMINI_MAX_TURNS", "64");
    set_shell_var("ISH_AUTO_DIAGNOSE", "1");
    set_shell_var("AI_EDIT", "0");
    set_shell_var("AI_OUTPUT", "0");
    set_shell_var("AI_AUTOFIX", "1");
}

static void source_rc_file(void) {
    char home_dir[PATH_MAX];
    get_home_dir(home_dir, sizeof(home_dir));
    char rc_path[PATH_MAX];
    snprintf(rc_path, sizeof(rc_path), "%s/.ishrc", home_dir);
    
    FILE *f = fopen(rc_path, "r");
    if (f != NULL) {
        char line[MAX_LINE];
        bool ai_loaded = false;
        while (fgets(line, sizeof(line), f) != NULL) {
            strip_newline(line);
            if (strlen(line) == 0 || line[0] == '#') {
                continue;
            }
            execute_line(line, false, &ai_loaded);
        }
        fclose(f);
        if (ai_loaded) {
            ai_cleanup();
        }
    }
}

int main(int argc, char **argv) {
    setbuf(stdout, NULL);
    init_default_variables(argc, argv);
    source_rc_file();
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
        } else {
            load_cmd_history();
        }
    }
    set_shell_var("ISH_INTERACTIVE", interactive ? "1" : "0");
#ifdef _WIN32
    SetEnvironmentVariableA("ISH_PARENT_INTERACTIVE", interactive ? "1" : "0");
#else
    setenv("ISH_PARENT_INTERACTIVE", interactive ? "1" : "0", 1);
#endif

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
            add_to_cmd_history(line);
        } else {
            // Read line of input
            if (fgets(line, sizeof(line), input) == NULL) {
                break;
            }
        }

        strip_newline(line);

        // Skip empty lines or comments (including shebang '#!') if NOT collecting loop, if, func, or write_file
        if (!collecting_loop && !collecting_if && !collecting_func && !collecting_write_file && (strlen(line) == 0 || line[0] == '#')) {
            continue;
        }

        // If collecting function block
        if (collecting_func) {
            char *trimmed = line;
            while (*trimmed == ' ' || *trimmed == '\t') trimmed++;
            if (strcmp(trimmed, "{") == 0 && func_lines_count == 0) {
                continue;
            }
            if (strcmp(trimmed, "}") == 0) {
                collecting_func = false;
                set_shell_func(func_name_being_defined, func_lines, func_lines_count);
                func_lines_count = 0;
                continue;
            }
            if (func_lines_count < MAX_LOOP_LINES) {
                func_lines[func_lines_count++] = strdup(line);
            }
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

        // Check for function start
        char func_name[128];
        if (parse_func_start(line, func_name)) {
            strcpy(func_name_being_defined, func_name);
            collecting_func = true;
            func_lines_count = 0;
            continue;
        }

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
        
        const char *auto_diag_val = get_shell_var("ISH_AUTO_DIAGNOSE");
        bool auto_diag = (auto_diag_val == NULL || strcmp(auto_diag_val, "1") == 0);
        const char *parent_interactive = getenv("ISH_PARENT_INTERACTIVE");
        bool is_parent_interactive = (parent_interactive != NULL && strcmp(parent_interactive, "1") == 0);
        if (script_has_failure && auto_diag && !is_parent_interactive) {
            FILE *lf = fopen(log_path, "r");
            if (lf != NULL) {
                fseek(lf, 0, SEEK_END);
                long sz = ftell(lf);
                fseek(lf, 0, SEEK_SET);
                char *log_content = malloc(sz + 1);
                if (log_content != NULL) {
                    size_t rb = fread(log_content, 1, sz, lf);
                    log_content[rb] = '\0';
                    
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
        for (int j = 0; j < shell_vars[i].element_count; j++) {
            free(shell_vars[i].elements[j].key);
            free(shell_vars[i].elements[j].value);
        }
        free(shell_vars[i].elements);
    }

    // Clean up functions table
    for (int i = 0; i < shell_func_count; i++) {
        free(shell_funcs[i].name);
        for (int j = 0; j < shell_funcs[i].line_count; j++) {
            free(shell_funcs[i].lines[j]);
        }
        free(shell_funcs[i].lines);
    }

    return last_status;
}
