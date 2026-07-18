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
    (void)argc;
    (void)argv;
    
    char line[MAX_LINE];

    printf("==========================================\n");
    printf(" Welcome to CShell (Skeleton Version)     \n");
    printf(" Portability: Windows & Linux             \n");
    printf(" Type 'help' to see built-in commands.    \n");
    printf("==========================================\n\n");

    // REPL Loop (Read-Eval-Print Loop)
    while (1) {
        print_prompt();

        // Read line of input
        if (fgets(line, sizeof(line), stdin) == NULL) {
            // End of File (Ctrl+D on Linux, Ctrl+Z on Windows)
            printf("\nExiting cshell...\n");
            break;
        }

        strip_newline(line);

        // Skip empty lines or comment lines
        if (strlen(line) == 0 || line[0] == '#') {
            continue;
        }

        /*
         * ====================================================================
         * FUTURE AI INTEGRATION HOOKS (llama.cpp)
         * ====================================================================
         * 
         * Option C (Embedded C API) will be integrated here:
         * 
         * 1. Interactive AI Assistant Prefix (e.g. "?how do I check memory")
         *    if (line[0] == '?') {
         *        // Extract prompt: char *prompt = &line[1];
         *        // Invoke llama.cpp direct C API inference context:
         *        // run_llama_inference(llama_ctx, prompt);
         *        continue;
         *    }
         * 
         * 2. Command suggestions on failure:
         *    If execute_command fails, we can catch the error and pass the command to
         *    llama.cpp context for an autocomplete suggestion or correction recommendation.
         * 
         * 3. Lazy initialization:
         *    Before the loop, we will set up the model context pointer:
         *    llama_model *model = NULL;
         *    llama_context *ctx = NULL;
         *    On first AI prompt or on background startup thread, load the model.
         * ====================================================================
         */

        // Parse line into arguments (modifies the buffer in-place)
        int parsed_argc = 0;
        char **parsed_argv = parse_input(line, &parsed_argc);

        if (parsed_argv != NULL) {
            // Execute the command
            int status = execute_command(parsed_argv, parsed_argc);
            
            // Free the container array (underlying strings reside in 'line' buffer)
            free_parsed_input(parsed_argv, parsed_argc);

            // Special exit code returned by built-in 'exit'
            if (status == -999) {
                printf("Exiting cshell...\n");
                break;
            }
        }
    }

    return EXIT_SUCCESS;
}
