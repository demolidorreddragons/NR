#!/usr/bin/env python3
"""
Generate full manifest.json for neural_inference.cpp loader.
Uses the correct sequential parsing from build_manifest_v2.py.
All 153 tensors in the weights file are model parameters (weights).
"""

import json
import re
import struct
import shutil
import hashlib

weights_path = r"C:\Users\Deniz\Desktop\teste\RenoDX\DLSS5-weights-only\WEIGHTS_HT_1033.bin"
project_model_dir = r"C:\Users\Deniz\Desktop\teste\models"

with open(weights_path, "rb") as f:
    data = f.read()

print(f"File size: {len(data)} bytes ({len(data)/1024/1024:.2f} MB)")

# Parse header
file_size = struct.unpack("<Q", data[0:8])[0]
first_name_len = struct.unpack("<Q", data[8:16])[0]
print(f"Header: file_size={file_size}, first_name_len={first_name_len}")

# Parse sequentially: [dir_entry][data(size-24)]...
offset = 16
entries = []
first_tensor = True
max_tensors = 200

for tensor_idx in range(max_tensors):
    if offset >= len(data) - 50:
        break

    if first_tensor:
        name_len = first_name_len
        first_tensor = False
    else:
        # Read name length
        if offset + 8 > len(data):
            break
        name_len = struct.unpack("<Q", data[offset:offset+8])[0]
        offset += 8

    # Validate name length
    if name_len < 10 or name_len > 100:
        print(f"  Invalid name_len={name_len} at tensor {tensor_idx}, offset {offset - (0 if first_tensor else 8)}")
        break

    # Read name
    if offset + name_len > len(data):
        break
    name_bytes = data[offset:offset+name_len]
    offset += name_len

    try:
        name = name_bytes.decode('ascii')
    except:
        name = name_bytes.decode('ascii', errors='replace')

    if not name.startswith("block"):
        print(f"  Name doesn't start with 'block': {name[:30]}")
        break

    # Read metadata (32 bytes)
    if offset + 32 > len(data):
        break

    size1 = struct.unpack("<Q", data[offset:offset+8])[0]
    size2 = struct.unpack("<Q", data[offset+8:offset+16])[0]
    size3 = struct.unpack("<Q", data[offset+16:offset+24])[0]
    const1 = struct.unpack("<I", data[offset+24:offset+28])[0]
    dtype_flags = struct.unpack("<I", data[offset+28:offset+32])[0]
    offset += 32

    # Validate metadata
    if not (size1 == size2 and size1 > 0 and size1 < 50_000_000 and const1 == 1):
        print(f"  Invalid metadata at tensor {tensor_idx}: size1={size1}, size2={size2}, const1={const1}")
        break

    # Parse block/layer
    m = re.match(r'block(\d+)\.layer(\d+)\.layer', name)
    if m:
        block_num = int(m.group(1))
        layer_num = int(m.group(2))
    else:
        block_num = -1
        layer_num = -1

    suffix_match = re.search(r'\.layer(.)$', name)
    suffix = suffix_match.group(1) if suffix_match else ""

    # Data starts at current offset (packed, no alignment)
    data_start = offset
    # Data size in file is size1 - 24 (24 bytes padding not stored)
    data_size_in_file = size1 - 24
    data_end = data_start + data_size_in_file

    if data_end > len(data):
        print(f"  Data exceeds file: {data_end} > {len(data)}")
        break

    entries.append({
        "name": name,
        "block": block_num,
        "layer": layer_num,
        "suffix": suffix,
        "size": size1,  # Full tensor size
        "size_in_file": data_size_in_file,
        "size3": size3,
        "dtype_flags": dtype_flags,
        "dir_offset": offset - 32 - name_len - (0 if first_tensor else 8),
        "data_offset": data_start,
    })

    # Next directory entry starts immediately after data (packed, no alignment)
    offset = data_end

print(f"\nParsed {len(entries)} tensors sequentially")

