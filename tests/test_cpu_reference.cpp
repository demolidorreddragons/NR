#include "platform/ps4/gcn8/ps4/cpu_reference.h"
#include <cassert>
#include <cmath>
#include <vector>
#include <iostream>

using namespace pne::gcn8::cpu_ref;

float rel_error(float a, float b) {
    if (a == b) return 0.0f;
    float denom = std::max(std::abs(a), std::abs(b));
    if (denom == 0.0f) return std::abs(a - b);
    return std::abs(a - b) / denom;
}

void test_tensor_format_conversions() {
    // Test FP32 <-> FP16 roundtrip
    Tensor t_fp32;
    t_fp32.format = TensorFormat::FP32;
    t_fp32.shape = {4};
    t_fp32.data.resize(16);
    float* fp32 = reinterpret_cast<float*>(t_fp32.data.data());
    fp32[0] = 1.0f;
    fp32[1] = -2.5f;
    fp32[2] = 0.0f;
    fp32[3] = 3.14159f;

    TensorView view = t_fp32.view();
    assert(view.format == TensorFormat::FP32);
    assert(view.num_elements == 4);

    // Test get_float/set_float for FP32
    assert(view.get_float(0) == 1.0f);
    assert(view.get_float(1) == -2.5f);
    assert(view.get_float(2) == 0.0f);
    assert(std::abs(view.get_float(3) - 3.14159f) < 1e-5);

    view.set_float(0, 2.0f);
    assert(view.get_float(0) == 2.0f);

    // Test FP16 conversion
    Tensor t_fp16;
    t_fp16.format = TensorFormat::FP16;
    t_fp16.shape = {4};
    t_fp16.data.resize(8);
    uint16_t* fp16 = reinterpret_cast<uint16_t*>(t_fp16.data.data());
    // Set via view
    TensorView view_fp16 = t_fp16.view();
    view_fp16.set_float(0, 1.0f);
    view_fp16.set_float(1, -2.5f);
    view_fp16.set_float(2, 0.0f);
    view_fp16.set_float(3, 3.14159f);

    // Check roundtrip error
    float err0 = rel_error(view_fp16.get_float(0), 1.0f);
    float err1 = rel_error(view_fp16.get_float(1), -2.5f);
    float err2 = rel_error(view_fp16.get_float(2), 0.0f);
    float err3 = rel_error(view_fp16.get_float(3), 3.14159f);
    assert(err0 < 0.001f);  // FP16 precision ~0.1%
    assert(err1 < 0.001f);
    assert(err2 < 0.001f);
    assert(err3 < 0.001f);

    // Test E4M3 conversion
    Tensor t_e4m3;
    t_e4m3.format = TensorFormat::E4M3;
    t_e4m3.shape = {4};
    t_e4m3.data.resize(4);
    TensorView view_e4m3 = t_e4m3.view();
    view_e4m3.set_float(0, 1.0f);
    view_e4m3.set_float(1, -1.5f);
    view_e4m3.set_float(2, 0.0f);
    view_e4m3.set_float(3, 128.0f);  // Large value

    // E4M3 has limited precision
    err0 = rel_error(view_e4m3.get_float(0), 1.0f);
    err1 = rel_error(view_e4m3.get_float(1), -1.5f);
    err2 = rel_error(view_e4m3.get_float(2), 0.0f);
    // Large value may saturate
    std::cout << "E4M3 values: " << view_e4m3.get_float(0) << ", "
              << view_e4m3.get_float(1) << ", " << view_e4m3.get_float(2) << ", "
              << view_e4m3.get_float(3) << std::endl;

    std::cout << "Tensor format conversion tests PASSED" << std::endl;
}

