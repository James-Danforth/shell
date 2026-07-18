#ifndef AI_H
#define AI_H

#include <stdbool.h>

/**
 * Initializes the llama.cpp backend, loads the model from the specified file,
 * and creates the context.
 *
 * @param model_path Path to the GGUF model weights file.
 * @return true on success, false on failure.
 */
bool ai_init(const char *model_path);

/**
 * Runs inference on the given prompt, streaming the response directly to stdout.
 *
 * @param prompt User prompt string.
 */
void ai_query(const char *prompt);

/**
 * Frees llama context, model weights, and backend resources.
 */
void ai_cleanup(void);

#endif // AI_H