# Verify total
total_data = sum(e['size'] for e in entries)
total_in_file = sum(e['size_in_file'] for e in entries)
print(f"Total tensor size (full): {total_data} bytes ({total_data/1024/1024:.2f} MB)")
print(f"Total in file (minus 24/tensor): {total_in_file} bytes ({total_in_file/1024/1024:.2f} MB)")

# Group by block for topology
blocks = {}
for e in entries:
    b = e['block']
    if b not in blocks:
        blocks[b] = []
    blocks[b].append(e)

print(f"\n=== Block Summary ({len(blocks)} blocks) ===")
for b in sorted(blocks.keys()):
    layers = blocks[b]
    layer_nums = sorted(set(e['layer'] for e in layers))
    total_size = sum(e['size'] for e in layers)
    print(f"  Block {b:3d}: {len(layers):2d} tensors, layers={layer_nums}, total={total_size/1024/1024:.2f} MB")

# Build tensor records for neural_inference.cpp
# All 153 tensors in the file are WEIGHTS (model parameters)
# We'll also add placeholder input/output tensors for the model interface
tensor_records = []

# First, add model input tensor (not in weights file, allocated at runtime)
# DLSS-NR typically takes: color, depth, motion vectors
# Input: [1, C, H, W] where C=3 (RGB) or more
tensor_records.append({
    "name": "input_color",
    "offset": 0,
    "size": 0,  # Runtime allocated
    "dtype": "float16",
    "layout": "nchw",
    "shape": [1, 3, 1080, 1920],  # PS4 Pro 1080p input
    "block_id": -1,
    "is_input": True,
    "is_output": False,
    "is_weight": False,
    "is_intermediate": False,
})

tensor_records.append({
    "name": "input_depth",
    "offset": 0,
    "size": 0,
    "dtype": "float16",
    "layout": "nchw",
    "shape": [1, 1, 1080, 1920],
    "block_id": -1,
    "is_input": True,
    "is_output": False,
    "is_weight": False,
    "is_intermediate": False,
})

tensor_records.append({
    "name": "input_motion_vectors",
    "offset": 0,
    "size": 0,
    "dtype": "float16",
    "layout": "nchw",
    "shape": [1, 2, 1080, 1920],
    "block_id": -1,
    "is_input": True,
    "is_output": False,
    "is_weight": False,
    "is_intermediate": False,
})

# Add all 153 weight tensors from the file
for e in entries:
    num_elements = e['size'] // 2  # fp16 = 2 bytes
    # Infer reasonable shape from size and block/layer
    # For weights: typically [out_channels, in_channels, kh, kw] or [out, in]
    # We'll use 1D for now; execution planner reshapes based on op_type
    shape = [num_elements]

    tensor_records.append({
        "name": e['name'],
        "offset": e['data_offset'],
        "size": e['size'],
        "dtype": "float16",
        "layout": "nchw",
        "shape": shape,
        "block_id": e['block'] if e['block'] >= 0 else 0,
        "is_input": False,
        "is_output": False,
        "is_weight": True,  # All tensors in weights file are parameters
        "is_intermediate": False,
    })

# Add model output tensor (not in weights file, runtime allocated)
# Output: upscaled color [1, 3, 2160, 3840] for 4K output from 1080p
tensor_records.append({
    "name": "output_color",
    "offset": 0,
    "size": 0,
    "dtype": "float16",
    "layout": "nchw",
    "shape": [1, 3, 2160, 3840],
    "block_id": 71,
    "is_input": False,
    "is_output": True,
    "is_weight": False,
    "is_intermediate": False,
})

# Build block records from the weight tensor structure
# Each unique block becomes a block record
block_records = []
topo_order = []
block_id = 0

# Input block (virtual)
block_records.append({
    "name": "input_block",
    "op_type": "Input",
    "block_id": block_id,
    "inputs": [],
    "outputs": ["input_color", "input_depth", "input_motion_vectors"],
    "attrs": []
})
topo_order.append(block_id)
block_id += 1

