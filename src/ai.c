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
#define getcwd _getcwd
#define PATH_MAX MAX_PATH
#else
#include <unistd.h>
#include <limits.h>
#include <dirent.h>
#endif

static struct llama_model * model = NULL;
static struct llama_context * ctx = NULL;
static const struct llama_vocab * vocab = NULL;

// Callback to suppress loading logs to keep the shell prompt looking clean
static void silent_log_callback(enum ggml_log_level level, const char * text, void * user_data) {
    (void)level;
    (void)text;
    (void)user_data;
    // Suppress logs completely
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
    // Enable GPU offloading if llama.cpp is compiled with CUDA/Vulkan/Metal.
    // -1 offloads all layers. If compiled without GPU backends, it runs purely on CPU.
    model_params.n_gpu_layers = -1;

    model = llama_model_load_from_file(model_path, model_params);
    if (model == NULL) {
        fprintf(stderr, "\ncshell: failed to load model from '%s'\n", model_path);
        return false;
    }

    vocab = llama_model_get_vocab(model);

    struct llama_context_params ctx_params = llama_context_default_params();
    ctx_params.n_ctx = 2048;          // 2048 token context window
    ctx_params.n_batch = 512;         // Default logical batch size
    ctx_params.n_threads = 4;         // Default CPU threads for inference
    ctx_params.n_threads_batch = 4;   // Default CPU threads for batch evaluation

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
                            // Load up to 150 lines (full file content for mentioned file)
                            while (fgets(file_line, sizeof(file_line), f) != NULL && lines_read < 150 && len < buf_max - 512) {
                                strncat(context_buf, "    ", buf_max - len - 1);
                                strncat(context_buf, file_line, buf_max - len - 1);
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
                            while (fgets(file_line, sizeof(file_line), f) != NULL && lines_read < 150 && len < buf_max - 512) {
                                strncat(context_buf, "    ", buf_max - len - 1);
                                strncat(context_buf, file_line, buf_max - len - 1);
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

    // 1. Clear context memory to start fresh
    llama_memory_clear(llama_get_memory(ctx), true);

    // 2. Format the query using the model's chat template
    struct llama_chat_message chat[2];
    chat[0].role = "system";
    
    // Custom system prompt that provides current directory and instructs the AI to return executable terminal commands.
    char *sys_prompt = malloc(32768);
    if (sys_prompt == NULL) {
        fprintf(stderr, "\ncshell: out of memory allocating system prompt\n");
        return;
    }

    snprintf(sys_prompt, 32768,
             "You are a helpful CShell AI assistant. You are running on %s. "
             "Current directory: %s. "
             "If the user's request requires running a command (like listing files, creating files, clearing screen, changing directory, etc.), "
             "reply ONLY with 'COMMAND: <exact_command>' (with no quotes, markdown formatting, or explanations). "
             "Otherwise, reply normally.",
#ifdef _WIN32
             "Windows",
#else
             "Linux",
#endif
             cwd);

    // Append directory structure and file contents to system prompt
    append_directory_context(sys_prompt, 32768, prompt);

    chat[0].content = sys_prompt;
    chat[1].role = "user";
    chat[1].content = prompt;

    const char * tmpl = llama_model_chat_template(model, NULL);
    if (tmpl == NULL) {
        // Fallback to default ChatML template if not specified in model metadata
        tmpl = "{% for message in messages %}{{'<|im_start|>' + message['role'] + '\\n' + message['content'] + '<|im_end|>\\n'}}{% endfor %}{% if add_generation_prompt %}{{ '<|im_start|>assistant\\n' }}{% endif %}";
    }

    int32_t buf_size = 2 * (strlen(chat[0].content) + strlen(chat[1].content) + 256);
    char * formatted_prompt = malloc(buf_size);
    if (formatted_prompt == NULL) {
        fprintf(stderr, "\ncshell: out of memory allocating format buffer\n");
        return;
    }

    int32_t formatted_len = llama_chat_apply_template(tmpl, chat, 2, true, formatted_prompt, buf_size);
    if (formatted_len > buf_size) {
        buf_size = formatted_len + 1;
        char * new_prompt = realloc(formatted_prompt, buf_size);
        if (new_prompt == NULL) {
            free(formatted_prompt);
            fprintf(stderr, "\ncshell: out of memory reallocating format buffer\n");
            return;
        }
        formatted_prompt = new_prompt;
        llama_chat_apply_template(tmpl, chat, 2, true, formatted_prompt, buf_size);
    }

    // 3. Tokenize formatted prompt
    int32_t n_tokens_max = formatted_len + 16;
    llama_token * tokens = malloc(n_tokens_max * sizeof(llama_token));
    if (tokens == NULL) {
        fprintf(stderr, "\ncshell: out of memory allocating tokens\n");
        free(formatted_prompt);
        return;
    }

    int32_t n_tokens = llama_tokenize(vocab, formatted_prompt, formatted_len, tokens, n_tokens_max, true, true);
    if (n_tokens < 0) {
        free(tokens);
        n_tokens_max = -n_tokens;
        tokens = malloc(n_tokens_max * sizeof(llama_token));
        n_tokens = llama_tokenize(vocab, formatted_prompt, formatted_len, tokens, n_tokens_max, true, true);
        if (n_tokens < 0) {
            fprintf(stderr, "\ncshell: failed to tokenize prompt\n");
            free(formatted_prompt);
            return;
        }
    }

    free(formatted_prompt); // Done with the formatted string buffer

    // 3. Prepare batch for prompt evaluation
    llama_batch batch = llama_batch_init(n_tokens, 0, 1);
    for (int32_t i = 0; i < n_tokens; i++) {
        batch.token[i] = tokens[i];
        batch.pos[i] = i;
        batch.n_seq_id[i] = 1;
        batch.seq_id[i][0] = 0;
        batch.logits[i] = (i == n_tokens - 1) ? 1 : 0; // Only generate logits for the final prompt token
    }
    batch.n_tokens = n_tokens;

    // 4. Initialize sampler chain
    struct llama_sampler_chain_params sparams = llama_sampler_chain_default_params();
    struct llama_sampler * smpl = llama_sampler_chain_init(sparams);
    
    // Add standard sampling stages: temp, top_p, greedy
    llama_sampler_chain_add(smpl, llama_sampler_init_temp(0.7f));
    llama_sampler_chain_add(smpl, llama_sampler_init_top_p(0.9f, 1));
    llama_sampler_chain_add(smpl, llama_sampler_init_greedy());

    // 5. Evaluate the prompt tokens
    if (llama_decode(ctx, batch) != 0) {
        fprintf(stderr, "\ncshell: failed to decode prompt\n");
        llama_sampler_free(smpl);
        llama_batch_free(batch);
        free(tokens);
        return;
    }

    // Print assistant header
    printf("\n[AI Assistant]:\n");
    fflush(stdout);

    // 6. Token generation loop
    int32_t n_past = n_tokens;
    int32_t n_decode = 0;
    int32_t max_tokens = 256; // Max tokens limit per query
    
    llama_token new_token = llama_sampler_sample(smpl, ctx, -1);
    char buf[256];

    // State machine for command interception
    char response[1024] = "";
    int response_len = 0;
    bool is_command = false;
    bool checked_prefix = false;

    while (n_decode < max_tokens) {
        if (llama_vocab_is_eog(vocab, new_token)) {
            break;
        }

        // Print token piece to stdout
        int32_t n = llama_token_to_piece(vocab, new_token, buf, sizeof(buf) - 1, 0, true);
        if (n > 0) {
            buf[n] = '\0';

            // Accumulate characters into response
            if (response_len + n < sizeof(response) - 1) {
                memcpy(response + response_len, buf, n);
                response_len += n;
                response[response_len] = '\0';
            }

            // Check if response is starting with COMMAND:
            if (!checked_prefix && response_len >= 8) {
                checked_prefix = true;
                if (strncmp(response, "COMMAND:", 8) == 0) {
                    is_command = true;
                } else {
                    // Not a command, print everything accumulated so far
                    printf("%s", response);
                    fflush(stdout);
                }
            } else if (checked_prefix && !is_command) {
                // Not a command, normal stream printing
                printf("%s", buf);
                fflush(stdout);
            }
        }

        // Prepare batch for next token decode
        batch.token[0] = new_token;
        batch.pos[0] = n_past;
        batch.n_seq_id[0] = 1;
        batch.seq_id[0][0] = 0;
        batch.logits[0] = 1;
        batch.n_tokens = 1;

        if (llama_decode(ctx, batch) != 0) {
            fprintf(stderr, "\ncshell: failed to decode generated token\n");
            break;
        }

        n_past++;
        n_decode++;

        new_token = llama_sampler_sample(smpl, ctx, -1);
    }

    // Flush any leftover text if the output was very short and never checked prefix
    if (!checked_prefix) {
        printf("%s", response);
        fflush(stdout);
    }

    printf("\n\n");
    fflush(stdout);

    // 7. Parse and execute suggested command if triggered
    if (is_command) {
        char *cmd = response + 8;
        // Trim leading whitespace
        while (*cmd == ' ' || *cmd == '\t' || *cmd == '\r' || *cmd == '\n') {
            cmd++;
        }
        // Trim trailing whitespace
        int cmd_len = (int)strlen(cmd);
        while (cmd_len > 0 && (cmd[cmd_len - 1] == ' ' || cmd[cmd_len - 1] == '\t' || cmd[cmd_len - 1] == '\r' || cmd[cmd_len - 1] == '\n')) {
            cmd[cmd_len - 1] = '\0';
            cmd_len--;
        }

        if (strlen(cmd) > 0) {
            printf("[AI suggested command]: %s\n", cmd);
            printf("Run this command? (y/n) [y]: ");
            fflush(stdout);

            int choice_char = getchar();
            // If user typed some other character, read remainder of the line to clear buffer
            if (choice_char != '\n' && choice_char != EOF) {
                int ch;
                while ((ch = getchar()) != '\n' && ch != EOF);
            }

            if (choice_char == 'y' || choice_char == 'Y' || choice_char == '\n') {
                printf("\nExecuting command...\n\n");
                int cmd_argc = 0;
                char **cmd_argv = parse_input(cmd, &cmd_argc);
                if (cmd_argv != NULL) {
                    execute_command(cmd_argv, cmd_argc);
                    free_parsed_input(cmd_argv, cmd_argc);
                }
            } else {
                printf("Command execution cancelled.\n");
            }
            printf("\n");
            fflush(stdout);
        }
    }

    // Clean up local resources
    llama_sampler_free(smpl);
    llama_batch_free(batch);
    free(tokens);
    free(sys_prompt);
}

void ai_cleanup(void) {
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
