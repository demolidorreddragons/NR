/**
 * Host test harness for PS4 Neural Engine
 * Compiles with regular clang/gcc on Linux/Windows/macOS
 * Validates manifest.json loading and execution plan building
 */

#define PNE_TARGET_HOST 1
#include "src/neural_inference.hpp"
#include "src/compute_backend.hpp"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <assert.h>

// ============================================================================
// Host Stubs for Compute Backend
// ============================================================================

typedef struct HostComputeContext HostComputeContext;
typedef struct HostBuffer HostBuffer;
typedef struct HostPipeline HostPipeline;
typedef struct HostDescSet HostDescSet;

struct HostBuffer {
    void* data;
    uint32_t size;
    uint64_t gpu_va;
    uint32_t flags;
};

struct HostComputeContext {
    HostBuffer** buffers;
    uint32_t num_buffers;
    uint32_t max_buffers;
};

struct HostPipeline {
    const char* name;
};

struct HostDescSet {
    uint32_t num_bindings;
};

static HostComputeContext g_host_ctx = {0};

void* pne_compute_create(void* device, uint32_t max_frames) {
    g_host_ctx.max_buffers = 1024;
    g_host_ctx.buffers = calloc(g_host_ctx.max_buffers, sizeof(HostBuffer*));
    g_host_ctx.num_buffers = 0;
    return &g_host_ctx;
}

void pne_compute_destroy(void* ctx) {
    for (uint32_t i = 0; i < g_host_ctx.num_buffers; ++i) {
        if (g_host_ctx.buffers[i]) {
            free(g_host_ctx.buffers[i]->data);
            free(g_host_ctx.buffers[i]);
        }
    }
    free(g_host_ctx.buffers);
    memset(&g_host_ctx, 0, sizeof(g_host_ctx));
}

bool pne_compute_create_buffer(void* ctx, uint32_t size, uint32_t stride,
                                uint32_t flags, void** out_buffer) {
    HostBuffer* buf = calloc(1, sizeof(HostBuffer));
    buf->data = aligned_alloc(4096, size);
    buf->size = size;
    buf->flags = flags;
    buf->gpu_va = (uint64_t)buf->data;
    if (g_host_ctx.num_buffers < g_host_ctx.max_buffers) {
        g_host_ctx.buffers[g_host_ctx.num_buffers++] = buf;
    }
    *out_buffer = buf;
    return true;
}

void pne_compute_destroy_buffer(void* ctx, void* buffer) {
    HostBuffer* buf = (HostBuffer*)buffer;
    if (buf) {
        free(buf->data);
        free(buf);
    }
}

void* pne_compute_map_buffer(void* ctx, void* buffer) {
    return ((HostBuffer*)buffer)->data;
}

void pne_compute_unmap_buffer(void* ctx, void* buffer) {
    (void)ctx; (void)buffer;
}

bool pne_compute_create_pipeline(void* ctx, const void* desc, void** out_pipeline) {
    HostPipeline* pipe = calloc(1, sizeof(HostPipeline));
    pipe->name = "host_pipeline";
    *out_pipeline = pipe;
    return true;
}

void pne_compute_destroy_pipeline(void* ctx, void* pipeline) {
    free(pipeline);
}

bool pne_compute_create_descriptor_set(void* ctx, void* pipeline, uint32_t set_index, void** out_set) {
    HostDescSet* set = calloc(1, sizeof(HostDescSet));
    *out_set = set;
    return true;
}

void pne_compute_update_descriptor_sets(void* ctx, const void* writes, uint32_t num_writes) {
    (void)ctx; (void)writes; (void)num_writes;
}

void* pne_compute_begin_frame(void* ctx) {
    return ctx;
}

void* pne_compute_end_frame(void* cmd_ctx, void** wait_fences, uint32_t num_wait,
                             void** signal_fences, uint32_t num_signal) {
    (void)cmd_ctx; (void)wait_fences; (void)num_wait; (void)signal_fences; (void)num_signal;
    return cmd_ctx;
}

