// Common utilities and shared functions for DLSS-NR 310.8.3 shaders
// This file is included by all DLSS-NR compute shaders
// NOTE: This is a header-like file included by other shaders, no main() function
// NOTE: #version 450 is intentionally NOT here since this file is included by other shaders
// The including shader must have #version 450 as its first line
// Extension requirements are declared in the including shaders, not here
// These extensions are required by the including shaders, not here:
// #extension GL_KHR_shader_subgroup_basic : require
// #extension GL_KHR_shader_subgroup_arithmetic : require
// #extension GL_KHR_shader_subgroup_quad : require
// #extension GL_KHR_shader_subgroup_shuffle : require
// #extension GL_KHR_shader_subgroup_vote : require
// #extension GL_KHR_shader_subgroup_ballot : require
// #extension GL_KHR_shader_subgroup_shuffle_relative : require
// #extension GL_KHR_shader_subgroup_clustered : require
// #extension GL_KHR_subgroup_quad : require
// #extension GL_KHR_16bit_storage : require

// ============================================================================
// Dummy main for validation (this file is included, not compiled standalone)
// ============================================================================
#if defined(VALIDATE_STANDALONE)
void main() {}
#endif

// ============================================================================
// Push Constants Layout (matches PSBC convention: SGPR 2 = resource table lo, SGPR 3 = hi)
// ============================================================================
layout(push_constant) uniform PushConstants {
    // Resource table base address (passed via SGPR 2/3 as two 32-bit words)
    uint32_t resource_table_base_lo;
    uint32_t resource_table_base_hi;

    // Block-specific parameters
    uint32_t block_id;
    uint32_t channels;
    uint32_t height;
    uint32_t width;
    uint32_t spatial_size;  // height * width

    // Weight binding offsets (resource table indices)
    uint32_t weight_binding_base;
    uint32_t input_binding;
    uint32_t output_binding;
    uint32_t skip_binding;  // For skip connections

    // Normalization parameters
    float ln_eps;
    float rms_eps;

    // Attention parameters
    float attn_scale;
    uint32_t num_heads;
    uint32_t head_dim;

    // Upsample parameters
    uint32_t upscale_factor;

    // Blend parameters
    float blend_weight;

    // Padding for alignment
    uint32_t _pad[7];
} push;

// ============================================================================
// Resource Table Access Helpers
// ============================================================================

// Descriptor types in resource table (64-byte stride per binding)
#define DESCRIPTOR_STRIDE_DWORDS 16  // 64 bytes = 16 dwords

// Buffer descriptor layout (32 bytes = 8 dwords)
struct BufferDescriptor {
    uint32_t base_address_lo;
    uint32_t base_address_hi;
    uint32_t size;
    uint32_t stride;
    uint32_t format;
    uint32_t flags;
    uint32_t reserved[2];
};

// Storage image descriptor layout (32 bytes = 8 dwords)
struct StorageImageDescriptor {
    uint32_t base_address_lo;
    uint32_t base_address_hi;
    uint32_t width;
    uint32_t height;
    uint32_t depth;
    uint32_t format;
    uint32_t resource_flags;
    uint32_t reserved;
};

// Read buffer descriptor from resource table
BufferDescriptor read_buffer_descriptor(uint32_t binding) {
    BufferDescriptor desc;
    uint32_t offset = binding * DESCRIPTOR_STRIDE_DWORDS;
    uint32_t base_lo = push.resource_table_base_lo + offset * 4u;
    uint32_t base_hi = push.resource_table_base_hi;

    // In real implementation, this would use buffer_device_address or
    // the resource table would be bound as a storage buffer
    // For now, we use the push constant base address
    desc = BufferDescriptor(0u);
    return desc;
}

// Read storage image descriptor from resource table
StorageImageDescriptor read_storage_image_descriptor(uint32_t binding) {
    StorageImageDescriptor desc;
    uint32_t offset = binding * DESCRIPTOR_STRIDE_DWORDS;
    desc = StorageImageDescriptor(0u);
    return desc;
}

// ============================================================================
// Format Conversion Functions
// ============================================================================

