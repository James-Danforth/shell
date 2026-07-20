#include "ai.h"
#include <llama.h>
#include <ggml.h>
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

static struct llama_model * model = NULL;
static struct llama_context * ctx = NULL;
static const struct llama_vocab * vocab = NULL;

static llama_token * cached_tokens = NULL;
static int32_t cached_tokens_count = 0;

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

static char * load_system_prompt(const char * os_name, const char * cwd) {
    char * file_content = NULL;
    FILE * f = fopen("system_prompt.txt", "r");
    if (f == NULL) {
        f = fopen("system_prompt.md", "r");
    }

    if (f != NULL) {
        fseek(f, 0, SEEK_END);
        long sz = ftell(f);
        fseek(f, 0, SEEK_SET);
        if (sz > 0) {
            file_content = malloc(sz + 1);
            if (file_content != NULL) {
                size_t read_bytes = fread(file_content, 1, sz, f);
                file_content[read_bytes] = '\0';
            }
        }
        fclose(f);
    }

    char * prompt_replaced = NULL;
    if (file_content != NULL) {
        char * r1 = replace_placeholder(file_content, "{{OS}}", os_name);
        free(file_content);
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
                 "You are a helpful CShell AI assistant. You are running on %s. "
                 "Current directory: %s.\n\n"
                 "You have access to the following built-in shell commands:\n"
                 "- cd [dir]: change current working directory\n"
                 "- ls: list directory contents\n"
                 "- cat [file]: print file contents\n"
                 "- head [file]: print first 10 lines of a file\n"
                 "- query [pattern] [file]: search for a pattern in a file (grep-like)\n"
                 "- echo [text]: print text\n"
                 "- help: print help menu\n"
                 "- exit: exit cshell\n"
                 "You can also run any standard OS executables/commands available on the system PATH.\n\n"
                 "Formatting Rules:\n"
                 "- To run a command, reply EXACTLY in the format: COMMAND: <exact_command> (with no quotes, explanations, or formatting).\n"
                 "- To answer the user directly (when no command is needed, or after you have completed running commands), "
                 "do NOT output 'COMMAND: ...' or 'COMMAND: None'. Just write your final response directly to the user.",
                 os_name, cwd);
    }
    return fallback;
}

#define MAX_HISTORY 32
static struct llama_chat_message history[MAX_HISTORY];
static int history_count = 0;

static void clear_history(void) {
    for (int i = 0; i < history_count; i++) {
        free((void*)history[i].role);
        free((void*)history[i].content);
    }
    history_count = 0;
}

