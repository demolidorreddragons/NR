#include "dlszika_executor.h"

#include <cmath>
#include <cstdio>

using namespace pne::dlszika;
static int fails = 0;
#define CHECK(cond)                                       \
  do {                                                    \
    if (!(cond)) {                                        \
      std::printf("FAIL %s:%d %s\n", __FILE__, __LINE__,  \
                  #cond);                                 \
      ++fails;                                            \
    }                                                     \
  } while (0)
static bool near(float a, float b) { return std::fabs(a - b) < 1e-5f; }

int main() {
  // Conv 1x1 identity + bias.
  Tensor in{{1, 1, 2, 2}, {1, 2, 3, 4}};
  Tensor w{{1, 1, 1, 1}, {2}};
  Tensor bias{{1}, {10}};
  Tensor out;
  CHECK(conv2d(in, w, &bias, 1, 1, 0, 0, &out) == ExecResult::ok);
  CHECK(out.shape == std::vector<std::uint32_t>({1, 1, 2, 2}));
  CHECK(near(out.data[0], 12) && near(out.data[3], 18));
  // Conv 3x3 pad1 all-ones on 1..9 center = 45.
  Tensor in9{{1, 1, 3, 3}, {1, 2, 3, 4, 5, 6, 7, 8, 9}};
  Tensor w9{{1, 1, 3, 3}, std::vector<float>(9, 1.0f)};
  CHECK(conv2d(in9, w9, nullptr, 1, 1, 1, 1, &out) ==
        ExecResult::ok);
  CHECK(near(out.data[4], 45));
  CHECK(conv2d(in9, w, nullptr, 0, 1, 0, 0, &out) ==
        ExecResult::shape_mismatch);

  // Linear.
  Tensor x{{1, 2}, {3, 4}};
  Tensor lw{{1, 2}, {1, 0.5f}};
  CHECK(linear(x, lw, nullptr, &out) == ExecResult::ok);
  CHECK(near(out.data[0], 5));

  // LayerNorm zero mean/unit var.
  Tensor ln{{1, 4}, {1, 2, 3, 4}};
  CHECK(layer_norm(ln, nullptr, nullptr, 1e-5f, &out) ==
        ExecResult::ok);
  float mean = 0;
  for (float v : out.data) mean += v;
  CHECK(near(mean / 4, 0));

  // Attention identity-ish: single token returns V.
  Tensor q{{1, 1, 2}, {1, 0}}, k = q, v{{1, 1, 2}, {7, 9}};
  CHECK(attention(q, k, v, &out) == ExecResult::ok);
  CHECK(near(out.data[0], 7) && near(out.data[1], 9));

  // SiLU(0)=0, add.
  Tensor z{{2}, {0, 2}};
  CHECK(silu(z, &out) == ExecResult::ok && near(out.data[0], 0));
  CHECK(add(z, z, &out) == ExecResult::ok && near(out.data[1], 4));

  // Relevance multiplier (Deniz): 1x=500, 2x=667, 10x=909.
  CHECK(relevance_share_permille(1) == 500);
  CHECK(relevance_share_permille(2) == 667);
  CHECK(relevance_share_permille(10) == 909);
  Tensor base{{1}, {0}}, neural{{1}, {10}};
  CHECK(relevance_blend(base, neural, 1, &out) == ExecResult::ok);
  CHECK(near(out.data[0], 5));
  CHECK(relevance_blend(base, neural, 2, &out) == ExecResult::ok);
  CHECK(near(out.data[0], 20.0f / 3.0f));
  CHECK(relevance_blend(base, neural, 10, &out) == ExecResult::ok);
  CHECK(near(out.data[0], 100.0f / 11.0f));

  // Hardening: inconsistent shape (product != data size)
  // is rejected everywhere, not just where dims are fixed.
  Tensor bad{{2, 3}, {1, 2, 3, 4, 5, 6, 7, 8, 9}};
  CHECK(layer_norm(bad, nullptr, nullptr, 1e-5f, &out) ==
        ExecResult::shape_mismatch);
  CHECK(silu(bad, &out) == ExecResult::shape_mismatch);
  CHECK(add(bad, bad, &out) == ExecResult::shape_mismatch);
  // NaN eps must not slip past eps <= 0.
  Tensor ln2{{1, 2}, {1, 3}};
  CHECK(layer_norm(ln2, nullptr, nullptr,
                   std::nanf(""), &out) ==
        ExecResult::shape_mismatch);
  // Bias/gamma must be exactly [len], not just len values.
  Tensor bias2d{{1, 1}, {10}};
  CHECK(conv2d(in, w, &bias2d, 1, 1, 0, 0, &out) ==
        ExecResult::shape_mismatch);
  // Aliasing: out may be an input (local-result kernels).
  Tensor alias{{1}, {10}};
  CHECK(relevance_blend(base, alias, 1, &alias) ==
        ExecResult::ok);
  CHECK(near(alias.data[0], 5));
  Tensor self{{2}, {1, 2}};
  CHECK(add(self, self, &self) == ExecResult::ok);
  CHECK(near(self.data[0], 2) && near(self.data[1], 4));
  Tensor conv_self = in9;
  CHECK(conv2d(conv_self, w9, nullptr, 1, 1, 1, 1,
               &conv_self) == ExecResult::ok);
  CHECK(near(conv_self.data[4], 45));
  // Non-finite attention scores fail closed, out untouched.
  Tensor qnan{{1, 1, 1}, {std::nanf("")}};
  Tensor one{{1, 1, 1}, {1}};
  Tensor sentinel{{1}, {42}};
  out = sentinel;
  CHECK(attention(qnan, one, one, &out) ==
        ExecResult::unsupported);
  CHECK(out.shape == sentinel.shape &&
        near(out.data[0], 42));
  // Score overflowing float fails closed too.
  Tensor qneg{{1, 1, 1}, {-1e20f}}, kneg{{1, 1, 1}, {1e20f}};
  CHECK(attention(qneg, kneg, one, &out) ==
        ExecResult::unsupported);

  std::printf(fails ? "FAILURES %d\n" : "ALL OK\n", fails);
  return fails ? 1 : 0;
}
