#include "cpu_reference.h"
#include <cmath>
#include <algorithm>
#include <cstring>
#include <stdexcept>
#include <map>

namespace pne::gcn8::cpu_ref {

// TensorFormat element sizes
size_t Tensor::element_size(TensorFormat fmt) {
    switch (fmt) {
        case TensorFormat::FP32: return 4;
        case TensorFormat::FP16: return 2;
        case TensorFormat::E4M3: return 1;
        case TensorFormat::INT32: return 4;
        case TensorFormat::UINT8: return 1;
    }
    return 0;
}

size_t TensorView::byte_size() const {
    return num_elements * Tensor::element_size(format);
}

float TensorView::get_float(size_t index) const {
    if (index >= num_elements) return 0.0f;

    switch (format) {
        case TensorFormat::FP32: {
            const float* ptr = static_cast<const float*>(data);
            return ptr[index];
        }
        case TensorFormat::FP16: {
            const uint16_t* ptr = static_cast<const uint16_t*>(data);
            // FP16 to FP32 conversion
            uint16_t h = ptr[index];
            uint32_t sign = (h >> 15) & 0x1;
            uint32_t exp = (h >> 10) & 0x1F;
            uint32_t mant = h & 0x3FF;

            if (exp == 0x1F) { // Inf/NaN
                return sign ? -INFINITY : INFINITY;
            }
            if (exp == 0) { // Subnormal or zero
                if (mant == 0) return sign ? -0.0f : 0.0f;
                // Subnormal
                float val = ldexpf(static_cast<float>(mant) / 1024.0f, -14);
                return sign ? -val : val;
            }
            // Normal
            float val = ldexpf(1.0f + static_cast<float>(mant) / 1024.0f, static_cast<int>(exp) - 15);
            return sign ? -val : val;
        }
        case TensorFormat::E4M3: {
            const uint8_t* ptr = static_cast<const uint8_t*>(data);
            uint8_t x = ptr[index];
            uint32_t sign = (x >> 7) & 0x1;
            uint32_t exp = (x >> 3) & 0xF;
            uint32_t mant = x & 0x7;

            if (exp == 0xF) {
                return sign ? -INFINITY : INFINITY;
            }
            if (exp == 0) {
                if (mant == 0) return sign ? -0.0f : 0.0f;
                float val = static_cast<float>(mant) / 8.0f * exp2f(-6.0f);
                return sign ? -val : val;
            }
            float val = (1.0f + static_cast<float>(mant) / 8.0f) * exp2f(static_cast<float>(exp) - 7.0f);
            return sign ? -val : val;
        }
        case TensorFormat::INT32: {
            const int32_t* ptr = static_cast<const int32_t*>(data);
            return static_cast<float>(ptr[index]);
        }
        case TensorFormat::UINT8: {
            const uint8_t* ptr = static_cast<const uint8_t*>(data);
            return static_cast<float>(ptr[index]);
        }
    }
    return 0.0f;
}

void TensorView::set_float(size_t index, float value) {
    if (index >= num_elements) return;

    switch (format) {
        case TensorFormat::FP32: {
            float* ptr = const_cast<float*>(static_cast<const float*>(data));
            ptr[index] = value;
            break;
        }
        case TensorFormat::FP16: {
            uint16_t* ptr = const_cast<uint16_t*>(static_cast<const uint16_t*>(data));
            // FP32 to FP16
            if (std::isnan(value) || std::isinf(value)) {
                ptr[index] = (value < 0) ? 0xFC00 : 0x7C00;
                break;
            }
            uint32_t sign = (value < 0) ? 1 : 0;
            float abs_v = std::abs(value);
            if (abs_v == 0) {
                ptr[index] = sign << 15;
                break;
            }
            int exp = static_cast<int>(std::floor(std::log2(abs_v)));
            float mantissa = abs_v / std::exp2(static_cast<float>(exp));
            int biased_exp = exp + 15;
            if (biased_exp >= 31) {
                ptr[index] = (sign << 15) | 0x7C00;
                break;
            }
            if (biased_exp <= 0) {
                ptr[index] = sign << 15;
                break;
            }
            uint32_t mant = static_cast<uint32_t>(std::round((mantissa - 1.0f) * 1024.0f));
            if (mant > 1023) mant = 1023;
            uint32_t biased = static_cast<uint32_t>(biased_exp) & 0x1F;
            ptr[index] = (sign << 15) | (biased << 10) | mant;
            break;
        }
        case TensorFormat::E4M3: {
            uint8_t* ptr = const_cast<uint8_t*>(static_cast<const uint8_t*>(data));
            if (std::isnan(value) || std::isinf(value)) {
                ptr[index] = (value < 0) ? 0xFF : 0x7F;
                break;
            }
            uint32_t sign = (value < 0) ? 1 : 0;
            float abs_v = std::abs(value);
            if (abs_v == 0) {
                ptr[index] = sign << 7;
                break;
            }
            int exp = static_cast<int>(std::floor(std::log2(abs_v)));
            float mantissa = abs_v / std::exp2(static_cast<float>(exp));
            int biased_exp = exp + 7;
            if (biased_exp >= 15) {
                ptr[index] = (sign << 7) | 0x7F;
                break;
            }
            if (biased_exp <= 0) {
                if (biased_exp < -3) {
                    ptr[index] = sign << 7;
                    break;
                }
                int shift = 1 - biased_exp;
                float sub_mant = mantissa * std::exp2f(-static_cast<float>(shift));
                uint32_t mant = static_cast<uint32_t>(std::round(sub_mant * 8.0f));
                if (mant > 7) mant = 7;
                ptr[index] = (sign << 7) | mant;
                break;
            }
            float norm_mant = (mantissa - 1.0f) * 8.0f;
            uint32_t mant = static_cast<uint32_t>(std::round(norm_mant));
            if (mant > 7) mant = 7;
            uint32_t biased = static_cast<uint32_t>(biased_exp) & 0xF;
            ptr[index] = (sign << 7) | (biased << 3) | mant;
            break;
        }
        case TensorFormat::INT32: {
            int32_t* ptr = const_cast<int32_t*>(static_cast<const int32_t*>(data));
            ptr[index] = static_cast<int32_t>(std::round(value));
            break;
        }
        case TensorFormat::UINT8: {
            uint8_t* ptr = const_cast<uint8_t*>(static_cast<const uint8_t*>(data));
            ptr[index] = static_cast<uint8_t>(std::clamp(static_cast<int>(std::round(value)), 0, 255));
            break;
        }
    }
}

// GEMM FP32: C = A * B + bias
// A: [M, K], B: [K, N], bias: [N], C: [M, N]
void gemm_fp32(const TensorView& A, const TensorView& B,
               const TensorView& bias, TensorView& C) {
    if (A.format != TensorFormat::FP32 || B.format != TensorFormat::FP32 ||
        bias.format != TensorFormat::FP32 || C.format != TensorFormat::FP32) {
        throw std::runtime_error("gemm_fp32: all tensors must be FP32");
    }

    const float* a = static_cast<const float*>(A.data);
    const float* b = static_cast<const float*>(B.data);
    const float* bias_ptr = static_cast<const float*>(bias.data);
    float* c = static_cast<float*>(C.data);

    // Infer dimensions from shapes
    // Assuming row-major: A[M][K], B[K][N], C[M][N]
    size_t M = A.shape.empty() ? 1 : A.shape[0];
    size_t K = A.shape.size() > 1 ? A.shape[1] : A.num_elements / M;
    size_t N = B.shape.size() > 1 ? B.shape[1] : B.num_elements / K;

    if (M * K != A.num_elements || K * N != B.num_elements || M * N != C.num_elements) {
        // Fallback: assume square-ish
        M = static_cast<size_t>(std::sqrt(A.num_elements));
        K = A.num_elements / M;
        N = B.num_elements / K;
    }

    for (size_t i = 0; i < M; ++i) {
        for (size_t j = 0; j < N; ++j) {
            float acc = 0.0f;
            for (size_t k = 0; k < K; ++k) {
                acc += a[i * K + k] * b[k * N + j];
            }
            acc += bias_ptr[j];  // bias per output channel
            c[i * N + j] = acc;
        }
    }
}

// GEMM FP16 accum: inputs FP16, accumulation FP32, output FP16
void gemm_fp16_accum(const TensorView& A, const TensorView& B,
                     const TensorView& bias, TensorView& C) {
    if (A.format != TensorFormat::FP16 || B.format != TensorFormat::FP16 ||
        C.format != TensorFormat::FP16) {
        throw std::runtime_error("gemm_fp16_accum: A, B, C must be FP16");
    }

    const uint16_t* a = static_cast<const uint16_t*>(A.data);
    const uint16_t* b = static_cast<const uint16_t*>(B.data);
    const float* bias_ptr = (bias.format == TensorFormat::FP32)
        ? static_cast<const float*>(bias.data)
        : (bias.format == TensorFormat::FP16)
        ? nullptr : nullptr;
    uint16_t* c = static_cast<uint16_t*>(C.data);

    size_t M = A.shape.empty() ? 1 : A.shape[0];
    size_t K = A.shape.size() > 1 ? A.shape[1] : A.num_elements / M;
    size_t N = B.shape.size() > 1 ? B.shape[1] : B.num_elements / K;

    // FP16 to FP32 helper
    auto to_fp32 = [](uint16_t h) -> float {
        uint32_t sign = (h >> 15) & 0x1;
        uint32_t exp = (h >> 10) & 0x1F;
        uint32_t mant = h & 0x3FF;
        if (exp == 0x1F) return sign ? -INFINITY : INFINITY;
        if (exp == 0) {
            if (mant == 0) return sign ? -0.0f : 0.0f;
            return sign ? -ldexpf(mant / 1024.0f, -14) : ldexpf(mant / 1024.0f, -14);
        }
        float val = (1.0f + mant / 1024.0f) * exp2f(exp - 15);
        return sign ? -val : val;
    };

    auto to_fp16 = [](float f) -> uint16_t {
        if (std::isnan(f) || std::isinf(f)) return (f < 0) ? 0xFC00 : 0x7C00;
        uint32_t sign = (f < 0) ? 1 : 0;
        float abs_f = std::abs(f);
        if (abs_f == 0) return sign << 15;
        int exp = static_cast<int>(std::floor(std::log2(abs_f)));
        float mantissa = abs_f / std::exp2f(static_cast<float>(exp));
        int biased_exp = exp + 15;
        if (biased_exp >= 31) return (sign << 15) | 0x7C00;
        if (biased_exp <= 0) return sign << 15;
        uint32_t mant = static_cast<uint32_t>(std::round((mantissa - 1.0f) * 1024.0f));
        if (mant > 1023) mant = 1023;
        uint32_t biased = biased_exp & 0x1F;
        return (sign << 15) | (biased << 10) | mant;
    };

    for (size_t i = 0; i < M; ++i) {
        for (size_t j = 0; j < N; ++j) {
            float acc = 0.0f;
            for (size_t k = 0; k < K; ++k) {
                acc += to_fp32(a[i * K + k]) * to_fp32(b[k * N + j]);
            }
            if (bias_ptr) acc += bias_ptr[j];
            else if (bias.format == TensorFormat::FP16) {
                const uint16_t* bias_h = static_cast<const uint16_t*>(bias.data);
                acc += to_fp32(bias_h[j]);
            }
            c[i * N + j] = to_fp16(acc);
        }
    }
}

// E4M3 decode
void e4m3_decode(const TensorView& input, TensorView& output) {
    if (input.format != TensorFormat::E4M3 || output.format != TensorFormat::FP32) {
        throw std::runtime_error("e4m3_decode: input E4M3, output FP32");
    }

    const uint8_t* in = static_cast<const uint8_t*>(input.data);
    float* out = static_cast<float*>(output.data);

    for (size_t i = 0; i < input.num_elements; ++i) {
        uint8_t x = in[i];
        uint32_t sign = (x >> 7) & 0x1;
        uint32_t exp = (x >> 3) & 0xF;
        uint32_t mant = x & 0x7;

        if (exp == 0xF) {
            out[i] = sign ? -INFINITY : INFINITY;
        } else if (exp == 0) {
            if (mant == 0) {
                out[i] = sign ? -0.0f : 0.0f;
            } else {
                out[i] = sign ? -static_cast<float>(mant) / 8.0f * exp2f(-6.0f)
                              : static_cast<float>(mant) / 8.0f * exp2f(-6.0f);
            }
        } else {
            float val = (1.0f + static_cast<float>(mant) / 8.0f) * exp2f(static_cast<float>(exp) - 7.0f);
            out[i] = sign ? -val : val;
        }
    }
}

// E4M3 encode
void e4m3_encode(const TensorView& input, TensorView& output) {
    if (input.format != TensorFormat::FP32 || output.format != TensorFormat::E4M3) {
        throw std::runtime_error("e4m3_encode: input FP32, output E4M3");
    }

    const float* in = static_cast<const float*>(input.data);
    uint8_t* out = static_cast<uint8_t*>(output.data);

    for (size_t i = 0; i < input.num_elements; ++i) {
        float x = in[i];
        if (std::isnan(x) || std::isinf(x)) {
            out[i] = (x < 0) ? 0xFF : 0x7F;
            continue;
        }
        uint32_t sign = (x < 0) ? 1 : 0;
        float abs_x = std::abs(x);
        if (abs_x == 0) {
            out[i] = sign << 7;
            continue;
        }
        int exp = static_cast<int>(std::floor(std::log2(abs_x)));
        float mantissa = abs_x / exp2f(static_cast<float>(exp));
        int biased_exp = exp + 7;
        if (biased_exp >= 15) {
            out[i] = (sign << 7) | 0x7F;
            continue;
        }
        if (biased_exp <= 0) {
            if (biased_exp < -3) {
                out[i] = sign << 7;
                continue;
            }
            int shift = 1 - biased_exp;
            float sub_mant = mantissa * exp2f(-static_cast<float>(shift));
            uint32_t mant = static_cast<uint32_t>(std::round(sub_mant * 8.0f));
            if (mant > 7) mant = 7;
            out[i] = (sign << 7) | mant;
            continue;
        }
        float norm_mant = (mantissa - 1.0f) * 8.0f;
        uint32_t mant = static_cast<uint32_t>(std::round(norm_mant));
        if (mant > 7) mant = 7;
        uint32_t biased = static_cast<uint32_t>(biased_exp) & 0xF;
        out[i] = (sign << 7) | (biased << 3) | mant;
    }
}

// LayerNorm
void layernorm_fp32(const TensorView& input, const TensorView& weight,
                    const TensorView& bias, float eps, TensorView& output) {
    if (input.format != TensorFormat::FP32 || weight.format != TensorFormat::FP32 ||
        bias.format != TensorFormat::FP32 || output.format != TensorFormat::FP32) {
        throw std::runtime_error("layernorm_fp32: all tensors must be FP32");
    }

    const float* in = static_cast<const float*>(input.data);
    const float* w = static_cast<const float*>(weight.data);
    const float* b = static_cast<const float*>(bias.data);
    float* out = static_cast<float*>(output.data);

    // Assume last dimension is normalized
    size_t num_elements = input.num_elements;
    size_t last_dim = input.shape.empty() ? num_elements : input.shape.back();
    size_t num_rows = num_elements / last_dim;

    for (size_t row = 0; row < num_rows; ++row) {
        const float* row_in = in + row * last_dim;
        float* row_out = out + row * last_dim;

        // Mean
        float mean = 0.0f;
        for (size_t i = 0; i < last_dim; ++i) mean += row_in[i];
        mean /= static_cast<float>(last_dim);

        // Variance
        float var = 0.0f;
        for (size_t i = 0; i < last_dim; ++i) {
            float diff = row_in[i] - mean;
            var += diff * diff;
        }
        var /= static_cast<float>(last_dim);

        float inv_std = 1.0f / std::sqrt(var + eps);

        for (size_t i = 0; i < last_dim; ++i) {
            row_out[i] = (row_in[i] - mean) * inv_std * w[i] + b[i];
        }
    }
}

// RMSNorm
void rmsnorm_fp32(const TensorView& input, const TensorView& weight,
                  float eps, TensorView& output) {
    if (input.format != TensorFormat::FP32 || weight.format != TensorFormat::FP32 ||
        output.format != TensorFormat::FP32) {
        throw std::runtime_error("rmsnorm_fp32: all tensors must be FP32");
    }

    const float* in = static_cast<const float*>(input.data);
    const float* w = static_cast<const float*>(weight.data);
    float* out = static_cast<float*>(output.data);

    size_t num_elements = input.num_elements;
    size_t last_dim = input.shape.empty() ? num_elements : input.shape.back();
    size_t num_rows = num_elements / last_dim;

    for (size_t row = 0; row < num_rows; ++row) {
        const float* row_in = in + row * last_dim;
        float* row_out = out + row * last_dim;

        float sq_sum = 0.0f;
        for (size_t i = 0; i < last_dim; ++i) {
            sq_sum += row_in[i] * row_in[i];
        }
        float rms = std::sqrt(sq_sum / static_cast<float>(last_dim) + eps);
        float scale = 1.0f / rms;

        for (size_t i = 0; i < last_dim; ++i) {
            row_out[i] = row_in[i] * scale * w[i];
        }
    }
}

// GeLU (approximate)
void gelu_fp32(const TensorView& input, TensorView& output) {
    if (input.format != TensorFormat::FP32 || output.format != TensorFormat::FP32) {
        throw std::runtime_error("gelu_fp32: tensors must be FP32");
    }

    const float* in = static_cast<const float*>(input.data);
    float* out = static_cast<float*>(output.data);

    for (size_t i = 0; i < input.num_elements; ++i) {
        float x = in[i];
        // GeLU approximate: 0.5 * x * (1 + tanh(sqrt(2/pi) * (x + 0.044715 * x^3)))
        float x3 = x * x * x;
        float inner = 0.7978845608028654f * (x + 0.044715f * x3);
        float tanh_inner = std::tanh(inner);
        out[i] = 0.5f * x * (1.0f + tanh_inner);
    }
}

// SiLU / Swish
void silu_fp32(const TensorView& input, TensorView& output) {
    if (input.format != TensorFormat::FP32 || output.format != TensorFormat::FP32) {
        throw std::runtime_error("silu_fp32: tensors must be FP32");
    }

    const float* in = static_cast<const float*>(input.data);
    float* out = static_cast<float*>(output.data);

    for (size_t i = 0; i < input.num_elements; ++i) {
        float x = in[i];
        float sigmoid = 1.0f / (1.0f + std::exp(-x));
        out[i] = x * sigmoid;
    }
}

// Softmax along last dimension
void softmax_fp32(const TensorView& input, TensorView& output) {
    if (input.format != TensorFormat::FP32 || output.format != TensorFormat::FP32) {
        throw std::runtime_error("softmax_fp32: tensors must be FP32");
    }

    const float* in = static_cast<const float*>(input.data);
    float* out = static_cast<float*>(output.data);

    size_t num_elements = input.num_elements;
    size_t last_dim = input.shape.empty() ? num_elements : input.shape.back();
    size_t num_rows = num_elements / last_dim;

    for (size_t row = 0; row < num_rows; ++row) {
        const float* row_in = in + row * last_dim;
        float* row_out = out + row * last_dim;

        // Find max for numerical stability
        float max_val = row_in[0];
        for (size_t i = 1; i < last_dim; ++i) {
            if (row_in[i] > max_val) max_val = row_in[i];
        }

        // Compute exp and sum
        float sum = 0.0f;
        for (size_t i = 0; i < last_dim; ++i) {
            float exp_val = std::exp(row_in[i] - max_val);
            row_out[i] = exp_val;
            sum += exp_val;
        }

        // Normalize
        for (size_t i = 0; i < last_dim; ++i) {
            row_out[i] /= sum;
        }
    }
}

// Multi-head attention
void attention_fp32(const TensorView& Q, const TensorView& K, const TensorView& V,
                    TensorView& output, float scale) {
    // Q: [seq_len, num_heads, head_dim]
    // K: [seq_len, num_heads, head_dim]
    // V: [seq_len, num_heads, head_dim]
    // Output: [seq_len, num_heads, head_dim]

    if (Q.format != TensorFormat::FP32 || K.format != TensorFormat::FP32 ||
        V.format != TensorFormat::FP32 || output.format != TensorFormat::FP32) {
        throw std::runtime_error("attention_fp32: all tensors must be FP32");
    }

    if (Q.shape.size() != 3 || K.shape.size() != 3 || V.shape.size() != 3) {
        throw std::runtime_error("attention_fp32: tensors must be 3D [seq, heads, dim]");
    }

    size_t seq_len = Q.shape[0];
    size_t num_heads = Q.shape[1];
    size_t head_dim = Q.shape[2];

    if (K.shape[0] != seq_len || K.shape[1] != num_heads || K.shape[2] != head_dim ||
        V.shape[0] != seq_len || V.shape[1] != num_heads || V.shape[2] != head_dim) {
        throw std::runtime_error("attention_fp32: Q, K, V shape mismatch");
    }

    const float* q = static_cast<const float*>(Q.data);
    const float* k = static_cast<const float*>(K.data);
    const float* v = static_cast<const float*>(V.data);
    float* out = static_cast<float*>(output.data);

    // For each head and query position
    for (size_t h = 0; h < num_heads; ++h) {
        for (size_t i = 0; i < seq_len; ++i) {
            // Compute attention scores for query i
            std::vector<float> scores(seq_len);
            float max_score = -INFINITY;

            for (size_t j = 0; j < seq_len; ++j) {
                float score = 0.0f;
                for (size_t d = 0; d < head_dim; ++d) {
                    size_t q_idx = (i * num_heads + h) * head_dim + d;
                    size_t k_idx = (j * num_heads + h) * head_dim + d;
                    score += q[q_idx] * k[k_idx];
                }
                scores[j] = score * scale;
                if (scores[j] > max_score) max_score = scores[j];
            }

            // Softmax
            float sum_exp = 0.0f;
            for (size_t j = 0; j < seq_len; ++j) {
                scores[j] = std::exp(scores[j] - max_score);
                sum_exp += scores[j];
            }
            for (size_t j = 0; j < seq_len; ++j) {
                scores[j] /= sum_exp;
            }

            // Weighted sum of values
            for (size_t d = 0; d < head_dim; ++d) {
                float acc = 0.0f;
                for (size_t j = 0; j < seq_len; ++j) {
                    size_t v_idx = (j * num_heads + h) * head_dim + d;
                    acc += scores[j] * v[v_idx];
                }
                size_t out_idx = (i * num_heads + h) * head_dim + d;
                out[out_idx] = acc;
            }
        }
    }
}

// Conv3x3
void conv3x3_fp32(const TensorView& input, const TensorView& weight,
                  const TensorView& bias, TensorView& output,
                  int padding, int stride, bool depthwise) {
    // Simplified implementation for validation
    throw std::runtime_error("conv3x3_fp32: not fully implemented yet");
}

// Conv1x1
void conv1x1_fp32(const TensorView& input, const TensorView& weight,
                  const TensorView& bias, TensorView& output) {
    // Simplified: treat as GEMM
    throw std::runtime_error("conv1x1_fp32: not fully implemented yet");
}

// Pixel shuffle
void pixel_shuffle_fp32(const TensorView& input, TensorView& output, int upscale_factor) {
    if (input.format != TensorFormat::FP32 || output.format != TensorFormat::FP32) {
        throw std::runtime_error("pixel_shuffle_fp32: tensors must be FP32");
    }

    if (input.shape.size() != 3) {
        throw std::runtime_error("pixel_shuffle_fp32: input must be [C, H, W]");
    }

    size_t C = input.shape[0];
    size_t H = input.shape[1];
    size_t W = input.shape[2];
    int r = upscale_factor;

    if (C % (r * r) != 0) {
        throw std::runtime_error("pixel_shuffle_fp32: C must be divisible by r*r");
    }

    size_t out_C = C / (r * r);
    size_t out_H = H * r;
    size_t out_W = W * r;

    const float* in = static_cast<const float*>(input.data);
    float* out = static_cast<float*>(output.data);

    for (size_t c = 0; c < out_C; ++c) {
        for (size_t h = 0; h < out_H; ++h) {
            for (size_t w = 0; w < out_W; ++w) {
                size_t in_c = c * r * r + (h % r) * r + (w % r);
                size_t in_h = h / r;
                size_t in_w = w / r;
                out[(c * out_H + h) * out_W + w] = in[(in_c * H + in_h) * W + in_w];
            }
        }
    }
}

// Bilinear upsample
void bilinear_upsample_fp32(const TensorView& input, TensorView& output, int scale) {
    if (input.format != TensorFormat::FP32 || output.format != TensorFormat::FP32) {
        throw std::runtime_error("bilinear_upsample_fp32: tensors must be FP32");
    }
    throw std::runtime_error("bilinear_upsample_fp32: not implemented");
}

// Skip add
void skip_add_fp32(const TensorView& input, const TensorView& skip, TensorView& output) {
    if (input.format != TensorFormat::FP32 || skip.format != TensorFormat::FP32 ||
        output.format != TensorFormat::FP32) {
        throw std::runtime_error("skip_add_fp32: tensors must be FP32");
    }

    if (input.num_elements != skip.num_elements || input.num_elements != output.num_elements) {
        throw std::runtime_error("skip_add_fp32: tensor size mismatch");
    }

    const float* in = static_cast<const float*>(input.data);
    const float* sk = static_cast<const float*>(skip.data);
    float* out = static_cast<float*>(output.data);

    for (size_t i = 0; i < input.num_elements; ++i) {
        out[i] = in[i] + sk[i];
    }
}

// Skip concat (channel dimension)
void skip_concat_fp32(const TensorView& input, const TensorView& skip,
                      int axis, TensorView& output) {
    if (input.format != TensorFormat::FP32 || skip.format != TensorFormat::FP32 ||
        output.format != TensorFormat::FP32) {
        throw std::runtime_error("skip_concat_fp32: tensors must be FP32");
    }
    throw std::runtime_error("skip_concat_fp32: not fully implemented");
}

// Blend
void blend_fp32(const TensorView& upscaled, const TensorView& original,
                const TensorView& blend_scale, TensorView& output) {
    if (upscaled.format != TensorFormat::FP32 || original.format != TensorFormat::FP32 ||
        blend_scale.format != TensorFormat::FP32 || output.format != TensorFormat::FP32) {
        throw std::runtime_error("blend_fp32: tensors must be FP32");
    }
    throw std::runtime_error("blend_fp32: not fully implemented");
}

// CpuReferenceEngine implementation
bool CpuReferenceEngine::load_weights(const std::string& packed_stage_path) {
    // This would use weight_loader to parse the packed stage
    // For now, return false as packed stage not available
    return false;
}

bool CpuReferenceEngine::execute_block(int block_id, const std::vector<TensorView>& inputs,
                                       std::vector<TensorView>& outputs) {
    // Dispatch to appropriate operation based on block_id
    // This would use the block_graph topology
    return false;
}

bool CpuReferenceEngine::execute_full_graph(const TensorView& input_frame, TensorView& output_frame) {
    // Execute all 71 blocks in order
    return false;
}

const Tensor* CpuReferenceEngine::get_tensor(const std::string& name) const {
    auto it = std::find(tensor_names_.begin(), tensor_names_.end(), name);
    if (it != tensor_names_.end()) {
        size_t idx = it - tensor_names_.begin();
        if (idx < tensors_.size()) return &tensors_[idx];
    }
    return nullptr;
}

bool CpuReferenceEngine::validate_tensor(const std::string& name, const std::vector<size_t>& expected_shape) const {
    const Tensor* t = get_tensor(name);
    if (!t) return false;
    return t->shape == expected_shape;
}

} // namespace pne::gcn8::cpu_ref