void test_gemm_fp32() {
    // Simple 2x3 * 3x2 = 2x2
    // A = [[1, 2, 3], [4, 5, 6]]  (2x3)
    // B = [[7, 8], [9, 1], [2, 3]] (3x2)
    // C = A*B = [[1*7+2*9+3*2, 1*8+2*1+3*3], [4*7+5*9+6*2, 4*8+5*1+6*3]]
    //   = [[7+18+6, 8+2+9], [28+45+12, 32+5+18]]
    //   = [[31, 19], [85, 55]]

    Tensor A, B, bias, C;
    A.format = TensorFormat::FP32;
    A.shape = {2, 3};
    A.data.resize(24);
    B.format = TensorFormat::FP32;
    B.shape = {3, 2};
    B.data.resize(24);
    bias.format = TensorFormat::FP32;
    bias.shape = {2};
    bias.data.resize(8);
    C.format = TensorFormat::FP32;
    C.shape = {2, 2};
    C.data.resize(16);

    float* a = reinterpret_cast<float*>(A.data.data());
    float* b = reinterpret_cast<float*>(B.data.data());
    float* bias_ptr = reinterpret_cast<float*>(bias.data.data());
    float* c = reinterpret_cast<float*>(C.data.data());

    a[0]=1; a[1]=2; a[2]=3;
    a[3]=4; a[4]=5; a[5]=6;

    b[0]=7; b[1]=8;
    b[2]=9; b[3]=1;
    b[4]=2; b[5]=3;

    bias_ptr[0]=0; bias_ptr[1]=0;

    gemm_fp32(A.view(), B.view(), bias.view(), C.view());

    // Verify results
    assert(c[0] == 31.0f);  // row 0, col 0
    assert(c[1] == 19.0f);  // row 0, col 1
    assert(c[2] == 85.0f);  // row 1, col 0
    assert(c[3] == 55.0f);  // row 1, col 1

    // Test with bias
    bias_ptr[0] = 1.0f;
    bias_ptr[1] = 2.0f;
    gemm_fp32(A.view(), B.view(), bias.view(), C.view());
    assert(c[0] == 32.0f);
    assert(c[1] == 21.0f);
    assert(c[2] == 86.0f);
    assert(c[3] == 57.0f);

    std::cout << "GEMM FP32 tests PASSED" << std::endl;
}

void test_e4m3_roundtrip() {
    // Test encode -> decode preserves values approximately
    Tensor input, encoded, decoded;
    input.format = TensorFormat::FP32;
    input.shape = {8};
    input.data.resize(32);
    encoded.format = TensorFormat::E4M3;
    encoded.shape = {8};
    encoded.data.resize(8);
    decoded.format = TensorFormat::FP32;
    decoded.shape = {8};
    decoded.data.resize(32);

    float* in = reinterpret_cast<float*>(input.data.data());
    // Test values within E4M3 range
    in[0] = 0.0f;
    in[1] = 1.0f;
    in[2] = -1.0f;
    in[3] = 0.5f;
    in[4] = 2.0f;
    in[4] = -2.0f;
    in[5] = 10.0f;
    in[6] = -10.0f;
    in[7] = 200.0f;  // Will saturate

    e4m3_encode(input.view(), encoded.view());
    e4m3_decode(encoded.view(), decoded.view());

    float* out = reinterpret_cast<float*>(decoded.data.data());
    std::cout << "E4M3 roundtrip:" << std::endl;
    for (int i = 0; i < 8; ++i) {
        float err = rel_error(out[i], in[i]);
        std::cout << "  in=" << in[i] << " out=" << out[i] << " rel_err=" << err << std::endl;
        // E4M3 has limited precision, expect ~3-4% error for normal values
        if (in[i] != 0 && std::abs(in[i]) < 200) {
            assert(err < 0.05f);  // ~5% tolerance for E4M3
        }
    }

    std::cout << "E4M3 roundtrip tests PASSED" << std::endl;
}

