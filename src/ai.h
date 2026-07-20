#ifndef AI_H
#define AI_H

#include <stdbool.h>

/**
 * Initializes the AI engine, loading/verifying the Gemini API key.
 *
 * @param model_path Unused (retained for signature compatibility).
 * @return true on success (key found), false on failure.
 */
bool ai_init(const char *model_path);

/**
 * Runs the ReAct agent loop using Google Gemini API, sending requests via curl,
 * and presenting the output to the user.
 *
 * @param prompt User prompt string.
 */
void ai_query(const char *prompt);

/**
 * Cleans up AI history and allocations.
 */
void ai_cleanup(void);

#endif // AI_H
