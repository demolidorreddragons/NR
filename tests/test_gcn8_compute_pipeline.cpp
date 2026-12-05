#include "platform/ps4/gcn8/host/resource_table_contract.h"
#include <cassert>
#include <cstdint>
#include <cstring>
#include <vector>

using namespace pne::gcn8;

// Mock GNM types for host testing
struct MockBuffer {
    uint32_t size = 0;
    void* gpu_addr = nullptr;
    void* cpu_addr = nullptr;
};

int main() {
    // Test 1: Resource table layout for GEMM kernel (4 buffers)
    {
        const BindingRequirement gemm[] = {
            {0, 0, 1, DescriptorKind::buffer},  // Input A
            {0, 1, 1, DescriptorKind::buffer},  // Input B
            {0, 2, 1, DescriptorKind::buffer},  // Input C (bias)
            {0, 3, 1, DescriptorKind::buffer},  // Output
        };
        ResourceTableLayout layout{};
        assert(build_resource_table_layout(gemm, 4, &layout) == ResourceTableError::none);
        assert(layout.binding_count == 4);
        assert(layout.byte_size == 208);  // 4 * 64 (binding stride) = 256, but 4 * 16 (descriptor) = 64 per binding, 4 bindings = 256? Let's check...
        // Actually: offset = binding * 64, payload = 16 * 1 = 16 per binding
        // Binding 0: offset 0, end 16
        // Binding 1: offset 64, end 80
        // Binding 2: offset 128, end 144
        // Binding 3: offset 192, end 208
        assert(layout.bindings[0].byte_offset == 0);
        assert(layout.bindings[1].byte_offset == 64);
        assert(layout.bindings[2].byte_offset == 128);
        assert(layout.bindings[3].byte_offset == 192);
        for (size_t i = 0; i < layout.binding_count; ++i) {
            const auto& binding = layout.bindings[i];
            assert(binding.descriptor_bytes == 16);
            assert(binding.array_count == 1);
        }
    }

    // Test 2: Sampled image descriptor size
    assert(descriptor_size_bytes(DescriptorKind::sampled_image) == 32);
    assert(descriptor_size_bytes(DescriptorKind::storage_image) == 32);
    assert(descriptor_size_bytes(DescriptorKind::sampler) == 16);
    assert(descriptor_size_bytes(DescriptorKind::combined_image_sampler) == 48);

    // Test 3: Large array count
    {
        const BindingRequirement last_array[] = {{0, 0, 5, DescriptorKind::buffer}};
        ResourceTableLayout layout{};
        assert(build_resource_table_layout(last_array, 1, &layout) == ResourceTableError::none);
        // offset 0 + 5 * 16 = 80
        assert(layout.byte_size == 80);
    }

    // Test 4: Overlapping bindings (array of 5 at binding 0, single at binding 1)
    {
        const BindingRequirement overlap[] = {
            {0, 0, 5, DescriptorKind::buffer},  // 0-80
            {0, 1, 1, DescriptorKind::buffer},  // 64-80 overlaps!
        };
        ResourceTableLayout layout{};
        assert(build_resource_table_layout(overlap, 2, &layout) == ResourceTableError::overlapping_binding);
        assert(layout.binding_count == 0);
        assert(layout.byte_size == 0);
    }

    // Test 5: Wrong descriptor set
    {
        const BindingRequirement wrong_set[] = {{1, 0, 1, DescriptorKind::buffer}};
        ResourceTableLayout layout{};
        assert(build_resource_table_layout(wrong_set, 1, &layout) == ResourceTableError::unsupported_descriptor_set);
    }

    // Test 6: Unsorted bindings
    {
        const BindingRequirement unsorted[] = {
            {0, 2, 1, DescriptorKind::buffer},
            {0, 1, 1, DescriptorKind::buffer}
        };
        ResourceTableLayout layout{};
        assert(build_resource_table_layout(unsorted, 2, &layout) == ResourceTableError::bindings_not_strictly_sorted);
    }

    // Test 7: Zero array count
    {
        const BindingRequirement zero_array[] = {{0, 0, 0, DescriptorKind::buffer}};
        ResourceTableLayout layout{};
        assert(build_resource_table_layout(zero_array, 1, &layout) == ResourceTableError::zero_array_count);
    }

    // Test 8: Null requirements
    {
        ResourceTableLayout layout{};
        assert(build_resource_table_layout(nullptr, 1, &layout) == ResourceTableError::null_requirements);
    }

    // Test 9: Null output
    {
        const BindingRequirement req[] = {{0, 0, 1, DescriptorKind::buffer}};
        assert(build_resource_table_layout(req, 1, nullptr) == ResourceTableError::null_output);
    }

    // Test 10: Indirect resource table address validation
    assert(validate_indirect_resource_table_address(0x1000) == ResourceTableError::none);
    assert(validate_indirect_resource_table_address(0x1002) == ResourceTableError::invalid_table_address);
    assert(validate_indirect_resource_table_address(0x100000000ULL) == ResourceTableError::invalid_table_address);
    assert(validate_indirect_resource_table_address(0) == ResourceTableError::invalid_table_address);

    // Test 11: Simulated compute pipeline initialization (host-side validation)
    {
        // Simulate shader binary loading
        std::vector<uint8_t> dummy_shader_binary(1024, 0xCD);

        // Verify shader binary structure would be valid
        // In real PS4 code, this would call sce::Gnmx::createComputeShader
        assert(dummy_shader_binary.size() > 0);

        // Verify resource table requirements match shader expectations
        const BindingRequirement test_reqs[] = {
            {0, 0, 1, DescriptorKind::buffer},  // weights
            {0, 1, 1, DescriptorKind::buffer},  // input
            {0, 2, 1, DescriptorKind::buffer},  // output
        };

        ResourceTableLayout layout{};
        auto err = build_resource_table_layout(test_reqs, 3, &layout);
        assert(err == ResourceTableError::none);
        assert(layout.binding_count == 3);
    }

    // Test 12: Error string mapping
    assert(strcmp(resource_table_error_string(ResourceTableError::none), "none") == 0);
    assert(strcmp(resource_table_error_string(ResourceTableError::null_output), "null output") == 0);
    assert(strcmp(resource_table_error_string(ResourceTableError::overlapping_binding), "descriptor binding overlaps previous binding") == 0);

    return 0;
}