void test_layernorm() {
    // Input: 2 rows, 4 features each
    Tensor input, weight, bias, output;
    input.format = TensorFormat::FP32;
    input.shape = {2, 4};
    input.data.resize(32);
    weight.format = TensorFormat::FP32;
    weight.shape = {4};
    weight.data.resize(16);
    bias.format = TensorFormat::FP32;
    bias.shape = {4};
    bias.data.resize(16);
    output.format = TensorFormat::FP32;
    output.shape = {2, 4};
    output.data.resize(32);

    float* in = reinterpret_cast<float*>(input.data.data());
    float* w = reinterpret_cast<float*>(weight.data.data());
    float* b = reinterpret_cast<float*>(bias.data.data());
    float* out = reinterpret_cast<float*>(output.data.data());

    // Row 0: [1, 2, 3, 4] -> mean=2.5, var=1.25
    // Row 1: [10, 20, 30, 40] -> mean=25, var=125
    in[0]=1; in[1]=2; in[2]=3; in[3]=4;
    in[4]=10; in[5]=20; in[6]=30; in[7]=40;

    // Weight=1, bias=0 -> output should be normalized
    w[0]=w[1]=w[2]=w[3]=1.0f;
    b[0]=b[1]=b[2]=b[3]=0.0f;

    layernorm_fp32(input.view(), weight.view(), bias.view(), 1e-5f, output.view());

    // Row 0: normalized
    // (1-2.5)/sqrt(1.25+eps) = -1.5/1.118 = -1.342
    // (2-2.5)/sqrt(1.25+eps) = -0.5/1.118 = -0.447
    // (3-2.5)/sqrt(1.25+eps) = 0.5/1.118 = 0.447
    // (4-2.5)/sqrt(1.25+eps) = 1.5/1.118 = 1.342
    float inv_std0 = 1.0f / std::sqrt(1.25f + 1e-5f);
    assert(rel_error(out[0], -1.5f * inv_std0) < 1e-4);
    assert(rel_error(out[1], -0.5f * inv_std0) < 1e-4);
    assert(rel_error(out[2], 0.5f * inv_std0) < 1e-4);
    assert(rel_error(out[3], 1.5f * inv_std0) < 1e-4);

    // Row 1:
    float inv_std1 = 1.0f / std::sqrt(125.0f + 1e-5f);
    assert(rel_error(out[4], -15.0f * inv_std1) < 1e-4);
    assert(rel_error(out[5], -5.0f * inv_std1) < 1e-4);
    assert(rel_error(out[6], 5.0f * inv_std1) < 1e-4);
    assert(rel_error(out[7], 15.0f * inv_std1) < 1e-4);

    std::cout << "LayerNorm tests PASSED" << std::endl;
}

void test_rmsnorm() {
    Tensor input, weight, output;
    input.format = TensorFormat::FP32;
    input.shape = {2, 4};
    input.data.resize(32);
    weight.format = TensorFormat::FP32;
    weight.shape = {4};
    weight.data.resize(16);
    output.format = TensorFormat::FP32;
    output.shape = {2, 4};
    output.data.resize(32);

    float* in = reinterpret_cast<float*>(input.data.data());
    float* w = reinterpret_cast<float*>(weight.data.data());
    float* out = reinterpret_cast<float*>(output.data.data());

    // Row 0: [3, 4, 0, 0] -> rms = sqrt((9+16)/4) = sqrt(6.25) = 2.5
    // Row 1: [5, 12, 0, 0] -> rms = sqrt((25+144)/4) = sqrt(42.25) = 6.5
    in[0]=3; in[1]=4; in[2]=0; in[3]=0;
    in[4]=5; in[5]=12; in[6]=0; in[7]=0;

    w[0]=w[1]=w[2]=w[3]=1.0f;

    rmsnorm_fp32(input.view(), weight.view(), 1e-5f, output.view());

    // Row 0: [3/2.5, 4/2.5, 0, 0] = [1.2, 1.6, 0, 0]
    assert(rel_error(out[0], 1.2f) < 1e-4);
    assert(rel_error(out[1], 1.6f) < 1e-4);
    assert(out[2] == 0.0f);
    assert(out[3] == 0.0f);

    // Row 1: [5/6.5, 12/6.5, 0, 0] = [0.769..., 1.846..., 0, 0]
    assert(rel_error(out[4], 5.0f/6.5f) < 1e-4);
    assert(rel_error(out[5], 12.0f/6.5f) < 1e-4);
    assert(out[6] == 0.0f);
    assert(out[7] == 0.0f);

    std::cout << "RMSNorm tests PASSED" << std::endl;
}

