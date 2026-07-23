#include "ai.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "parser.h"
#include "executor.h"

#ifdef _WIN32
#include <windows.h>
#include <direct.h>
#include <io.h>
#define getcwd _getcwd
#define PATH_MAX MAX_PATH
#define dup _dup
#define dup2 _dup2
#define fileno _fileno
#define close _close
#else
#include <unistd.h>
#include <limits.h>
#include <dirent.h>
#endif

static char gemini_api_key[MAX_API_KEY_LEN] = "";
static char gemini_model_name[MAX_MODEL_NAME_LEN] = "gemini-1.5-flash";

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

static char * replace_placeholder(const char * src, const char * placeholder, const char * replacement) {
    if (!src || !placeholder) return NULL;
    size_t len_placeholder = strlen(placeholder);
    if (len_placeholder == 0) return strdup(src);
    if (!replacement) replacement = "";
    size_t len_rep = strlen(replacement);

    const char * ins = src;
    int count = 0;
    const char * tmp;
    while ((tmp = strstr(ins, placeholder))) {
        count++;
        ins = tmp + len_placeholder;
    }

    char * result = malloc(strlen(src) + (len_rep - len_placeholder) * count + 1);
    if (!result) return NULL;

    char * dst = result;
    const char * curr = src;
    while (count--) {
        ins = strstr(curr, placeholder);
        size_t len_front = ins - curr;
        memcpy(dst, curr, len_front);
        dst += len_front;
        memcpy(dst, replacement, len_rep);
        dst += len_rep;
        curr = ins + len_placeholder;
    }
    strcpy(dst, curr);
    return result;
}

static char * read_file_to_string(const char * path1, const char * path2) {
    char * content = NULL;
    FILE * f = fopen(path1, "r");
    if (f == NULL && path2 != NULL) {
        f = fopen(path2, "r");
    }
    if (f != NULL) {
        fseek(f, 0, SEEK_END);
        long sz = ftell(f);
        fseek(f, 0, SEEK_SET);
        if (sz > 0) {
            content = malloc(sz + 1);
            if (content != NULL) {
                size_t read_bytes = fread(content, 1, sz, f);
                content[read_bytes] = '\0';
            }
        }
        fclose(f);
    }
    return content;
}

static char * load_system_prompt(const char * os_name, const char * cwd) {
    char * sys_prompt = read_file_to_string("prompts/system_prompt.md", "system_prompt.md");
    char * syntax_prompt = read_file_to_string("prompts/ish_syntax.md", "ish_syntax.md");
    
    char * combined = NULL;
    if (sys_prompt != NULL) {
        if (syntax_prompt != NULL) {
            size_t len = strlen(sys_prompt) + strlen(syntax_prompt) + 64;
            combined = malloc(len);
            if (combined != NULL) {
                snprintf(combined, len, "%s\n\n# IShell Syntax Guide\n\n%s", sys_prompt, syntax_prompt);
            }
            free(sys_prompt);
            free(syntax_prompt);
        } else {
            combined = sys_prompt;
        }
    }

    char * prompt_replaced = NULL;
    if (combined != NULL) {
        char * r1 = replace_placeholder(combined, "{{OS}}", os_name);
        free(combined);
        if (r1 != NULL) {
            prompt_replaced = replace_placeholder(r1, "{{CWD}}", cwd);
            free(r1);
        }
    }

    if (prompt_replaced != NULL) {
        return prompt_replaced;
    }

    // Default fallback prompt
    char * fallback = malloc(8192);
    if (fallback != NULL) {
        snprintf(fallback, 8192,
                 "You are a helpful IShell AI assistant. You are running on %s. "
                 "Current directory: %s.\n\n"
                 "If you need to know about any files, folders, or directory layout in order to answer a query, you MUST run a command (like 'ls', 'cat [file]', or 'head [file]') to collect that information. Do not guess or reply that you do not have access; use your commands to inspect them!\n\n"
                 "You have access to the following built-in shell commands:\n"
                 "- cd [dir]: change current working directory\n"
                 "- ls [dir]: list directory contents\n"
                 "- cat <file>: print file contents\n"
                 "- head <file>: print first 10 lines of a file\n"
                 "- query <pattern> [file]: search for a pattern in a file (grep-like)\n"
                 "- query <col_idx> <pattern> [file]: search on a specific column (awk-like)\n"
                 "- echo [text]: print text\n"
                 "- clear: clears the terminal screen (erases viewport and scrollback)\n"
                 "- mv <src> <dest>: move or rename files\n"
                 "- rm <file>: delete files\n"
                 "- alias [name=val]: define or display command aliases\n"
                 "- unset <var>: delete environment or shell variables\n"
                 "- edit <file>: open terminal modal text editor with inline '??' AI completions\n"
                 "- [ or test: portable conditional tests\n"
                 "- help: print help menu\n"
                 "- exit: exit ishell\n"
                 "You can also run any standard OS executables/commands available on the system PATH.\n\n"
                 "Language & Built-in Code Guidelines:\n"
                 "- Prefer using built-in features and commands of the target language or shell you are writing. For example, if you are writing or proposing commands for 'ish', use the built-in commands listed above. Do not assume GNU/Unix utilities (like 'awk', 'sed', 'grep', 'rm', 'mv') are installed; use 'ish' built-ins instead.\n"
                 "- If writing Python, C, or Java, use their standard library features rather than executing external OS shell commands.\n\n"
                 "Formatting Rules:\n"
                 "- Do NOT make comparisons to other shells or mention other shells (like bash, zsh, cmd, or powershell) when explaining behaviors or errors. Focus your explanations entirely on the capabilities, syntax, and built-ins of IShell.\n"
                 "- To run a command, reply EXACTLY in the format: COMMAND: <exact_command> (with no quotes, explanations, or formatting).\n"
                 "- To answer the user directly (when no command is needed, or after you have completed running commands), "
                 "do NOT output 'COMMAND: ...' or 'COMMAND: None'. Just write your final response directly to the user.",
                 os_name, cwd);
    }
    return fallback;
}

struct chat_message {
    char * role;
    char * content;
};

static struct chat_message history[MAX_HISTORY];
static int history_count = 0;

static void clear_history(void) {
    for (int i = 0; i < history_count; i++) {
        free(history[i].role);
        free(history[i].content);
    }
    history_count = 0;
}

static void add_history_message(const char *role, const char *content) {
    if (history_count >= MAX_HISTORY) {
        free(history[0].role);
        free(history[0].content);
        for (int i = 1; i < history_count; i++) {
            history[i - 1] = history[i];
        }
        history_count--;
    }
    history[history_count].role = strdup(role);
    history[history_count].content = strdup(content);
    history_count++;
}

static int estimate_history_tokens(void) {
    int total_chars = 0;
    for (int i = 0; i < history_count; i++) {
        total_chars += (int)strlen(history[i].role);
        total_chars += (int)strlen(history[i].content);
    }
    return total_chars / 4;
}

