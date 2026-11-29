# Independent Architecture Review — PS4 Neural Engine (DLSS-like on PS4 Pro)

**Reviewer:** Independent Architect (no prior project context)  
**Date:** 2026-11-28  
**Source Document:** `NR_TECHNICAL_PLAN.md`

---

## 🎯 EXECUTIVE VERDICT: **CONDITIONAL GO** — *Only if critical conditions met*

---

## ❌ TOP 5 "WILL LIKELY FAIL" ITEMS

| # | Item | Why It Fails | Evidence |
|---|------|--------------|----------|
| **1** | **Neural inference < 4ms on GCN 4.0** | 71 blocks, 153 tensors, no tensor cores. 4.2 TFLOPS FP16 theoretical → ~1.5 TFLOPS sustained. 147MB weights = bandwidth bound. DLSS 2.x on RTX 2060 (6.5 TFLOPS FP16 + tensor cores) takes 2-3ms. PS4 Pro has **40% compute, 0% tensor acceleration**. | `GCN8_GFX8_ARTIFACT` shows 5 kernels validated host-side only. Zero console dispatch data. |
| **2** | **VRAM budget (8GB shared)** | Game uses 4-6GB. Model weights 147MB (FP16) + 8 history buffers (1080p RGBA16F = 8×8MB = 64MB) + intermediate tensors (est. 200-400MB) + game framebuffers. **OOM risk > 80%**. | No streaming/paging design in plan. "Weight streaming" mentioned but not spec'd. |
| **3** | **GNM hook stability across titles** | Hooking `sceGnmSubmitAndFlipCommandBuffers` works for timestamping. **Extracting MV/Depth/Color reliably per-title is unsolved**. Each engine (Decima, Unreal, Unity, custom) organizes render passes differently. No universal heuristic exists. | Plan admits "title-specific adapters" but Phase 1 delivers "universal adapter v1" — contradiction. |
| **4** | **GoldHEN PRX + async compute + game = GPU hangs** | Game owns graphics queue. PRX submits compute queue on **same CUs**. No preemption on GCN. One bad barrier/fence = full GPU hang → game crash → console reboot. Plan has "fences" but no recovery/watchdog. | `main.c` only has basic chords. No GPU hang detection, no safe unload path. |
| **5** | **"DLSS 5 leaked weights" — Legal/Technical Blockers** | NVIDIA DLSS weights are **proprietary, encrypted, tied to driver/runtime**. Cannot load raw weights without NVIDIA's inference stack (TensorRT/ONNX Runtime + proprietary ops). OpenDLSS-NR is reverse-engineered **DLSS 2.x**, not 5. REA = ? | Plan assumes weights + REA "just work". No evidence of compatible format. |

---

## ⚠️ TOP 3 "OVER-ENGINEERED / SIMPLIFY" ITEMS

| # | Item | Simplification |
|---|------|----------------|
| **1** | **71-block full graph execution** | Start with **single upscale pass** (Conv + PixelShuffle + Sharpen). Validate perf/quality. Add temporal later. DLSS 1→2→3→4 evolved incrementally. |
| **2** | **Universal adapter framework (Phase 1/5)** | Build **3 concrete adapters first** (Decima, Unreal, Custom). Abstract *after* patterns emerge. Premature abstraction = wasted effort. |
| **3** | **Full temporal reconstruction (Phase 4)** | **Defer to post-MVP**. Spatial upscale (FSR-style) + CAS sharpening ships faster, proves pipeline, buys time for temporal. |

---

## 🔴 TOP 3 "CRITICAL MISSING PIECES"

| # | Missing Piece | Impact |
|---|---------------|--------|
| **1** | **Weight format specification** | No `manifest.json` schema, no tensor layout (NCHW/NHWC), no quantization scheme, no operator set. Cannot write loader without this. |
| **2** | **GPU hang recovery / watchdog** | PRX runs in game process. GPU hang = game crash. Need: timeout detection, safe compute queue drain, PRX self-unload, user notification. |
| **3** | **Per-title resource binding specification** | How to locate MV/Depth/Color in GNM command buffer? Need: render pass identification, resource table parsing, descriptor extraction. Not in plan. |

---

## 📋 CONDITIONS FOR "GO"

**All must be satisfied before Phase 1 code merges:**

1.  **Weight package delivered** — `manifest.json` + `weights.bin` + operator list + quantization spec (FP16/INT8/E4M3). SHA-256 documented.
2.  **Legal clearance** — Written confirmation weights are OpenDLSS-NR (MIT) or custom-trained, **not NVIDIA proprietary**.
3.  **PS4 Pro hardware access confirmed** — Developer has console on 14.02 + GoldHEN 2.4b18.14, can deploy/test/iterate daily.
4.  **Scope reduced to MVP** — Phase 1: Spatial upscale only (no temporal). Phase 2: 3 target games only. Phase 3: Quality mode only.
5.  **GPU hang mitigation designed** — Watchdog thread, fence timeout, graceful degradation to passthrough.

---

## 📊 REALISTIC TIMELINE (If Conditions Met)

| Phase | Original | Realistic (Solo) | Realistic (2-dev) |
|-------|----------|------------------|-------------------|
| 0: PRX Conflict + Load | 1-2 wk | **2-3 wk** | 1-2 wk |
| 1: Framebuffer Capture | 2-4 wk | **4-6 wk** | 3-4 wk |
| 2: Compute Backend | 3-6 wk | **6-8 wk** | 4-6 wk |
| 3: Neural Inference (MVP) | 4-8 wk | **8-12 wk** | 6-8 wk |
| 4: Temporal (deferred) | 3-5 wk | **Post-MVP** | Post-MVP |
| 5: 3 Game Adapters | Ongoing | **4-6 wk** | 3-4 wk |
| 6: Validation/Release | 2-4 wk | **3-4 wk** | 2-3 wk |
| **TOTAL** | **20-30 wk** | **27-39 wk** | **19-27 wk** |

---

## 🎯 RECOMMENDED NEXT ACTIONS (Priority Order)

1.  **Deliver weight package spec** — Blockers everything else
2.  **Resolve PRX identity conflict (Phase 0)** — Zero progress without console load
3.  **Implement GPU hang watchdog** — Safety prerequisite for any compute dispatch
4.  **Build 3 concrete title adapters** — Not framework; ship adapters for Decima, Unreal, Custom
5.  **MVP: Spatial upscale only** — Conv → PixelShuffle → CAS. Measure. Then iterate.

---

**Bottom Line:** Technically *possible* but high risk. The plan reads like a research proposal, not a shipping project. **Cut scope 60%, prove spatial upscale on 1 game first, then expand.** The "DLSS 5" framing sets unrealistic expectations — target "FSR 2.0 quality on PS4 Pro" as MVP.

---
*Review complete. No project bias inherited. Based solely on technical plan + GCN architecture constraints.*