void test_gelu_silu() {
    Tensor input, output;
    input.format = TensorFormat::FP32;
    input.shape = {5};
    input.data.resize(20);
    output.format = TensorFormat::FP32;
    output.shape = {5};
    output.data.resize(20);

    float* in = reinterpret_cast<float*>(input.data.data());
    float* out = reinterpret_cast<float*>(output.data.data());

    in[0] = -2.0f;
    in[1] = -1.0f;
    in[2] = 0.0f;
    in[3] = 1.0f;
    in[4] = 2.0f;

    gelu_fp32(input.view(), output.view());

    // GeLU reference values
    // GeLU(-2) ≈ -0.045
    // GeLU(-1) ≈ -0.158
    // GeLU(0) = 0
    // GeLU(1) ≈ 0.841
    // GeLU(2) ≈ 1.954
    assert(rel_error(out[0], -0.045f) < 0.01f);
    assert(rel_error(out[1], -0.158f) < 0.01f);
    assert(rel_error(out[2], 0.0f) < 1e-4);
    assert(rel_error(out[3], 0.841f) < 0.01f);
    assert(rel_error(out[4], 1.954f) < 0.01f);

    silu_fp32(input.view(), output.view());

    // SiLU(x) = x * sigmoid(x)
    // SiLU(-2) = -2 * 0.119 = -0.238
    // SiLU(-1) = -1 * 0.269 = -0.269
    // SiLU(0) = 0
    // SiLU(1) = 1 * 0.731 = 0.731
    // SiLU(2) = 2 * 0.881 = 1.762
    assert(rel_error(out[0], -0.238f) < 0.01f);
    assert(rel_error(out[1], -0.269f) < 0.01f);
    assert(rel_error(out[2], 0.0f) < 1e-4);
    assert(rel_error(out[3], 0.731f) < 0.01f);
    assert(rel_error(out[4], 1.762f) < 0.01f);

    std::cout << "GeLU/SiLU tests PASSED" << std::endl;
}

void test_softmax() {
    Tensor input, output;
    input.format = TensorFormat::FP32;
    input.shape = {2, 3};
    input.data.resize(24);
    output.format = TensorFormat::FP32;
    output.shape = {2, 3};
    output.data.resize(24);

    float* in = reinterpret_cast<float*>(input.data.data());
    float* out = reinterpret_cast<float*>(output.data.data());

    // Row 0: [1, 2, 3] -> softmax = [0.09, 0.24, 0.67]
    // Row 1: [3, 2, 1] -> softmax = [0.67, 0.24, 0.09]
    in[0]=1; in[1]=2; in[2]=3;
    in[3]=3; in[4]=2; in[5]=1;

    softmax_fp32(input.view(), output.view());

    // Row 0
    float sum0 = out[0] + out[1] + out[2];
    assert(std::abs(sum0 - 1.0f) < 1e-5);
    assert(out[0] < out[1] && out[1] < out[2]);

    // Row 1
    float sum1 = out[3] + out[4] + out[5];
    assert(std::abs(sum1 - 1.0f) < 1e-5);
    assert(out[3] > out[4] && out[4] > out[5]);

    // Symmetry
    assert(rel_error(out[0], out[5]) < 1e-4);
    assert(rel_error(out[1], out[4]) < 1e-4);
    assert(rel_error(out[2], out[3]) < 1e-4);

    std::cout << "Softmax tests PASSED" << std::endl;
}

void test_attention() {
    // Simple attention: 2 seq, 2 heads, 2 dim
    // Q = K = V = identity-like
    Tensor Q, K, V, output;
    Q.format = TensorFormat::FP32;
    Q.shape = {2, 2, 2};  // seq=2, heads=2, dim=2
    Q.data.resize(32);
    K.format = TensorFormat::FP32;
    K.shape = {2, 2, 2};
    K.data.resize(32);
    V.format = TensorFormat::FP32;
    V.shape = {2, 2, 2};
    V.data.resize(32);
    output.format = TensorFormat::FP32;
    output.shape = {2, 2, 2};
    output.data.resize(32);

    float* q = reinterpret_cast<float*>(Q.data.data());
    float* k = reinterpret_cast<float*>(K.data.data());
    float* v = reinterpret_cast<float*>(V.data.data());

    // Identity matrices
    // Head 0: Q=[[1,0],[0,1]], K=[[1,0],[0,1]], V=[[1,0],[0,1]]
    // Head 1: same
    q[0]=1; q[1]=0; q[2]=0; q[3]=1;
    q[4]=1; q[5]=0; q[6]=0; q[7]=1;
    k[0]=1; k[1]=0; k[2]=0; k[3]=1;
    k[4]=1; k[5]=0; k[6]=0; k[7]=1;
    v[0]=1; v[1]=0; v[2]=0; v[3]=1;
    v[4]=1; v[5]=0; v[6]=0; v[7]=1;

    attention_fp32(Q.view(), K.view(), V.view(), output.view(), 1.0f);

    float* out = reinterpret_cast<float*>(output.data.data());
    // With identity Q=K=V, attention should be identity
    // Head 0
    assert(rel_error(out[0], 1.0f) < 1e-4);  // [0,0,0]
    assert(rel_error(out[1], 0.0f) < 1e-4);  // [0,0,1]
    assert(rel_error(out[2], 0.0f) < 1e-4);  // [0,1,0]
    assert(rel_error(out[3], 1.0f) < 1e-4);  // [0,1,1]
    // Head 1
    assert(rel_error(out[4], 1.0f) < 1e-4);
    assert(rel_error(out[5], 0.0f) < 1e-4);
    assert(rel_error(out[6], 0.0f) < 1e-4);
    assert(rel_error(out[7], 1.0f) < 1e-4);

    std::cout << "Attention tests PASSED" << std::endl;
}

