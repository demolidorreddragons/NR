/**
 * @file neural_kernels.cpp
 * @brief Built-in Kernel Registration for PS4 Neural Engine
 *
 * Registers the 9 validated compute kernels for OpenDLSS-NR.
 * Kernels are loaded from .sb files compiled via PSBC for GCN8 (gfx804).
 * Includes 3 separate attention kernels (QKV, Scores, Output) for ViT blocks.
 */

#include "neural_inference.hpp"
#include "compute_backend.hpp"
#include <gnm.h>
#include <kernel.h>
#include <stdio.h>
#include <string.h>

namespace pne {
namespace neural {

// ============================================================================
// Kernel Paths (on PS4: /data/PS4NeuralEngine/shaders/)
// ============================================================================

static const char* KERNEL_PATHS[] = {
    "gemm_tiled_fp16.sb",
    "conv2d_im2col.sb",
    "pointwise_fused.sb",
    "layernorm.sb",
    "attention_qkv.sb",         // Attention QKV projection
    "attention_scores.sb",      // Attention scores (Q*K^T)
    "attention_output.sb",      // Attention output (scores*V)
    "upsample_pixel_shuffle.sb",
    "fp8_quantize_dequantize.sb"
};

static const char* KERNEL_NAMES[] = {
    "GEMM",
    "Conv2D",
    "Pointwise",
    "LayerNorm",
    "Attention_QKV",
    "Attention_Scores",
    "Attention_Output",
    "PixelShuffle",
    "FP8Quant"
};

static const uint32_t NUM_BUILTIN_KERELS = 9;

// ============================================================================
// Pipeline Descriptors for Each Kernel
// ============================================================================

// GEMM: 2 SRVs (A, B) + 1 UAV (C) + push constants (M, N, K, lda, ldb, ldc)
static PneComputePipelineDesc GEMM_DESC = {
    .shader = { nullptr, 0, "main" },
    .layout = {
        .num_sets = 1,
        .sets = {{
            .num_bindings = 3,
            .bindings = {{
                {0, 0, 1, 0},  // SRV: Input A
                {1, 0, 1, 0},  // SRV: Input B
                {2, 1, 1, 0},  // UAV: Output C
            }}
        }}
    },
    .push_constant_size = 6 * sizeof(uint32_t),  // M, N, K, lda, ldb, ldc
    .push_constant_register_space = 0
};

// Conv2D im2col: 2 SRVs (input, weight) + 1 UAV (output) + push constants
static PneComputePipelineDesc CONV2D_DESC = {
    .shader = { nullptr, 0, "main" },
    .layout = {
        .num_sets = 1,
        .sets = {{
            .num_bindings = 3,
            .bindings = {{
                {0, 0, 1, 0},  // SRV: Input
                {1, 0, 1, 0},  // SRV: Weight
                {2, 1, 1, 0},  // UAV: Output
            }}
        }}
    },
    .push_constant_size = 12 * sizeof(uint32_t),  // N,C,H,W, K,kH,kW, stride,pad,dil, groups
    .push_constant_register_space = 0
};

// Pointwise fused: 2 SRVs (A, B) + 1 UAV (out) + push constants (op, params)
static PneComputePipelineDesc POINTWISE_DESC = {
    .shader = { nullptr, 0, "main" },
    .layout = {
        .num_sets = 1,
        .sets = {{
            .num_bindings = 3,
            .bindings = {{
                {0, 0, 1, 0},  // SRV: Input A
                {1, 0, 1, 0},  // SRV: Input B (optional)
                {2, 1, 1, 0},  // UAV: Output
            }}
        }}
    },
    .push_constant_size = 8 * sizeof(uint32_t),  // op, num_elements, alpha, beta, etc.
    .push_constant_register_space = 0
};

// LayerNorm: 1 SRV (input) + 2 SRVs (weight, bias) + 1 UAV (output)
static PneComputePipelineDesc LAYERNORM_DESC = {
    .shader = { nullptr, 0, "main" },
    .layout = {
        .num_sets = 1,
        .sets = {{
            .num_bindings = 4,
            .bindings = {{
                {0, 0, 1, 0},  // SRV: Input
                {1, 0, 1, 0},  // SRV: Weight (gamma)
                {2, 0, 1, 0},  // SRV: Bias (beta)
                {3, 1, 1, 0},  // UAV: Output
            }}
        }}
    },
    .push_constant_size = 4 * sizeof(uint32_t),  // num_rows, row_stride, eps, flags
    .push_constant_register_space = 0
};

// Attention QKV: 1 SRV (input) + 3 UAVs (Q, K, V)
static PneComputePipelineDesc ATTENTION_QKV_DESC = {
    .shader = { nullptr, 0, "main" },
    .layout = {
        .num_sets = 1,
        .sets = {{
            .num_bindings = 4,
            .bindings = {{
                {0, 0, 1, 0},  // SRV: Input
                {1, 1, 1, 0},  // UAV: Q
                {2, 1, 1, 0},  // UAV: K
                {3, 1, 1, 0},  // UAV: V
            }}
        }}
    },
    .push_constant_size = 5 * sizeof(uint32_t),  // seq_len, head_dim, num_heads, hidden_dim, bias
    .push_constant_register_space = 0
};

// Attention Scores: 2 SRVs (Q, K) + 1 UAV (scores)
static PneComputePipelineDesc ATTENTION_SCORES_DESC = {
    .shader = { nullptr, 0, "main" },
    .layout = {
        .num_sets = 1,
        .sets = {{
            .num_bindings = 3,
            .bindings = {{
                {0, 0, 1, 0},  // SRV: Q
                {1, 0, 1, 0},  // SRV: K
                {2, 1, 1, 0},  // UAV: Scores
            }}
        }}
    },
    .push_constant_size = 6 * sizeof(uint32_t),  // seq_len, head_dim, num_heads, scale, mask_type, causal
    .push_constant_register_space = 0
};

// Attention Output: 2 SRVs (scores, V) + 1 UAV (output)
static PneComputePipelineDesc ATTENTION_OUTPUT_DESC = {
    .shader = { nullptr, 0, "main" },
    .layout = {
        .num_sets = 1,
        .sets = {{
            .num_bindings = 3,
            .bindings = {{
                {0, 0, 1, 0},  // SRV: Scores
                {1, 0, 1, 0},  // SRV: V
                {2, 1, 1, 0},  // UAV: Output
            }}
        }}
    },
    .push_constant_size = 4 * sizeof(uint32_t),  // seq_len, head_dim, num_heads, out_dim
    .push_constant_register_space = 0
};

// Pixel Shuffle (upsample): 1 SRV (input) + 1 UAV (output)
static PneComputePipelineDesc PIXEL_SHUFFLE_DESC = {
    .shader = { nullptr, 0, "main" },
    .layout = {
        .num_sets = 1,
        .sets = {{
            .num_bindings = 2,
            .bindings = {{
                {0, 0, 1, 0},  // SRV: Input
                {1, 1, 1, 0},  // UAV: Output
            }}
        }}
    },
    .push_constant_size = 5 * sizeof(uint32_t),  // C, H, W, upscale_factor, mode
    .push_constant_register_space = 0
};

// FP8 Quantize/Dequantize: 1 SRV + 1 UAV
static PneComputePipelineDesc FP8_DESC = {
    .shader = { nullptr, 0, "main" },
    .layout = {
        .num_sets = 1,
        .sets = {{
            .num_bindings = 2,
            .bindings = {{
                {0, 0, 1, 0},  // SRV: Input
                {1, 1, 1, 0},  // UAV: Output
            }}
        }}
    },
    .push_constant_size = 4 * sizeof(uint32_t),  // num_elements, op_type, scale, zero_point
    .push_constant_register_space = 0
};

static PneComputePipelineDesc* KERNEL_DESCS[] = {
    &GEMM_DESC,
    &CONV2D_DESC,
    &POINTWISE_DESC,
    &LAYERNORM_DESC,
    &ATTENTION_QKV_DESC,
    &ATTENTION_SCORES_DESC,
    &ATTENTION_OUTPUT_DESC,
    &PIXEL_SHUFFLE_DESC,
    &FP8_DESC
};

// ============================================================================
// Kernel Loading & Registration
// ============================================================================

bool pne_kernels_load_and_register(void* compute_ctx, const char* shader_root) {
    if (!compute_ctx || !shader_root) return false;

    char path[512];
    uint32_t loaded = 0;

    for (uint32_t i = 0; i < NUM_BUILTIN_KERELS; ++i) {
        // Build full path
        snprintf(path, sizeof(path), "%s/%s", shader_root, KERNEL_PATHS[i]);

        // Load .sb binary
        uint8_t* bytecode = nullptr;
        uint32_t bytecode_size = 0;

        if (!pne_shader_load_sb(path, &bytecode, &bytecode_size)) {
            klog("[PNE] Failed to load kernel: %s", KERNEL_PATHS[i]);
            continue;
        }

        if (!pne_shader_validate(bytecode, bytecode_size)) {
            klog("[PNE] Invalid kernel binary: %s", KERNEL_PATHS[i]);
            pne_shader_free(bytecode);
            continue;
        }

        // Update descriptor with loaded bytecode
        KERNEL_DESCS[i]->shader.bytecode = bytecode;
        KERNEL_DESCS[i]->shader.bytecode_size = bytecode_size;

        // Create pipeline
        PneComputePipelineHandle pipeline = nullptr;
        if (!pne_compute_create_pipeline(compute_ctx, KERNEL_DESCS[i], &pipeline)) {
            klog("[PNE] Failed to create pipeline: %s", KERNEL_NAMES[i]);
            pne_shader_free(bytecode);
            continue;
        }

        // Register in kernel registry (global extern handles)
        // These are defined in neural_inference.cpp
        switch (i) {
            case 0: pne_kernel_gemm_tiled_fp16 = pipeline; break;
            case 1: pne_kernel_conv2d_im2col = pipeline; break;
            case 2: pne_kernel_pointwise_fused = pipeline; break;
            case 3: pne_kernel_layernorm = pipeline; break;
            case 4: pne_kernel_attention_qkv = pipeline; break;
            case 5: pne_kernel_attention_scores = pipeline; break;
            case 6: pne_kernel_attention_output = pipeline; break;
            case 7: pne_kernel_upsample_pixel_shuffle = pipeline; break;
            case 8: pne_kernel_fp8_quantize_dequantize = pipeline; break;
        }

        klog("[PNE] Loaded kernel: %s (%s)", KERNEL_NAMES[i], KERNEL_PATHS[i]);
        loaded++;

        // Bytecode no longer needed after pipeline creation
        pne_shader_free(bytecode);
    }

    klog("[PNE] Kernel loading complete: %u/%u kernels loaded", loaded, NUM_BUILTIN_KERELS);
    return loaded == NUM_BUILTIN_KERELS;
}

void pne_kernels_unregister_all(void) {
    // Pipeline handles are destroyed by compute backend on context destroy
    // Just null out the extern handles
    pne_kernel_gemm_tiled_fp16 = nullptr;
    pne_kernel_conv2d_im2col = nullptr;
    pne_kernel_pointwise_fused = nullptr;
    pne_kernel_layernorm = nullptr;
    pne_kernel_attention_qkv = nullptr;
    pne_kernel_attention_scores = nullptr;
    pne_kernel_attention_output = nullptr;
    pne_kernel_upsample_pixel_shuffle = nullptr;
    pne_kernel_fp8_quantize_dequantize = nullptr;
}

bool pne_kernels_are_loaded(void) {
    return pne_kernel_gemm_tiled_fp16 != nullptr &&
           pne_kernel_conv2d_im2col != nullptr &&
           pne_kernel_pointwise_fused != nullptr &&
           pne_kernel_layernorm != nullptr &&
           pne_kernel_attention_qkv != nullptr &&
           pne_kernel_attention_scores != nullptr &&
           pne_kernel_attention_output != nullptr &&
           pne_kernel_upsample_pixel_shuffle != nullptr &&
           pne_kernel_fp8_quantize_dequantize != nullptr;
}

// ============================================================================
// Dispatch Helpers (called from neural_inference.cpp execution plan)
// ============================================================================

void pne_dispatch_gemm(PneCommandContext* cmd_ctx, PneDispatchParams* params,
                       uint32_t M, uint32_t N, uint32_t K,
                       PneBuffer* A, PneBuffer* B, PneBuffer* C) {
    if (!params || !pne_kernel_gemm_tiled_fp16) return;

    params->pipeline = pne_kernel_gemm_tiled_fp16;
    params->push_constant_size = 6 * sizeof(uint32_t);
    uint32_t push_consts[6] = { M, N, K, K, K, N };  // lda=K, ldb=K, ldc=N
    memcpy(params->push_constants, push_consts, params->push_constant_size);

    params->group_x = (N + 15) / 16;
    params->group_y = (M + 15) / 16;
    params->group_z = 1;

    pne_compute_dispatch(cmd_ctx, params);
}

void pne_dispatch_conv2d(PneCommandContext* cmd_ctx, PneDispatchParams* params,
                          const PneConvParams* conv_params,
                          PneBuffer* input, PneBuffer* weight, PneBuffer* output) {
    if (!params || !pne_kernel_conv2d_im2col || !conv_params) return;

    params->pipeline = pne_kernel_conv2d_im2col;
    params->push_constant_size = 12 * sizeof(uint32_t);
    uint32_t push_consts[12] = {
        conv_params->N, conv_params->C, conv_params->H, conv_params->W,
        conv_params->K, conv_params->kH, conv_params->kW,
        conv_params->stride, conv_params->pad, conv_params->dilation,
        conv_params->groups, 0
    };
    memcpy(params->push_constants, push_consts, params->push_constant_size);

    params->group_x = (conv_params->W + 15) / 16;
    params->group_y = (conv_params->H + 15) / 16;
    params->group_z = conv_params->N;

    pne_compute_dispatch(cmd_ctx, params);
}

void pne_dispatch_pointwise(PneCommandContext* cmd_ctx, PneDispatchParams* params,
                             PnePointwiseOp op,
                             PneBuffer* A, PneBuffer* B, PneBuffer* out,
                             uint32_t num_elements,
                             float alpha, float beta) {
    if (!params || !pne_kernel_pointwise_fused) return;

    params->pipeline = pne_kernel_pointwise_fused;
    params->push_constant_size = 8 * sizeof(uint32_t);
    uint32_t push_consts[8] = {
        (uint32_t)op, num_elements,
        *(uint32_t*)&alpha, *(uint32_t*)&beta,  // float as bits
        0, 0, 0, 0
    };
    memcpy(params->push_constants, push_consts, params->push_constant_size);

    params->group_x = (num_elements + 255) / 256;
    params->group_y = 1;
    params->group_z = 1;

    pne_compute_dispatch(cmd_ctx, params);
}

void pne_dispatch_layernorm(PneCommandContext* cmd_ctx, PneDispatchParams* params,
                             PneBuffer* input, PneBuffer* weight, PneBuffer* bias,
                             PneBuffer* output,
                             uint32_t num_rows, uint32_t row_stride,
                             float eps) {
    if (!params || !pne_kernel_layernorm) return;

    params->pipeline = pne_kernel_layernorm;
    params->push_constant_size = 4 * sizeof(uint32_t);
    uint32_t push_consts[4] = { num_rows, row_stride, *(uint32_t*)&eps, 0 };
    memcpy(params->push_constants, push_consts, params->push_constant_size);

    params->group_x = num_rows;
    params->group_y = 1;
    params->group_z = 1;

    pne_compute_dispatch(cmd_ctx, params);
}

// Three-step attention dispatch (QKV → Scores → Output)
void pne_dispatch_attention(PneCommandContext* cmd_ctx, PneDispatchParams* params,
                             PneBuffer* input, PneBuffer* Q, PneBuffer* K, PneBuffer* V,
                             PneBuffer* scores, PneBuffer* output,
                             uint32_t seq_len, uint32_t head_dim,
                             uint32_t num_heads, float scale,
                             bool causal) {
    if (!params || !pne_kernel_attention_qkv || !pne_kernel_attention_scores || !pne_kernel_attention_output) return;

    // Step 1: QKV projection (input → Q, K, V)
    params->pipeline = pne_kernel_attention_qkv;
    params->push_constant_size = 5 * sizeof(uint32_t);
    uint32_t push_consts_qkv[5] = { seq_len, head_dim, num_heads, head_dim * num_heads, 0 };
    memcpy(params->push_constants, push_consts_qkv, params->push_constant_size);
    params->group_x = (head_dim * num_heads + 15) / 16;
    params->group_y = seq_len;
    params->group_z = 1;
    pne_compute_dispatch(cmd_ctx, params);

    // Barrier between QKV and Scores
    Gnm::GlobalBarrier barrier;
    barrier.init(Gnm::kGlobalBarrierSyncAll, Gnm::kGlobalBarrierAccessAll);
    pne_compute_barrier(cmd_ctx, 0, nullptr, 0, nullptr, 1, &barrier);

    // Step 2: Scores (Q, K → scores)
    params->pipeline = pne_kernel_attention_scores;
    params->push_constant_size = 6 * sizeof(uint32_t);
    uint32_t push_consts_scores[6] = { seq_len, head_dim, num_heads,
                                        *(uint32_t*)&scale, causal ? 1 : 0, 0 };
    memcpy(params->push_constants, push_consts_scores, params->push_constant_size);
    params->group_x = (seq_len + 15) / 16;
    params->group_y = (seq_len + 15) / 16;
    params->group_z = num_heads;
    pne_compute_dispatch(cmd_ctx, params);

    // Barrier between Scores and Output
    pne_compute_barrier(cmd_ctx, 0, nullptr, 0, nullptr, 1, &barrier);

    // Step 3: Output (scores, V → output)
    params->pipeline = pne_kernel_attention_output;
    params->push_constant_size = 4 * sizeof(uint32_t);
    uint32_t push_consts_output[4] = { seq_len, head_dim, num_heads, head_dim * num_heads };
    memcpy(params->push_constants, push_consts_output, params->push_constant_size);
    params->group_x = (head_dim * num_heads + 15) / 16;
    params->group_y = seq_len;
    params->group_z = 1;
    pne_compute_dispatch(cmd_ctx, params);
}

void pne_dispatch_pixel_shuffle(PneCommandContext* cmd_ctx, PneDispatchParams* params,
                                 PneBuffer* input, PneBuffer* output,
                                 uint32_t C, uint32_t H, uint32_t W,
                                 uint32_t upscale_factor) {
    if (!params || !pne_kernel_upsample_pixel_shuffle) return;

    params->pipeline = pne_kernel_upsample_pixel_shuffle;
    params->push_constant_size = 5 * sizeof(uint32_t);
    uint32_t push_consts[5] = { C, H, W, upscale_factor, 0 };  // mode=0 (pixel shuffle)
    memcpy(params->push_constants, push_consts, params->push_constant_size);

    params->group_x = (W * upscale_factor + 15) / 16;
    params->group_y = (H * upscale_factor + 15) / 16;
    params->group_z = C;

    pne_compute_dispatch(cmd_ctx, params);
}

void pne_dispatch_fp8(PneCommandContext* cmd_ctx, PneDispatchParams* params,
                       PneBuffer* input, PneBuffer* output,
                       uint32_t num_elements,
                       uint32_t op_type,  // 0=quantize, 1=dequantize
                       float scale, float zero_point) {
    if (!params || !pne_kernel_fp8_quantize_dequantize) return;

    params->pipeline = pne_kernel_fp8_quantize_dequantize;
    params->push_constant_size = 4 * sizeof(uint32_t);
    uint32_t push_consts[4] = { num_elements, op_type,
                                *(uint32_t*)&scale, *(uint32_t*)&zero_point };
    memcpy(params->push_constants, push_consts, params->push_constant_size);

    params->group_x = (num_elements + 255) / 256;
    params->group_y = 1;
    params->group_z = 1;

    pne_compute_dispatch(cmd_ctx, params);
}

}  // namespace neural
}  // namespace pne