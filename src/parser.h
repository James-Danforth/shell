#ifndef PARSER_H
#define PARSER_H

/**
 * Parses a single command line string into an array of argument strings (argv).
 * Respects double quotes (e.g. cd "C:\Program Files" counts as one argument).
 *
 * @param line The raw input string (will be modified in-place during tokenization).
 * @param argc Pointer to an integer where the number of parsed arguments will be stored.
 * @return Dynamically allocated array of strings, NULL-terminated, or NULL on error/empty.
 */
char **parse_input(char *line, int *argc);

/**
 * Frees the memory allocated by parse_input.
 *
 * @param argv The argument array to free.
 * @param argc The number of arguments in the array.
 */
void free_parsed_input(char **argv, int argc);

#endif // PARSER_H