void test_pixel_shuffle() {
    // Input: [C=4, H=2, W=2], upscale_factor=2
    // Output: [C=1, H=4, W=4]
    Tensor input, output;
    input.format = TensorFormat::FP32;
    input.shape = {4, 2, 2};
    input.data.resize(64);
    output.format = TensorFormat::FP32;
    output.shape = {1, 4, 4};
    output.data.resize(64);

    float* in = reinterpret_cast<float*>(input.data.data());
    float* out = reinterpret_cast<float*>(output.data.data());

    // Fill input with identifiable pattern
    // Channel 0 (goes to output pos (0,0)): all 1.0
    // Channel 1 (goes to output pos (0,1)): all 2.0
    // Channel 2 (goes to output pos (1,0)): all 3.0
    // Channel 3 (goes to output pos (1,1)): all 4.0
    for (int c = 0; c < 4; ++c) {
        for (int h = 0; h < 2; ++h) {
            for (int w = 0; w < 2; ++w) {
                in[(c * 2 + h) * 2 + w] = static_cast<float>(c + 1);
            }
        }
    }

    pixel_shuffle_fp32(input.view(), output.view(), 2);

    // Verify output: 4x4 grid with pattern
    // Each 2x2 block should have the channel value
    for (int h = 0; h < 4; ++h) {
        for (int w = 0; w < 4; ++w) {
            int expected = (h % 2) * 2 + (w % 2) + 1;
            float val = out[h * 4 + w];
            assert(rel_error(val, static_cast<float>(expected)) < 1e-4);
        }
    }

    std::cout << "Pixel shuffle tests PASSED" << std::endl;
}

void test_skip_add() {
    Tensor input, skip, output;
    input.format = TensorFormat::FP32;
    input.shape = {6};
    input.data.resize(24);
    skip.format = TensorFormat::FP32;
    skip.shape = {6};
    skip.data.resize(24);
    output.format = TensorFormat::FP32;
    output.shape = {6};
    output.data.resize(24);

    float* in = reinterpret_cast<float*>(input.data.data());
    float* sk = reinterpret_cast<float*>(skip.data.data());
    float* out = reinterpret_cast<float*>(output.data.data());

    for (int i = 0; i < 6; ++i) {
        in[i] = i * 1.0f;
        sk[i] = (5 - i) * 1.0f;
    }

    skip_add_fp32(input.view(), skip.view(), output.view());

    for (int i = 0; i < 6; ++i) {
        assert(out[i] == 5.0f);  // i + (5-i) = 5
    }

    std::cout << "Skip add tests PASSED" << std::endl;
}

int main() {
    std::cout << "Running CPU Reference tests..." << std::endl;

    test_tensor_format_conversions();
    test_gemm_fp32();
    test_e4m3_roundtrip();
    test_layernorm();
    test_rmsnorm();
    test_gelu_silu();
    test_softmax();
    test_attention();
    test_pixel_shuffle();
    test_skip_add();

    std::cout << "\n=== ALL CPU REFERENCE TESTS PASSED ===" << std::endl;
    return 0;
}