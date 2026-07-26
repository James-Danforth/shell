#ifndef AI_H
#define AI_H

#include <stdbool.h>

#define MAX_HISTORY 64
#define MAX_API_KEY_LEN 256
#define MAX_MODEL_NAME_LEN 128

/**
 * Initializes the AI engine, loading/verifying the Gemini API key.
 *
 * @param model_path Unused (retained for signature compatibility).
 * @return true on success (key found), false on failure.
 */
bool ai_init(const char *model_path);

void ai_query(const char *prompt);
void ai_query_with_context(const char *prompt, const char *context);
void ai_query_diagnose(const char *log_content);

/**
 * Cleans up AI history and allocations.
 */
void ai_cleanup(void);
void set_shell_var(const char *name, const char *value);
const char *get_shell_var(const char *name);

void append_to_session_log(const char *cmd, int status, const char *stdout_log, const char *stderr_log);
char *get_session_log_string(void);
int execute_line(char *line, bool interactive, bool *ai_loaded);

char *ai_query_editor(const char *file_content, const char *query, const char *filename);
char *get_ai_response_string(const char *prompt);
int handle_command_failure(const char *cmd, int exit_code);

#endif // AI_H
