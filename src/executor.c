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
#endif

// Forward declarations of built-ins
static int cshell_cd(char **argv, int argc);
static int cshell_exit(char **argv, int argc);
static int cshell_help(char **argv, int argc);

// Structure for built-in commands
struct builtin {
    const char *name;
    int (*func)(char **, int);
};

static struct builtin builtins[] = {
    {"cd", cshell_cd},
    {"exit", cshell_exit},
    {"help", cshell_help},
};

static int num_builtins(void) {
    return sizeof(builtins) / sizeof(struct builtin);
}

// Built-in command implementations
static int cshell_cd(char **argv, int argc) {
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
            fprintf(stderr, "cshell: cd: home directory not found\n");
            return 1;
        }
        argv[1] = (char *)home;
    }

#ifdef _WIN32
    if (!SetCurrentDirectoryA(argv[1])) {
        fprintf(stderr, "cshell: cd: %s: Directory not found or access denied\n", argv[1]);
        return 1;
    }
#else
    if (chdir(argv[1]) != 0) {
        perror("cshell: cd");
        return 1;
    }
#endif
    return 0;
}

static int cshell_exit(char **argv, int argc) {
    (void)argv;
    (void)argc;
    // Return a special code to tell the main loop to exit
    return -999;
}

static int cshell_help(char **argv, int argc) {
    (void)argv;
    (void)argc;
    printf("\n--- CShell (Skeleton) ---\n");
    printf("Type program names and arguments, then hit enter.\n");
    printf("The following commands are built-in:\n");
    for (int i = 0; i < num_builtins(); i++) {
        printf("  %s\n", builtins[i].name);
    }
    printf("Use 'exit' to close the shell.\n\n");
    return 0;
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
        fprintf(stderr, "cshell: memory allocation failed for command string\n");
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
            fprintf(stderr, "cshell: command not found: %s\n", argv[0]);
        } else {
            fprintf(stderr, "cshell: failed to execute process (Error %lu)\n", err);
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
            fprintf(stderr, "cshell: command not found or execution failed: %s\n", argv[0]);
        }
        exit(EXIT_FAILURE);
    } else if (pid < 0) {
        // fork error
        perror("cshell fork failed");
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
