#pragma once

#include <stddef.h>
#include <stdint.h>
#include <vector>
#include <string>
#include <memory>

namespace pne::gcn8::cpu_ref {

// Tensor format matching the packed stage
enum class TensorFormat {
    FP32,
    FP16,
    E4M3,
    INT32,
    UINT8
};

// Tensor view (non-owning)
struct TensorView {
    const void* data = nullptr;
    size_t num_elements = 0;
    TensorFormat format = TensorFormat::FP32;
    std::vector<size_t> shape;  // e.g., {C, H, W} or {H, W, C}

    // Helper to get element as float
    float get_float(size_t index) const;
    void set_float(size_t index, float value);

    size_t byte_size() const;
};

// Owning tensor buffer
struct Tensor {
    std::vector<uint8_t> data;
    TensorFormat format = TensorFormat::FP32;
    std::vector<size_t> shape;

    TensorView view() const {
        return TensorView{data.data(), data.size() / element_size(format), format, shape};
    }

    static size_t element_size(TensorFormat fmt);
};

// Mathematical operations (CPU reference implementations)

// GEMM: C = A * B + bias
// A: [M, K], B: [K, N], C: [M, N], bias: [N] or [M, N]
void gemm_fp32(const TensorView& A, const TensorView& B,
               const TensorView& bias, TensorView& C);

// GEMM with FP16 inputs, FP32 accumulation
void gemm_fp16_accum(const TensorView& A, const TensorView& B,
                     const TensorView& bias, TensorView& C);

// E4M3 decode: uint8_t (E4M3) -> float (FP32)
void e4m3_decode(const TensorView& input, TensorView& output);

// E4M3 encode: float (FP32) -> uint8_t (E4M3)
void e4m3_encode(const TensorView& input, TensorView& output);

// LayerNorm: y = (x - mean) / sqrt(var + eps) * weight + bias
void layernorm_fp32(const TensorView& input, const TensorView& weight,
                    const TensorView& bias, float eps, TensorView& output);

// RMSNorm: y = x / sqrt(mean(x^2) + eps) * weight
void rmsnorm_fp32(const TensorView& input, const TensorView& weight,
                  float eps, TensorView& output);

// GeLU activation (approximate)
void gelu_fp32(const TensorView& input, TensorView& output);

// SiLU / Swish activation
void silu_fp32(const TensorView& input, TensorView& output);

// Softmax along last dimension
void softmax_fp32(const TensorView& input, TensorView& output);

// Multi-head attention
// Q: [seq_len, num_heads, head_dim], K: [seq_len, num_heads, head_dim], V: [seq_len, num_heads, head_dim]
// Output: [seq_len, num_heads, head_dim]
void attention_fp32(const TensorView& Q, const TensorView& K, const TensorView& V,
                    TensorView& output, float scale = 1.0f);

// Convolution 3x3 (depthwise or standard)
// Input: [C, H, W] or [N, C, H, W]
// Weight: [C_out, C_in, 3, 3] or [C, 1, 3, 3] for depthwise
void conv3x3_fp32(const TensorView& input, const TensorView& weight,
                  const TensorView& bias, TensorView& output,
                  int padding = 1, int stride = 1, bool depthwise = false);

// Convolution 1x1
void conv1x1_fp32(const TensorView& input, const TensorView& weight,
                  const TensorView& bias, TensorView& output);

// Pixel shuffle / upsample
// Input: [C * r * r, H, W] -> Output: [C, H * r, W * r]
void pixel_shuffle_fp32(const TensorView& input, TensorView& output, int upscale_factor);

// Bilinear upsample
void bilinear_upsample_fp32(const TensorView& input, TensorView& output, int scale);

// Skip connection add: output = input + skip
void skip_add_fp32(const TensorView& input, const TensorView& skip, TensorView& output);

// Skip connection concat: output = concat(input, skip, axis)
// axis=0 for channel concat
void skip_concat_fp32(const TensorView& input, const TensorView& skip,
                      int axis, TensorView& output);

// Blend final output with original input
void blend_fp32(const TensorView& upscaled, const TensorView& original,
                const TensorView& blend_scale, TensorView& output);

// Block execution: dispatch a single DLSS-NR block
// Returns true on success
struct BlockParams {
    int block_id = 0;
    std::string block_type;  // "fused", "split_512", "vit", "upsample", "final", "input"
    int channels = 0;
    int spatial = 0;
    bool is_expert = false;
    // Pointers to tensors in a tensor registry
};

class CpuReferenceEngine {
public:
    CpuReferenceEngine() = default;

    // Load weights from packed stage (parsed by weight_loader)
    bool load_weights(const std::string& packed_stage_path);

    // Execute single block
    bool execute_block(int block_id, const std::vector<TensorView>& inputs,
                       std::vector<TensorView>& outputs);

    // Execute full graph (71 blocks)
    bool execute_full_graph(const TensorView& input_frame, TensorView& output_frame);

    // Get tensor by name (for debugging/inspection)
    const Tensor* get_tensor(const std::string& name) const;

    // Validate tensor dimensions against expected
    bool validate_tensor(const std::string& name, const std::vector<size_t>& expected_shape) const;

private:
    std::vector<Tensor> tensors_;
    std::vector<std::string> tensor_names_;
    // Weight tensors indexed by block/layer/param
    struct WeightKey {
        int block, layer;
        std::string param;
        bool operator<(const WeightKey& other) const {
            if (block != other.block) return block < other.block;
            if (layer != other.layer) return layer < other.layer;
            return param < other.param;
        }
    };
    std::map<WeightKey, Tensor> weights_;
};

} // namespace pne::gcn8::cpu_ref