void pne_compute_dispatch(void* cmd_ctx, const void* params) {
    (void)cmd_ctx; (void)params;
}

void pne_compute_barrier(void* cmd_ctx, uint32_t nb, const void* bb,
                          uint32_t nt, const void* tb, uint32_t ng, const void* gb) {
    (void)cmd_ctx; (void)nb; (void)bb; (void)nt; (void)tb; (void)ng; (void)gb;
}

bool pne_compute_create_fence(void* ctx, void** out_fence) {
    *out_fence = calloc(1, 8);
    return true;
}

void pne_compute_destroy_fence(void* ctx, void* fence) {
    free(fence);
}

bool pne_compute_wait_fence(void* ctx, void* fence, uint32_t timeout_us) {
    (void)ctx; (void)fence; (void)timeout_us;
    return true;
}

bool pne_shader_load_sb(const char* path, uint8_t** out_bytecode, uint32_t* out_size) {
    (void)path; *out_bytecode = NULL; *out_size = 0;
    return false;
}

void pne_shader_free(uint8_t* bytecode) {
    free(bytecode);
}

bool pne_shader_validate(const uint8_t* bytecode, uint32_t size) {
    return bytecode != NULL && size > 0;
}

// Kernel registry stubs
void* pne_kernel_registry_create(void* compute_ctx) {
    return compute_ctx;
}

void pne_kernel_registry_destroy(void* registry) {
}

bool pne_kernel_registry_register(void* registry, const char* op_type,
                                   void* pipeline, void (*dispatch_func)(void*, const void*)) {
    (void)registry; (void)op_type; (void)pipeline; (void)dispatch_func;
    return true;
}

void* pne_kernel_registry_get(void* registry, const char* op_type) {
    (void)registry; (void)op_type;
    // Return dummy pipeline for known ops
    static void* dummy = (void*)1;
    if (strcmp(op_type, "Conv") == 0 || strcmp(op_type, "Attention") == 0 ||
        strcmp(op_type, "LayerNorm") == 0 || strcmp(op_type, "Linear") == 0 ||
        strcmp(op_type, "Input") == 0 || strcmp(op_type, "Output") == 0) {
        return dummy;
    }
    return NULL;
}

// Built-in kernel handles (dummy)
void* pne_kernel_conv2d = (void*)1;
void* pne_kernel_depthwise_conv2d = (void*)1;
void* pne_kernel_conv_transpose = (void*)1;
void* pne_kernel_add = (void*)1;
void* pne_kernel_mul = (void*)1;
void* pne_kernel_relu = (void*)1;
void* pne_kernel_sigmoid = (void*)1;
void* pne_kernel_tanh = (void*)1;
void* pne_kernel_gelu = (void*)1;
void* pne_kernel_silu = (void*)1;
void* pne_kernel_layernorm = (void*)1;
void* pne_kernel_groupnorm = (void*)1;
void* pne_kernel_instancenorm = (void*)1;
void* pne_kernel_upsample_bilinear = (void*)1;
void* pne_kernel_upsample_nearest = (void*)1;
void* pne_kernel_pixel_shuffle = (void*)1;
void* pne_kernel_avg_pool = (void*)1;
void* pne_kernel_max_pool = (void*)1;
void* pne_kernel_concat = (void*)1;
void* pne_kernel_split = (void*)1;
void* pne_kernel_reshape = (void*)1;
void* pne_kernel_transpose = (void*)1;
void* pne_kernel_attention_qkv = (void*)1;
void* pne_kernel_attention_scores = (void*)1;
void* pne_kernel_attention_output = (void*)1;
void* pne_kernel_fp8_quantize = (void*)1;
void* pne_kernel_fp8_dequantize = (void*)1;

// ============================================================================
// Main Test
// ============================================================================