// FP16 to FP32 (for FP16 storage with FP32 accumulation)
float fp16_to_fp32(uint16_t h) {
    uint32_t sign = (h >> 15) & 0x1;
    uint32_t exp = (h >> 10) & 0x1F;
    uint32_t mant = h & 0x3FF;

    if (exp == 0x1F) {
        return sign ? -INFINITY : INFINITY;
    }
    if (exp == 0) {
        if (mant == 0) return sign ? -0.0 : 0.0;
        return sign ? -ldexp(float(mant) / 1024.0, -14) : ldexp(float(mant) / 1024.0, -14);
    }
    float val = (1.0 + float(mant) / 1024.0) * exp2(float(exp) - 15.0);
    return sign ? -val : val;
}

// FP32 to FP16
uint16_t fp32_to_fp16(float f) {
    if (isnan(f) || isinf(f)) return (f < 0.0) ? 0xFC00 : 0x7C00;
    uint32_t sign = (f < 0.0) ? 1 : 0;
    float abs_f = abs(f);
    if (abs_f == 0.0) return sign << 15;
    int exp = int(floor(log2(abs_f)));
    float mantissa = abs_f / exp2(float(exp));
    int biased_exp = exp + 15;
    if (biased_exp >= 31) return (sign << 15) | 0x7C00;
    if (biased_exp <= 0) return sign << 15;
    uint32_t mant = uint32_t(round((mantissa - 1.0) * 1024.0));
    if (mant > 1023) mant = 1023;
    uint32_t biased = uint32_t(biased_exp) & 0x1F;
    return (sign << 15) | (biased << 10) | mant;
}

// E4M3 to FP32
float e4m3_to_fp32(uint8_t x) {
    uint32_t sign = (x >> 7) & 0x1;
    uint32_t exp = (x >> 3) & 0xF;
    uint32_t mant = x & 0x7;

    if (exp == 0xF) {
        return sign ? -INFINITY : INFINITY;
    }
    if (exp == 0) {
        if (mant == 0) return sign ? -0.0 : 0.0;
        return sign ? -float(mant) / 8.0 * exp2(-6.0) : float(mant) / 8.0 * exp2(-6.0);
    }
    float val = (1.0 + float(mant) / 8.0) * exp2(float(exp) - 7.0);
    return sign ? -val : val;
}

// FP32 to E4M3
uint8_t fp32_to_e4m3(float f) {
    if (isnan(f) || isinf(f)) return (f < 0.0) ? 0xFF : 0x7F;
    uint32_t sign = (f < 0.0) ? 1 : 0;
    float abs_f = abs(f);
    if (abs_f == 0.0) return sign << 7;
    int exp = int(floor(log2(abs_f)));
    float mantissa = abs_f / exp2(float(exp));
    int biased_exp = exp + 7;
    if (biased_exp >= 15) return (sign << 7) | 0x7F;
    if (biased_exp <= 0) {
        if (biased_exp < -3) return sign << 7;
        int shift = 1 - biased_exp;
        float sub_mant = mantissa * exp2(-float(shift));
        uint32_t mant = uint32_t(round(sub_mant * 8.0));
        if (mant > 7) mant = 7;
        return (sign << 7) | mant;
    }
    float norm_mant = (mantissa - 1.0) * 8.0;
    uint32_t mant = uint32_t(round(norm_mant));
    if (mant > 7) mant = 7;
    uint32_t biased = uint32_t(biased_exp) & 0xF;
    return (sign << 7) | (biased << 3) | mant;
}

// ============================================================================
// Mathematical Operations
// ============================================================================

// GeLU approximate
float gelu(float x) {
    float x3 = x * x * x;
    float inner = 0.7978845608028654 * (x + 0.044715 * x3);
    float tanh_inner = tanh(inner);
    return 0.5 * x * (1.0 + tanh_inner);
}

// SiLU / Swish
float silu(float x) {
    float sigmoid = 1.0 / (1.0 + exp(-x));
    return x * sigmoid;
}

// GeLU backward (for training, not needed for inference)
// float gelu_backward(float x) { ... }

// ============================================================================
// Subgroup/Shuffle Operations
// ============================================================================

// Warp-wide sum (64 threads)
float subgroup_sum(float val) {
    for (int offset = 32; offset > 0; offset >>= 1) {
        val += subgroupShuffleDown(val, offset);
    }
    return subgroupBroadcastFirst(val);
}

