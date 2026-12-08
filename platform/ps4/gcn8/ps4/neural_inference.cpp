#include "neural_inference.h"
#include "compute_pipeline.h"
#include "shader_binaries.h"
#include "block_graph.h"
#include "weight_loader.h"
#include <cstring>
#include <cstdio>
#include <algorithm>

namespace pne::gcn8 {

const char* inference_error_string(InferenceError error) noexcept {
    switch (error) {
        case InferenceError::none: return "none";
        case InferenceError::not_initialized: return "not initialized";
        case InferenceError::shader_not_found: return "shader not found";
        case InferenceError::pipeline_init_failed: return "pipeline init failed";
        case InferenceError::buffer_allocation_failed: return "buffer allocation failed";
        case InferenceError::resource_table_failed: return "resource table failed";
        case InferenceError::dispatch_failed: return "dispatch failed";
        case InferenceError::synchronization_failed: return "synchronization failed";
        case InferenceError::invalid_config: return "invalid config";
        case InferenceError::tensor_binding_failed: return "tensor binding failed";
        case InferenceError::out_of_tensor_buffers: return "out of tensor buffers";
        case InferenceError::weight_load_failed: return "weight load failed";
        case InferenceError::manifest_parse_failed: return "manifest parse failed";
    }
    return "unknown";
}

// Helper: Create compute pipeline for a shader
static InferenceError create_shader_pipeline(
    ComputePipeline* pipeline,
    const ShaderBinary* shader,
    const sce::Gnmx::Toolkit* toolkit
) noexcept {
    if (!pipeline || !shader || !toolkit) {
        return InferenceError::null_argument;
    }

    ComputeError err = compute_pipeline_init(
        pipeline,
        shader->data,
        shader->size,
        toolkit
    );

    if (err != ComputeError::none) {
        return InferenceError::pipeline_init_failed;
    }

    return InferenceError::none;
}

// Helper: Build resource table for neural inference
static InferenceError build_neural_resource_table(
    NeuralInferenceEngine* engine,
    const sce::Gnmx::Toolkit* toolkit
) noexcept {
    if (!engine || !toolkit) {
        return InferenceError::null_argument;
    }

    // Initialize the block graph from manifest to get tensor binding requirements
    NeuralBlockGraph::initialize_graph(&engine->block_graph, engine->manifest);
    NeuralBlockGraph::compute_execution_order(&engine->block_graph,
        engine->execution_order, &engine->execution_order_count);

    if (!NeuralBlockGraph::validate_graph(&engine->block_graph)) {
        return InferenceError::resource_table_failed;
    }

    // DLSS-NR 310.8.3 resource bindings
    // Binding 0: Input frame (storage image)
    // Binding 1: Output frame (storage image)
    // Binding 2: Previous frame (storage image, for temporal)
    // Binding 3-10: Weight buffers (buffer)
    // Binding 11+: Intermediate tensor buffers (buffer)

    const BindingRequirement requirements[] = {
        {0, 0, 1, DescriptorKind::storage_image},   // Input frame
        {0, 1, 1, DescriptorKind::storage_image},   // Output frame
        {0, 2, 1, DescriptorKind::storage_image},   // Previous frame
        {0, 3, 8, DescriptorKind::buffer},          // Weight buffers (8)
        {0, 11, 200, DescriptorKind::buffer},       // Intermediate tensors (up to 200)
    };

    ResourceTableLayout layout = {};
    ResourceTableError layout_err = build_resource_table_layout(
        requirements,
        sizeof(requirements) / sizeof(requirements[0]),
        &layout
    );

    if (layout_err != ResourceTableError::none) {
        return InferenceError::resource_table_failed;
    }

    // Allocate resource table buffer
    BufferAllocation table_alloc = {};
    ComputeError alloc_err = compute_buffer_allocate(
        &table_alloc,
        layout.byte_size,
        sce::Gnm::BufferUsage::kBufferUsageResourceTable,
        "PNE_Neural_Resource_Table",
        toolkit
    );

    if (alloc_err != ComputeError::none) {
        return InferenceError::buffer_allocation_failed;
    }

    engine->resource_table_buffer = table_alloc.buffer;
    engine->resource_table = static_cast<uint32_t*>(table_alloc.cpu_address);
    engine->resource_table_size = layout.byte_size;

    // Zero-initialize the resource table
    std::memset(engine->resource_table, 0, layout.byte_size);

    return InferenceError::none;
}

// Allocate all tensor buffers needed by the block graph
static InferenceError allocate_tensor_buffers(
    NeuralInferenceEngine* engine,
    const sce::Gnmx::Toolkit* toolkit
) noexcept {
    if (!engine || !toolkit) return InferenceError::null_argument;

    // Allocate buffers for all tensors in the block graph
    for (uint32_t i = 0; i < 512; ++i) {
        const auto& tensor = engine->block_graph.tensors[i];
        if (!tensor.allocated) continue;

        if (tensor.is_persistent && (tensor.binding_index == 0 || tensor.binding_index == 1 || tensor.binding_index == 2)) {
            // Skip frame buffers - allocated separately
            continue;
        }

        if (tensor.is_weight) {
            // Weight buffers allocated separately
            continue;
        }

        // Allocate intermediate tensor buffer
        BufferAllocation alloc = {};
        ComputeError err = compute_buffer_allocate(
            &alloc,
            tensor.size,
            sce::Gnm::BufferUsage::kBufferUsageBuffer,
            "PNE_Intermediate_Tensor",
            toolkit
        );

        if (err != ComputeError::none) {
            return InferenceError::buffer_allocation_failed;
        }

        engine->tensor_buffers[tensor.binding_index].allocation = alloc;
        engine->tensor_buffers[tensor.binding_index].binding_index = tensor.binding_index;
        engine->tensor_buffers[tensor.binding_index].in_use = true;
        engine->tensor_buffer_count++;
    }

    return InferenceError::none;
}

// Allocate weight buffers
static InferenceError allocate_weight_buffers(
    NeuralInferenceEngine* engine,
    const sce::Gnmx::Toolkit* toolkit
) noexcept {
    if (!engine || !toolkit) return InferenceError::null_argument;

    // Weight buffers at bindings 3-10
    for (uint32_t binding = 3; binding <= 10; ++binding) {
        const auto& tensor = engine->block_graph.tensors[binding];
        if (!tensor.allocated || !tensor.is_weight) continue;

        BufferAllocation alloc = {};
        ComputeError err = compute_buffer_allocate(
            &alloc,
            tensor.size,
            sce::Gnm::BufferUsage::kBufferUsageBuffer,
            "PNE_Weight_Buffer",
            toolkit
        );

        if (err != ComputeError::none) {
            return InferenceError::buffer_allocation_failed;
        }

        engine->tensor_buffers[binding].allocation = alloc;
        engine->tensor_buffers[binding].binding_index = binding;
        engine->tensor_buffers[binding].in_use = true;
        engine->tensor_buffer_count++;
    }

    return InferenceError::none;
}

// Load weights from manifest into engine's tensor buffers
InferenceError neural_inference_load_weights(
    NeuralInferenceEngine* engine,
    const sce::Gnmx::Toolkit* toolkit
) noexcept {
    if (!engine || !toolkit || !engine->manifest || !engine->weights_data) {
        return InferenceError::weight_load_failed;
    }

    WeightLoadConfig config = {};
    config.manifest = engine->manifest;
    config.weights_data = engine->weights_data;
    config.weights_size = engine->weights_size;
    config.block_graph = &engine->block_graph;
    config.verify_sha256 = true;

    // Map tensor buffers to weight buffers (bindings 3-10)
    for (uint32_t binding = 3; binding <= 10; ++binding) {
        if (engine->tensor_buffers[binding].in_use) {
            config.weight_buffers[binding - 3] = &engine->tensor_buffers[binding].allocation;
        } else {
            config.weight_buffers[binding - 3] = nullptr;
        }
    }

    WeightLoadResult result = load_weights_from_manifest(&config);
    if (!result.success) {
        return InferenceError::weight_load_failed;
    }

    return InferenceError::none;
}

InferenceError neural_inference_populate_resources(
    NeuralInferenceEngine* engine
) noexcept {
    if (!engine || !engine->initialized || !engine->resource_table) {
        return InferenceError::not_initialized;
    }

    // Build resource table entries for all allocated buffers
    // The resource table layout was built during initialization with bindings:
    // Binding 0: Input frame (storage image)
    // Binding 1: Output frame (storage image)
    // Binding 2: Previous frame (storage image)
    // Binding 3-10: Weight buffers (buffer)
    // Binding 11+: Intermediate tensor buffers (buffer)

    constexpr uint32_t kMaxEntries = 64;
    pne::gcn8::ResourceTableEntry entries[kMaxEntries];
    uint32_t entry_count = 0;

    // Binding 0: Input frame (storage image)
    if (engine->input_frame.valid) {
        entries[entry_count++] = {
            pne::gcn8::DescriptorType::kDescriptorTypeStorageImage,
            { .image = { &engine->input_frame,
                static_cast<uint32_t>(engine->config.input_width),
                static_cast<uint32_t>(engine->config.input_height),
                1,
                pne::gcn8::kDataFormatRgba8Unorm } },
            0, 0
        };
    }

    // Binding 1: Output frame (storage image)
    if (engine->output_frame.valid) {
        entries[entry_count++] = {
            pne::gcn8::DescriptorType::kDescriptorTypeStorageImage,
            { .image = { &engine->output_frame,
                static_cast<uint32_t>(engine->config.output_width),
                static_cast<uint32_t>(engine->config.output_height),
                1,
                pne::gcn8::kDataFormatRgba8Unorm } },
            1, 0
        };
    }

    // Binding 2: Previous frame (storage image, temporal)
    if (engine->prev_frame.valid && engine->config.use_temporal) {
        entries[entry_count++] = {
            pne::gcn8::DescriptorType::kDescriptorTypeStorageImage,
            { .image = { &engine->prev_frame,
                static_cast<uint32_t>(engine->config.output_width),
                static_cast<uint32_t>(engine->config.output_height),
                1,
                pne::gcn8::kDataFormatRgba8Unorm } },
            2, 0
        };
    }

    // Bindings 3-10: Weight buffers
    for (uint32_t binding = 3; binding <= 10 && entry_count < kMaxEntries; ++binding) {
        if (engine->tensor_buffers[binding].in_use && engine->tensor_buffers[binding].allocation.valid) {
            entries[entry_count++] = {
                pne::gcn8::DescriptorType::kDescriptorTypeBuffer,
                { .buffer = &engine->tensor_buffers[binding].allocation },
                binding, 0
            };
        }
    }

    // Bindings 11+: Intermediate tensor buffers
    for (uint32_t binding = 11; binding < 512 && entry_count < kMaxEntries; ++binding) {
        if (engine->tensor_buffers[binding].in_use && engine->tensor_buffers[binding].allocation.valid) {
            entries[entry_count++] = {
                pne::gcn8::DescriptorType::kDescriptorTypeBuffer,
                { .buffer = &engine->tensor_buffers[binding].allocation },
                binding, 0
            };
        }
    }

    // Populate resource table with actual GPU addresses
    pne::gcn8::ComputeError err = pne::gcn8::compute_resource_table_populate(
        &engine->stage_pipelines[0],  // Use any initialized pipeline
        entries, entry_count
    );

    if (err != pne::gcn8::ComputeError::none) {
        return InferenceError::resource_table_failed;
    }

    return InferenceError::none;
}

InferenceError neural_inference_init(
    NeuralInferenceEngine* engine,
    const InferenceConfig* config,
    const ParsedManifest* manifest,
    const uint8_t* weights_data,
    size_t weights_size,
    const sce::Gnmx::Toolkit* toolkit
) noexcept {
    if (!engine || !config || !toolkit) {
        return InferenceError::null_argument;
    }

    if (config->input_width == 0 || config->input_height == 0 ||
        config->output_width == 0 || config->output_height == 0) {
        return InferenceError::invalid_config;
    }

    if (!manifest || !weights_data || weights_size == 0) {
        return InferenceError::manifest_parse_failed;
    }

    *engine = {};
    engine->config = *config;
    engine->manifest = manifest;
    engine->weights_data = weights_data;
    engine->weights_size = weights_size;

    // Initialize single-kernel pipelines
    const struct { const char* name; ComputePipeline* pipeline; } singles[] = {
        {"gemm_fp32", &engine->gemm_fp32_pipeline},
        {"gemm_fp16_accum", &engine->gemm_fp16_pipeline},
        {"e4m3_decode", &engine->e4m3_decode_pipeline},
        {"e4m3_encode", &engine->e4m3_encode_pipeline},
        {"gemm_fp32_wave64_tiled", &engine->gemm_tiled_pipeline},
        {"block_upsample", &engine->block_upsample_pipeline},
    };
    for (const auto& single : singles) {
        const ShaderBinary* shader = find_shader_binary(single.name);
        if (!shader) return InferenceError::shader_not_found;
        InferenceError err = create_shader_pipeline(single.pipeline, shader, toolkit);
        if (err != InferenceError::none) return err;
    }

    // One pipeline per stage kernel, in all_stage_infos() order.
    // Fails closed while the real .sb blobs are not embedded
    // (shader_binaries.cpp: data == nullptr).
    size_t stage_count = 0;
    const StageInfo* stages = all_stage_infos(&stage_count);
    if (!stages || stage_count != kStageKernelCount) {
        return InferenceError::shader_not_found;
    }
    for (size_t i = 0; i < stage_count; ++i) {
        const ShaderBinary* shader = find_shader_binary(stages[i].shader_name);
        if (!shader) return InferenceError::shader_not_found;
        InferenceError err = create_shader_pipeline(
            &engine->stage_pipelines[i], shader, toolkit);
        if (err != InferenceError::none) return err;
    }

    // Build resource table (also initializes block graph from manifest)
    InferenceError err = build_neural_resource_table(engine, toolkit);
    if (err != InferenceError::none) return err;

    // Allocate frame buffers
    size_t input_size = config->input_width * config->input_height * 4;  // RGBA8
    size_t output_size = config->output_width * config->output_height * 4;

    err = static_cast<InferenceError>(compute_buffer_allocate(
        &engine->input_frame,
        input_size,
        sce::Gnm::BufferUsage::kBufferUsageStorageImage,
        "PNE_Input_Frame",
        toolkit
    ));
    if (err != InferenceError::none) return err;

    err = static_cast<InferenceError>(compute_buffer_allocate(
        &engine->output_frame,
        output_size,
        sce::Gnm::BufferUsage::kBufferUsageStorageImage,
        "PNE_Output_Frame",
        toolkit
    ));
    if (err != InferenceError::none) return err;

    if (config->use_temporal) {
        err = static_cast<InferenceError>(compute_buffer_allocate(
            &engine->prev_frame,
            output_size,
            sce::Gnm::BufferUsage::kBufferUsageStorageImage,
            "PNE_Prev_Frame",
            toolkit
        ));
        if (err != InferenceError::none) return err;
    }

    // Allocate tensor buffers for intermediate results
    err = allocate_tensor_buffers(engine, toolkit);
    if (err != InferenceError::none) return err;

    // Allocate weight buffers
    err = allocate_weight_buffers(engine, toolkit);
    if (err != InferenceError::none) return err;

    // Load weights from manifest
    err = neural_inference_load_weights(engine, toolkit);
    if (err != InferenceError::none) return err;

    // Populate resource table with all bindings
    err = neural_inference_populate_resources(engine);
    if (err != InferenceError::none) return err;

    // Create frame fence
    int fence_err = sce::Gnmx::createFence(&engine->frame_fence, toolkit, 0, "PNE_Frame_Fence");
    if (fence_err != sce::Gnm::kSuccess) {
        return InferenceError::synchronization_failed;
    }

    engine->initialized = true;
    return InferenceError::none;
}

InferenceError neural_inference_allocate_tensor(
    NeuralInferenceEngine* engine,
    size_t size,
    uint32_t* out_binding_index,
    const sce::Gnmx::Toolkit* toolkit
) noexcept {
    if (!engine || !toolkit || !out_binding_index || !engine->initialized) {
        return InferenceError::not_initialized;
    }

    // Find free tensor buffer slot
    for (uint32_t i = 0; i < 512; ++i) {
        if (!engine->tensor_buffers[i].in_use) {
            InferenceError err = static_cast<InferenceError>(compute_buffer_allocate(
                &engine->tensor_buffers[i].allocation,
                size,
                sce::Gnm::BufferUsage::kBufferUsageBuffer,
                "PNE_Tensor_Buffer",
                toolkit
            ));
            if (err != InferenceError::none) return err;

            engine->tensor_buffers[i].binding_index = i;
            engine->tensor_buffers[i].in_use = true;
            engine->tensor_buffer_count++;
            *out_binding_index = i;
            return InferenceError::none;
        }
    }

    return InferenceError::out_of_tensor_buffers;
}

void neural_inference_release_tensor(
    NeuralInferenceEngine* engine,
    uint32_t binding_index
) noexcept {
    if (!engine) return;

    for (uint32_t i = 0; i < 512; ++i) {
        if (engine->tensor_buffers[i].in_use &&
            engine->tensor_buffers[i].binding_index == binding_index) {
            compute_buffer_free(&engine->tensor_buffers[i].allocation, nullptr);
            engine->tensor_buffers[i].in_use = false;
            engine->tensor_buffer_count--;
            break;
        }
    }
}

// Execute a single block based on its type
InferenceError execute_block(
    const NeuralInferenceEngine* engine,
    const BlockExecutionContext* block,
    sce::Gnm::CommandBuffer* cmd_buffer
) noexcept {
    if (!engine || !block || !cmd_buffer) {
        return InferenceError::null_argument;
    }

    // Staged blocks: dispatch every stage in sequence order with a
    // barrier (fence wait on the producing pipeline) between stages,
    // because each stage reads the previous stage's intermediate
    // writes in the ping-pong buffers (bindings 11 <-> 12).
    if (block->stages) {
        size_t stage_count = 0;
        const StageInfo* all = all_stage_infos(&stage_count);
        for (uint32_t s = 0; s < block->stages->stage_count; ++s) {
            const StageInfo& stage = block->stages->stages[s];
            size_t pipeline_index = kStageKernelCount;
            for (size_t i = 0; i < stage_count; ++i) {
                if (std::strcmp(all[i].shader_name, stage.shader_name) == 0) {
                    pipeline_index = i;
                    break;
                }
            }
            if (pipeline_index >= kStageKernelCount) {
                return InferenceError::shader_not_found;
            }
            const ComputePipeline* stage_pipeline =
                &engine->stage_pipelines[pipeline_index];
            if (!stage_pipeline->initialized) {
                return InferenceError::pipeline_init_failed;
            }
            if (engine->resource_table_size > 0) {
                sce::Gnmx::setComputeUserDataBuffer(
                    cmd_buffer, 2,
                    sce::Gnm::kComputeUserDataBufferBuffer);
            }
            ComputeError err = compute_dispatch(
                stage_pipeline, cmd_buffer,
                block->groups_x, block->groups_y, block->groups_z);
            if (err != ComputeError::none) {
                return InferenceError::dispatch_failed;
            }
            if (s + 1 < block->stages->stage_count) {
                // Barrier: stage s+1 consumes stage s's writes.
                err = compute_wait_fence(stage_pipeline, cmd_buffer);
                if (err != ComputeError::none) {
                    return InferenceError::synchronization_failed;
                }
            }
        }
        return InferenceError::none;
    }

    // Select pipeline based on block's shader (single-kernel blocks)
    const ComputePipeline* pipeline = nullptr;
    const ShaderBinary* shader = block->shader;

    if (std::strcmp(shader->name, "gemm_fp32") == 0) {
        pipeline = &engine->gemm_fp32_pipeline;
    } else if (std::strcmp(shader->name, "gemm_fp16_accum") == 0) {
        pipeline = &engine->gemm_fp16_pipeline;
    } else if (std::strcmp(shader->name, "gemm_fp32_wave64_tiled") == 0) {
        pipeline = &engine->gemm_tiled_pipeline;
    } else if (std::strcmp(shader->name, "e4m3_decode") == 0) {
        pipeline = &engine->e4m3_decode_pipeline;
    } else if (std::strcmp(shader->name, "e4m3_encode") == 0) {
        pipeline = &engine->e4m3_encode_pipeline;
    } else if (std::strcmp(shader->name, "block_upsample") == 0) {
        pipeline = &engine->block_upsample_pipeline;
    }

    if (!pipeline || !pipeline->initialized) {
        return InferenceError::pipeline_init_failed;
    }

    // Bind resource table (set user SGPR 2 to resource table base)
    if (engine->resource_table_size > 0) {
        sce::Gnmx::setComputeUserDataBuffer(
            cmd_buffer,
            2,  // Start register 2 (matches PSBC input usage: PTR_INDIRECTRESOURCETABLE at SGPR 2)
            sce::Gnm::kComputeUserDataBufferBuffer
        );
    }

    // Dispatch
    ComputeError err = compute_dispatch(
        pipeline,
        cmd_buffer,
        block->groups_x,
        block->groups_y,
        block->groups_z
    );

    if (err != ComputeError::none) {
        return InferenceError::dispatch_failed;
    }

    return InferenceError::none;
}

InferenceError execute_block_gemm(
    const NeuralInferenceEngine* engine,
    const BlockExecutionContext* block,
    sce::Gnm::CommandBuffer* cmd_buffer
) noexcept {
    return execute_block(engine, block, cmd_buffer);
}

InferenceError execute_block_e4m3_decode(
    const NeuralInferenceEngine* engine,
    const BlockExecutionContext* block,
    sce::Gnm::CommandBuffer* cmd_buffer
) noexcept {
    return execute_block(engine, block, cmd_buffer);
}

InferenceError execute_block_e4m3_encode(
    const NeuralInferenceEngine* engine,
    const BlockExecutionContext* block,
    sce::Gnm::CommandBuffer* cmd_buffer
) noexcept {
    return execute_block(engine, block, cmd_buffer);
}

InferenceError neural_inference_execute(
    NeuralInferenceEngine* engine,
    const void* input_rgba8,
    size_t input_pitch,
    void* output_rgba8,
    size_t output_pitch,
    sce::Gnm::CommandBuffer* cmd_buffer,
    const sce::Gnmx::Toolkit* toolkit
) noexcept {
    if (!engine || !engine->initialized || !cmd_buffer || !toolkit) {
        return InferenceError::not_initialized;
    }

    if (!input_rgba8 || !output_rgba8) {
        return InferenceError::invalid_config;
    }

    // Copy input frame to GPU buffer
    if (engine->input_frame.valid && engine->input_frame.cpu_address) {
        const uint8_t* src = static_cast<const uint8_t*>(input_rgba8);
        uint8_t* dst = static_cast<uint8_t*>(engine->input_frame.cpu_address);

        uint32_t w = engine->config.input_width;
        uint32_t h = engine->config.input_height;

        for (uint32_t y = 0; y < h; ++y) {
            std::memcpy(dst + y * w * 4, src + y * input_pitch, w * 4);
        }

        // Flush cache
        sce::Gnmx::flushBufferCache(engine->input_frame.cpu_address, engine->input_frame.size);
    }

    // Populate resource table with current frame and tensor bindings
    InferenceError err = neural_inference_populate_resources(engine);
    if (err != InferenceError::none) return err;

    // Execute the 105-node graph in topological order from manifest
    for (uint32_t i = 0; i < engine->execution_order_count; ++i) {
        uint32_t node_idx = engine->execution_order[i];
        const BlockExecutionContext* block = &engine->block_graph.nodes[node_idx];

        err = execute_block(engine, block, cmd_buffer);
        if (err != InferenceError::none) return err;

        // Insert fence/wait between dependent blocks if needed
        // For now, we rely on the fence at the end
    }

    // Wait for completion
    err = neural_inference_wait_frame(engine, cmd_buffer);
    if (err != InferenceError::none) return err;

    // Read back output
    if (engine->output_frame.valid && engine->output_frame.cpu_address) {
        err = static_cast<InferenceError>(compute_readback_buffer(&engine->output_frame, toolkit));
        if (err != InferenceError::none) return err;

        uint8_t* src = static_cast<uint8_t*>(engine->output_frame.cpu_address);
        uint8_t* dst = static_cast<uint8_t*>(output_rgba8);

        uint32_t w = engine->config.output_width;
        uint32_t h = engine->config.output_height;

        for (uint32_t y = 0; y < h; ++y) {
            std::memcpy(dst + y * output_pitch, src + y * w * 4, w * 4);
        }
    }

    // Swap prev/current for temporal
    if (engine->config.use_temporal && engine->prev_frame.valid) {
        // Copy current output to prev_frame for next frame
        // (Would use a compute copy shader in real implementation)
    }

    engine->frame_counter++;
    return InferenceError::none;
}

InferenceError neural_inference_wait_frame(
    NeuralInferenceEngine* engine,
    sce::Gnm::CommandBuffer* cmd_buffer
) noexcept {
    if (!engine || !engine->initialized || !cmd_buffer) {
        return InferenceError::not_initialized;
    }

    // Use the first initialized pipeline for fence
    const ComputePipeline* pipeline = engine->stage_pipelines[0].initialized
        ? &engine->stage_pipelines[0]
        : (engine->gemm_fp32_pipeline.initialized ? &engine->gemm_fp32_pipeline
            : (engine->gemm_fp16_pipeline.initialized ? &engine->gemm_fp16_pipeline : &engine->gemm_tiled_pipeline));

    ComputeError err = compute_wait_fence(pipeline, cmd_buffer);
    if (err != ComputeError::none) {
        return InferenceError::synchronization_failed;
    }

    return InferenceError::none;
}

void neural_inference_cleanup(
    NeuralInferenceEngine* engine,
    const sce::Gnmx::Toolkit* toolkit
) noexcept {
    if (!engine || !toolkit) return;

    // Cleanup pipelines
    for (auto& stage_pipeline : engine->stage_pipelines) {
        compute_pipeline_cleanup(&stage_pipeline, toolkit);
    }
    compute_pipeline_cleanup(&engine->gemm_fp32_pipeline, toolkit);
    compute_pipeline_cleanup(&engine->gemm_fp16_pipeline, toolkit);
    compute_pipeline_cleanup(&engine->e4m3_decode_pipeline, toolkit);
    compute_pipeline_cleanup(&engine->e4m3_encode_pipeline, toolkit);
    compute_pipeline_cleanup(&engine->gemm_tiled_pipeline, toolkit);
    compute_pipeline_cleanup(&engine->block_upsample_pipeline, toolkit);

    // Free resource table
    if (engine->resource_table_size > 0) {
        BufferAllocation table_alloc = {};
        table_alloc.buffer = engine->resource_table_buffer;
        table_alloc.valid = true;
        compute_buffer_free(&table_alloc, toolkit);
    }

    // Free frame buffers
    compute_buffer_free(&engine->input_frame, toolkit);
    compute_buffer_free(&engine->output_frame, toolkit);
    compute_buffer_free(&engine->prev_frame, toolkit);

    // Free tensor buffers
    for (uint32_t i = 0; i < 512; ++i) {
        if (engine->tensor_buffers[i].in_use) {
            compute_buffer_free(&engine->tensor_buffers[i].allocation, toolkit);
        }
    }

    // Destroy fence
    if (engine->frame_fence.m_gpuAddr != 0) {
        sce::Gnmx::destroyFence(&engine->frame_fence, toolkit);
    }

    *engine = {};
}

} // namespace pne::gcn8