static void prune_history_if_needed(void) {
    if (estimate_history_tokens() < 30000) {
        return;
    }
    if (history_count > 6) {
        // Discard 4 intermediate turns starting at index 1 (since index 0 is the original user query + code)
        int discard_start = 1;
        int discard_count = 4;

        if (history_count >= discard_start + discard_count) {
            for (int i = 0; i < discard_count; i++) {
                free(history[discard_start + i].role);
                free(history[discard_start + i].content);
            }
            for (int i = discard_start + discard_count; i < history_count; i++) {
                history[i - discard_count] = history[i];
            }
            history_count -= discard_count;

            // Insert system note at index discard_start (after original user prompt)
            for (int i = history_count; i > discard_start; i--) {
                history[i] = history[i - 1];
            }
            history[discard_start].role = strdup("system");
            history[discard_start].content = strdup("[System Note: Older intermediate tool execution logs have been pruned to fit context window.]");
            history_count++;
        }
    }
}

static bool is_write_command(const char *cmd) {
    char cmd_lower[512];
    size_t len = strlen(cmd);
    if (len >= sizeof(cmd_lower)) {
        len = sizeof(cmd_lower) - 1;
    }
    for (size_t i = 0; i < len; i++) {
        char c = cmd[i];
        if (c >= 'A' && c <= 'Z') c += 32;
        cmd_lower[i] = c;
    }
    cmd_lower[len] = '\0';

    const char *write_keywords[] = {
        ">", "echo", "rm", "del", "mkdir", "rmdir", "gcc", "clang",
        "cmake", "make", "git", "mv", "cp", "copy", "touch", "write",
        "create", "delete", "remove", "compile", "build"
    };
    int num_keywords = sizeof(write_keywords) / sizeof(write_keywords[0]);
    for (int i = 0; i < num_keywords; i++) {
        if (strstr(cmd_lower, write_keywords[i]) != NULL) {
            return true;
        }
    }
    return false;
}

static bool is_delete_command(const char *cmd) {
    char cmd_lower[512];
    size_t len = strlen(cmd);
    if (len >= sizeof(cmd_lower)) {
        len = sizeof(cmd_lower) - 1;
    }
    for (size_t i = 0; i < len; i++) {
        char c = cmd[i];
        if (c >= 'A' && c <= 'Z') c += 32;
        cmd_lower[i] = c;
    }
    cmd_lower[len] = '\0';

    const char *delete_keywords[] = {
        "rm ", "del ", "rmdir ", "remove ", "delete "
    };
    int num_keywords = sizeof(delete_keywords) / sizeof(delete_keywords[0]);
    for (int i = 0; i < num_keywords; i++) {
        if (strstr(cmd_lower, delete_keywords[i]) != NULL) {
            return true;
        }
    }
    if (strcmp(cmd_lower, "rm") == 0 || strcmp(cmd_lower, "del") == 0) {
        return true;
    }
    return false;
}

static char *capture_ishell_command(const char *cmd) {
    int stdout_fd = dup(1);
    int stderr_fd = dup(2);
    if (stdout_fd < 0 || stderr_fd < 0) {
        if (stdout_fd >= 0) close(stdout_fd);
        if (stderr_fd >= 0) close(stderr_fd);
        return NULL;
    }

    char temp_path[PATH_MAX];
    snprintf(temp_path, sizeof(temp_path), "%s/ishell_temp_out.txt", get_temp_dir());

    FILE *temp_f = fopen(temp_path, "w");
    if (temp_f == NULL) {
        close(stdout_fd);
        close(stderr_fd);
        return NULL;
    }

    fflush(stdout);
    fflush(stderr);
    dup2(fileno(temp_f), 1);
    dup2(fileno(temp_f), 2);
    fclose(temp_f);

    char *cmd_copy = strdup(cmd);
    bool sub_ai_loaded = true;
    int status = execute_line(cmd_copy, false, &sub_ai_loaded);
    free(cmd_copy);

    fflush(stdout);
    fflush(stderr);
    dup2(stdout_fd, 1);
    dup2(stderr_fd, 2);
    close(stdout_fd);
    close(stderr_fd);

    FILE *read_f = fopen(temp_path, "r");
    if (read_f == NULL) {
        return NULL;
    }

    size_t buf_size = 4096;
    char *out_buf = malloc(buf_size);
    if (out_buf == NULL) {
        fclose(read_f);
        return NULL;
    }
    out_buf[0] = '\0';

    char line[256];
    size_t current_len = 0;
    while (fgets(line, sizeof(line), read_f) != NULL) {
        size_t line_len = strlen(line);
        if (current_len + line_len < buf_size - 256) {
            strcat(out_buf, line);
            current_len += line_len;
        } else {
            buf_size *= 2;
            char *new_buf = realloc(out_buf, buf_size);
            if (new_buf == NULL) {
                break;
            }
            out_buf = new_buf;
            strcat(out_buf, line);
            current_len += line_len;
        }
    }
    fclose(read_f);
    remove(temp_path);

    if (status != 0) {
        char status_msg[128];
        snprintf(status_msg, sizeof(status_msg), "\n[Command exited with status code: %d]\n", status);
        size_t msg_len = strlen(status_msg);
        if (current_len + msg_len < buf_size - 1) {
            strcat(out_buf, status_msg);
        } else {
            buf_size += msg_len + 16;
            char *new_buf = realloc(out_buf, buf_size);
            if (new_buf != NULL) {
                out_buf = new_buf;
                strcat(out_buf, status_msg);
            }
        }
    }

    return out_buf;
}

static void sanitize_context_text(char *dest, const char *src, size_t dest_max) {
    size_t i = 0;
    size_t j = 0;
    size_t src_len = strlen(src);
    while (i < src_len && j < dest_max - 1) {
        if (i + 2 <= src_len && strncmp(src + i, "< |", 2) == 0) {
            if (j + 3 < dest_max - 1) {
                strcpy(dest + j, "< |");
                j += 3;
                i += 2;
            } else {
                break;
            }
        } else {
            dest[j++] = src[i++];
        }
    }
    dest[j] = '\0';
}