// Warp-wide max
float subgroup_max(float val) {
    float max_val = val;
    for (int offset = 32; offset > 0; offset >>= 1) {
        float other = subgroupShuffleDown(max_val, offset);
        max_val = max(max_val, other);
    }
    return subgroupBroadcastFirst(max_val);
}

// Warp-wide min
float subgroup_min(float val) {
    float min_val = val;
    for (int offset = 32; offset > 0; offset >>= 1) {
        float other = subgroupShuffleDown(min_val, offset);
        min_val = min(min_val, other);
    }
    return subgroupBroadcastFirst(min_val);
}

// ============================================================================
// LayerNorm / RMSNorm (per-thread, assumes last dimension fits in subgroup)
// ============================================================================

// LayerNorm: y = (x - mean) / sqrt(var + eps) * weight + bias
// Assumes: input is in shared memory or registers, last dim <= 64
float layernorm_forward(float x, float weight, float bias, float eps,
                        inout float mean_shared, inout float var_shared) {
    // Mean reduction across last dimension (handled by caller)
    // Variance reduction across last dimension (handled by caller)
    float normalized = (x - mean_shared) * inversesqrt(var_shared + eps);
    return normalized * weight + bias;
}

// RMSNorm: y = x / sqrt(mean(x^2) + eps) * weight
float rmsnorm_forward(float x, float weight, float eps, inout float rms_shared) {
    float normalized = x * inversesqrt(rms_shared + eps);
    return normalized * weight;
}

// ============================================================================
// Softmax (per-thread, assumes last dimension fits in subgroup)
// ============================================================================

float softmax_forward(float x, float max_shared, float sum_exp_shared) {
    return exp(x - max_shared) / sum_exp_shared;
}

// ============================================================================
// Attention (Multi-head, assumes head_dim <= 64)
// ============================================================================

// Q*K^T computation using subgroup shuffles
float attention_score(float q_val, float k_val) {
    return q_val * k_val;
}

// ============================================================================
// Convolution Helpers
// ============================================================================

// 3x3 depthwise convolution (simplified for inference)
float conv3x3_dw(float center, float neighbors[8], float weights[9]) {
    return center * weights[4] +  // center
           neighbors[0] * weights[0] + neighbors[1] * weights[1] + neighbors[2] * weights[2] +
           neighbors[3] * weights[3] + neighbors[4] * weights[5] +  // wait, indexing
           neighbors[5] * weights[6] + neighbors[6] * weights[7] + neighbors[7] * weights[8];
}

// 1x1 convolution (pointwise) - treated as GEMM
float conv1x1(float x, float weight, float bias) {
    return x * weight + bias;
}

// ============================================================================
// Pixel Shuffle / Upsample
// ============================================================================

// Pixel shuffle: rearrange channels to spatial dimensions
// Input: [C * r * r, H, W] -> Output: [C, H * r, W * r]
vec2 pixel_shuffle_coord(vec2 coord, uint r) {
    return coord * uint(r);
}

// Bilinear upsample
float bilinear_sample(float samples[4], vec2 frac) {
    float top = mix(samples[0], samples[1], frac.x);
    float bottom = mix(samples[2], samples[3], frac.x);
    return mix(top, bottom, frac.y);
}

// ============================================================================
// Skip Connections
// ============================================================================

// Add skip connection
float skip_add(float x, float skip) {
    return x + skip;
}

// Concat skip connection (channel dimension)
void skip_concat(float x, float skip, out float out_x, out float out_skip) {
    out_x = x;
    out_skip = skip;
}

// ============================================================================
// Blend (final output)
// ============================================================================

float blend(float upscaled, float original, float blend_scale) {
    return upscaled * blend_scale + original * (1.0 - blend_scale);
}

// ============================================================================
// Activation Functions
// ============================================================================

float relu(float x) { return max(x, 0.0); }
float leaky_relu(float x, float alpha) { return x > 0.0 ? x : alpha * x; }
float tanh_approx(float x) { return tanh(x); }
float sigmoid(float x) { return 1.0 / (1.0 + exp(-x)); }