# Process each block from weights
for b in sorted(blocks.keys()):
    layers = blocks[b]
    layer_nums = sorted(set(e['layer'] for e in layers))

    # Determine block op_type from position
    if b <= 30:
        op_type = "Conv"
    elif 31 <= b <= 38:
        op_type = "Attention"  # ViT blocks
    else:
        op_type = "Conv"  # Decoder

    # For ViT blocks (31-38), each layer is a sub-block
    if 31 <= b <= 38 and len(layer_nums) >= 4:
        for sub_layer in layer_nums:
            sub_block = {
                "name": f"block{b}.layer{sub_layer}",
                "op_type": "Attention" if sub_layer in [0, 1] else ("Linear" if sub_layer in [2, 3] else "LayerNorm"),
                "block_id": block_id,
                "inputs": [],
                "outputs": [],
                "attrs": []
            }
            # Find tensors for this sub-layer
            for e in layers:
                if e['layer'] == sub_layer:
                    sub_block["inputs"].append(e['name'])
                    sub_block["outputs"].append(e['name'])  # Weight tensors are both input and output for the op
            block_records.append(sub_block)
            topo_order.append(block_id)
            block_id += 1
    else:
        # CNN block - single block per block number
        input_names = [e['name'] for e in layers]
        output_names = [e['name'] for e in layers]

        block_records.append({
            "name": f"block{b}",
            "op_type": op_type,
            "block_id": block_id,
            "inputs": input_names,
            "outputs": output_names,
            "attrs": []
        })
        topo_order.append(block_id)
        block_id += 1

# Output block (virtual)
block_records.append({
    "name": "output_block",
    "op_type": "Output",
    "block_id": block_id,
    "inputs": [f"block70"],  # Last weight block feeds output
    "outputs": ["output_color"],
    "attrs": []
})
topo_order.append(block_id)
block_id += 1

print(f"\nGenerated {len(tensor_records)} tensor records")
print(f"Generated {len(block_records)} block records")
print(f"Topological order: {len(topo_order)} steps")

# Calculate memory requirements
total_weights_size = sum(t['size'] for t in tensor_records if t['is_weight'])
max_intermediate_size = max((t['size'] for t in tensor_records if t['is_intermediate']), default=0)
# Estimate intermediate buffers needed (activations)
# Rough estimate: several MB for feature maps at various resolutions
max_intermediate_size = 64 * 1024 * 1024  # 64 MB for intermediates
max_dispatch_threads = 1024  # PS4 Pro GCN 4.0 limit

# SHA-256 of weights file
weights_hash = hashlib.sha256(data).hexdigest()
sha_parts = [int(weights_hash[i:i+16], 16) for i in range(0, 64, 16)]

# Build full manifest matching PneModelManifest structure
manifest = {
    "version_major": 310,
    "version_minor": 8,
    "version_patch": 3,
    "model_name": "DLSS-NR",
    "source_commit": "9d08f41",
    "weights_sha256": sha_parts,
    "tensors": tensor_records,
    "blocks": block_records,
    "topo_order": topo_order,
    "total_weights_size": total_weights_size,
    "max_intermediate_size": max_intermediate_size,
    "max_dispatch_threads": max_dispatch_threads,
}

# Save
with open(r"C:\Users\Deniz\Desktop\teste\manifest.json", "w") as f:
    json.dump(manifest, f, indent=2)

print(f"\nSaved full manifest to C:\\Users\\Deniz\\Desktop\\teste\\manifest.json")

# Also copy to models directory
shutil.copy2(r"C:\Users\Deniz\Desktop\teste\manifest.json",
             r"C:\Users\Deniz\Desktop\teste\models\manifest.json")
print(f"Copied to models directory")

# Print stats
input_count = sum(1 for t in tensor_records if t['is_input'])
output_count = sum(1 for t in tensor_records if t['is_output'])
weight_count = sum(1 for t in tensor_records if t['is_weight'])
intermediate_count = sum(1 for t in tensor_records if t['is_intermediate'])
print(f"\nTensor roles: {input_count} inputs, {output_count} outputs, {weight_count} weights, {intermediate_count} intermediates")
print(f"Total weights size: {total_weights_size/1024/1024:.2f} MB")
print(f"Max intermediate (estimated): {max_intermediate_size/1024/1024:.2f} MB")