static void append_directory_context(char *context_buf, size_t buf_max, const char *user_prompt) {
    size_t len = strlen(context_buf);
    if (len >= buf_max - 256) {
        return;
    }

    strncat(context_buf, "\n--- Directory Layout & Text File Contents ---\n", buf_max - len - 1);
    len = strlen(context_buf);

    const char *dirs[] = {".", "src", "prompts", "scripts"};
    int num_dirs = sizeof(dirs) / sizeof(dirs[0]);

    for (int d = 0; d < num_dirs; d++) {
        const char *dir_path = dirs[d];
        
        char path_desc[128];
        snprintf(path_desc, sizeof(path_desc), "\nFiles in directory '%s':\n", dir_path);
        strncat(context_buf, path_desc, buf_max - len - 1);
        len = strlen(context_buf);

#ifdef _WIN32
        char search_pattern[260];
        snprintf(search_pattern, sizeof(search_pattern), "%s/*", dir_path);

        WIN32_FIND_DATAA findData;
        HANDLE hFind = FindFirstFileA(search_pattern, &findData);
        if (hFind != INVALID_HANDLE_VALUE) {
            do {
                const char *name = findData.cFileName;
                if (strcmp(name, ".") == 0 || strcmp(name, "..") == 0) {
                    continue;
                }
                if (strcmp(name, ".git") == 0 || strcmp(name, "build") == 0 ||
                    strcmp(name, "llama.cpp") == 0 || strcmp(name, "model.gguf") == 0 ||
                    strstr(name, ".exe") != NULL || strstr(name, ".dll") != NULL ||
                    strstr(name, ".obj") != NULL || strstr(name, ".o") != NULL) {
                    continue;
                }

                char file_desc[512];
                if (findData.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
                    snprintf(file_desc, sizeof(file_desc), "  [Directory] %s\n", name);
                    strncat(context_buf, file_desc, buf_max - len - 1);
                    len = strlen(context_buf);
                } else {
                    snprintf(file_desc, sizeof(file_desc), "  [File] %s\n", name);
                    strncat(context_buf, file_desc, buf_max - len - 1);
                    len = strlen(context_buf);

                    bool is_mentioned = (user_prompt != NULL && strstr(user_prompt, name) != NULL);

                    const char *ext = strrchr(name, '.');
                    bool is_text = false;
                    if (ext != NULL) {
                        if (strcmp(ext, ".c") == 0 || strcmp(ext, ".h") == 0 ||
                            strcmp(ext, ".txt") == 0 || strcmp(ext, ".md") == 0 ||
                            strcmp(ext, ".yml") == 0 || strcmp(ext, ".json") == 0 ||
                            strcmp(ext, ".bat") == 0 || strcmp(ext, ".sh") == 0) {
                            is_text = true;
                        }
                    } else if (strcmp(name, "CMakeLists.txt") == 0 || strcmp(name, "Makefile") == 0) {
                        is_text = true;
                    }

                    if (is_text && is_mentioned && len < buf_max - 512) {
                        char full_path[512];
                        snprintf(full_path, sizeof(full_path), "%s/%s", dir_path, name);
                        FILE *f = fopen(full_path, "r");
                        if (f != NULL) {
                            strncat(context_buf, "    Content:\n    \"\"\"\n", buf_max - len - 1);
                            len = strlen(context_buf);

                            char file_line[256];
                            int lines_read = 0;
                            while (fgets(file_line, sizeof(file_line), f) != NULL && lines_read < 1000 && len < buf_max - 512) {
                                char sanitized_line[512];
                                sanitize_context_text(sanitized_line, file_line, sizeof(sanitized_line));
                                strncat(context_buf, "    ", buf_max - len - 1);
                                strncat(context_buf, sanitized_line, buf_max - len - 1);
                                len = strlen(context_buf);
                                lines_read++;
                            }
                            fclose(f);
                            strncat(context_buf, "    \"\"\"\n", buf_max - len - 1);
                            len = strlen(context_buf);
                        }
                    }
                }
            } while (FindNextFileA(hFind, &findData) && len < buf_max - 256);
            FindClose(hFind);
        }
#else
        DIR *dir = opendir(dir_path);
        if (dir != NULL) {
            struct dirent *entry;
            while ((entry = readdir(dir)) != NULL && len < buf_max - 256) {
                const char *name = entry->d_name;
                if (strcmp(name, ".") == 0 || strcmp(name, "..") == 0) {
                    continue;
                }
                if (strcmp(name, ".git") == 0 || strcmp(name, "build") == 0 ||
                    strcmp(name, "llama.cpp") == 0 || strcmp(name, "model.gguf") == 0 ||
                    strstr(name, ".exe") != NULL || strstr(name, ".dll") != NULL ||
                    strstr(name, ".obj") != NULL || strstr(name, ".o") != NULL) {
                    continue;
                }

                char file_desc[512];
                if (entry->d_type == DT_DIR) {
                    snprintf(file_desc, sizeof(file_desc), "  [Directory] %s\n", name);
                    strncat(context_buf, file_desc, buf_max - len - 1);
                    len = strlen(context_buf);
                } else {
                    snprintf(file_desc, sizeof(file_desc), "  [File] %s\n", name);
                    strncat(context_buf, file_desc, buf_max - len - 1);
                    len = strlen(context_buf);

                    bool is_mentioned = (user_prompt != NULL && strstr(user_prompt, name) != NULL);

                    const char *ext = strrchr(name, '.');
                    bool is_text = false;
                    if (ext != NULL) {
                        if (strcmp(ext, ".c") == 0 || strcmp(ext, ".h") == 0 ||
                            strcmp(ext, ".txt") == 0 || strcmp(ext, ".md") == 0 ||
                            strcmp(ext, ".yml") == 0 || strcmp(ext, ".json") == 0 ||
                            strcmp(ext, ".sh") == 0) {
                            is_text = true;
                        }
                    } else if (strcmp(name, "CMakeLists.txt") == 0 || strcmp(name, "Makefile") == 0) {
                        is_text = true;
                    }

                    if (is_text && is_mentioned && len < buf_max - 512) {
                        char full_path[512];
                        snprintf(full_path, sizeof(full_path), "%s/%s", dir_path, name);
                        FILE *f = fopen(full_path, "r");
                        if (f != NULL) {
                            strncat(context_buf, "    Content:\n    \"\"\"\n", buf_max - len - 1);
                            len = strlen(context_buf);

                            char file_line[256];
                            int lines_read = 0;
                            while (fgets(file_line, sizeof(file_line), f) != NULL && lines_read < 1000 && len < buf_max - 512) {
                                char sanitized_line[512];
                                sanitize_context_text(sanitized_line, file_line, sizeof(sanitized_line));
                                strncat(context_buf, "    ", buf_max - len - 1);
                                strncat(context_buf, sanitized_line, buf_max - len - 1);
                                len = strlen(context_buf);
                                lines_read++;
                            }
                            fclose(f);
                            strncat(context_buf, "    \"\"\"\n", buf_max - len - 1);
                            len = strlen(context_buf);
                        }
                    }
                }
            }
            closedir(dir);
        }
#endif
    }
}

