#include "ai.h"
#include <llama.h>
#include <ggml.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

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

    // Set the silent log callback (temporarily disabled for crash debugging)
    // llama_log_set(silent_log_callback, NULL);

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

void ai_query(const char *prompt) {
    if (model == NULL || ctx == NULL || vocab == NULL) {
        fprintf(stderr, "\ncshell: AI engine is not initialized\n");
        return;
    }
    printf("[debug] ai_query starting...\n"); fflush(stdout);

    // 1. Clear context memory to start fresh
    llama_memory_clear(llama_get_memory(ctx), true);

    printf("[debug] Clear memory done. Defining messages...\n"); fflush(stdout);

    // 2. Format the query using the model's chat template
    struct llama_chat_message chat[2];
    chat[0].role = "system";
    chat[0].content = "You are a helpful, concise AI coding and shell assistant. Give short, direct answers. Suggest terminal commands where appropriate.";
    chat[1].role = "user";
    chat[1].content = prompt;

    printf("[debug] Fetching chat template...\n"); fflush(stdout);
    const char * tmpl = llama_model_chat_template(model, NULL);
    printf("[debug] Chat template fetched: %s\n", tmpl ? "non-NULL" : "NULL"); fflush(stdout);
    if (tmpl == NULL) {
        tmpl = "{% for message in messages %}{{'<|im_start|>' + message['role'] + '\\n' + message['content'] + '<|im_end|>\\n'}}{% endfor %}{% if add_generation_prompt %}{{ '<|im_start|>assistant\\n' }}{% endif %}";
    }

    int32_t buf_size = 2 * (strlen(chat[0].content) + strlen(chat[1].content) + 256);
    char * formatted_prompt = malloc(buf_size);
    if (formatted_prompt == NULL) {
        fprintf(stderr, "\ncshell: out of memory allocating format buffer\n");
        return;
    }

    printf("[debug] Applying template (buf_size=%d)...\n", buf_size); fflush(stdout);
    int32_t formatted_len = llama_chat_apply_template(tmpl, chat, 2, true, formatted_prompt, buf_size);
    printf("[debug] Template applied. formatted_len=%d\n", formatted_len); fflush(stdout);
    if (formatted_len > buf_size) {
        buf_size = formatted_len + 1;
        char * new_prompt = realloc(formatted_prompt, buf_size);
        if (new_prompt == NULL) {
            free(formatted_prompt);
            fprintf(stderr, "\ncshell: out of memory reallocating format buffer\n");
            return;
        }
        formatted_prompt = new_prompt;
        printf("[debug] Re-applying template (buf_size=%d)...\n", buf_size); fflush(stdout);
        llama_chat_apply_template(tmpl, chat, 2, true, formatted_prompt, buf_size);
    }

    // 3. Tokenize formatted prompt
    int32_t n_tokens_max = formatted_len + 16;
    printf("[debug] Allocating token buffer (n_tokens_max=%d)...\n", n_tokens_max); fflush(stdout);
    llama_token * tokens = malloc(n_tokens_max * sizeof(llama_token));
    if (tokens == NULL) {
        fprintf(stderr, "\ncshell: out of memory allocating tokens\n");
        free(formatted_prompt);
        return;
    }

    printf("[debug] Tokenizing formatted prompt...\n"); fflush(stdout);
    int32_t n_tokens = llama_tokenize(vocab, formatted_prompt, formatted_len, tokens, n_tokens_max, true, true);
    printf("[debug] Tokenization completed. n_tokens=%d\n", n_tokens); fflush(stdout);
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
    printf("[debug] Initializing batch for %d tokens...\n", n_tokens); fflush(stdout);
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
    printf("[debug] Decoding prompt...\n"); fflush(stdout);
    if (llama_decode(ctx, batch) != 0) {
        fprintf(stderr, "\ncshell: failed to decode prompt\n");
        llama_sampler_free(smpl);
        llama_batch_free(batch);
        free(tokens);
        return;
    }

    printf("[debug] Prompt decoded. Sampling first token...\n"); fflush(stdout);
    printf("\n[AI Assistant]:\n");
    fflush(stdout);

    // 6. Token generation loop
    int32_t n_past = n_tokens;
    int32_t n_decode = 0;
    int32_t max_tokens = 256; // Max tokens limit per query
    
    llama_token new_token = llama_sampler_sample(smpl, ctx, -1);
    char buf[256];

    while (n_decode < max_tokens) {
        if (llama_vocab_is_eog(vocab, new_token)) {
            break;
        }

        // Print token piece to stdout
        int32_t n = llama_token_to_piece(vocab, new_token, buf, sizeof(buf) - 1, 0, true);
        if (n > 0) {
            buf[n] = '\0';
            printf("%s", buf);
            fflush(stdout);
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

    printf("\n\n");
    fflush(stdout);

    // Clean up local resources
    llama_sampler_free(smpl);
    llama_batch_free(batch);
    free(tokens);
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
