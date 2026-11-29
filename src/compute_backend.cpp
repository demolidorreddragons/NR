/**
 * @file compute_backend.cpp
 * @brief GNM Compute Backend Implementation for PS4 Neural Engine
 *
 * Manages async compute queue, pipelines, descriptors, synchronization.
 * Targets PS4 Pro (GCN 4.0) with GoldHEN PRX constraints.
 */

#include "compute_backend.hpp"
#include <gnm.h>
#include <gnmx.h>
#include <kernel.h>
#include <string.h>
#include <stdlib.h>
#include <new>
#include <vector>

// ============================================================================
// Internal Structures
// ============================================================================

namespace pne {
namespace compute {

struct ComputePipelineImpl {
    Gnm::ComputePipeline gnm_pipeline;
    Gnm::Shader gnm_shader;
    PneComputePipelineDesc desc;
    uint32_t vgpr, sgpr, lds_bytes;
};

struct DescriptorSetImpl {
    Gnm::BufferView* srv_views;
    Gnm::BufferView* uav_views;
    Gnm::BufferView* cbv_views;
    Gnm::Sampler* samplers;
    uint32_t num_srv, num_uav, num_cbv, num_samplers;
};

struct CommandContextImpl {
    Gnm::GfxCmdBuffer* cmd_buffer;
    Gnm::Fence fence;
    uint32_t frame_index;
    std::vector<PneTimestampQuery> timestamp_queries;
};

struct FenceImpl {
    Gnm::Fence gnm_fence;
    uint64_t cpu_value;
};

struct SemaphoreImpl {
    Gnm::Semaphore gnm_sema;
};

struct ComputeContextImpl {
    Gnm::Device* device;
    uint32_t max_frames_in_flight;

    // Compute queue
    Gnm::Queue* compute_queue;

    // Per-frame command buffers
    CommandContextImpl* frames;

    // Pipeline cache
    ComputePipelineImpl* pipelines[PNE_MAX_COMPUTE_PIPELINES];
    uint32_t num_pipelines;

    // Descriptor sets
    DescriptorSetImpl* desc_sets[PNE_MAX_DESCRIPTOR_SETS];
    uint32_t num_desc_sets;

    // Resource heaps
    Gnm::Heap* gpu_heap;
    Gnm::Heap* cpu_gpu_heap;

    // Sync objects
    FenceImpl* fences[PNE_MAX_FRAMES_IN_FLIGHT * 4];
    uint32_t num_fences;

    SemaphoreImpl* semaphores[16];
    uint32_t num_semaphores;

    // Stats
    uint64_t total_dispatches;
    uint64_t total_cycles;

    // Mutex
    SceKernelLwMutex mutex;

