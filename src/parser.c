#include "parser.h"
#include <stdlib.h>
#include <string.h>
#include <stdbool.h>

#define INITIAL_ARG_CAPACITY 16

char **parse_input(char *line, int *argc) {
    *argc = 0;
    if (line == NULL || strlen(line) == 0) {
        return NULL;
    }

    int capacity = INITIAL_ARG_CAPACITY;
    char **argv = malloc(capacity * sizeof(char *));
    if (argv == NULL) {
        return NULL;
    }

    int len = (int)strlen(line);
    int i = 0;
    bool in_quotes = false;
    char *token_start = NULL;

    while (i < len) {
        char c = line[i];

        if (in_quotes) {
            if (c == '"') {
                // End of quotes
                line[i] = '\0';
                in_quotes = false;
                // Move past closing quote
                i++;
                // If followed by space or null, terminate token.
                // If it's something else, let the loop continue (though malformed, standard behavior).
                token_start = NULL; 
            } else {
                if (token_start == NULL) {
                    token_start = &line[i];
                    
                    // Resize argv if needed
                    if (*argc >= capacity - 1) {
                        capacity *= 2;
                        char **new_argv = realloc(argv, capacity * sizeof(char *));
                        if (new_argv == NULL) {
                            free(argv);
                            return NULL;
                        }
                        argv = new_argv;
                    }
                    argv[*argc] = token_start;
                    (*argc)++;
                }
                i++;
            }
        } else {
            // Not in quotes
            if (c == ' ' || c == '\t' || c == '\n' || c == '\r') {
                // Whitespace
                line[i] = '\0';
                token_start = NULL;
                i++;
            } else if (c == '"') {
                // Start of quotes
                in_quotes = true;
                i++; // skip the quote character
            } else {
                // Regular character
                if (token_start == NULL) {
                    token_start = &line[i];
                    
                    // Resize argv if needed
                    if (*argc >= capacity - 1) {
                        capacity *= 2;
                        char **new_argv = realloc(argv, capacity * sizeof(char *));
                        if (new_argv == NULL) {
                            free(argv);
                            return NULL;
                        }
                        argv = new_argv;
                    }
                    argv[*argc] = token_start;
                    (*argc)++;
                }
                i++;
            }
        }
    }

    argv[*argc] = NULL; // NULL-terminate the argv list
    
    if (*argc == 0) {
        free(argv);
        return NULL;
    }

    return argv;
}

void free_parsed_input(char **argv, int argc) {
    (void)argc; // Unused parameter
    // Since argv elements point directly into the original line buffer,
    // we only need to free the array container itself.
    if (argv != NULL) {
        free(argv);
    }
}