static void get_exe_dir(char *buf, size_t max_len) {
#ifdef _WIN32
    GetModuleFileNameA(NULL, buf, (DWORD)max_len);
    char *last_slash = strrchr(buf, '\\');
    if (last_slash != NULL) {
        *last_slash = '\0';
    } else {
        strcpy(buf, ".");
    }
#else
    ssize_t len = readlink("/proc/self/exe", buf, max_len - 1);
    if (len != -1) {
        buf[len] = '\0';
        char *last_slash = strrchr(buf, '/');
        if (last_slash != NULL) {
            *last_slash = '\0';
        } else {
            strcpy(buf, ".");
        }
    } else {
        strcpy(buf, ".");
    }
#endif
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

static char * get_api_key(void) {
    const char * envs[] = {"GEMINI_API_KEY", "GOOGLE_API_KEY", "GOOGLE_API"};
    for (int i = 0; i < 3; i++) {
        const char * val = get_shell_var(envs[i]);
        if (val != NULL && strlen(val) > 0) {
            return strdup(val);
        }
    }

    char paths[4][PATH_MAX];
    int path_count = 0;
    
    // 1. Current working directory
    strcpy(paths[path_count++], ".env");
    
    // 2. Executable directory
    char exe_dir[PATH_MAX];
    get_exe_dir(exe_dir, sizeof(exe_dir));
    snprintf(paths[path_count++], PATH_MAX, "%s/.env", exe_dir);
    
    // 3. Home directory .env
    char home_dir[PATH_MAX];
    get_home_dir(home_dir, sizeof(home_dir));
    snprintf(paths[path_count++], PATH_MAX, "%s/.env", home_dir);
    
    // 4. Home directory .ishrc
    snprintf(paths[path_count++], PATH_MAX, "%s/.ishrc", home_dir);
    
    for (int p = 0; p < path_count; p++) {
        FILE * f = fopen(paths[p], "r");
        if (f != NULL) {
            char line[512];
            while (fgets(line, sizeof(line), f) != NULL) {
                char * eq = strchr(line, '=');
                if (eq != NULL) {
                    *eq = '\0';
                    char * key = line;
                    char * val = eq + 1;

                    char * hash = strchr(val, '#');
                    if (hash != NULL) {
                        *hash = '\0';
                    }

                    while (*key == ' ' || *key == '\t') key++;
                    char * end_key = key + strlen(key) - 1;
                    while (end_key >= key && (*end_key == ' ' || *end_key == '\t' || *end_key == '\r' || *end_key == '\n')) {
                        *end_key = '\0';
                        end_key--;
                    }

                    while (*val == ' ' || *val == '\t') val++;
                    char * end_val = val + strlen(val) - 1;
                    while (end_val >= val && (*end_val == ' ' || *end_val == '\t' || *end_val == '\r' || *end_val == '\n' || *end_val == '"' || *end_val == '\'')) {
                        *end_val = '\0';
                        end_val--;
                    }
                    if (*val == '"' || *val == '\'') {
                        val++;
                    }

                    if (strcmp(key, "GEMINI_API_KEY") == 0 || 
                        strcmp(key, "GOOGLE_API_KEY") == 0 || 
                        strcmp(key, "GOOGLE_API") == 0) {
                        fclose(f);
                        return strdup(val);
                    }
                }
            }
            fclose(f);
        }
    }

    return NULL;
}

static char * get_model_name(void) {
    const char * envs[] = {"GEMINI_MODEL", "GOOGLE_MODEL"};
    for (int i = 0; i < 2; i++) {
        const char * val = get_shell_var(envs[i]);
        if (val != NULL && strlen(val) > 0) {
            return strdup(val);
        }
    }

    char paths[4][PATH_MAX];
    int path_count = 0;
    
    // 1. Current working directory
    strcpy(paths[path_count++], ".env");
    
    // 2. Executable directory
    char exe_dir[PATH_MAX];
    get_exe_dir(exe_dir, sizeof(exe_dir));
    snprintf(paths[path_count++], PATH_MAX, "%s/.env", exe_dir);
    
    // 3. Home directory .env
    char home_dir[PATH_MAX];
    get_home_dir(home_dir, sizeof(home_dir));
    snprintf(paths[path_count++], PATH_MAX, "%s/.env", home_dir);
    
    // 4. Home directory .ishrc
    snprintf(paths[path_count++], PATH_MAX, "%s/.ishrc", home_dir);
    
    for (int p = 0; p < path_count; p++) {
        FILE * f = fopen(paths[p], "r");
        if (f != NULL) {
            char line[512];
            while (fgets(line, sizeof(line), f) != NULL) {
                char * eq = strchr(line, '=');
                if (eq != NULL) {
                    *eq = '\0';
                    char * key = line;
                    char * val = eq + 1;

                    char * hash = strchr(val, '#');
                    if (hash != NULL) {
                        *hash = '\0';
                    }

                    while (*key == ' ' || *key == '\t') key++;
                    char * end_key = key + strlen(key) - 1;
                    while (end_key >= key && (*end_key == ' ' || *end_key == '\t' || *end_key == '\r' || *end_key == '\n')) {
                        *end_key = '\0';
                        end_key--;
                    }

                    while (*val == ' ' || *val == '\t') val++;
                    char * end_val = val + strlen(val) - 1;
                    while (end_val >= val && (*end_val == ' ' || *end_val == '\t' || *end_val == '\r' || *end_val == '\n' || *end_val == '"' || *end_val == '\'')) {
                        *end_val = '\0';
                        end_val--;
                    }
                    if (*val == '"' || *val == '\'') {
                        val++;
                    }

                    if (strcmp(key, "GEMINI_MODEL") == 0 || strcmp(key, "GOOGLE_MODEL") == 0) {
                        fclose(f);
                        return strdup(val);
                    }
                }
            }
            fclose(f);
        }
    }

    return NULL;
}

bool ai_init(const char *model_path) {
    (void)model_path;
    char * key = get_api_key();
    if (key == NULL) {
        fprintf(stderr, "\n[ishell] Error: Gemini API key is not configured.\n"
                        "Please get a free API key from https://aistudio.google.com/ and set it:\n"
                        "  Option 1: Add a '.env' file in the directory containing GOOGLE_API=your_key\n"
                        "  Option 2: set GEMINI_API_KEY=your_key\n\n");
        return false;
    }
    strncpy(gemini_api_key, key, sizeof(gemini_api_key) - 1);
    gemini_api_key[sizeof(gemini_api_key) - 1] = '\0';
    free(key);

    char * model = get_model_name();
    if (model != NULL) {
        strncpy(gemini_model_name, model, sizeof(gemini_model_name) - 1);
        gemini_model_name[sizeof(gemini_model_name) - 1] = '\0';
        free(model);
    }
    return true;
}

static void json_escape(char *dest, const char *src, size_t max_len) {
    size_t j = 0;
    for (size_t i = 0; src[i] != '\0' && j < max_len - 3; i++) {
        char c = src[i];
        if (c == '"') {
            dest[j++] = '\\';
            dest[j++] = '"';
        } else if (c == '\\') {
            dest[j++] = '\\';
            dest[j++] = '\\';
        } else if (c == '\n') {
            dest[j++] = '\\';
            dest[j++] = 'n';
        } else if (c == '\r') {
            dest[j++] = '\\';
            dest[j++] = 'r';
        } else if (c == '\t') {
            dest[j++] = '\\';
            dest[j++] = 't';
        } else {
            dest[j++] = c;
        }
    }
    dest[j] = '\0';
}

static void json_unescape(char *dest, const char *src) {
    while (*src) {
        if (*src == '\\') {
            src++;
            if (*src == 'n') {
                *dest++ = '\n';
            } else if (*src == 'r') {
                *dest++ = '\r';
            } else if (*src == 't') {
                *dest++ = '\t';
            } else if (*src == '"') {
                *dest++ = '"';
            } else if (*src == '\\') {
                *dest++ = '\\';
            } else {
                *dest++ = *src;
            }
        } else {
            *dest++ = *src;
        }
        src++;
    }
    *dest = '\0';
}

static char * extract_json_text(const char * json_str) {
    const char *p = json_str;
    while (1) {
        p = strstr(p, "\"text\"");
        if (p == NULL) return NULL;
        p += 6;
        while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') p++;
        if (*p == ':') {
            p++;
            break;
        }
    }
    while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') p++;
    if (*p != '"') return NULL;
    p++;

    size_t capacity = 8192;
    char *text = malloc(capacity);
    if (text == NULL) return NULL;
    size_t len = 0;

    while (*p != '\0') {
        if (*p == '"') {
            break;
        }
        if (len + 2 >= capacity) {
            capacity *= 2;
            char *new_text = realloc(text, capacity);
            if (new_text == NULL) {
                free(text);
                return NULL;
            }
            text = new_text;
        }

        if (*p == '\\') {
            p++;
            if (*p == '\0') break;
            if (*p == '"') text[len++] = '"';
            else if (*p == '\\') text[len++] = '\\';
            else if (*p == '/') text[len++] = '/';
            else if (*p == 'b') text[len++] = '\b';
            else if (*p == 'f') text[len++] = '\f';
            else if (*p == 'n') text[len++] = '\n';
            else if (*p == 'r') text[len++] = '\r';
            else if (*p == 't') text[len++] = '\t';
            else if (*p == 'u') {
                if (*(p + 1) != '\0' && *(p + 2) != '\0' && *(p + 3) != '\0' && *(p + 4) != '\0') {
                    char hex[5] = { *(p + 1), *(p + 2), *(p + 3), *(p + 4), '\0' };
                    unsigned int val = (unsigned int)strtol(hex, NULL, 16);
                    if (val >= 32 && val <= 126) {
                        text[len++] = (char)val;
                    } else {
                        text[len++] = '\\';
                        text[len++] = 'u';
                        text[len++] = hex[0];
                        text[len++] = hex[1];
                        text[len++] = hex[2];
                        text[len++] = hex[3];
                    }
                    p += 4;
                }
            } else {
                text[len++] = '\\';
                text[len++] = *p;
            }
        } else {
            text[len++] = *p;
        }
        p++;
    }
    text[len] = '\0';
    return text;
}

void ai_query_with_context(const char *prompt, const char *context) {
    size_t new_prompt_len = strlen(prompt) + strlen(context) + 256;
    char *new_prompt = malloc(new_prompt_len);
    if (new_prompt != NULL) {
        snprintf(new_prompt, new_prompt_len,
                 "Here is the context/input content:\n"
                 "---\n"
                 "%s\n"
                 "---\n"
                 "Instruction/Query: %s",
                 context, prompt);
        ai_query(new_prompt);
        free(new_prompt);
    }
}

static int prompt_user_yn(const char *prompt_msg) {
    printf("%s", prompt_msg);
    fflush(stdout);
#ifdef _WIN32
    FILE *tty = fopen("CONIN$", "r");
#else
    FILE *tty = fopen("/dev/tty", "r");
#endif
    if (tty == NULL) {
        tty = stdin;
    }
    char answer[32];
    if (fgets(answer, sizeof(answer), tty) != NULL) {
        if (tty != stdin) {
            fclose(tty);
        }
        if (answer[0] == 'y' || answer[0] == 'Y') {
            return 1;
        }
    } else {
        if (tty != stdin) {
            fclose(tty);
        }
    }
    return 0;
}

static char *read_file_to_string_simple(const char *path) {
    FILE *f = fopen(path, "r");
    if (f == NULL) return NULL;
    fseek(f, 0, SEEK_END);
    long sz = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (sz <= 0) {
        fclose(f);
        return strdup("");
    }
    char *content = malloc(sz + 1);
    if (content != NULL) {
        size_t rb = fread(content, 1, sz, f);
        content[rb] = '\0';
    }
    fclose(f);
    return content;
}

static bool write_string_to_file(const char *path, const char *content) {
    FILE *f = fopen(path, "w");
    if (f == NULL) return false;
    size_t len = strlen(content);
    size_t wb = fwrite(content, 1, len, f);
    fclose(f);
    return wb == len;
}

void ai_query_diagnose_script(const char *log_content, const char *script_path) {
    size_t new_prompt_len = strlen(log_content) + 512;
    char *new_prompt = malloc(new_prompt_len);
    if (new_prompt != NULL) {
        snprintf(new_prompt, new_prompt_len,
                 "Auto-Diagnostics Context:\n"
                 "The script '%s' encountered a failure during execution. Here are the aggregated execution logs (stdout and stderr for commands run):\n"
                 "---\n"
                 "%s\n"
                 "---\n"
                 "Please explain what went wrong with the script based on these logs, and suggest the exact correction or fix.",
                 script_path, log_content);
        ai_query(new_prompt);
        free(new_prompt);
    }

    if (prompt_user_yn("\nWould you like me to automatically fix this script? [y/n]: ")) {
        printf("[IShell Auto-Fix]: Generating corrected script...\n");
        char *current_code = read_file_to_string_simple(script_path);
        if (current_code == NULL) {
            printf("[IShell Auto-Fix Error]: Could not read script file '%s'.\n", script_path);
            return;
        }

        size_t fix_prompt_len = strlen(current_code) + strlen(log_content) + 1024;
        char *fix_prompt = malloc(fix_prompt_len);
        if (fix_prompt != NULL) {
            snprintf(fix_prompt, fix_prompt_len,
                     "You are an expert developer fixing a buggy shell script.\n"
                     "Script path: %s\n"
                     "Execution log of failure:\n"
                     "---\n"
                     "%s\n"
                     "---\n"
                     "Current script contents:\n"
                     "\"\"\"\n"
                     "%s\n"
                     "\"\"\"\n\n"
                     "Please correct the errors and output ONLY the complete, raw corrected script content.\n"
                     "Do NOT output any markdown code blocks (such as ```bash ... ``` or ```ish ... ```), explanations, notes, or quotes.\n"
                     "Your entire output will overwrite the original script file directly.",
                     script_path, log_content, current_code);
            
            char *corrected_code = ai_query_raw(fix_prompt);
            if (corrected_code != NULL) {
                char *clean_code = corrected_code;
                if (strncmp(clean_code, "```", 3) == 0) {
                    char *newline = strchr(clean_code, '\n');
                    if (newline != NULL) {
                        clean_code = newline + 1;
                    }
                    char *trailing = strstr(clean_code, "```");
                    if (trailing != NULL) {
                        *trailing = '\0';
                    }
                }
                
                if (write_string_to_file(script_path, clean_code)) {
                    printf("[IShell Auto-Fix]: Script '%s' has been successfully fixed and updated!\n", script_path);
                } else {
                    printf("[IShell Auto-Fix Error]: Failed to write corrected code to '%s'.\n", script_path);
                }
                free(corrected_code);
            } else {
                printf("[IShell Auto-Fix Error]: Failed to generate corrected code from Gemini.\n");
            }
            free(fix_prompt);
        }
        free(current_code);
    }
}

void ai_query(const char *prompt) {
    if (strlen(gemini_api_key) == 0) {
        fprintf(stderr, "\nishell: Gemini API key is not initialized\n");
        return;
    }

    char cwd[PATH_MAX] = "";
    if (getcwd(cwd, sizeof(cwd)) == NULL) {
        strcpy(cwd, "unknown");
    }

    const char * os_name =
#ifdef _WIN32
        "Windows";
#else
        "Linux";
#endif

    char * sys_prompt = load_system_prompt(os_name, cwd);
    if (sys_prompt == NULL) {
        fprintf(stderr, "\nishell: out of memory allocating system prompt\n");
        return;
    }

    const char *ai_edit_val = get_shell_var("AI_EDIT");
    int ai_edit_mode = ai_edit_val ? atoi(ai_edit_val) : 0;
    char *temp_prompt = malloc(strlen(sys_prompt) + 512);
    if (temp_prompt != NULL) {
        sprintf(temp_prompt, "%s\n\n[Active Session Environment]:\nAI_EDIT is currently set to: %d. "
                             "(0 = write/delete commands are blocked; 1 = prompt user for all writes/deletes; "
                             "2 = auto-run create/write/edit commands but prompt user for deletes; "
                             "3 = auto-run all commands without prompting.)", 
                sys_prompt, ai_edit_mode);
        free(sys_prompt);
        sys_prompt = temp_prompt;
    }

    if (history_count == 0) {
        size_t user_buf_size = 262144;
        char *user_message_buf = malloc(user_buf_size);
        if (user_message_buf != NULL) {
            snprintf(user_message_buf, user_buf_size, 
                     "User Request:\n%s\n\n"
                     "Note: The directory layout and the contents of files mentioned in your request are provided below. "
                     "Please read them directly and answer the request using the 'ANSWER:' format. "
                     "Do NOT run any shell commands (like ls, cat, head) to view them.\n", prompt);
            
            char *sess_log = get_session_log_string();
            if (sess_log != NULL) {
                size_t curr_len = strlen(user_message_buf);
                if (curr_len + strlen(sess_log) + 128 < user_buf_size) {
                    strcat(user_message_buf, "\n--- Recent Interactive Session Execution Log ---\n");
                    strcat(user_message_buf, sess_log);
                    strcat(user_message_buf, "-------------------------------------------------\n");
                }
                free(sess_log);
            }

            append_directory_context(user_message_buf, user_buf_size, prompt);

            char *sanitized_user_msg = malloc(strlen(user_message_buf) * 2 + 1);
            if (sanitized_user_msg != NULL) {
                sanitize_context_text(sanitized_user_msg, user_message_buf, strlen(user_message_buf) * 2 + 1);
                add_history_message("user", sanitized_user_msg);
                free(sanitized_user_msg);
            } else {
                add_history_message("user", user_message_buf);
            }
            free(user_message_buf);
        } else {
            add_history_message("user", prompt);
        }
    } else {
        add_history_message("user", prompt);
    }

    bool continue_agent_loop = true;
    int loop_iterations = 0;
    char executed_cmds[5][256];
    int executed_cmds_count = 0;

    while (continue_agent_loop && loop_iterations < 5) {
        loop_iterations++;
        prune_history_if_needed();

        char payload_path[PATH_MAX];
        char response_path[PATH_MAX];
        snprintf(payload_path, sizeof(payload_path), "%s/ish_payload.json", get_temp_dir());
        snprintf(response_path, sizeof(response_path), "%s/ish_response.json", get_temp_dir());

        FILE *f = fopen(payload_path, "w");
        if (f == NULL) {
            fprintf(stderr, "\nishell: failed to create payload file\n");
            break;
        }
        fprintf(f, "{\n");
        fprintf(f, "  \"systemInstruction\": {\n");
        fprintf(f, "    \"parts\": [\n");
        
        char *escaped_sys = malloc(strlen(sys_prompt) * 4 + 1);
        json_escape(escaped_sys, sys_prompt, strlen(sys_prompt) * 4 + 1);
        fprintf(f, "      { \"text\": \"%s\" }\n", escaped_sys);
        free(escaped_sys);
        
        fprintf(f, "    ]\n");
        fprintf(f, "  },\n");
        fprintf(f, "  \"contents\": [\n");

        bool first_content = true;
        for (int i = 0; i < history_count; i++) {
            const char * current_role = (strcmp(history[i].role, "assistant") == 0) ? "model" : "user";
            
            int next_idx = i;
            size_t total_size = 0;
            while (next_idx < history_count) {
                const char * r = (strcmp(history[next_idx].role, "assistant") == 0) ? "model" : "user";
                if (strcmp(r, current_role) != 0) {
                    break;
                }
                total_size += strlen(history[next_idx].content) + 4;
                next_idx++;
            }
            
            char * merged_content = malloc(total_size + 1);
            merged_content[0] = '\0';
            for (int k = i; k < next_idx; k++) {
                if (k > i) {
                    strcat(merged_content, "\n\n");
                }
                strcat(merged_content, history[k].content);
            }
            
            char *escaped_content = malloc(strlen(merged_content) * 4 + 1);
            json_escape(escaped_content, merged_content, strlen(merged_content) * 4 + 1);
            free(merged_content);
            
            fprintf(f, "    %s{\n", first_content ? "" : ",\n");
            fprintf(f, "      \"role\": \"%s\",\n", current_role);
            fprintf(f, "      \"parts\": [{ \"text\": \"%s\" }]\n", escaped_content);
            fprintf(f, "    }");
            free(escaped_content);
            
            first_content = false;
            i = next_idx - 1;
        }
        
        fprintf(f, "\n  ]\n");
        fprintf(f, "}\n");
        fclose(f);

        // Build the URL safely without shell injection risk
        char url[512];
        snprintf(url, sizeof(url), "https://generativelanguage.googleapis.com/v1/models/%s:generateContent?key=%s", 
                 gemini_model_name, gemini_api_key);

        char data_arg[PATH_MAX + 4];
        snprintf(data_arg, sizeof(data_arg), "@%s", payload_path);

        // Redirect stdout to response_path
        int saved_stdout = dup(1);
        int curl_status = -1;
        FILE *resp_f = fopen(response_path, "w");
        if (resp_f != NULL) {
            dup2(fileno(resp_f), 1);
            fclose(resp_f);
            
            // Run curl securely as a direct process
            char *curl_argv[] = {
                "curl", "-s", "-X", "POST", url,
                "-H", "Content-Type: application/json",
                "-d", data_arg, NULL
            };
            curl_status = execute_command(curl_argv, 9);
        } else {
            fprintf(stderr, "\nishell: failed to open response file for writing\n");
        }

        // Restore stdout
        if (saved_stdout != -1) {
            dup2(saved_stdout, 1);
            close(saved_stdout);
        }

        remove(payload_path);

        if (curl_status != 0) {
            fprintf(stderr, "\nishell: curl command failed or was not found. Please ensure curl is on your PATH.\n");
            remove(response_path);
            break;
        }

        FILE *rf = fopen(response_path, "r");
        if (rf == NULL) {
            fprintf(stderr, "\nishell: failed to read API response\n");
            break;
        }
        fseek(rf, 0, SEEK_END);
        long sz = ftell(rf);
        fseek(rf, 0, SEEK_SET);
        char *json_res = malloc(sz + 1);
        if (json_res != NULL) {
            size_t read_bytes = fread(json_res, 1, sz, rf);
            json_res[read_bytes] = '\0';
        }
        fclose(rf);
        remove(response_path);

        if (json_res == NULL) {
            fprintf(stderr, "\nishell: out of memory reading response\n");
            break;
        }

        char *response = extract_json_text(json_res);
        if (response == NULL) {
            const char * err_p = strstr(json_res, "\"message\": \"");
            if (err_p == NULL) {
                err_p = strstr(json_res, "\"message\":\"");
            }
            if (err_p != NULL) {
                err_p = strchr(err_p, ':');
                if (err_p != NULL) {
                    err_p++;
                    while (*err_p == ' ' || *err_p == '\t' || *err_p == '"') err_p++;
                    char err_msg[256] = "";
                    int idx = 0;
                    while (*err_p != '\0' && *err_p != '"' && *err_p != '\\' && idx < sizeof(err_msg) - 1) {
                        err_msg[idx++] = *err_p++;
                    }
                    err_msg[idx] = '\0';
                    fprintf(stderr, "\n[Gemini API Error]: %s\n", err_msg);
                } else {
                    fprintf(stderr, "\nishell: failed to parse response JSON. Check your API key and connection.\n");
                }
            } else {
                fprintf(stderr, "\nishell: failed to parse response JSON. Check your API key and connection.\n");
            }
            free(json_res);
            break;
        }
        free(json_res);

        bool is_command = false;
        const char * answer_content = NULL;

        if (strncmp(response, "COMMAND:", 8) == 0) {
            is_command = true;
        } else if (strncmp(response, "ANSWER:", 7) == 0) {
            answer_content = response + 7;
            while (*answer_content == ' ' || *answer_content == '\t') {
                answer_content++;
            }
        } else {
            answer_content = response;
        }

        printf("\n[AI Assistant]:\n");
        if (answer_content != NULL) {
            printf("%s\n\n", answer_content);
            fflush(stdout);
        }

        if (is_command) {
            char *cmd = response + 8;
            while (*cmd == ' ' || *cmd == '\t' || *cmd == '\r' || *cmd == '\n') {
                cmd++;
            }
            int cmd_len = (int)strlen(cmd);
            while (cmd_len > 0 && (cmd[cmd_len - 1] == ' ' || cmd[cmd_len - 1] == '\t' || cmd[cmd_len - 1] == '\r' || cmd[cmd_len - 1] == '\n')) {
                cmd[cmd_len - 1] = '\0';
                cmd_len--;
            }

            bool is_none = false;
#ifdef _WIN32
            if (stricmp(cmd, "none") == 0 || strlen(cmd) == 0) {
#else
            if (strcasecmp(cmd, "none") == 0 || strlen(cmd) == 0) {
#endif
                is_none = true;
            }

            if (is_none) {
                add_history_message("assistant", response);
                add_history_message("user", "Observation: No command executed. Please provide your direct response/answer to the user now.");
            } else if (strlen(cmd) > 0) {
                bool already_run = false;
                for (int i = 0; i < executed_cmds_count; i++) {
                    if (strcmp(executed_cmds[i], cmd) == 0) {
                        already_run = true;
                        break;
                    }
                }

                char *cmd_out = NULL;
                bool run_cmd = false;
                const char *ai_out_val = get_shell_var("AI_OUTPUT");
                int ai_output_mode = (ai_out_val != NULL) ? atoi(ai_out_val) : 0;

                if (already_run) {
                    size_t msg_len = strlen(cmd) + 256;
                    cmd_out = malloc(msg_len);
                    if (cmd_out != NULL) {
                        snprintf(cmd_out, msg_len,
                                 "Observation: The command '%s' has already been executed/attempted. "
                                 "Do not run it again. If it failed, try a different utility. "
                                 "If it succeeded, use the previous output to answer the user directly.", cmd);
                    }
                } else {
                    if (executed_cmds_count < 5) {
                        strncpy(executed_cmds[executed_cmds_count], cmd, 255);
                        executed_cmds[executed_cmds_count][255] = '\0';
                        executed_cmds_count++;
                    }

                    bool write_op = is_write_command(cmd);
                    if (write_op) {
                        const char *ai_edit_val = get_shell_var("AI_EDIT");
                        int ai_edit_mode = ai_edit_val ? atoi(ai_edit_val) : 0;
                        bool is_del = is_delete_command(cmd);

                        if (ai_edit_mode <= 0) {
                            if (ai_output_mode != 1) {
                                printf("\n[IShell Warning]: AI write/edit/delete commands are disabled (AI_EDIT is off).\n");
                                printf("To allow the AI to edit files, set: AI_EDIT=1 (prompt all), AI_EDIT=2 (auto-write, prompt-delete), or AI_EDIT=3 (auto-all)\n\n");
                                fflush(stdout);
                            }
                            
                            size_t msg_len = strlen(cmd) + 256;
                            cmd_out = malloc(msg_len);
                            if (cmd_out != NULL) {
                                snprintf(cmd_out, msg_len, 
                                         "Observation: Execution of write command '%s' was blocked because write/edit operations "
                                         "are disabled by default (AI_EDIT=0). Please notify the user that they must set AI_EDIT to 1, 2, or 3.", cmd);
                            }
                        } else if (ai_edit_mode == 1) {
                            printf("[AI requested command]: %s\n", cmd);
                            printf("Run this command? (y/n) [y]: ");
                            fflush(stdout);

                            int choice_char = getchar();
                            if (choice_char != '\n' && choice_char != EOF) {
                                int ch;
                                while ((ch = getchar()) != '\n' && ch != EOF);
                            }
                            if (choice_char == 'y' || choice_char == 'Y' || choice_char == '\n') {
                                run_cmd = true;
                            }
                        } else if (ai_edit_mode == 2) {
                            if (is_del) {
                                printf("[AI requested delete command]: %s\n", cmd);
                                printf("Run this delete command? (y/n) [y]: ");
                                fflush(stdout);

                                int choice_char = getchar();
                                if (choice_char != '\n' && choice_char != EOF) {
                                    int ch;
                                    while ((ch = getchar()) != '\n' && ch != EOF);
                                }
                                if (choice_char == 'y' || choice_char == 'Y' || choice_char == '\n') {
                                    run_cmd = true;
                                }
                            } else {
                                if (ai_output_mode != 1) {
                                    printf("[AI automatically running write command]: %s\n", cmd);
                                    fflush(stdout);
                                }
                                run_cmd = true;
                            }
                        } else if (ai_edit_mode >= 3) {
                            if (ai_output_mode != 1) {
                                printf("[AI automatically running command]: %s\n", cmd);
                                fflush(stdout);
                            }
                            run_cmd = true;
                        }
                    } else {
                        if (ai_output_mode != 1) {
                            printf("[AI automatically running read command]: %s\n", cmd);
                            fflush(stdout);
                        }
                        run_cmd = true;
                    }

                    if (run_cmd) {
                        if (ai_output_mode != 1) {
                            printf("Executing command...\n");
                            fflush(stdout);
                        }
                        cmd_out = capture_ishell_command(cmd);
                    }
                }

                add_history_message("assistant", response);

                if (cmd_out != NULL) {
                    if (!already_run && run_cmd) {
                        if (ai_output_mode != 1) {
                            printf("--- Command Output ---\n%s\n----------------------\n", cmd_out);
                            fflush(stdout);
                        }
                    }

                    char observation[4096];
                    snprintf(observation, sizeof(observation), "Observation from command '%s':\n%s", cmd, cmd_out);

                    add_history_message("user", observation);
                    free(cmd_out);
                } else {
                    if (already_run) {
                        add_history_message("user", "Observation: Command already run.");
                    } else if (run_cmd) {
                        add_history_message("user", "Observation: Command returned no output.");
                    } else {
                        if (ai_output_mode != 1) {
                            printf("Command execution cancelled.\n\n");
                        }
                        add_history_message("user", "Observation: Command cancelled by user.");
                    }
                }
            } else {
                continue_agent_loop = false;
            }
        } else {
            add_history_message("assistant", response);
            continue_agent_loop = false;
        }

        free(response);
    }

    free(sys_prompt);
}

void ai_cleanup(void) {
    clear_history();
}

char *ai_query_editor(const char *file_content, const char *query, const char *filename) {
    if (strlen(gemini_api_key) == 0) {
        if (!ai_init(NULL)) {
            return NULL;
        }
    }
    
    char payload_path[PATH_MAX];
    char response_path[PATH_MAX];
    snprintf(payload_path, sizeof(payload_path), "%s/ish_editor_payload.json", get_temp_dir());
    snprintf(response_path, sizeof(response_path), "%s/ish_editor_response.json", get_temp_dir());

    FILE *f = fopen(payload_path, "w");
    if (f == NULL) {
        return NULL;
    }
    
    char *sys_prompt_loaded = load_system_prompt(
#ifdef _WIN32
        "Windows_NT",
#else
        "Linux",
#endif
        "."
    );

    size_t comb_len = (sys_prompt_loaded ? strlen(sys_prompt_loaded) : 0) + 1024;
    char *combined_instructions = malloc(comb_len);
    snprintf(combined_instructions, comb_len,
             "You are an expert AI code completion assistant inside a text editor.\n"
             "You are given the full text of the file and a query asking for code/text to be inserted.\n"
             "Please write code matching the file type (inferred from the filename extension). The default language if unspecified or unrecognized should always be the 'ish' shell script code.\n"
             "Generate ONLY the code/text that must replace the ?? ... ?? query region (or be inserted there).\n"
             "Do NOT repeat the surrounding code. Do NOT output markdown code fences (like ```c ... ```) or any explanations.\n"
             "You must return ONLY pure code or text formatted as a comment for the file's language. If the user asks a question or asks for explanations, you must write those explanations entirely inside comments (using the comment syntax of the file's language, e.g. '#' for ish/python/bash, '//' or '/* ... */' for C/C++, etc.). Do NOT output any raw conversational text that is not commented out.\n"
             "Your output will be dropped directly into the file as is.\n\n"
             "Below is the shell environment, syntax reference, and formatting constraints that you MUST follow if you generate any shell commands or shell scripts:\n\n%s",
             sys_prompt_loaded ? sys_prompt_loaded : "");

    fprintf(f, "{\n");
    fprintf(f, "  \"systemInstruction\": {\n");
    fprintf(f, "    \"parts\": [\n");
    char *escaped_sys = malloc(strlen(combined_instructions) * 4 + 1);
    json_escape(escaped_sys, combined_instructions, strlen(combined_instructions) * 4 + 1);
    fprintf(f, "      { \"text\": \"%s\" }\n", escaped_sys);
    free(escaped_sys);
    free(combined_instructions);
    if (sys_prompt_loaded != NULL) {
        free(sys_prompt_loaded);
    }
    fprintf(f, "    ]\n");
    fprintf(f, "  },\n");
    
    fprintf(f, "  \"contents\": [\n");
    fprintf(f, "    {\n");
    fprintf(f, "      \"role\": \"user\",\n");
    fprintf(f, "      \"parts\": [\n");
    
    size_t prompt_sz = strlen(file_content) + strlen(query) + 256;
    char *user_prompt = malloc(prompt_sz);
    snprintf(user_prompt, prompt_sz,
             "Filename: %s\n"
             "File Contents:\n"
             "\"\"\"\n%s\n\"\"\"\n\n"
             "Query to replace: %s\n",
             filename, file_content, query);
             
    char *escaped_user = malloc(strlen(user_prompt) * 4 + 1);
    json_escape(escaped_user, user_prompt, strlen(user_prompt) * 4 + 1);
    fprintf(f, "        { \"text\": \"%s\" }\n", escaped_user);
    free(escaped_user);
    free(user_prompt);
    
    fprintf(f, "      ]\n");
    fprintf(f, "    }\n");
    fprintf(f, "  ]\n");
    fprintf(f, "}\n");
    fclose(f);

    char url[512];
    snprintf(url, sizeof(url), "https://generativelanguage.googleapis.com/v1/models/%s:generateContent?key=%s", 
             gemini_model_name, gemini_api_key);

    char data_arg[PATH_MAX + 4];
    snprintf(data_arg, sizeof(data_arg), "@%s", payload_path);

    int saved_stdout = dup(1);
    int curl_status = -1;
    FILE *resp_f = fopen(response_path, "w");
    if (resp_f != NULL) {
        dup2(fileno(resp_f), 1);
        fclose(resp_f);
        
        char *curl_argv[] = {
            "curl", "-s", "-X", "POST", url,
            "-H", "Content-Type: application/json",
            "-d", data_arg, NULL
        };
        curl_status = execute_command(curl_argv, 9);
    }

    if (saved_stdout != -1) {
        dup2(saved_stdout, 1);
        close(saved_stdout);
    }

    remove(payload_path);

    if (curl_status != 0) {
        remove(response_path);
        return NULL;
    }

    FILE *rf = fopen(response_path, "r");
    if (rf == NULL) {
        return NULL;
    }
    fseek(rf, 0, SEEK_END);
    long sz = ftell(rf);
    fseek(rf, 0, SEEK_SET);
    char *json_res = malloc(sz + 1);
    if (json_res != NULL) {
        size_t read_bytes = fread(json_res, 1, sz, rf);
        json_res[read_bytes] = '\0';
    }
    fclose(rf);
    remove(response_path);

    if (json_res == NULL) {
        return NULL;
    }

    char *response = extract_json_text(json_res);
    free(json_res);
    return response;
}

char *ai_query_raw(const char *prompt) {
    if (strlen(gemini_api_key) == 0) {
        if (!ai_init(NULL)) {
            return NULL;
        }
    }
    
    char payload_path[PATH_MAX];
    char response_path[PATH_MAX];
    snprintf(payload_path, sizeof(payload_path), "%s/ish_raw_payload.json", get_temp_dir());
    snprintf(response_path, sizeof(response_path), "%s/ish_raw_response.json", get_temp_dir());

    FILE *f = fopen(payload_path, "w");
    if (f == NULL) {
        return NULL;
    }
    
    fprintf(f, "{\n");
    fprintf(f, "  \"contents\": [\n");
    fprintf(f, "    {\n");
    fprintf(f, "      \"role\": \"user\",\n");
    fprintf(f, "      \"parts\": [\n");
    
    char *escaped_user = malloc(strlen(prompt) * 4 + 1);
    json_escape(escaped_user, prompt, strlen(prompt) * 4 + 1);
    fprintf(f, "        { \"text\": \"%s\" }\n", escaped_user);
    free(escaped_user);
    
    fprintf(f, "      ]\n");
    fprintf(f, "    }\n");
    fprintf(f, "  ]\n");
    fprintf(f, "}\n");
    fclose(f);

    char url[512];
    snprintf(url, sizeof(url), "https://generativelanguage.googleapis.com/v1/models/%s:generateContent?key=%s", 
             gemini_model_name, gemini_api_key);

    char data_arg[PATH_MAX + 4];
    snprintf(data_arg, sizeof(data_arg), "@%s", payload_path);

    int saved_stdout = dup(1);
    int curl_status = -1;
    FILE *resp_f = fopen(response_path, "w");
    if (resp_f != NULL) {
        dup2(fileno(resp_f), 1);
        fclose(resp_f);
        
        char *curl_argv[] = {
            "curl", "-s", "-X", "POST", url,
            "-H", "Content-Type: application/json",
            "-d", data_arg, NULL
        };
        curl_status = execute_command(curl_argv, 9);
    }

    if (saved_stdout != -1) {
        dup2(saved_stdout, 1);
        close(saved_stdout);
    }

    remove(payload_path);

    if (curl_status != 0) {
        remove(response_path);
        return NULL;
    }

    FILE *rf = fopen(response_path, "r");
    if (rf == NULL) {
        return NULL;
    }
    fseek(rf, 0, SEEK_END);
    long sz = ftell(rf);
    fseek(rf, 0, SEEK_SET);
    char *json_res = malloc(sz + 1);
    if (json_res != NULL) {
        size_t read_bytes = fread(json_res, 1, sz, rf);
        json_res[read_bytes] = '\0';
    }
    fclose(rf);
    remove(response_path);

    if (json_res == NULL) {
        return NULL;
    }

    char *response = extract_json_text(json_res);
    free(json_res);
    return response;
}