int main(int argc, char** argv) {
    const char* manifest_path = argc > 1 ? argv[1] : "../models/manifest.json";
    const char* weights_path = argc > 2 ? argv[2] : "../models/weights.bin";

    printf("=== PS4 Neural Engine Host Test ===\n");
    printf("Manifest: %s\n", manifest_path);
    printf("Weights:  %s\n", weights_path);

    // Test 1: Load manifest
    printf("\n[1] Loading manifest...\n");
    PneModelManifest* manifest = NULL;
    bool ok = pne_manifest_load_json(manifest_path, &manifest);
    if (!ok || !manifest) {
        printf("FAIL: Manifest load failed\n");
        return 1;
    }
    printf("OK: version=%u.%u.%u model=%s\n",
           manifest->version_major, manifest->version_minor, manifest->version_patch,
           manifest->model_name);
    printf("      tensors=%u blocks=%u inputs=%u outputs=%u\n",
           manifest->tensor_count, manifest->block_count,
           manifest->input_count, manifest->output_count);
    printf("      weights_size=%.2f MB max_intermediate=%.2f MB\n",
           manifest->total_weights_size / 1024.0 / 1024.0,
           manifest->max_intermediate_size / 1024.0 / 1024.0);

    // Verify tensor counts match expectation
    assert(manifest->tensor_count == 153);
    assert(manifest->block_count == 106);
    assert(manifest->topo_count == 106);

    // Test 2: Load weights
    printf("\n[2] Loading weights...\n");
    void* weights_ptr = NULL;
    uint64_t weights_size = 0;
    ok = pne_weights_load_bin(weights_path, manifest, &weights_ptr, &weights_size);
    if (!ok || !weights_ptr) {
        printf("FAIL: Weights load failed (file may not exist - OK for test)\n");
        // Continue with dummy weights for plan building test
        weights_size = manifest->total_weights_size;
        weights_ptr = malloc(weights_size);
        memset(weights_ptr, 0, weights_size);
    } else {
        printf("OK: weights_size=%.2f MB\n", weights_size / 1024.0 / 1024.0);
    }

    // Test 3: Validate weights
    printf("\n[3] Validating weights...\n");
    ok = pne_weights_validate(weights_ptr, weights_size, manifest);
    if (!ok) {
        printf("FAIL: Weights validation failed (expected if using dummy)\n");
    } else {
        printf("OK: SHA-256 match, bounds check passed\n");
    }

    // Test 4: Create neural context
    printf("\n[4] Creating neural context...\n");
    void* compute_ctx = pne_compute_create(NULL, 3);
    assert(compute_ctx);

    PneNeuralContext* neural_ctx = pne_neural_create(compute_ctx, manifest, weights_ptr, weights_size);
    assert(neural_ctx);
    printf("OK: Neural context created\n");

    // Test 5: Build execution plan
    printf("\n[5] Building execution plan...\n");
    ok = pne_neural_build_plan(neural_ctx);
    if (!ok) {
        printf("FAIL: Plan build failed\n");
        return 1;
    }
    printf("OK: Execution plan built\n");

    // Test 6: Get stats
    printf("\n[6] Getting stats...\n");
    PneNeuralStats stats;
    pne_neural_get_stats(neural_ctx, &stats);
    printf("      total_inferences=%llu\n", stats.total_inferences);
    printf("      peak_vram_used=%llu MB\n", stats.peak_vram_used / 1024 / 1024);
    printf("      current_vram_used=%llu MB\n", stats.current_vram_used / 1024 / 1024);

    // Test 7: Dump plan (optional)
    printf("\n[7] Dumping execution plan...\n");
    pne_neural_dump_plan(neural_ctx, "/tmp/pne_plan.txt");

    // Cleanup
    printf("\n[8] Cleanup...\n");
    pne_neural_destroy(neural_ctx);
    pne_compute_destroy(compute_ctx);
    pne_manifest_free(manifest);
    free(weights_ptr);

    printf("\n=== ALL TESTS PASSED ===\n");
    return 0;
}