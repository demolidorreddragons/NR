#!/usr/bin/env python3
"""Host equivalence proof for the compact FP16 conversions in
platform/ps4/gcn8/shaders/dlss_nr_common.glsl.

The compact bit-manipulation forms replaced the previous branchy
log2/exp2 implementations to keep gemm_fp16_accum GCN code under the
.sb chunk-offset cap (docs/GCN8_CHUNK_USAGE_OFFSET.md). This test
mirrors both GLSL implementations in Python and proves they agree:
decode exhaustively over all 65536 inputs, encode over all
fp16-representable values, boundary cases, and random f32 patterns.
"""
import math
import random
import struct


def f32(x):
    return struct.unpack("f", struct.pack("f", x))[0]


def orig_dec(h):
    sign = (h >> 15) & 1
    exp = (h >> 10) & 0x1F
    mant = h & 0x3FF
    if exp == 0x1F:
        return -math.inf if sign else math.inf
    if exp == 0:
        if mant == 0:
            return -0.0 if sign else 0.0
        v = math.ldexp(mant / 1024.0, -14)
        return -v if sign else v
    v = (1.0 + mant / 1024.0) * 2.0 ** (exp - 15)
    return -v if sign else v


def new_dec(h):
    sign = (h >> 15) & 1
    exp = (h >> 10) & 0x1F
    mant = h & 0x3FF
    if exp == 0x1F:
        return -math.inf if sign else math.inf
    if exp == 0:
        v = mant * 2.0 ** -24
        return -v if sign else v
    bits = (sign << 31) | ((exp + 112) << 23) | (mant << 13)
    return struct.unpack("f", struct.pack("I", bits))[0]


def orig_enc(f):
    if math.isnan(f) or math.isinf(f):
        return 0xFC00 if f < 0 else 0x7C00
    sign = 1 if f < 0 else 0
    af = abs(f)
    if af == 0:
        return sign << 15
    exp = math.floor(math.log2(af))
    mantissa = af / 2.0 ** exp
    biased = exp + 15
    if biased >= 31:
        return (sign << 15) | 0x7C00
    if biased <= 0:
        return sign << 15
    # GLSL round() is half away from zero; mantissa-1 >= 0 here.
    mant = math.floor((mantissa - 1.0) * 1024.0 + 0.5)
    if mant > 1023:
        mant = 1023
    return (sign << 15) | ((biased & 0x1F) << 10) | mant


def new_enc(f):
    if math.isnan(f):
        return 0x7C00
    sign = 1 if f < 0 else 0
    if math.isinf(f):
        return (sign << 15) | 0x7C00
    bits = struct.unpack("I", struct.pack("f", abs(f)))[0]
    biased = ((bits >> 23) & 0xFF) - 112
    if biased >= 31:
        return (sign << 15) | 0x7C00
    if biased <= 0:
        return sign << 15
    mant = ((bits & 0x7FFFFF) + 4096) >> 13
    if mant > 1023:
        mant = 1023
    return (sign << 15) | (biased << 10) | mant


def main():
    for h in range(65536):
        assert struct.pack("f", orig_dec(h)) == struct.pack("f", new_dec(h)), hex(h)
    vals = [orig_dec(h) for h in range(65536)]
    vals += [0.0, -0.0, math.inf, -math.inf, math.nan, 1e-8, -1e-8,
             65504.0, 65520.0, 70000.0, 2 ** -14, 2 ** -15, 2 ** -24,
             1.0, 1.00048828125, 1.0009765625]
    rng = random.Random(1)
    for _ in range(200000):
        vals.append(struct.unpack("f", struct.pack("I", rng.getrandbits(32)))[0])
    for f in vals:
        f = f32(f)
        assert orig_enc(f) == new_enc(f), f
    print("PASS: fp16 conversion equivalence (decode exhaustive, encode sampled)")


if __name__ == "__main__":
    main()