static void add_history_message(const char *role, const char *content) {
    if (history_count >= MAX_HISTORY) {
        free((void*)history[0].role);
        free((void*)history[0].content);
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
    if (estimate_history_tokens() < 14000) {
        return;
    }
    if (history_count > 6) {
        // Discard 4 intermediate turns starting at index 2 (first assistant command and user observation)
        int discard_start = 2;
        int discard_count = 4;

        if (history_count >= discard_start + discard_count) {
            for (int i = 0; i < discard_count; i++) {
                free((void*)history[discard_start + i].role);
                free((void*)history[discard_start + i].content);
            }
            for (int i = discard_start + discard_count; i < history_count; i++) {
                history[i - discard_count] = history[i];
            }
            history_count -= discard_count;

            // Insert system note at index discard_start (after system and original user prompt)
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

static char *capture_cshell_command(const char *cmd) {
    // Save current stdout descriptor
    int stdout_fd = dup(1);
    if (stdout_fd < 0) return NULL;

    // Open a temporary file to capture CShell stdout
    FILE *temp_f = fopen("cshell_temp_out.txt", "w");
    if (temp_f == NULL) {
        close(stdout_fd);
        return NULL;
    }

    // Flush current stdout buffer before redirecting
    fflush(stdout);

    // Redirect stdout to the temp file
    dup2(fileno(temp_f), 1);
    fclose(temp_f); // The underlying file descriptor remains active under fd 1

    // Parse and execute command inside CShell natively!
    int cmd_argc = 0;
    char *cmd_copy = strdup(cmd);
    char **cmd_argv = parse_input(cmd_copy, &cmd_argc);
    if (cmd_argv != NULL) {
        execute_command(cmd_argv, cmd_argc);
        free_parsed_input(cmd_argv, cmd_argc);
    }
    free(cmd_copy);

    // Flush CShell's output buffer and restore original stdout descriptor
    fflush(stdout);
    dup2(stdout_fd, 1);
    close(stdout_fd);

    // Read the temp file contents back into a string
    FILE *read_f = fopen("cshell_temp_out.txt", "r");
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
        if (current_len + line_len < buf_size - 1) {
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

    // Remove the temp file from the disk
    remove("cshell_temp_out.txt");

    return out_buf;
}

// Callback to suppress informational loading logs but print warnings and errors
static void silent_log_callback(enum ggml_log_level level, const char * text, void * user_data) {
    (void)user_data;
    if (level >= GGML_LOG_LEVEL_WARN) {
        fprintf(stderr, "%s", text);
    }
}

// Replaces "<|" with "< |" to prevent the llama.cpp tokenizer from interpreting
// it as control/special tokens (like `<|im_start|>`) when reading file content.
static void sanitize_context_text(char *dest, const char *src, size_t dest_max) {
    size_t i = 0;
    size_t j = 0;
    size_t src_len = strlen(src);
    while (i < src_len && j < dest_max - 1) {
        if (i + 2 <= src_len && strncmp(src + i, "<|", 2) == 0) {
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

bool ai_init(const char *model_path) {
    if (model != NULL) {
        return true; // Already initialized
    }

    // Set the silent log callback to keep shell output clean
    llama_log_set(silent_log_callback, NULL);

    // Initialize backend
    llama_backend_init();

    struct llama_model_params model_params = llama_model_default_params();
    // Set to 0 to run purely on CPU and prevent GPU driver/VRAM crashes on Windows.
    model_params.n_gpu_layers = 0;
    model_params.use_mmap = false; // Disable memory mapping to avoid access violation crashes during file read on Windows

    model = llama_model_load_from_file(model_path, model_params);
    if (model == NULL) {
        fprintf(stderr, "\ncshell: failed to load model from '%s'\n", model_path);
        return false;
    }

    vocab = llama_model_get_vocab(model);

    struct llama_context_params ctx_params = llama_context_default_params();
    ctx_params.n_ctx = 16384;         // 16384 token context window to handle large script/code reviews
    ctx_params.n_batch = 512;         // Safe default logical batch size
    ctx_params.n_threads = 4;         // Default CPU threads for inference
    ctx_params.n_threads_batch = 4;   // Default CPU threads for batch evaluation
    ctx_params.flash_attn_type = LLAMA_FLASH_ATTN_TYPE_ENABLED;

    ctx = llama_init_from_model(model, ctx_params);
    if (ctx == NULL) {
        fprintf(stderr, "\ncshell: failed to create context from model\n");
        llama_model_free(model);
        model = NULL;
        vocab = NULL;
        return false;
    }

    return true;
}

static void append_directory_context(char *context_buf, size_t buf_max, const char *user_prompt) {
    size_t len = strlen(context_buf);
    if (len >= buf_max - 256) {
        return;
    }

    strncat(context_buf, "\n--- Directory Layout & Text File Contents ---\n", buf_max - len - 1);
    len = strlen(context_buf);

    // Scan the current directory and the src/ subdirectory
    const char *dirs[] = {".", "src"};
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
                // Skip git metadata, build directories, submodules, and model binaries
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

                    // Check if the user prompt mentions this file
                    bool is_mentioned = (user_prompt != NULL && strstr(user_prompt, name) != NULL);

                    // Only read text and source files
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
                            // Load up to 1000 lines (full file content for mentioned file)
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

static int32_t apply_chatml_template_fallback(
    const struct llama_chat_message * chat,
    size_t n_msg,
    bool add_ass,
    char * buf,
    int32_t length) {
    
    int32_t total_len = 0;
    for (size_t i = 0; i < n_msg; i++) {
        total_len += (int32_t)(strlen("<|im_start|>") + strlen(chat[i].role) + 1 + strlen(chat[i].content) + strlen("<|im_end|>\n"));
    }
    if (add_ass) {
        total_len += (int32_t)strlen("<|im_start|>assistant\n");
    }
    
    if (buf == NULL || length == 0) {
        return total_len;
    }
    
    if (total_len >= length) {
        return total_len;
    }
    
    buf[0] = '\0';
    for (size_t i = 0; i < n_msg; i++) {
        strcat(buf, "<|im_start|>");
        strcat(buf, chat[i].role);
        strcat(buf, "\n");
        strcat(buf, chat[i].content);
        strcat(buf, "<|im_end|>\n");
    }
    if (add_ass) {
        strcat(buf, "<|im_start|>assistant\n");
    }
    
    return total_len;
}

void ai_query(const char *prompt) {
    if (model == NULL || ctx == NULL || vocab == NULL) {
        fprintf(stderr, "\ncshell: AI engine is not initialized\n");
        return;
    }

    // Get current directory for AI context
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
        fprintf(stderr, "\ncshell: out of memory allocating system prompt\n");
        return;
    }

    // Reset prompt cache and KV cache if history is empty
    if (history_count == 0) {
        llama_memory_clear(llama_get_memory(ctx), true);
        free(cached_tokens);
        cached_tokens = NULL;
        cached_tokens_count = 0;
    }

    // Initialize or update index 0 system prompt in history
    if (history_count == 0) {
        add_history_message("system", sys_prompt);
    } else {
        free((void*)history[0].content);
        history[0].content = strdup(sys_prompt);
    }
    free(sys_prompt);

    // Prepare user prompt with appended directory context
    size_t user_buf_size = 262144; // 256KB
    char *user_message_buf = malloc(user_buf_size);
    if (user_message_buf != NULL) {
        snprintf(user_message_buf, user_buf_size, 
                 "User Request:\n%s\n\n", prompt);
        append_directory_context(user_message_buf, user_buf_size, prompt);

        // Sanitize the user message to prevent special token parsing issues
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

    // ReAct Agent Loop
    bool continue_agent_loop = true;
    int loop_iterations = 0;
    char executed_cmds[5][256];
    int executed_cmds_count = 0;

    int32_t total_tokens_evaluated = 0;

    while (continue_agent_loop && loop_iterations < 5) {
        loop_iterations++;
        
        int32_t prev_history_count = history_count;
        prune_history_if_needed();
        if (history_count != prev_history_count) {
            // Context was pruned, clear KV cache and reset cached tokens
            llama_memory_clear(llama_get_memory(ctx), true);
            free(cached_tokens);
            cached_tokens = NULL;
            cached_tokens_count = 0;
            total_tokens_evaluated = 0;
        }

        // 1. Format prompt using chat template
        const char * tmpl = llama_model_chat_template(model, NULL);
        if (tmpl == NULL) {
            tmpl = "{% for message in messages %}{{'<|im_start|>' + message['role'] + '\\n' + message['content'] + '<|im_end|>\\n'}}{% endfor %}{% if add_generation_prompt %}{{ '<|im_start|>assistant\\n' }}{% endif %}";
        }

        size_t total_chat_chars = 0;
        for (int i = 0; i < history_count; i++) {
            total_chat_chars += strlen(history[i].content);
        }
        int32_t buf_size = 2 * (int32_t)total_chat_chars + 1024;
        char * formatted_prompt = malloc(buf_size);
        if (formatted_prompt == NULL) {
            fprintf(stderr, "\ncshell: out of memory allocating format buffer\n");
            break;
        }

        int32_t new_len = llama_chat_apply_template(tmpl, history, history_count, true, formatted_prompt, buf_size);
        if (new_len < 0) {
            new_len = apply_chatml_template_fallback(history, history_count, true, formatted_prompt, buf_size);
            if (new_len > buf_size) {
                buf_size = new_len + 1;
                char * new_prompt = realloc(formatted_prompt, buf_size);
                if (new_prompt != NULL) {
                    formatted_prompt = new_prompt;
                    new_len = apply_chatml_template_fallback(history, history_count, true, formatted_prompt, buf_size);
                }
            }
        } else if (new_len > buf_size) {
            buf_size = new_len + 1;
            char * new_prompt = realloc(formatted_prompt, buf_size);
            if (new_prompt == NULL) {
                free(formatted_prompt);
                fprintf(stderr, "\ncshell: out of memory reallocating format buffer\n");
                break;
            }
            formatted_prompt = new_prompt;
            new_len = llama_chat_apply_template(tmpl, history, history_count, true, formatted_prompt, buf_size);
            if (new_len < 0) {
                new_len = apply_chatml_template_fallback(history, history_count, true, formatted_prompt, buf_size);
            }
        }

        // DEBUG: Write the exact prompt to debug_prompt.txt
        {
            FILE *debug_f = fopen("debug_prompt.txt", "w");
            if (debug_f != NULL) {
                fprintf(debug_f, "%s", formatted_prompt);
                fclose(debug_f);
            }
        }

        // 2. Tokenize the entire formatted prompt
        int32_t n_tokens_max = new_len + 16;
        llama_token * tokens = malloc(n_tokens_max * sizeof(llama_token));
        if (tokens == NULL) {
            free(formatted_prompt);
            break;
        }

        int32_t n_tokens = llama_tokenize(vocab, formatted_prompt, new_len, tokens, n_tokens_max, true, true);
        if (n_tokens < 0) {
            free(tokens);
            n_tokens_max = -n_tokens;
            tokens = malloc(n_tokens_max * sizeof(llama_token));
            n_tokens = llama_tokenize(vocab, formatted_prompt, new_len, tokens, n_tokens_max, true, true);
            if (n_tokens < 0) {
                fprintf(stderr, "\ncshell: failed to tokenize prompt\n");
                free(formatted_prompt);
                break;
            }
        }
        free(formatted_prompt);

        // 3. Find common prefix (prompt caching)
        int32_t n_past = 0;
        while (n_past < cached_tokens_count && n_past < n_tokens && cached_tokens[n_past] == tokens[n_past]) {
            n_past++;
        }

        // We must re-evaluate the last token if everything matched, to generate its logits
        if (n_past == n_tokens && n_past > 0) {
            n_past--;
        }

        // Query the actual maximum position in the KV cache for sequence 0
        llama_pos kv_max_pos = llama_memory_seq_pos_max(llama_get_memory(ctx), 0);
        if (kv_max_pos >= n_past) {
            llama_memory_seq_rm(llama_get_memory(ctx), 0, n_past, -1);
        }

        // 4. Decode new tokens in chunks of n_batch
        int32_t n_batch_sz = 512;
        int32_t decoded = 0;
        bool decode_failed = false;

        while (decoded < n_tokens - n_past) {
            int32_t batch_size = (n_tokens - n_past) - decoded;
            if (batch_size > n_batch_sz) {
                batch_size = n_batch_sz;
            }

            llama_batch batch = llama_batch_init(batch_size, 0, 1);
            for (int32_t i = 0; i < batch_size; i++) {
                batch.token[i] = tokens[n_past + decoded + i];
                batch.pos[i] = n_past + decoded + i;
                batch.n_seq_id[i] = 1;
                batch.seq_id[i][0] = 0;
                batch.logits[i] = (n_past + decoded + i == n_tokens - 1) ? 1 : 0;
            }
            batch.n_tokens = batch_size;

            if (llama_decode(ctx, batch) != 0) {
                fprintf(stderr, "\ncshell: failed to decode prompt chunk\n");
                llama_batch_free(batch);
                decode_failed = true;
                break;
            }
            llama_batch_free(batch);
            decoded += batch_size;
        }

        if (decode_failed) {
            free(tokens);
            break;
        }

        // Update cache
        free(cached_tokens);
        cached_tokens = tokens; // transfer ownership
        cached_tokens_count = n_tokens;

        total_tokens_evaluated = n_tokens;

        // 4. Initialize sampler chain
        struct llama_sampler_chain_params sparams = llama_sampler_chain_default_params();
        struct llama_sampler * smpl = llama_sampler_chain_init(sparams);
        llama_sampler_chain_add(smpl, llama_sampler_init_temp(0.7f));
        llama_sampler_chain_add(smpl, llama_sampler_init_top_p(0.9f, 1));
        llama_sampler_chain_add(smpl, llama_sampler_init_greedy());

        // Initialize batch for token generation
        llama_batch batch = llama_batch_init(1, 0, 1);

        // Print assistant header
        printf("\n[AI Assistant]:\n");
        fflush(stdout);

        // 5. Token generation loop
        int32_t n_decode = 0;
        int32_t max_tokens = 1024;
        
        llama_token new_token = llama_sampler_sample(smpl, ctx, -1);
        char buf[256];

        char response[4096] = "";
        int response_len = 0;
        bool is_command = false;
        bool checked_prefix = false;

        while (n_decode < max_tokens) {
            if (llama_vocab_is_eog(vocab, new_token)) {
                break;
            }

            int32_t n = llama_token_to_piece(vocab, new_token, buf, sizeof(buf) - 1, 0, true);
            if (n > 0) {
                buf[n] = '\0';

                if (response_len + n < sizeof(response) - 1) {
                    memcpy(response + response_len, buf, n);
                    response_len += n;
                    response[response_len] = '\0';
                }

                if (!checked_prefix && (response_len >= 8 || (response_len >= 7 && strncmp(response, "ANSWER:", 7) == 0))) {
                    checked_prefix = true;
                    if (strncmp(response, "COMMAND:", 8) == 0) {
                        is_command = true;
                    } else if (strncmp(response, "ANSWER:", 7) == 0) {
                        is_command = false;
                        printf("%s", response + 7);
                        fflush(stdout);
                    } else {
                        printf("%s", response);
                        fflush(stdout);
                    }
                } else if (checked_prefix && !is_command) {
                    printf("%s", buf);
                    fflush(stdout);
                }

                if (is_command && (strchr(buf, '\n') != NULL || strchr(buf, '\r') != NULL)) {
                    break;
                }
            }

            batch.token[0] = new_token;
            batch.pos[0] = total_tokens_evaluated;
            batch.n_seq_id[0] = 1;
            batch.seq_id[0][0] = 0;
            batch.logits[0] = 1;
            batch.n_tokens = 1;

            if (llama_decode(ctx, batch) != 0) {
                break;
            }

            total_tokens_evaluated++;
            n_decode++;
            new_token = llama_sampler_sample(smpl, ctx, -1);
        }

        if (!checked_prefix) {
            printf("%s", response);
            fflush(stdout);
        }

        printf("\n\n");
        fflush(stdout);

        llama_sampler_free(smpl);
        llama_batch_free(batch);

        // 6. Handle agent action feedback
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
                // Guide the model back to direct response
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
                        printf("[AI requested write command]: %s\n", cmd);
                        printf("Run this write command? (y/n) [y]: ");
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
                        printf("[AI automatically running read command]: %s\n", cmd);
                        fflush(stdout);
                        run_cmd = true;
                    }

                    if (run_cmd) {
                        printf("Executing command...\n");
                        fflush(stdout);
                        cmd_out = capture_cshell_command(cmd);
                    }
                }

                // Add the assistant response first
                add_history_message("assistant", response);

                // Now add the observation to the history. It will be decoded on the next loop iteration.
                if (cmd_out != NULL) {
                    if (!already_run && run_cmd) {
                        printf("--- Command Output ---\n%s\n----------------------\n", cmd_out);
                        fflush(stdout);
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
                        printf("Command execution cancelled.\n\n");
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
    }
}

void ai_cleanup(void) {
    clear_history();
    free(cached_tokens);
    cached_tokens = NULL;
    cached_tokens_count = 0;
    if (ctx != NULL) {
        llama_free(ctx);
        ctx = NULL;
    }
    if (model != NULL) {
        llama_model_free(model);
        model = NULL;
    }
    vocab = NULL;
    llama_backend_free();
}
