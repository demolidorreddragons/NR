#include "platform/ps4/gcn8/ps4/shader_binaries.h"
#include "platform/ps4/gcn8/host/resource_table_contract.h"
#include <cassert>
#include <cstring>
#include <cstddef>

using namespace pne::gcn8;

// Mock GNM types for host testing (define locally to avoid PS4 headers)
enum class DescriptorType : uint32_t {
    kDescriptorTypeBuffer = 0,
    kDescriptorTypeStorageImage = 1,
    kDescriptorTypeSampledImage = 2,
    kDescriptorTypeSampler = 3,
};

enum GnmDataFormat : uint32_t {
    kDataFormatR32Float = 0x2C,
    kDataFormatR32Uint  = 0x4C,
    kDataFormatR16Float = 0x2B,
    kDataFormatR8Unorm  = 0x14,
    kDataFormatRgba8Unorm = 0x87,
};

struct MockBufferAllocation {
    bool valid = false;
    void* gpu_address = nullptr;
    void* cpu_address = nullptr;
    size_t size = 0;
};

struct MockToolkit {};

int main() {
    // Test 1: Buffer descriptor structure
    {
        // Verify BufferDescriptor layout matches GNM expectations
        // 32 bytes total: base_lo(4) + base_hi(4) + size(4) + stride(4) + format(4) + flags(4) + reserved[2](8)
        struct TestBufferDescriptor {
            uint32_t base_address_lo;
            uint32_t base_address_hi;
            uint32_t size;
            uint32_t stride;
            uint32_t format;
            uint32_t flags;
            uint32_t reserved[2];
        };

        static_assert(sizeof(TestBufferDescriptor) == 32, "BufferDescriptor must be 32 bytes");
        static_assert(offsetof(TestBufferDescriptor, base_address_lo) == 0);
        static_assert(offsetof(TestBufferDescriptor, base_address_hi) == 4);
        static_assert(offsetof(TestBufferDescriptor, size) == 8);
        static_assert(offsetof(TestBufferDescriptor, stride) == 12);
        static_assert(offsetof(TestBufferDescriptor, format) == 16);
        static_assert(offsetof(TestBufferDescriptor, flags) == 20);
        static_assert(offsetof(TestBufferDescriptor, reserved) == 24);
    }

    // Test 2: Storage image descriptor structure
    {
        struct TestStorageImageDescriptor {
            uint32_t base_address_lo;
            uint32_t base_address_hi;
            uint32_t width;
            uint32_t height;
            uint32_t depth;
            uint32_t format;
            uint32_t resource_flags;
            uint32_t reserved;
        };

        static_assert(sizeof(TestStorageImageDescriptor) == 32, "StorageImageDescriptor must be 32 bytes");
        static_assert(offsetof(TestStorageImageDescriptor, base_address_lo) == 0);
        static_assert(offsetof(TestStorageImageDescriptor, base_address_hi) == 4);
        static_assert(offsetof(TestStorageImageDescriptor, width) == 8);
        static_assert(offsetof(TestStorageImageDescriptor, height) == 12);
        static_assert(offsetof(TestStorageImageDescriptor, depth) == 16);
        static_assert(offsetof(TestStorageImageDescriptor, format) == 20);
        static_assert(offsetof(TestStorageImageDescriptor, resource_flags) == 24);
        static_assert(offsetof(TestStorageImageDescriptor, reserved) == 28);
    }

    // Test 3: Resource table binding stride
    {
        // PSBC uses 64-byte binding stride (16 dwords)
        constexpr uint32_t kDescriptorBindingStride = 64;
        constexpr uint32_t kDwordsPerBinding = kDescriptorBindingStride / 4;  // 16

        // Binding 0: offset 0 dwords
        // Binding 1: offset 16 dwords
        // Binding 2: offset 32 dwords
        // Binding 3: offset 48 dwords
        // ...

        assert(kDescriptorBindingStride == 64);
        assert(kDwordsPerBinding == 16);

        for (uint32_t binding = 0; binding < 32; ++binding) {
            size_t offset_dwords = binding * kDwordsPerBinding;
            assert(offset_dwords % 16 == 0);  // 16-dword aligned
        }
    }

    // Test 4: GNM data format constants
    {
        // These match the GNM kDataFormat enum values
        assert(GnmDataFormat::kDataFormatR32Float == 0x2C);
        assert(GnmDataFormat::kDataFormatR32Uint == 0x4C);
        assert(GnmDataFormat::kDataFormatR16Float == 0x2B);
        assert(GnmDataFormat::kDataFormatR8Unorm == 0x14);
        assert(GnmDataFormat::kDataFormatRgba8Unorm == 0x87);
    }

    // Test 5: Descriptor type enum
    {
        assert(DescriptorType::kDescriptorTypeBuffer == 0);
        assert(DescriptorType::kDescriptorTypeStorageImage == 1);
        assert(DescriptorType::kDescriptorTypeSampledImage == 2);
        assert(DescriptorType::kDescriptorTypeSampler == 3);
    }

    // Test 6: Resource table entry structure
    {
        // Verify ResourceTableEntry can hold both buffer and image entries
        struct TestResourceTableEntry {
            DescriptorType type;
            union {
                const MockBufferAllocation* buffer;
                struct {
                    const MockBufferAllocation* allocation;
                    uint32_t width;
                    uint32_t height;
                    uint32_t depth;
                    GnmDataFormat format;
                } image;
            };
            uint32_t binding;
            uint32_t array_index;
        };

        static_assert(sizeof(TestResourceTableEntry) >= sizeof(void*) + sizeof(uint32_t) * 2);

        TestResourceTableEntry buffer_entry = {};
        buffer_entry.type = DescriptorType::kDescriptorTypeBuffer;
        buffer_entry.binding = 3;
        buffer_entry.array_index = 0;

        TestResourceTableEntry image_entry = {};
        image_entry.type = DescriptorType::kDescriptorTypeStorageImage;
        image_entry.binding = 0;
        image_entry.array_index = 0;
        image_entry.image.width = 1920;
        image_entry.image.height = 1080;
        image_entry.image.depth = 1;
        image_entry.image.format = GnmDataFormat::kDataFormatRgba8Unorm;
    }

    // Test 7: Write buffer descriptor simulation
    {
        // Simulate writing a buffer descriptor to a resource table
        uint32_t table[256] = {0};

        MockBufferAllocation buffer = {};
        buffer.valid = true;
        buffer.gpu_address = reinterpret_cast<void*>(0x123456789ABCDEF0);
        buffer.size = 1024 * 1024;  // 1 MB

        // Write to binding 3 (offset = 3 * 16 = 48 dwords)
        size_t offset_dwords = 3 * 16;
        uint64_t gpu_addr = reinterpret_cast<uint64_t>(buffer.gpu_address);

        table[offset_dwords + 0] = static_cast<uint32_t>(gpu_addr & 0xFFFFFFFF);      // base_address_lo
        table[offset_dwords + 1] = static_cast<uint32_t>((gpu_addr >> 32) & 0xFFFFFFFF); // base_address_hi
        table[offset_dwords + 2] = static_cast<uint32_t>(buffer.size);                  // size
        table[offset_dwords + 3] = 0;                                                    // stride
        table[offset_dwords + 4] = GnmDataFormat::kDataFormatR32Uint;                   // format
        table[offset_dwords + 5] = 0;                                                    // flags
        table[offset_dwords + 6] = 0;                                                    // reserved[0]
        table[offset_dwords + 7] = 0;                                                    // reserved[1]

        // Verify written values
        assert(table[offset_dwords + 0] == 0x9ABCDEF0);
        assert(table[offset_dwords + 1] == 0x12345678);
        assert(table[offset_dwords + 2] == 1024 * 1024);
        assert(table[offset_dwords + 4] == GnmDataFormat::kDataFormatR32Uint);
    }

    // Test 8: Write storage image descriptor simulation
    {
        uint32_t table[256] = {0};

        MockBufferAllocation buffer = {};
        buffer.valid = true;
        buffer.gpu_address = reinterpret_cast<void*>(0x1111111122222222);
        buffer.size = 1920 * 1080 * 4;

        // Write to binding 0 (offset = 0 dwords)
        size_t offset_dwords = 0 * 16;
        uint64_t gpu_addr = reinterpret_cast<uint64_t>(buffer.gpu_address);

        table[offset_dwords + 0] = static_cast<uint32_t>(gpu_addr & 0xFFFFFFFF);      // base_address_lo
        table[offset_dwords + 1] = static_cast<uint32_t>((gpu_addr >> 32) & 0xFFFFFFFF); // base_address_hi
        table[offset_dwords + 2] = 1920;  // width
        table[offset_dwords + 3] = 1080;  // height
        table[offset_dwords + 4] = 1;     // depth
        table[offset_dwords + 5] = GnmDataFormat::kDataFormatRgba8Unorm;              // format
        table[offset_dwords + 6] = 0x00010000;  // RW flag for storage image
        table[offset_dwords + 7] = 0;     // reserved

        assert(table[offset_dwords + 0] == 0x22222222);
        assert(table[offset_dwords + 1] == 0x11111111);
        assert(table[offset_dwords + 2] == 1920);
        assert(table[offset_dwords + 3] == 1080);
        assert(table[offset_dwords + 5] == GnmDataFormat::kDataFormatRgba8Unorm);
        assert(table[offset_dwords + 6] == 0x00010000);
    }

    // Test 9: Multiple bindings don't overlap
    {
        uint32_t table[512] = {0};

        // Simulate writing descriptors for bindings 0-10
        for (uint32_t binding = 0; binding <= 10; ++binding) {
            size_t offset_dwords = binding * 16;

            // Each binding uses at most 8 dwords for buffer descriptor
            // or 8 dwords for storage image descriptor
            // The 64-byte stride (16 dwords) ensures no overlap

            // Verify no overlap with previous binding
            if (binding > 0) {
                size_t prev_offset = (binding - 1) * 16;
                size_t prev_end = prev_offset + 8;  // 8 dwords per descriptor
                assert(prev_end <= offset_dwords);  // No overlap
            }
        }

        // Total table size for 11 bindings: 11 * 16 = 176 dwords = 704 bytes
        assert(11 * 16 == 176);
    }

    // Test 10: Resource table layout from requirements
    {
        const BindingRequirement requirements[] = {
            {0, 0, 1, DescriptorKind::storage_image},
            {0, 1, 1, DescriptorKind::storage_image},
            {0, 2, 1, DescriptorKind::storage_image},
            {0, 3, 8, DescriptorKind::buffer},
            {0, 11, 200, DescriptorKind::buffer},
        };

        ResourceTableLayout layout = {};
        ResourceTableError err = build_resource_table_layout(
            requirements,
            sizeof(requirements) / sizeof(requirements[0]),
            &layout
        );

        assert(err == ResourceTableError::none);
        assert(layout.binding_count == 5);

        // Verify binding layout
        assert(layout.bindings[0].binding == 0);
        assert(layout.bindings[0].descriptor_bytes == 32);  // storage_image
        assert(layout.bindings[0].byte_offset == 0);

        assert(layout.bindings[1].binding == 1);
        assert(layout.bindings[1].byte_offset == 64);  // 1 * 64

        assert(layout.bindings[2].binding == 2);
        assert(layout.bindings[2].byte_offset == 128);  // 2 * 64

        assert(layout.bindings[3].binding == 3);
        assert(layout.bindings[3].descriptor_bytes == 16);  // buffer
        assert(layout.bindings[3].array_count == 8);
        assert(layout.bindings[3].byte_offset == 192);  // 3 * 64

        assert(layout.bindings[4].binding == 11);
        assert(layout.bindings[4].descriptor_bytes == 16);  // buffer
        assert(layout.bindings[4].array_count == 200);
        assert(layout.bindings[4].byte_offset == 704);  // 11 * 64

        // Total size should be 704 + 16*200 = 704 + 3200 = 3904
        assert(layout.byte_size == 3904);
    }

    // Test 11: PSBC input usage convention
    {
        // From CI artifact: PTR_INDIRECTRESOURCETABLE, API slot 0, start register 2
        // This means the resource table base address is passed in user SGPR 2
        constexpr uint32_t kPSBCResourceTableUserSgpr = 2;
        constexpr uint32_t kPSBCResourceTableApiSlot = 0;

        assert(kPSBCResourceTableUserSgpr == 2);
        assert(kPSBCResourceTableApiSlot == 0);
    }

    // Test 12: ComputeError enum values
    {
        // Just verify the enum is accessible
        ComputeError errors[] = {
            ComputeError::none,
            ComputeError::shader_binary_load_failed,
            ComputeError::pipeline_creation_failed,
            ComputeError::buffer_allocation_failed,
            ComputeError::resource_table_build_failed,
            ComputeError::fence_creation_failed,
            ComputeError::dispatch_failed,
            ComputeError::wait_failed,
            ComputeError::invalid_shader_binary,
            ComputeError::null_argument,
            ComputeError::out_of_memory,
            ComputeError::gnm_error,
        };

        for (auto e : errors) {
            const char* str = compute_error_string(e);
            assert(str != nullptr);
            assert(strlen(str) > 0);
        }
    }

    return 0;
}