    bool initialized;
};

static ComputeContextImpl g_ctx = {};

// ============================================================================
// Helpers
// ============================================================================

static Gnm::DataFormat pne_format_to_gnm(uint32_t fmt) {
    return (Gnm::DataFormat)fmt;  // Direct mapping for Gnm::DataFormat values
}

static uint32_t gnm_format_size(Gnm::DataFormat fmt) {
    switch (fmt) {
        case Gnm::kDataFormatR32Float:
        case Gnm::kDataFormatR32Uint:
        case Gnm::kDataFormatR32Sint:
        case Gnm::kDataFormatR16G16Float:
        case Gnm::kDataFormatR16G16Unorm:
        case Gnm::kDataFormatR10G10B10A2Unorm:
        case Gnm::kDataFormatR8G8B8A8Unorm:
        case Gnm::kDataFormatR8G8B8A8Srgb:
            return 4;
        case Gnm::kDataFormatR16Float:
        case Gnm::kDataFormatR16Unorm:
        case Gnm::kDataFormatR8G8Unorm:
            return 2;
        case Gnm::kDataFormatR8Unorm:
            return 1;
        case Gnm::kDataFormatR16G16B16A16Float:
            return 8;
        default:
            return 4;
    }
}

// ============================================================================
// Context Management
// ============================================================================

PneComputeContext* pne_compute_create(Gnm::Device* device, uint32_t max_frames_in_flight) {
    if (g_ctx.initialized) return &g_ctx;
    if (!device) return nullptr;
    if (max_frames_in_flight < 2) max_frames_in_flight = 2;
    if (max_frames_in_flight > PNE_MAX_FRAMES_IN_FLIGHT) max_frames_in_flight = PNE_MAX_FRAMES_IN_FLIGHT;

    // Mutex
    int ret = sceKernelCreateLwMutex(&g_ctx.mutex, "pne_compute_mutex", 0, 0, nullptr);
    if (ret < 0) return nullptr;

    g_ctx.device = device;
    g_ctx.max_frames_in_flight = max_frames_in_flight;

    // Get compute queue
    g_ctx.compute_queue = device->getQueue(Gnm::kQueueTypeCompute);
    if (!g_ctx.compute_queue) {
        sceKernelDeleteLwMutex(&g_ctx.mutex);
        return nullptr;
    }

    // Allocate per-frame command contexts
    g_ctx.frames = new (std::nothrow) CommandContextImpl[max_frames_in_flight];
    if (!g_ctx.frames) goto fail_mutex;
    memset(g_ctx.frames, 0, sizeof(CommandContextImpl) * max_frames_in_flight);

    // Create command buffers for each frame
    for (uint32_t i = 0; i < max_frames_in_flight; ++i) {
        g_ctx.frames[i].cmd_buffer = new (std::nothrow) Gnm::GfxCmdBuffer();
        if (!g_ctx.frames[i].cmd_buffer) goto fail_frames;

        Gnm::GfxCmdBufferCreateOptions opts;
        opts.setType(Gnm::kGfxCmdBufferTypeCompute);
        opts.setMaxCommandBufferSize(2 * 1024 * 1024);  // 2MB
        opts.setQueueType(Gnm::kQueueTypeCompute);

        if (g_ctx.frames[i].cmd_buffer->init(&opts) != Gnm::kResultOk) {
            goto fail_frames;
        }

        if (g_ctx.frames[i].fence.init() != Gnm::kResultOk) {
            goto fail_frames;
        }

        g_ctx.frames[i].frame_index = i;
    }

    // Create heaps
    // GPU-only heap for weights/textures
    Gnm::HeapCreateOptions heap_opts;
    heap_opts.setSize(256 * 1024 * 1024);  // 256MB
    heap_opts.setFlags(Gnm::kHeapFlagGpuOnly);
    heap_opts.setType(Gnm::kHeapTypeStandard);
    g_ctx.gpu_heap = new (std::nothrow) Gnm::Heap();
    if (!g_ctx.gpu_heap || g_ctx.gpu_heap->init(&heap_opts) != Gnm::kResultOk) {
        goto fail_frames;
    }

    // CPU-GPU shared heap for staging/readback
    heap_opts.setFlags(Gnm::kHeapFlagCpuVisible | Gnm::kHeapFlagGpuVisible);
    g_ctx.cpu_gpu_heap = new (std::nothrow) Gnm::Heap();
    if (!g_ctx.cpu_gpu_heap || g_ctx.cpu_gpu_heap->init(&heap_opts) != Gnm::kResultOk) {
        goto fail_frames;
    }

    g_ctx.initialized = true;
    return &g_ctx;

fail_frames:
    for (uint32_t i = 0; i < max_frames_in_flight; ++i) {
        if (g_ctx.frames[i].cmd_buffer) delete g_ctx.frames[i].cmd_buffer;
    }
    delete[] g_ctx.frames;
    g_ctx.frames = nullptr;
fail_mutex:
    sceKernelDeleteLwMutex(&g_ctx.mutex);
    return nullptr;
}

void pne_compute_destroy(PneComputeContext* ctx) {
    if (!g_ctx.initialized) return;

    sceKernelWaitLwMutex(&g_ctx.mutex, 1000000);

    // Destroy pipelines
    for (uint32_t i = 0; i < g_ctx.num_pipelines; ++i) {
        if (g_ctx.pipelines[i]) {
            g_ctx.pipelines[i]->gnm_pipeline.release();
            g_ctx.pipelines[i]->gnm_shader.release();
            delete g_ctx.pipelines[i];
        }
    }

    // Destroy descriptor sets
    for (uint32_t i = 0; i < g_ctx.num_desc_sets; ++i) {
        if (g_ctx.desc_sets[i]) {
            delete[] g_ctx.desc_sets[i]->srv_views;
            delete[] g_ctx.desc_sets[i]->uav_views;
            delete[] g_ctx.desc_sets[i]->cbv_views;
            delete[] g_ctx.desc_sets[i]->samplers;
            delete g_ctx.desc_sets[i];
        }
    }

    // Destroy fences
    for (uint32_t i = 0; i < g_ctx.num_fences; ++i) {
        if (g_ctx.fences[i]) delete g_ctx.fences[i];
    }

    // Destroy semaphores
    for (uint32_t i = 0; i < g_ctx.num_semaphores; ++i) {
        if (g_ctx.semaphores[i]) delete g_ctx.semaphores[i];
    }

    // Destroy heaps
    if (g_ctx.gpu_heap) { g_ctx.gpu_heap->release(); delete g_ctx.gpu_heap; }
    if (g_ctx.cpu_gpu_heap) { g_ctx.cpu_gpu_heap->release(); delete g_ctx.cpu_gpu_heap; }

    // Destroy frame command buffers
    for (uint32_t i = 0; i < g_ctx.max_frames_in_flight; ++i) {
        if (g_ctx.frames[i].cmd_buffer) delete g_ctx.frames[i].cmd_buffer;
    }
    delete[] g_ctx.frames;

    sceKernelDeleteLwMutex(&g_ctx.mutex);
    memset(&g_ctx, 0, sizeof(g_ctx));
}

Gnm::Device* pne_compute_get_device(PneComputeContext* ctx) {
    return g_ctx.device;
}

// ============================================================================
// Pipeline Management
// ============================================================================

bool pne_compute_create_pipeline(PneComputeContext* ctx,
                                  const PneComputePipelineDesc* desc,
                                  PneComputePipelineHandle* out_pipeline) {
    if (!g_ctx.initialized || !desc || !out_pipeline) return false;

    // Load shader binary
    const uint8_t* bytecode = desc->shader.bytecode;
    uint32_t bytecode_size = desc->shader.bytecode_size;

    if (!bytecode || bytecode_size == 0) return false;

    // Create shader
    Gnm::Shader shader;
    Gnm::ShaderCreateOptions shader_opts;
    shader_opts.setType(Gnm::kShaderTypeCompute);
    shader_opts.setBinary(bytecode, bytecode_size);
    shader_opts.setEntryPoint(desc->shader.entry_point ? desc->shader.entry_point : "main");

    if (shader.init(&shader_opts) != Gnm::kResultOk) return false;

    // Create pipeline
    ComputePipelineImpl* pipeline = new (std::nothrow) ComputePipelineImpl();
    if (!pipeline) { shader.release(); return false; }
    memset(pipeline, 0, sizeof(ComputePipelineImpl));

    pipeline->gnm_shader = shader;
    pipeline->desc = *desc;

    Gnm::ComputePipelineCreateOptions pipe_opts;
    pipe_opts.setShader(&shader);

    if (pipeline->gnm_pipeline.init(&pipe_opts) != Gnm::kResultOk) {
        shader.release();
        delete pipeline;
        return false;
    }

    // Query pipeline info
    Gnm::ComputePipelineInfo info;
    pipeline->gnm_pipeline.getInfo(&info);
    pipeline->vgpr = info.vgprCount;
    pipeline->sgpr = info.sgprCount;
    pipeline->lds_bytes = info.ldsSize;

    // Store
    sceKernelWaitLwMutex(&g_ctx.mutex, 100000);
    if (g_ctx.num_pipelines < PNE_MAX_COMPUTE_PIPELINES) {
        g_ctx.pipelines[g_ctx.num_pipelines++] = pipeline;
    }
    sceKernelSignalLwMutex(&g_ctx.mutex);

    *out_pipeline = pipeline;
    return true;
}

void pne_compute_destroy_pipeline(PneComputeContext* ctx, PneComputePipelineHandle pipeline) {
    if (!pipeline) return;
    ComputePipelineImpl* impl = (ComputePipelineImpl*)pipeline;
    impl->gnm_pipeline.release();
    impl->gnm_shader.release();
    delete impl;
}

bool pne_compute_get_pipeline_info(PneComputePipelineHandle pipeline,
                                    uint32_t* out_vgpr,
                                    uint32_t* out_sgpr,
                                    uint32_t* out_lds_bytes) {
    ComputePipelineImpl* impl = (ComputePipelineImpl*)pipeline;
    if (!impl) return false;
    if (out_vgpr) *out_vgpr = impl->vgpr;
    if (out_sgpr) *out_sgpr = impl->sgpr;
    if (out_lds_bytes) *out_lds_bytes = impl->lds_bytes;
    return true;
}

// ============================================================================
// Resource Management
// ============================================================================

bool pne_compute_create_buffer(PneComputeContext* ctx,
                                uint32_t size,
                                uint32_t stride,
                                uint32_t flags,
                                PneBuffer** out_buffer) {
    if (!g_ctx.initialized || !out_buffer) return false;

    PneBuffer* buf = new (std::nothrow) PneBuffer();
    if (!buf) return false;
    memset(buf, 0, sizeof(PneBuffer));

    buf->size = size;
    buf->stride = stride;
    buf->flags = flags;

    Gnm::BufferCreateOptions opts;
    opts.setSize(size);
    opts.setAlignment(256);

    uint32_t gnm_flags = 0;
    if (flags & PNE_BUFFER_FLAG_CPU_VISIBLE) gnm_flags |= Gnm::kBufferFlagCpuVisible;
    if (flags & PNE_BUFFER_FLAG_GPU_ONLY) gnm_flags |= Gnm::kBufferFlagGpuOnly;
    if (flags & PNE_BUFFER_FLAG_STRUCTURED) gnm_flags |= Gnm::kBufferFlagStructured;
    if (flags & PNE_BUFFER_FLAG_RAW) gnm_flags |= Gnm::kBufferFlagRaw;
    if (flags & PNE_BUFFER_FLAG_CONSTANT) gnm_flags |= Gnm::kBufferFlagConstant;
    if (flags & PNE_BUFFER_FLAG_INDIRECT_ARGS) gnm_flags |= Gnm::kBufferFlagIndirectArgs;
    opts.setFlags((Gnm::BufferFlags)gnm_flags);

    if (flags & PNE_BUFFER_FLAG_GPU_ONLY) {
        opts.setHeap(g_ctx.gpu_heap);
    } else {
        opts.setHeap(g_ctx.cpu_gpu_heap);
    }

    if (buf->gnm_buffer.init(&opts) != Gnm::kResultOk) {
        delete buf;
        return false;
    }

    buf->gpu_va = buf->gnm_buffer.getGpuAddress();

    if (flags & PNE_BUFFER_FLAG_CPU_VISIBLE) {
        Gnm::Result res = buf->gnm_buffer.map(&buf->cpu_mapped_ptr, Gnm::kMapFlagRead | Gnm::kMapFlagWrite);
        if (res != Gnm::kResultOk) {
            buf->gnm_buffer.release();
            delete buf;
            return false;
        }
    }

    *out_buffer = buf;
    return true;
}

void pne_compute_destroy_buffer(PneComputeContext* ctx, PneBuffer* buffer) {
    if (!buffer) return;
    if (buffer->cpu_mapped_ptr) {
        buffer->gnm_buffer.unmap();
    }
    buffer->gnm_buffer.release();
    delete buffer;
}

void* pne_compute_map_buffer(PneComputeContext* ctx, PneBuffer* buffer) {
    if (!buffer || !(buffer->flags & PNE_BUFFER_FLAG_CPU_VISIBLE)) return nullptr;
    if (buffer->cpu_mapped_ptr) return buffer->cpu_mapped_ptr;

    void* ptr = nullptr;
    if (buffer->gnm_buffer.map(&ptr, Gnm::kMapFlagRead | Gnm::kMapFlagWrite) == Gnm::kResultOk) {
        buffer->cpu_mapped_ptr = ptr;
        return ptr;
    }
    return nullptr;
}

void pne_compute_unmap_buffer(PneComputeContext* ctx, PneBuffer* buffer) {
    if (!buffer || !buffer->cpu_mapped_ptr) return;
    buffer->gnm_buffer.unmap();
    buffer->cpu_mapped_ptr = nullptr;
}

bool pne_compute_create_texture2d(PneComputeContext* ctx,
                                   uint32_t width, uint32_t height,
                                   uint32_t format,
                                   uint32_t mip_levels,
                                   uint32_t flags,
                                   PneTexture** out_texture) {
    if (!g_ctx.initialized || !out_texture) return false;

    PneTexture* tex = new (std::nothrow) PneTexture();
    if (!tex) return false;
    memset(tex, 0, sizeof(PneTexture));

    tex->width = width;
    tex->height = height;
    tex->depth = 1;
    tex->mip_levels = mip_levels ? mip_levels : 1;
    tex->array_size = 1;
    tex->format = format;
    tex->flags = flags;

    Gnm::TextureCreateOptions opts;
    opts.setWidth(width);
    opts.setHeight(height);
    opts.setMipCount(tex->mip_levels);
    opts.setFormat((Gnm::DataFormat)format);
    opts.setType(Gnm::kTextureType2d);
    opts.setAlignment(4096);

    uint32_t gnm_flags = 0;
    if (flags & PNE_BUFFER_FLAG_GPU_ONLY) gnm_flags |= Gnm::kTextureFlagGpuOnly;
    if (flags & PNE_BUFFER_FLAG_CPU_VISIBLE) gnm_flags |= Gnm::kTextureFlagCpuVisible;
    opts.setFlags((Gnm::TextureFlags)gnm_flags);

    if (flags & PNE_BUFFER_FLAG_GPU_ONLY) {
        opts.setHeap(g_ctx.gpu_heap);
    } else {
        opts.setHeap(g_ctx.cpu_gpu_heap);
    }

    if (tex->gnm_texture.init(&opts) != Gnm::kResultOk) {
        delete tex;
        return false;
    }

    // Create shader resource view
    Gnm::TextureViewCreateOptions view_opts;
    view_opts.setTexture(&tex->gnm_texture);
    view_opts.setBaseMip(0);
    view_opts.setMipCount(tex->mip_levels);
    view_opts.setBaseArraySlice(0);
    view_opts.setArraySize(1);

    if (tex->view.init(&view_opts) != Gnm::kResultOk) {
        tex->gnm_texture.release();
        delete tex;
        return false;
    }

    tex->gnm_texture.getGpuAddress();  // For UAV

    *out_texture = tex;
    return true;
}

void pne_compute_destroy_texture(PneComputeContext* ctx, PneTexture* texture) {
    if (!texture) return;
    texture->view.release();
    texture->gnm_texture.release();
    delete texture;
}

// ============================================================================
// Descriptor Sets
// ============================================================================

bool pne_compute_create_descriptor_set(PneComputeContext* ctx,
                                        PneComputePipelineHandle pipeline,
                                        uint32_t set_index,
                                        PneDescriptorSetHandle* out_set) {
    if (!g_ctx.initialized || !pipeline || !out_set) return false;

    DescriptorSetImpl* set = new (std::nothrow) DescriptorSetImpl();
    if (!set) return false;
    memset(set, 0, sizeof(DescriptorSetImpl));

    // Allocate based on pipeline layout
    ComputePipelineImpl* pipe = (ComputePipelineImpl*)pipeline;
    set->num_srv = pipe->desc.layout.sets[set_index].num_bindings;  // Simplified
    set->num_uav = 0;
    set->num_cbv = 0;
    set->num_samplers = 0;

    // Count binding types
    for (uint32_t i = 0; i < pipe->desc.layout.sets[set_index].num_bindings; ++i) {
        uint32_t type = pipe->desc.layout.sets[set_index].bindings[i].type;
        if (type == 0) set->num_srv++;
        else if (type == 1) set->num_uav++;
        else if (type == 2) set->num_cbv++;
        else if (type == 3) set->num_samplers++;
    }

    if (set->num_srv) set->srv_views = new Gnm::BufferView[set->num_srv];
    if (set->num_uav) set->uav_views = new Gnm::BufferView[set->num_uav];
    if (set->num_cbv) set->cbv_views = new Gnm::BufferView[set->num_cbv];
    if (set->num_samplers) set->samplers = new Gnm::Sampler[set->num_samplers];

    sceKernelWaitLwMutex(&g_ctx.mutex, 100000);
    if (g_ctx.num_desc_sets < PNE_MAX_DESCRIPTOR_SETS) {
        g_ctx.desc_sets[g_ctx.num_desc_sets++] = set;
    }
    sceKernelSignalLwMutex(&g_ctx.mutex);

    *out_set = set;
    return true;
}

void pne_compute_update_descriptor_sets(PneComputeContext* ctx,
                                         const PneDescriptorWrite* writes,
                                         uint32_t num_writes) {
    if (!g_ctx.initialized) return;

    for (uint32_t i = 0; i < num_writes; ++i) {
        const PneDescriptorWrite* w = &writes[i];
        DescriptorSetImpl* set = (DescriptorSetImpl*)w->set;

        switch (w->type) {
            case 0: { // SRV
                PneBuffer* buf = w->buffer.buffer;
                if (buf) {
                    Gnm::BufferViewCreateOptions opts;
                    opts.setBuffer(&buf->gnm_buffer);
                    opts.setFormat(Gnm::kDataFormatR32Uint);  // Raw
                    opts.setRange(w->buffer.offset, w->buffer.range);
                    Gnm::BufferView* view = &set->srv_views[w->binding];
                    view->init(&opts);
                }
                break;
            }
            case 1: { // UAV
                PneBuffer* buf = w->buffer.buffer;
                if (buf) {
                    Gnm::BufferViewCreateOptions opts;
                    opts.setBuffer(&buf->gnm_buffer);
                    opts.setFormat(Gnm::kDataFormatR32Uint);
                    opts.setRange(w->buffer.offset, w->buffer.range);
                    Gnm::BufferView* view = &set->uav_views[w->binding];
                    view->init(&opts);
                }
                break;
            }
            case 2: { // CBV
                PneBuffer* buf = w->buffer.buffer;
                if (buf) {
                    Gnm::BufferViewCreateOptions opts;
                    opts.setBuffer(&buf->gnm_buffer);
                    opts.setFormat(Gnm::kDataFormatR32Uint);
                    opts.setRange(w->buffer.offset, w->buffer.range);
                    Gnm::BufferView* view = &set->cbv_views[w->binding];
                    view->init(&opts);
                }
                break;
            }
            case 3: { // Sampler
                if (w->sampler.sampler) {
                    set->samplers[w->binding] = *w->sampler.sampler;
                }
                break;
            }
        }
    }
}

void pne_compute_destroy_descriptor_set(PneComputeContext* ctx, PneDescriptorSetHandle set) {
    if (!set) return;
    DescriptorSetImpl* impl = (DescriptorSetImpl*)set;
    delete[] impl->srv_views;
    delete[] impl->uav_views;
    delete[] impl->cbv_views;
    delete[] impl->samplers;
    delete impl;
}

// ============================================================================
// Command Recording & Dispatch
// ============================================================================

PneCommandContext* pne_compute_begin_frame(PneComputeContext* ctx) {
    if (!g_ctx.initialized) return nullptr;

    // Round-robin frame selection
    static uint32_t frame_index = 0;
    frame_index = (frame_index + 1) % g_ctx.max_frames_in_flight;

    CommandContextImpl* frame = &g_ctx.frames[frame_index];
    frame->cmd_buffer->reset();
    frame->frame_index = frame_index;

    return (PneCommandContext*)frame;
}

PneFence* pne_compute_end_frame(PneCommandContext* cmd_ctx,
                                 PneFence** wait_fences, uint32_t num_wait_fences,
                                 PneFence** signal_fences, uint32_t num_signal_fences) {
    if (!cmd_ctx) return nullptr;

    CommandContextImpl* frame = (CommandContextImpl*)cmd_ctx;

    // Wait fences
    for (uint32_t i = 0; i < num_wait_fences; ++i) {
        FenceImpl* f = (FenceImpl*)wait_fences[i];
        if (f) {
            frame->cmd_buffer->waitOnFence(&f->gnm_fence, Gnm::kFenceWaitAll);
        }
    }

    // Submit
    frame->cmd_buffer->submit();
    frame->fence = frame->cmd_buffer->getFence();

    // Signal fences
    for (uint32_t i = 0; i < num_signal_fences; ++i) {
        FenceImpl* f = (FenceImpl*)signal_fences[i];
        if (f) {
            f->gnm_fence = frame->fence;
        }
    }

    g_ctx.total_dispatches++;

    return (PneFence*)&frame->fence;
}

void pne_compute_dispatch(PneCommandContext* cmd_ctx, const PneDispatchParams* params) {
    if (!cmd_ctx || !params || !params->pipeline) return;

    CommandContextImpl* frame = (CommandContextImpl*)cmd_ctx;
    ComputePipelineImpl* pipeline = (ComputePipelineImpl*)params->pipeline;

    // Set pipeline
    frame->cmd_buffer->setComputePipeline(&pipeline->gnm_pipeline);

    // Set descriptor sets
    for (uint32_t i = 0; i < params->num_descriptor_sets; ++i) {
        DescriptorSetImpl* set = (DescriptorSetImpl*)params->descriptor_sets[i];
        if (set) {
            // Bind SRVs
            for (uint32_t j = 0; j < set->num_srv; ++j) {
                frame->cmd_buffer->setComputeShaderResource(j, &set->srv_views[j]);
            }
            // Bind UAVs
            for (uint32_t j = 0; j < set->num_uav; ++j) {
                frame->cmd_buffer->setComputeUnorderedAccessView(j, &set->uav_views[j]);
            }
            // Bind CBVs
            for (uint32_t j = 0; j < set->num_cbv; ++j) {
                frame->cmd_buffer->setComputeConstantBuffer(j, &set->cbv_views[j]);
            }
            // Bind Samplers
            for (uint32_t j = 0; j < set->num_samplers; ++j) {
                frame->cmd_buffer->setComputeSampler(j, &set->samplers[j]);
            }
        }
    }

    // Set push constants
    if (params->push_constants && params->push_constant_size > 0) {
        frame->cmd_buffer->setComputeUserData(0, params->push_constant_size / 4,
                                               (const uint32_t*)params->push_constants);
    }

    // Dispatch
    frame->cmd_buffer->dispatchCompute(params->group_x, params->group_y, params->group_z);
}

void pne_compute_barrier(PneCommandContext* cmd_ctx,
                          uint32_t num_buffer_barriers, const Gnm::BufferBarrier* buffer_barriers,
                          uint32_t num_texture_barriers, const Gnm::TextureBarrier* texture_barriers,
                          uint32_t num_global_barriers, const Gnm::GlobalBarrier* global_barriers) {
    if (!cmd_ctx) return;

    CommandContextImpl* frame = (CommandContextImpl*)cmd_ctx;

    if (num_buffer_barriers > 0) {
        frame->cmd_buffer->bufferBarrier(num_buffer_barriers, buffer_barriers);
    }
    if (num_texture_barriers > 0) {
        frame->cmd_buffer->textureBarrier(num_texture_barriers, texture_barriers);
    }
    if (num_global_barriers > 0) {
        frame->cmd_buffer->globalBarrier(num_global_barriers, global_barriers);
    }
}

void pne_compute_copy_texture_to_buffer(PneCommandContext* cmd_ctx,
                                         PneTexture* src_texture,
                                         PneBuffer* dst_buffer,
                                         uint32_t mip_level, uint32_t array_slice) {
    if (!cmd_ctx || !src_texture || !dst_buffer) return;

    CommandContextImpl* frame = (CommandContextImpl*)cmd_ctx;

    // Transition texture to SHADER_READ
    Gnm::TextureBarrier barrier;
    barrier.init(&src_texture->gnm_texture, 0,
                  Gnm::kTextureUsageRenderTarget, Gnm::kTextureUsageShaderRead,
                  Gnm::kTextureLayoutShaderRead, Gnm::kTextureLayoutShaderRead);
    frame->cmd_buffer->textureBarrier(1, &barrier);

    // Copy via compute shader (simplified - real impl uses blit or copy shader)
    // GNM doesn't have direct texture-to-buffer copy, need compute shader
}

void pne_compute_copy_buffer_to_texture(PneCommandContext* cmd_ctx,
                                         PneBuffer* src_buffer,
                                         PneTexture* dst_texture,
                                         uint32_t mip_level, uint32_t array_slice) {
    if (!cmd_ctx || !src_buffer || !dst_texture) return;

    CommandContextImpl* frame = (CommandContextImpl*)cmd_ctx;

    // Transition texture to UNORDERED_ACCESS
    Gnm::TextureBarrier barrier;
    barrier.init(&dst_texture->gnm_texture, 0,
                  Gnm::kTextureUsageShaderRead, Gnm::kTextureUsageUnorderedAccess,
                  Gnm::kTextureLayoutUnorderedAccess, Gnm::kTextureLayoutUnorderedAccess);
    frame->cmd_buffer->textureBarrier(1, &barrier);

    // Copy via compute shader
}

// ============================================================================
// Synchronization
// ============================================================================

bool pne_compute_create_fence(PneComputeContext* ctx, PneFence** out_fence) {
    if (!g_ctx.initialized || !out_fence) return false;

    FenceImpl* fence = new (std::nothrow) FenceImpl();
    if (!fence) return false;
    memset(fence, 0, sizeof(FenceImpl));

    if (fence->gnm_fence.init() != Gnm::kResultOk) {
        delete fence;
        return false;
    }

    sceKernelWaitLwMutex(&g_ctx.mutex, 100000);
    if (g_ctx.num_fences < PNE_MAX_FRAMES_IN_FLIGHT * 4) {
        g_ctx.fences[g_ctx.num_fences++] = fence;
    }
    sceKernelSignalLwMutex(&g_ctx.mutex);

    *out_fence = (PneFence*)fence;
    return true;
}

void pne_compute_destroy_fence(PneComputeContext* ctx, PneFence* fence) {
    if (!fence) return;
    FenceImpl* impl = (FenceImpl*)fence;
    impl->gnm_fence.release();
    delete impl;
}

bool pne_compute_wait_fence(PneComputeContext* ctx, PneFence* fence, uint32_t timeout_us) {
    if (!fence) return false;

    FenceImpl* impl = (FenceImpl*)fence;
    uint64_t start = sceKernelGetProcessTime();
    uint64_t freq = sceKernelGetProcessTimeCounterFrequency();

    while (impl->gnm_fence.checkStatus() != Gnm::kFenceStatusSignaled) {
        if (timeout_us > 0) {
            uint64_t elapsed = (sceKernelGetProcessTime() - start) * 1000000 / freq;
            if (elapsed >= timeout_us) return false;
        }
        sceKernelUsleep(100);
    }
    return true;
}

bool pne_compute_check_fence(PneFence* fence) {
    if (!fence) return false;
    FenceImpl* impl = (FenceImpl*)fence;
    return impl->gnm_fence.checkStatus() == Gnm::kFenceStatusSignaled;
}

void pne_compute_signal_fence(PneFence* fence, uint64_t value) {
    if (!fence) return;
    FenceImpl* impl = (FenceImpl*)fence;
    impl->cpu_value = value;
    // GNM fences are GPU-signaled only; CPU signaling requires semaphore
}

bool pne_compute_create_semaphore(PneComputeContext* ctx, PneSemaphore** out_sema) {
    if (!g_ctx.initialized || !out_sema) return false;

    SemaphoreImpl* sema = new (std::nothrow) SemaphoreImpl();
    if (!sema) return false;

    if (sema->gnm_sema.init() != Gnm::kResultOk) {
        delete sema;
        return false;
    }

    sceKernelWaitLwMutex(&g_ctx.mutex, 100000);
    if (g_ctx.num_semaphores < 16) {
        g_ctx.semaphores[g_ctx.num_semaphores++] = sema;
    }
    sceKernelSignalLwMutex(&g_ctx.mutex);

    *out_sema = (PneSemaphore*)sema;
    return true;
}

void pne_compute_destroy_semaphore(PneComputeContext* ctx, PneSemaphore* sema) {
    if (!sema) return;
    SemaphoreImpl* impl = (SemaphoreImpl*)sema;
    impl->gnm_sema.release();
    delete impl;
}

// ============================================================================
// Shader Loading
// ============================================================================

bool pne_shader_load_sb(const char* path, uint8_t** out_bytecode, uint32_t* out_size) {
    FILE* f = fopen(path, "rb");
    if (!f) return false;

    fseek(f, 0, SEEK_END);
    long fsize = ftell(f);
    fseek(f, 0, SEEK_SET);

    if (fsize <= 0 || fsize > 16 * 1024 * 1024) { fclose(f); return false; }

    uint8_t* buf = (uint8_t*)malloc(fsize);
    if (!buf) { fclose(f); return false; }

    size_t read = fread(buf, 1, fsize, f);
    fclose(f);

    if (read != (size_t)fsize) { free(buf); return false; }

    *out_bytecode = buf;
    *out_size = (uint32_t)fsize;
    return true;
}

void pne_shader_free(uint8_t* bytecode) {
    free(bytecode);
}

bool pne_shader_validate(const uint8_t* bytecode, uint32_t size) {
    if (!bytecode || size < 64) return false;

    // Check ELF header (PS4 .sb files are ELF)
    if (bytecode[0] == 0x7F && bytecode[1] == 'E' && bytecode[2] == 'L' && bytecode[3] == 'F') {
        return true;
    }

    // Check for GCN ISA header patterns
    return true;  // Permissive
}

// ============================================================================
// Timestamp Queries
// ============================================================================

void pne_compute_timestamp_begin(PneCommandContext* cmd_ctx, PneTimestampQuery* query) {
    if (!cmd_ctx || !query) return;

    CommandContextImpl* frame = (CommandContextImpl*)cmd_ctx;
    Gnm::TimestampQueryCreateOptions opts;
    opts.setType(Gnm::kTimestampQueryTypeTimestamp);

    if (query->gnm_query.init(&opts) == Gnm::kResultOk) {
        frame->cmd_buffer->writeTimestamp(&query->gnm_query, Gnm::kTimestampQueryWriteBottom);
        query->resolved = false;
    }
}

void pne_compute_timestamp_end(PneCommandContext* cmd_ctx, PneTimestampQuery* query) {
    if (!cmd_ctx || !query) return;

    CommandContextImpl* frame = (CommandContextImpl*)cmd_ctx;
    frame->cmd_buffer->writeTimestamp(&query->gnm_query, Gnm::kTimestampQueryWriteBottom);
}

uint64_t pne_compute_timestamp_resolve(PneComputeContext* ctx, PneTimestampQuery* query) {
    if (!query || query->resolved) return 0;

    uint64_t value = 0;
    if (query->gnm_query.getResult(&value, sizeof(value)) == Gnm::kResultOk) {
        query->resolved = true;
        query->end_value = value;
        return value;
    }
    return 0;
}

// ============================================================================
// Stats
// ============================================================================

void pne_compute_get_stats(PneComputeContext* ctx,
                            uint64_t* out_total_dispatches,
                            uint64_t* out_total_cycles,
                            uint64_t* out_avg_cycles_per_dispatch) {
    if (out_total_dispatches) *out_total_dispatches = g_ctx.total_dispatches;
    if (out_total_cycles) *out_total_cycles = g_ctx.total_cycles;
    if (out_avg_cycles_per_dispatch) {
        *out_avg_cycles_per_dispatch = g_ctx.total_dispatches > 0
            ? g_ctx.total_cycles / g_ctx.total_dispatches : 0;
    }
}

}  // namespace compute
}  // namespace pne