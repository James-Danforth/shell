#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "parser.h"
#include "executor.h"
#include "ai.h"

#ifdef _WIN32
#include <windows.h>
#include <direct.h>
#define getcwd _getcwd
#define PATH_MAX MAX_PATH
#else
#include <unistd.h>
#include <limits.h>
#endif

#define MAX_LINE 4096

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
    char cwd[PATH_MAX];
    if (getcwd(cwd, sizeof(cwd)) != NULL) {
        // Extract the last folder name for a cleaner prompt, or show full path
        printf("[%s] cshell> ", cwd);
    } else {
        printf("cshell> ");
    }
    fflush(stdout);
}

int main(int argc, char **argv) {
    setbuf(stdout, NULL);
    FILE *input = stdin;
    bool interactive = true;

    if (argc > 1) {
        // Run in script mode
        input = fopen(argv[1], "r");
        if (input == NULL) {
            fprintf(stderr, "cshell: cannot open script file '%s': ", argv[1]);
            perror("");
            return EXIT_FAILURE;
        }
        interactive = false;
    }

    char line[MAX_LINE];
    bool ai_loaded = false;
    int last_status = EXIT_SUCCESS;

    if (interactive) {
        printf("==========================================\n");
        printf(" Welcome to CShell (AI-Capable Version)  \n");
        printf(" Portability: Windows & Linux             \n");
        printf(" Prefix queries with '?' to ask AI.       \n");
        printf(" Type 'help' to see built-in commands.    \n");
        printf("==========================================\n\n");
    }

    // REPL Loop (Read-Eval-Print Loop)
    while (1) {
        if (interactive) {
            print_prompt();
        }

        // Read line of input
        if (fgets(line, sizeof(line), input) == NULL) {
            if (interactive) {
                printf("\nExiting cshell...\n");
            }
            break;
        }

        strip_newline(line);

        // Skip empty lines or comment lines (including shebang '#!')
        if (strlen(line) == 0 || line[0] == '#') {
            continue;
        }

        // Intercept AI queries prefixed with '?'
        if (line[0] == '?') {
            // Lazy load the model on first query
            if (!ai_loaded) {
                const char *model_path = getenv("CSHELL_MODEL");
                if (model_path == NULL) {
                    model_path = "model.gguf"; // Default model weights path
                }
                
                if (interactive) {
                    printf("[cshell] Loading AI model from '%s'... (this may take a few seconds)\n", model_path);
                    fflush(stdout);
                }
                
                if (ai_init(model_path)) {
                    ai_loaded = true;
                } else {
                    fprintf(stderr, "[cshell] Failed to load AI engine. Normal shell execution active.\n");
                    continue;
                }
            }
            
            // Run inference with the query prompt
            ai_query(&line[1]);
            continue;
        }

        // Parse line into arguments (modifies the buffer in-place)
        int parsed_argc = 0;
        char **parsed_argv = parse_input(line, &parsed_argc);

        if (parsed_argv != NULL) {
            // Execute the command
            int status = execute_command(parsed_argv, parsed_argc);
            last_status = status;
            
            // Free the container array (underlying strings reside in 'line' buffer)
            free_parsed_input(parsed_argv, parsed_argc);

            // Special exit code returned by built-in 'exit'
            if (status == -999) {
                if (interactive) {
                    printf("Exiting cshell...\n");
                }
                last_status = EXIT_SUCCESS;
                break;
            }
        }
    }

    if (!interactive) {
        fclose(input);
    }

    // Clean up AI model resources if they were loaded
    if (ai_loaded) {
        ai_cleanup();
    }

    return last_status;
}
