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

    // Set the silent log callback (temporarily disabled to print loading errors)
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

    // 1. Clear context memory to start fresh
    llama_memory_clear(llama_get_memory(ctx), true);

    // 2. Tokenize prompt
    int32_t n_tokens_max = (int32_t)strlen(prompt) + 16;
    llama_token * tokens = malloc(n_tokens_max * sizeof(llama_token));
    if (tokens == NULL) {
        fprintf(stderr, "\ncshell: out of memory allocating tokens\n");
        return;
    }

    int32_t n_tokens = llama_tokenize(vocab, prompt, (int32_t)strlen(prompt), tokens, n_tokens_max, true, true);
    if (n_tokens < 0) {
        // Tokenization buffer too small, retry with exact size required
        free(tokens);
        n_tokens_max = -n_tokens;
        tokens = malloc(n_tokens_max * sizeof(llama_token));
        n_tokens = llama_tokenize(vocab, prompt, (int32_t)strlen(prompt), tokens, n_tokens_max, true, true);
        if (n_tokens < 0) {
            fprintf(stderr, "\ncshell: failed to tokenize prompt\n");
            return;
        }
    }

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
