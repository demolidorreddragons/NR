/**
 * @file neural_inference.cpp
 * @brief Neural Inference Engine Implementation
 *
 * Loads OpenDLSS-NR 310.8.3 model and executes on PS4 Pro GCN 4.0.
 * Framework is format-agnostic — user provides manifest.json + weights.bin.
 */

#include "neural_inference.hpp"
#include "compute_backend.hpp"
#include <string.h>
#include <stdlib.h>
#include <stdio.h>
#include <new>
#include <vector>
#include <unordered_map>
#include <algorithm>
#include <cstdint>

#ifdef __ORBIS__
#include <crypto/sha256.h>
#else
static void sha256_init(void* ctx);
static void sha256_update(void* ctx, const void* data, size_t len);
static void sha256_final(void* ctx, uint8_t* out);
#endif

// ============================================================================
// Internal Structures
// ============================================================================

namespace pne {
namespace neural {

struct TensorBinding {
    PneTensorRecord* record;
    PneBuffer* buffer;          // For 1D/weights
    PneTexture* texture;        // For 2D/4D
    uint64_t gpu_va;
    bool is_bound;
    uint32_t frame_index;       // For ping-pong tracking
};

struct BlockExecutionInfo {
    PneBlockRecord* block;
    PneComputePipelineHandle pipeline;
    PneDescriptorSetHandle desc_set;
    uint32_t group_x, group_y, group_z;
    uint32_t push_const_size;
    uint32_t push_const_offset;
    std::vector<uint32_t> input_bindings;
    std::vector<uint32_t> output_bindings;
    uint32_t srv_base_binding;
    uint32_t uav_base_binding;
};

struct NeuralContextImpl {
    void* compute_ctx;
    const PneModelManifest* manifest;
    const void* weights_ptr;
    uint64_t weights_size;

    // Tensor bindings (indexed by tensor record index)
    TensorBinding* tensor_bindings;
    uint32_t num_tensors;

    // Execution plan
    BlockExecutionInfo* exec_steps;
    uint32_t num_steps;

    // Memory pools
    PneBuffer** weight_buffers;           // Persistent weight buffers
    uint32_t num_weight_buffers;

    PneBuffer** intermediate_buffers;     // Per-output intermediate buffers (no aliasing)
    uint32_t num_intermediate_buffers;

    PneBuffer** ping_pong_buffers;        // Legacy ping-pong (kept for compat)
    uint32_t num_ping_pong;
    uint32_t ping_pong_index;             // 0 or 1 (alternating)

    // Kernel registry
    PneKernelRegistry* kernel_registry;

    // Stats
    PneNeuralStats stats;

    // Temp storage for push constants
    uint8_t push_constant_buffer[4096];

    bool plan_built;
};

struct KernelRegistryImpl {
    void* compute_ctx;
    std::unordered_map<std::string, PneComputePipelineHandle> kernels;
    std::unordered_map<std::string, void (*)(void*, const PneDispatchParams*)> custom_dispatch;
};

// ============================================================================
// JSON Parsing (Simplified - uses manual parsing for no-dependency)
// ============================================================================

namespace json {

struct Value {
    enum Type { NULL_T, BOOL, INT, DOUBLE, STRING, ARRAY, OBJECT } type;
    union {
        bool b;
        int64_t i;
        double d;
        const char* s;
        struct { Value* data; size_t count; } arr;
        struct { const char** keys; Value* values; size_t count; } obj;
    };
};

class Parser {
    const char* str;
    size_t len;
    size_t pos;

    void skip_ws() { while (pos < len && isspace(str[pos])) pos++; }

    Value parse_value() {
        skip_ws();
        if (pos >= len) return {Value::NULL_T};

        char c = str[pos];
        if (c == 't' || c == 'f') return parse_bool();
        if (c == '"') return parse_string();
        if (c == '[') return parse_array();
        if (c == '{') return parse_object();
        if (c == '-' || isdigit(c)) return parse_number();
        return {Value::NULL_T};
    }

    Value parse_bool() {
        if (strncmp(str + pos, "true", 4) == 0) { pos += 4; return {Value::BOOL, .b = true}; }
        if (strncmp(str + pos, "false", 5) == 0) { pos += 5; return {Value::BOOL, .b = false}; }
        return {Value::NULL_T};
    }

    Value parse_string() {
        pos++; // skip "
        size_t start = pos;
        while (pos < len && str[pos] != '"') pos++;
        size_t slen = pos - start;
        char* buf = new char[slen + 1];
        memcpy(buf, str + start, slen);
        buf[slen] = 0;
        pos++; // skip "
        return {Value::STRING, .s = buf};
    }

    Value parse_number() {
        size_t start = pos;
        bool has_dot = false;
        while (pos < len && (isdigit(str[pos]) || str[pos] == '.' || str[pos] == '-' || str[pos] == 'e' || str[pos] == 'E')) {
            if (str[pos] == '.') has_dot = true;
            pos++;
        }
        char* buf = new char[pos - start + 1];
        memcpy(buf, str + start, pos - start);
        buf[pos - start] = 0;
        if (has_dot) {
            return {Value::DOUBLE, .d = strtod(buf, nullptr)};
        } else {
            return {Value::INT, .i = strtoll(buf, nullptr, 10)};
        }
    }

    Value parse_array() {
        pos++; // skip [
        std::vector<Value> arr;
        skip_ws();
        if (str[pos] != ']') {
            while (true) {
                arr.push_back(parse_value());
                skip_ws();
                if (str[pos] == ',') { pos++; skip_ws(); }
                else break;
            }
        }
        pos++; // skip ]
        Value* data = new Value[arr.size()];
        for (size_t i = 0; i < arr.size(); ++i) data[i] = arr[i];
        return {Value::ARRAY, .arr = {data, arr.size()}};
    }

    Value parse_object() {
        pos++; // skip {
        std::vector<const char*> keys;
        std::vector<Value> vals;
        skip_ws();
        if (str[pos] != '}') {
            while (true) {
                skip_ws();
                if (str[pos] != '"') break;
                Value key_val = parse_string();
                keys.push_back(key_val.s);
                skip_ws();
                if (str[pos] == ':') pos++;
                vals.push_back(parse_value());
                skip_ws();
                if (str[pos] == ',') { pos++; skip_ws(); }
                else break;
            }
        }
        pos++; // skip }
        const char** k = new const char*[keys.size()];
        Value* v = new Value[vals.size()];
        for (size_t i = 0; i < keys.size(); ++i) { k[i] = keys[i]; v[i] = vals[i]; }
        return {Value::OBJECT, .obj = {k, v, keys.size()}};
    }

public:
    Parser(const char* s, size_t l) : str(s), len(l), pos(0) {}
    Value parse() { return parse_value(); }
};

Value* obj_get(Value* obj, const char* key) {
    if (!obj || obj->type != Value::OBJECT) return nullptr;
    for (size_t i = 0; i < obj->obj.count; ++i) {
        if (strcmp(obj->obj.keys[i], key) == 0) return &obj->obj.values[i];
    }
    return nullptr;
}

const char* obj_get_str(Value* obj, const char* key, const char* def = "") {
    Value* v = obj_get(obj, key);
    return (v && v->type == Value::STRING) ? v->s : def;
}

int64_t obj_get_int(Value* obj, const char* key, int64_t def = 0) {
    Value* v = obj_get(obj, key);
    if (!v) return def;
    if (v->type == Value::INT) return v->i;
    if (v->type == Value::DOUBLE) return (int64_t)v->d;
    return def;
}

double obj_get_double(Value* obj, const char* key, double def = 0.0) {
    Value* v = obj_get(obj, key);
    if (!v) return def;
    if (v->type == Value::DOUBLE) return v->d;
    if (v->type == Value::INT) return (double)v->i;
    return def;
}

Value* obj_get_arr(Value* obj, const char* key) {
    Value* v = obj_get(obj, key);
    return (v && v->type == Value::ARRAY) ? v : nullptr;
}

}  // namespace json

// ============================================================================
// Manifest Loading
// ============================================================================

static bool parse_tensor_shape(json::Value* v, PneTensorShape* out) {
    if (!v || v->type != json::Value::ARRAY) return false;
    out->rank = (uint32_t)v->arr.count;
    for (size_t i = 0; i < v->arr.count && i < 8; ++i) {
        json::Value* dim = &v->arr.data[i];
        out->dims[i] = (uint32_t)(dim->type == json::Value::INT ? dim->i : (dim->type == json::Value::DOUBLE ? (int64_t)dim->d : 0));
    }
    return true;
}

static PneDataType parse_dtype(const char* str) {
    if (strcmp(str, "float32") == 0) return PNE_DTYPE_FLOAT32;
    if (strcmp(str, "float16") == 0) return PNE_DTYPE_FLOAT16;
    if (strcmp(str, "int32") == 0) return PNE_DTYPE_INT32;
    if (strcmp(str, "int16") == 0) return PNE_DTYPE_INT16;
    if (strcmp(str, "int8") == 0) return PNE_DTYPE_INT8;
    if (strcmp(str, "uint8") == 0) return PNE_DTYPE_UINT8;
    if (strcmp(str, "bool") == 0) return PNE_DTYPE_BOOL;
    if (strcmp(str, "e4m3") == 0) return PNE_DTYPE_E4M3;
    if (strcmp(str, "e5m2") == 0) return PNE_DTYPE_E5M2;
    return PNE_DTYPE_UNKNOWN;
}

static PneTensorLayout parse_layout(const char* str) {
    if (strcmp(str, "nchw") == 0) return PNE_LAYOUT_NCHW;
    if (strcmp(str, "nhwc") == 0) return PNE_LAYOUT_NHWC;
    if (strcmp(str, "oihw") == 0) return PNE_LAYOUT_OIHW;
    if (strcmp(str, "hwoi") == 0) return PNE_LAYOUT_HWOI;
    if (strcmp(str, "scalar") == 0) return PNE_LAYOUT_SCALAR;
    if (strcmp(str, "vector") == 0) return PNE_LAYOUT_VECTOR;
    return PNE_LAYOUT_UNKNOWN;
}

static bool parse_attr_value(json::Value* v, PneBlockAttr* out) {
    if (!v) return false;
    switch (v->type) {
        case json::Value::INT:
            out->value.i64 = v->i; out->type = 0; return true;
        case json::Value::DOUBLE:
            out->value.f64 = v->d; out->type = 1; return true;
        case json::Value::STRING:
            out->value.str = v->s; out->type = 2; return true;
        case json::Value::ARRAY: {
            bool all_int = true, all_float = true;
            for (size_t i = 0; i < v->arr.count; ++i) {
                json::Value* e = &v->arr.data[i];
                if (e->type != json::Value::INT) all_int = false;
                if (e->type != json::Value::DOUBLE && e->type != json::Value::INT) all_float = false;
            }
            if (all_int) {
                int64_t* data = new int64_t[v->arr.count];
                for (size_t i = 0; i < v->arr.count; ++i) data[i] = v->arr.data[i].i;
                out->value.arr_i64 = {data, (uint32_t)v->arr.count};
                out->type = 3; return true;
            }
            if (all_float) {
                double* data = new double[v->arr.count];
                for (size_t i = 0; i < v->arr.count; ++i) {
                    json::Value* e = &v->arr.data[i];
                    data[i] = (e->type == json::Value::DOUBLE) ? e->d : (double)e->i;
                }
                out->value.arr_f64 = {data, (uint32_t)v->arr.count};
                out->type = 4; return true;
            }
            return false;
        }
        default: return false;
    }
}

bool pne_manifest_load_json(const char* path, PneModelManifest** out_manifest) {
    // Read file
    FILE* f = fopen(path, "rb");
    if (!f) return false;
    fseek(f, 0, SEEK_END);
    long fsize = ftell(f);
    fseek(f, 0, SEEK_SET);
    char* buffer = new char[fsize + 1];
    fread(buffer, 1, fsize, f);
    buffer[fsize] = 0;
    fclose(f);

    // Parse JSON
    json::Parser parser(buffer, fsize);
    json::Value root = parser.parse();
    delete[] buffer;

    if (root.type != json::Value::OBJECT) return false;

    // Allocate manifest
    PneModelManifest* manifest = new (std::nothrow) PneModelManifest();
    if (!manifest) return false;
    memset(manifest, 0, sizeof(PneModelManifest));

    // Header
    manifest->version_major = (uint32_t)json::obj_get_int(&root, "version_major", 310);
    manifest->version_minor = (uint32_t)json::obj_get_int(&root, "version_minor", 8);
    manifest->version_patch = (uint32_t)json::obj_get_int(&root, "version_patch", 3);
    strncpy(manifest->model_name, json::obj_get_str(&root, "model_name", "DLSS-NR"), 63);
    strncpy(manifest->source_commit, json::obj_get_str(&root, "source_commit", "9d08f41"), 63);

    // SHA-256
    json::Value* sha = json::obj_get_arr(&root, "weights_sha256");
    if (sha && sha->type == json::Value::ARRAY) {
        for (size_t i = 0; i < sha->arr.count && i < 4; ++i) {
            manifest->weights_sha256[i] = (uint64_t)json::obj_get_int(&sha->arr.data[i], "", 0);
        }
    }

    // Tensors
    json::Value* tensors_arr = json::obj_get_arr(&root, "tensors");
    if (tensors_arr && tensors_arr->type == json::Value::ARRAY) {
        manifest->tensor_count = (uint32_t)std::min<size_t>(tensors_arr->arr.count, PNE_MAX_TENSORS);
        for (uint32_t i = 0; i < manifest->tensor_count; ++i) {
            json::Value* t = &tensors_arr->arr.data[i];
            if (t->type != json::Value::OBJECT) continue;

            PneTensorRecord* rec = &manifest->tensors[i];
            strncpy(rec->name, json::obj_get_str(t, "name", ""), PNE_MAX_TENSOR_NAME - 1);
            rec->offset = (uint64_t)json::obj_get_int(t, "offset", 0);
            rec->size = (uint64_t)json::obj_get_int(t, "size", 0);
            rec->dtype = parse_dtype(json::obj_get_str(t, "dtype", "float16"));
            rec->layout = parse_layout(json::obj_get_str(t, "layout", "nchw"));
            parse_tensor_shape(json::obj_get_arr(t, "shape"), &rec->shape);
            rec->block_id = (uint32_t)json::obj_get_int(t, "block_id", 0);
            rec->is_input = json::obj_get_int(t, "is_input", 0) != 0;
            rec->is_output = json::obj_get_int(t, "is_output", 0) != 0;
            rec->is_weight = json::obj_get_int(t, "is_weight", 0) != 0;
            rec->is_intermediate = json::obj_get_int(t, "is_intermediate", 0) != 0;
        }
    }

    // Blocks
    json::Value* blocks_arr = json::obj_get_arr(&root, "blocks");
    if (blocks_arr && blocks_arr->type == json::Value::ARRAY) {
        manifest->block_count = (uint32_t)std::min<size_t>(blocks_arr->arr.count, PNE_MAX_BLOCKS);
        for (uint32_t i = 0; i < manifest->block_count; ++i) {
            json::Value* b = &blocks_arr->arr.data[i];
            if (b->type != json::Value::OBJECT) continue;

            PneBlockRecord* rec = &manifest->blocks[i];
            strncpy(rec->name, json::obj_get_str(b, "name", ""), PNE_MAX_BLOCK_NAME - 1);
            strncpy(rec->op_type, json::obj_get_str(b, "op_type", ""), PNE_MAX_OP_NAME - 1);
            rec->block_id = (uint32_t)json::obj_get_int(b, "block_id", i);

            // Inputs
            json::Value* inputs = json::obj_get_arr(b, "inputs");
            if (inputs && inputs->type == json::Value::ARRAY) {
                rec->num_inputs = (uint32_t)std::min<size_t>(inputs->arr.count, PNE_MAX_INPUTS_PER_BLOCK);
                for (uint32_t j = 0; j < rec->num_inputs; ++j) {
                    json::Value* inp = &inputs->arr.data[j];
                    if (inp->type == json::Value::STRING) {
                        strncpy(rec->input_names[j], inp->s, PNE_MAX_TENSOR_NAME - 1);
                    }
                }
            }

            // Outputs
            json::Value* outputs = json::obj_get_arr(b, "outputs");
            if (outputs && outputs->type == json::Value::ARRAY) {
                rec->num_outputs = (uint32_t)std::min<size_t>(outputs->arr.count, PNE_MAX_OUTPUTS_PER_BLOCK);
                for (uint32_t j = 0; j < rec->num_outputs; ++j) {
                    json::Value* out = &outputs->arr.data[j];
                    if (out->type == json::Value::STRING) {
                        strncpy(rec->output_names[j], out->s, PNE_MAX_TENSOR_NAME - 1);
                    }
                }
            }

            // Attributes
            json::Value* attrs = json::obj_get_arr(b, "attrs");
            if (attrs && attrs->type == json::Value::ARRAY) {
                rec->num_attrs = (uint32_t)std::min<size_t>(attrs->arr.count, PNE_MAX_ATTRS_PER_BLOCK);
                for (uint32_t j = 0; j < rec->num_attrs; ++j) {
                    json::Value* attr_obj = &attrs->arr.data[j];
                    if (attr_obj->type != json::Value::OBJECT) continue;
                    PneBlockAttr* attr = &rec->attrs[j];
                    strncpy(attr->key, json::obj_get_str(attr_obj, "key", ""), PNE_MAX_OP_NAME - 1);
                    json::Value* val = json::obj_get(attr_obj, "value");
                    parse_attr_value(val, attr);
                }
            }
        }
    }

    // Topological order
    json::Value* topo = json::obj_get_arr(&root, "topo_order");
    if (topo && topo->type == json::Value::ARRAY) {
        manifest->topo_count = (uint32_t)std::min<size_t>(topo->arr.count, PNE_MAX_BLOCKS);
        for (uint32_t i = 0; i < manifest->topo_count; ++i) {
            manifest->topo_order[i] = (uint32_t)json::obj_get_int(&topo->arr.data[i], "", 0);
        }
    }

    // Memory requirements
    manifest->total_weights_size = (uint64_t)json::obj_get_int(&root, "total_weights_size", 0);
    manifest->max_intermediate_size = (uint64_t)json::obj_get_int(&root, "max_intermediate_size", 0);
    manifest->max_dispatch_threads = (uint32_t)json::obj_get_int(&root, "max_dispatch_threads", 0);

    // Count inputs/outputs
    for (uint32_t i = 0; i < manifest->tensor_count; ++i) {
        if (manifest->tensors[i].is_input) manifest->input_count++;
        if (manifest->tensors[i].is_output) manifest->output_count++;
    }

    *out_manifest = manifest;
    return true;
}

void pne_manifest_free(PneModelManifest* manifest) {
    if (!manifest) return;
    // Free attr arrays
    for (uint32_t i = 0; i < manifest->block_count; ++i) {
        for (uint32_t j = 0; j < manifest->blocks[i].num_attrs; ++j) {
            PneBlockAttr* attr = &manifest->blocks[i].attrs[j];
            if (attr->type == 3) delete[] attr->value.arr_i64.data;
            else if (attr->type == 4) delete[] attr->value.arr_f64.data;
        }
    }
    delete manifest;
}

// ============================================================================
// Weights Loading
// ============================================================================

bool pne_weights_load_bin(const char* path, const PneModelManifest* manifest,
                           void** out_weights_ptr, uint64_t* out_weights_size) {
    FILE* f = fopen(path, "rb");
    if (!f) return false;
    fseek(f, 0, SEEK_END);
    long fsize = ftell(f);
    fseek(f, 0, SEEK_SET);

    void* ptr = malloc(fsize);
    if (!ptr) { fclose(f); return false; }

    size_t read = fread(ptr, 1, fsize, f);
    fclose(f);

    if (read != (size_t)fsize) { free(ptr); return false; }

    *out_weights_ptr = ptr;
    *out_weights_size = fsize;
    return true;
}

#ifndef __ORBIS__
typedef struct { uint32_t state[8]; uint64_t count; uint8_t buffer[64]; } Sha256Ctx;

static const uint32_t K[64] = {
    0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5,
    0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174,
    0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da,
    0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967,
    0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85,
    0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070,
    0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3,
    0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2
};

#define ROTR(x,n) (((x)>>(n)) | ((x)<<(32-(n))))
#define SHR(x,n)  ((x)>>(n))
#define SIG0(x)   (ROTR(x,2)^ROTR(x,13)^ROTR(x,22))
#define SIG1(x)   (ROTR(x,6)^ROTR(x,11)^ROTR(x,25))
#define EP0(x)    (ROTR(x,7)^ROTR(x,18)^SHR(x,3))
#define EP1(x)    (ROTR(x,17)^ROTR(x,19)^SHR(x,10))

static void sha256_transform(Sha256Ctx* ctx, const uint8_t* data) {
    uint32_t w[64], a,b,c,d,e,f,g,h;
    for (int i=0;i<16;i++) w[i] = (data[i*4]<<24)|(data[i*4+1]<<16)|(data[i*4+2]<<8)|data[i*4+3];
    for (int i=16;i<64;i++) w[i] = SIG1(w[i-2])+w[i-7]+SIG0(w[i-15])+w[i-16];
    a=ctx->state[0]; b=ctx->state[1]; c=ctx->state[2]; d=ctx->state[3];
    e=ctx->state[4]; f=ctx->state[5]; g=ctx->state[6]; h=ctx->state[7];
    for (int i=0;i<64;i++) {
        uint32_t t1 = h+EP1(e)+((e&f)^(~e&g))+K[i]+w[i];
        uint32_t t2 = SIG0(a)+((a&b)|(a&c)|(b&c));
        h=g; g=f; f=e; e=d+t1; d=c; c=b; b=a; a=t1+t2;
    }
    ctx->state[0]+=a; ctx->state[1]+=b; ctx->state[2]+=c; ctx->state[3]+=d;
    ctx->state[4]+=e; ctx->state[5]+=f; ctx->state[6]+=g; ctx->state[7]+=h;
}

static void sha256_init(void* ctx) {
    Sha256Ctx* c = (Sha256Ctx*)ctx;
    c->state[0]=0x6a09e667; c->state[1]=0xbb67ae85; c->state[2]=0x3c6ef372; c->state[3]=0xa54ff53a;
    c->state[4]=0x510e527f; c->state[5]=0x9b05688c; c->state[6]=0x1f83d9ab; c->state[7]=0x5be0cd19;
    c->count=0;
}

static void sha256_update(void* ctx, const void* data, size_t len) {
    Sha256Ctx* c = (Sha256Ctx*)ctx;
    const uint8_t* p = (const uint8_t*)data;
    size_t idx = c->count & 63;
    c->count += len;
    while (len--) {
        c->buffer[idx++] = *p++;
        if (idx==64) { sha256_transform(c, c->buffer); idx=0; }
    }
}

static void sha256_final(void* ctx, uint8_t* out) {
    Sha256Ctx* c = (Sha256Ctx*)ctx;
    size_t idx = c->count & 63;
    c->buffer[idx++] = 0x80;
    if (idx > 56) { while (idx<64) c->buffer[idx++]=0; sha256_transform(c, c->buffer); idx=0; }
    while (idx<56) c->buffer[idx++]=0;
    uint64_t bits = c->count * 8;
    for (int i=7;i>=0;i--) c->buffer[idx++] = (bits>>(i*8))&0xFF;
    sha256_transform(c, c->buffer);
    for (int i=0;i<8;i++) {
        out[i*4]   = (c->state[i]>>24)&0xFF;
        out[i*4+1] = (c->state[i]>>16)&0xFF;
        out[i*4+2] = (c->state[i]>>8)&0xFF;
        out[i*4+3] = c->state[i]&0xFF;
    }
}
#endif

bool pne_weights_validate(const void* weights_ptr, uint64_t weights_size,
                           const PneModelManifest* manifest) {
    if (!weights_ptr || !manifest) return false;

    if (weights_size != manifest->total_weights_size) return false;

    for (uint32_t i = 0; i < manifest->tensor_count; ++i) {
        const PneTensorRecord* t = &manifest->tensors[i];
        if (t->offset + t->size > weights_size) return false;
    }

    uint8_t hash[32];
#ifdef __ORBIS__
    SceSha256Context ctx;
    sceSha256Init(&ctx);
    sceSha256Update(&ctx, weights_ptr, weights_size);
    sceSha256Final(&ctx, hash);
#else
    Sha256Ctx ctx;
    sha256_init(&ctx);
    sha256_update(&ctx, weights_ptr, weights_size);
    sha256_final(&ctx, hash);
#endif

    for (int i = 0; i < 4; ++i) {
        uint64_t expected = manifest->weights_sha256[i];
        uint64_t actual = ((uint64_t)hash[i*8]<<56) | ((uint64_t)hash[i*8+1]<<48) |
                          ((uint64_t)hash[i*8+2]<<40) | ((uint64_t)hash[i*8+3]<<32) |
                          ((uint64_t)hash[i*8+4]<<24) | ((uint64_t)hash[i*8+5]<<16) |
                          ((uint64_t)hash[i*8+6]<<8)  | ((uint64_t)hash[i*8+7]);
        if (expected != actual) return false;
    }
    return true;
}

void pne_weights_unmap(void* weights_ptr, uint64_t size) {
    (void)size;
    free(weights_ptr);
}

// ============================================================================
// Neural Context Implementation
// ============================================================================

PneNeuralContext* pne_neural_create(void* compute_ctx,
                                     const PneModelManifest* manifest,
                                     const void* weights_ptr,
                                     uint64_t weights_size) {
    if (!compute_ctx || !manifest || !weights_ptr) return nullptr;

    NeuralContextImpl* ctx = new (std::nothrow) NeuralContextImpl();
    if (!ctx) return nullptr;
    memset(ctx, 0, sizeof(NeuralContextImpl));

    ctx->compute_ctx = compute_ctx;
    ctx->manifest = manifest;
    ctx->weights_ptr = weights_ptr;
    ctx->weights_size = weights_size;

    // Tensor bindings
    ctx->num_tensors = manifest->tensor_count;
    ctx->tensor_bindings = new (std::nothrow) TensorBinding[ctx->num_tensors];
    if (!ctx->tensor_bindings) { delete ctx; return nullptr; }
    memset(ctx->tensor_bindings, 0, sizeof(TensorBinding) * ctx->num_tensors);

    // Initialize tensor records
    for (uint32_t i = 0; i < ctx->num_tensors; ++i) {
        ctx->tensor_bindings[i].record = &manifest->tensors[i];
    }

    // Kernel registry
    ctx->kernel_registry = pne_kernel_registry_create(compute_ctx);

    ctx->plan_built = false;
    return (PneNeuralContext*)ctx;
}

void pne_neural_destroy(PneNeuralContext* ctx) {
    if (!ctx) return;
    NeuralContextImpl* impl = (NeuralContextImpl*)ctx;

    // Destroy weight buffers
    for (uint32_t i = 0; i < impl->num_weight_buffers; ++i) {
        if (impl->weight_buffers[i]) {
            pne_compute_destroy_buffer(impl->compute_ctx, impl->weight_buffers[i]);
        }
    }
    delete[] impl->weight_buffers;

    // Destroy intermediate buffers (per-output, no aliasing)
    for (uint32_t i = 0; i < impl->num_intermediate_buffers; ++i) {
        if (impl->intermediate_buffers[i]) {
            pne_compute_destroy_buffer(impl->compute_ctx, impl->intermediate_buffers[i]);
        }
    }
    delete[] impl->intermediate_buffers;

    // Destroy ping-pong buffers (legacy)
    for (uint32_t i = 0; i < impl->num_ping_pong; ++i) {
        if (impl->ping_pong_buffers[i]) {
            pne_compute_destroy_buffer(impl->compute_ctx, impl->ping_pong_buffers[i]);
        }
    }
    delete[] impl->ping_pong_buffers;

    // Destroy execution plan
    delete[] impl->exec_steps;

    // Destroy kernel registry
    pne_kernel_registry_destroy(impl->kernel_registry);

    // Tensor bindings
    delete[] impl->tensor_bindings;

    delete impl;
}

// ============================================================================
// Execution Plan Building
// ============================================================================

static PneComputePipelineHandle get_kernel_for_op(NeuralContextImpl* ctx, const char* op_type) {
    // Map op_type to built-in kernel
    if (strcmp(op_type, "Conv") == 0 || strcmp(op_type, "Conv2D") == 0) return pne_kernel_conv2d;
    if (strcmp(op_type, "DepthwiseConv2D") == 0) return pne_kernel_depthwise_conv2d;
    if (strcmp(op_type, "ConvTranspose") == 0) return pne_kernel_conv_transpose;
    if (strcmp(op_type, "Add") == 0) return pne_kernel_add;
    if (strcmp(op_type, "Mul") == 0) return pne_kernel_mul;
    if (strcmp(op_type, "Relu") == 0 || strcmp(op_type, "ReLU") == 0) return pne_kernel_relu;
    if (strcmp(op_type, "Sigmoid") == 0) return pne_kernel_sigmoid;
    if (strcmp(op_type, "Tanh") == 0) return pne_kernel_tanh;
    if (strcmp(op_type, "Gelu") == 0 || strcmp(op_type, "GeLU") == 0) return pne_kernel_gelu;
    if (strcmp(op_type, "Silu") == 0 || strcmp(op_type, "SiLU") == 0) return pne_kernel_silu;
    if (strcmp(op_type, "LayerNorm") == 0) return pne_kernel_layernorm;
    if (strcmp(op_type, "GroupNorm") == 0) return pne_kernel_groupnorm;
    if (strcmp(op_type, "InstanceNorm") == 0) return pne_kernel_instancenorm;
    if (strcmp(op_type, "Upsample") == 0 || strcmp(op_type, "UpsampleBilinear") == 0) return pne_kernel_upsample_bilinear;
    if (strcmp(op_type, "UpsampleNearest") == 0) return pne_kernel_upsample_nearest;
    if (strcmp(op_type, "PixelShuffle") == 0) return pne_kernel_pixel_shuffle;
    if (strcmp(op_type, "AvgPool") == 0) return pne_kernel_avg_pool;
    if (strcmp(op_type, "MaxPool") == 0) return pne_kernel_max_pool;
    if (strcmp(op_type, "Concat") == 0) return pne_kernel_concat;
    if (strcmp(op_type, "Split") == 0) return pne_kernel_split;
    if (strcmp(op_type, "Reshape") == 0) return pne_kernel_reshape;
    if (strcmp(op_type, "Transpose") == 0) return pne_kernel_transpose;

    // Attention: split into 3 kernels per KNOWN_ISSUES.md #12
    // The manifest should have separate blocks for QKV, Scores, Output
    // But if a single "Attention" block exists, we need to handle it
    if (strcmp(op_type, "Attention_QKV") == 0) return pne_kernel_attention_qkv;
    if (strcmp(op_type, "Attention_Scores") == 0) return pne_kernel_attention_scores;
    if (strcmp(op_type, "Attention_Output") == 0) return pne_kernel_attention_output;
    if (strcmp(op_type, "Attention") == 0 || strcmp(op_type, "MultiHeadAttention") == 0) {
        // Fallback: use QKV kernel (manifest should be updated to split)
        return pne_kernel_attention_qkv;
    }

    if (strcmp(op_type, "FP8Quantize") == 0) return pne_kernel_fp8_quantize;
    if (strcmp(op_type, "FP8Dequantize") == 0) return pne_kernel_fp8_dequantize;

    // Try registry
    return pne_kernel_registry_get(ctx->kernel_registry, op_type);
}

static uint64_t calc_tensor_size(const PneTensorRecord* t) {
    uint64_t elems = 1;
    for (uint32_t i = 0; i < t->shape.rank; ++i) elems *= t->shape.dims[i];
    uint32_t bytes_per_elem = 0;
    switch (t->dtype) {
        case PNE_DTYPE_FLOAT32: case PNE_DTYPE_INT32: bytes_per_elem = 4; break;
        case PNE_DTYPE_FLOAT16: case PNE_DTYPE_INT16: bytes_per_elem = 2; break;
        case PNE_DTYPE_INT8: case PNE_DTYPE_UINT8: case PNE_DTYPE_BOOL: bytes_per_elem = 1; break;
        case PNE_DTYPE_E4M3: case PNE_DTYPE_E5M2: bytes_per_elem = 1; break;
        default: bytes_per_elem = 2; break;
    }
    return elems * bytes_per_elem;
}

static uint32_t find_tensor_index(const PneModelManifest* manifest, const char* name) {
    for (uint32_t i = 0; i < manifest->tensor_count; ++i) {
        if (strcmp(manifest->tensors[i].name, name) == 0) return i;
    }
    return UINT32_MAX;
}

// ============================================================================
// Push Constant Layout (Must match shader push constant struct exactly)
// ============================================================================
//
// Shader expects (std140 layout):
// struct PushConstants {
//     // Common for all blocks
//     uint32_t width;
//     uint32_t height;
//     uint32_t channels;
//     uint32_t block_id;
//
//     // Op-specific (union-like, but we pack all for simplicity)
//     // Conv: stride_x, stride_y, pad_x, pad_y, dilation_x, dilation_y, groups
//     // Pointwise: op_type (0=add, 1=mul, 2=relu, 3=sigmoid, 4=gelu, 5=silu)
//     // LayerNorm: normalized_shape, eps (float)
//     // Attention: num_heads, head_dim, scale (float)
//     // Upsample: scale_factor
//     // FP8: nothing extra
//
//     // We use a fixed 64-byte layout (16 uint32_t = 64 bytes)
//     uint32_t params[12];  // 48 bytes for op-specific params
// };
// Total: 64 bytes (aligned to 16 bytes for GCN)
//
// This matches the GLSL push constant block in all shaders.

typedef struct PnePushConstants {
    uint32_t width;
    uint32_t height;
    uint32_t channels;
    uint32_t block_id;
    uint32_t params[12];  // Op-specific parameters
} PnePushConstants;

static_assert(sizeof(PnePushConstants) == 64, "Push constants must be 64 bytes");

// Pack push constants into standardized layout matching shader
static uint32_t pack_push_constants(const PneBlockRecord* block, uint8_t* buffer, uint32_t max_size) {
    if (max_size < sizeof(PnePushConstants)) return 0;

    PnePushConstants* pc = (PnePushConstants*)buffer;
    memset(pc, 0, sizeof(PnePushConstants));

    // Default values (will be overridden by attrs)
    pc->width = 0;
    pc->height = 0;
    pc->channels = 0;
    pc->block_id = block->block_id;

    // Parse attributes into standardized param array
    // Param indices (matching shader):
    // [0] = stride_x / op_type / normalized_shape / num_heads / scale_factor
    // [1] = stride_y / eps_bits / head_dim / etc.
    // [2] = pad_x
    // [3] = pad_y
    // [4] = dilation_x
    // [5] = dilation_y
    // [6] = groups
    // [7] = reserved
    // [8-11] = extra

    for (uint32_t i = 0; i < block->num_attrs; ++i) {
        const PneBlockAttr* attr = &block->attrs[i];

        // Map common attribute keys to param indices
        if (strcmp(attr->key, "stride") == 0 && attr->type == 3 && attr->value.arr_i64.count >= 2) {
            pc->params[0] = (uint32_t)attr->value.arr_i64.data[0];  // stride_x
            pc->params[1] = (uint32_t)attr->value.arr_i64.data[1];  // stride_y
        } else if (strcmp(attr->key, "stride_x") == 0 && attr->type == 0) {
            pc->params[0] = (uint32_t)attr->value.i64;
        } else if (strcmp(attr->key, "stride_y") == 0 && attr->type == 0) {
            pc->params[1] = (uint32_t)attr->value.i64;
        } else if (strcmp(attr->key, "padding") == 0 && attr->type == 3 && attr->value.arr_i64.count >= 2) {
            pc->params[2] = (uint32_t)attr->value.arr_i64.data[0];  // pad_x
            pc->params[3] = (uint32_t)attr->value.arr_i64.data[1];  // pad_y
        } else if (strcmp(attr->key, "pad_x") == 0 && attr->type == 0) {
            pc->params[2] = (uint32_t)attr->value.i64;
        } else if (strcmp(attr->key, "pad_y") == 0 && attr->type == 0) {
            pc->params[3] = (uint32_t)attr->value.i64;
        } else if (strcmp(attr->key, "dilation") == 0 && attr->type == 3 && attr->value.arr_i64.count >= 2) {
            pc->params[4] = (uint32_t)attr->value.arr_i64.data[0];  // dilation_x
            pc->params[5] = (uint32_t)attr->value.arr_i64.data[1];  // dilation_y
        } else if (strcmp(attr->key, "groups") == 0 && attr->type == 0) {
            pc->params[6] = (uint32_t)attr->value.i64;
        } else if (strcmp(attr->key, "op_type") == 0 && attr->type == 0) {
            pc->params[0] = (uint32_t)attr->value.i64;  // Pointwise op type
        } else if (strcmp(attr->key, "normalized_shape") == 0 && attr->type == 0) {
            pc->params[0] = (uint32_t)attr->value.i64;  // LayerNorm
        } else if (strcmp(attr->key, "eps") == 0 && attr->type == 1) {
            // Pack float eps as uint32_t bits
            pc->params[1] = *(uint32_t*)&attr->value.f64;
        } else if (strcmp(attr->key, "num_heads") == 0 && attr->type == 0) {
            pc->params[0] = (uint32_t)attr->value.i64;  // Attention
        } else if (strcmp(attr->key, "head_dim") == 0 && attr->type == 0) {
            pc->params[1] = (uint32_t)attr->value.i64;
        } else if (strcmp(attr->key, "scale") == 0 && attr->type == 1) {
            // Pack float scale as uint32_t bits
            pc->params[2] = *(uint32_t*)&attr->value.f64;
        } else if (strcmp(attr->key, "scale_factor") == 0 && attr->type == 0) {
            pc->params[0] = (uint32_t)attr->value.i64;  // Upsample
        }
    }

    // Set defaults for missing params
    if (pc->params[0] == 0 && pc->params[1] == 0) {
        // Default stride = 1,1 for conv
        if (strcmp(block->op_type, "Conv") == 0) {
            pc->params[0] = 1;
            pc->params[1] = 1;
        }
    }
    if (pc->params[4] == 0 && pc->params[5] == 0) {
        // Default dilation = 1,1
        if (strcmp(block->op_type, "Conv") == 0) {
            pc->params[4] = 1;
            pc->params[5] = 1;
        }
    }
    if (pc->params[6] == 0) {
        // Default groups = 1
        if (strcmp(block->op_type, "Conv") == 0) {
            pc->params[6] = 1;
        }
    }

    return sizeof(PnePushConstants);
}

bool pne_neural_build_plan(PneNeuralContext* ctx) {
    NeuralContextImpl* impl = (NeuralContextImpl*)ctx;
    if (impl->plan_built) return true;
    if (!impl->manifest) return false;

    const PneModelManifest* m = impl->manifest;

    // Allocate weight buffers for persistent weights
    uint32_t weight_tensor_count = 0;
    for (uint32_t i = 0; i < m->tensor_count; ++i) {
        if (m->tensors[i].is_weight) weight_tensor_count++;
    }

    impl->weight_buffers = new (std::nothrow) PneBuffer*[weight_tensor_count];
    if (!impl->weight_buffers) return false;
    impl->num_weight_buffers = 0;

    // Create weight buffers and upload data
    for (uint32_t i = 0; i < m->tensor_count; ++i) {
        const PneTensorRecord* t = &m->tensors[i];
        if (!t->is_weight) continue;

        uint64_t size = calc_tensor_size(t);
        PneBuffer* buf = nullptr;
        if (!pne_compute_create_buffer(impl->compute_ctx, (uint32_t)size, 0,
                                        PNE_BUFFER_FLAG_GPU_ONLY | PNE_BUFFER_FLAG_STRUCTURED, &buf)) {
            return false;
        }

        void* mapped = pne_compute_map_buffer(impl->compute_ctx, buf);
        if (mapped) {
            const uint8_t* src = (const uint8_t*)impl->weights_ptr + t->offset;
            memcpy(mapped, src, size);
            pne_compute_unmap_buffer(impl->compute_ctx, buf);
        }

        impl->tensor_bindings[i].buffer = buf;
        impl->tensor_bindings[i].gpu_va = buf->gnm_buffer.getGpuAddress();
        impl->tensor_bindings[i].is_bound = true;

        impl->weight_buffers[impl->num_weight_buffers++] = buf;
    }

    // Create ping-pong buffers for intermediates
    uint64_t max_intermediate = m->max_intermediate_size;
    if (max_intermediate == 0) {
        for (uint32_t i = 0; i < m->tensor_count; ++i) {
            if (m->tensors[i].is_intermediate) {
                max_intermediate = std::max(max_intermediate, calc_tensor_size(&m->tensors[i]));
            }
        }
    }

    impl->num_ping_pong = 3;
    impl->ping_pong_buffers = new (std::nothrow) PneBuffer*[impl->num_ping_pong];
    if (!impl->ping_pong_buffers) return false;

    for (uint32_t i = 0; i < impl->num_ping_pong; ++i) {
        PneBuffer* buf = nullptr;
        if (!pne_compute_create_buffer(impl->compute_ctx, (uint32_t)max_intermediate, 0,
                                        PNE_BUFFER_FLAG_GPU_ONLY | PNE_BUFFER_FLAG_STRUCTURED, &buf)) {
            return false;
        }
        impl->ping_pong_buffers[i] = buf;
    }
    impl->ping_pong_index = 0;

    // Build execution steps (topological order)
    impl->num_steps = m->topo_count;
    impl->exec_steps = new (std::nothrow) BlockExecutionInfo[impl->num_steps];
    if (!impl->exec_steps) return false;

    for (uint32_t step_idx = 0; step_idx < impl->num_steps; ++step_idx) {
        uint32_t block_id = m->topo_order[step_idx];
        if (block_id >= m->block_count) continue;

        PneBlockRecord* block = &m->blocks[block_id];
        BlockExecutionInfo* step = &impl->exec_steps[step_idx];
        step->block = block;

        step->pipeline = get_kernel_for_op(impl, block->op_type);
        if (!step->pipeline) {
            step->pipeline = pne_kernel_registry_get(impl->kernel_registry, block->op_type);
        }
        if (!step->pipeline) {
            step->pipeline = pne_kernel_add;
        }

        pne_compute_create_descriptor_set(impl->compute_ctx, step->pipeline, 0, &step->desc_set);

        step->input_binding_indices.clear();
        for (uint32_t i = 0; i < block->num_inputs; ++i) {
            uint32_t idx = find_tensor_index(m, block->input_names[i]);
            if (idx != UINT32_MAX) step->input_binding_indices.push_back(idx);
        }
        step->num_input_bindings = (uint32_t)step->input_binding_indices.size();

        step->output_binding_indices.clear();
        for (uint32_t i = 0; i < block->num_outputs; ++i) {
            uint32_t idx = find_tensor_index(m, block->output_names[i]);
            if (idx != UINT32_MAX) step->output_binding_indices.push_back(idx);
        }
        step->num_output_bindings = (uint32_t)step->output_binding_indices.size();

        if (step->num_output_bindings > 0) {
            const PneTensorRecord* out = &m->tensors[step->output_binding_indices[0]];
            uint32_t w = out->shape.dims[out->shape.rank > 2 ? 3 : 1];
            uint32_t h = out->shape.dims[out->shape.rank > 2 ? 2 : 0];
            step->group_x = (w + 15) / 16;
            step->group_y = (h + 15) / 16;
            step->group_z = 1;
        }

        // Assign descriptor binding slots
        // NOTE: Each pipeline has its own descriptor set layout with bindings starting at 0.
        // We query the pipeline to get the actual binding indices.
        // For now, assume standard layout: SRVs at bindings 0..N-1, UAVs at bindings N..N+M-1
        // This should match the PneComputePipelineDesc layout used when creating the pipeline.
        step->srv_base_binding = 0;
        step->uav_base_binding = step->num_input_bindings;

        // Pack push constants from block attributes
        step->push_const_offset = 0;
        step->push_const_size = pack_push_constants(block, impl->push_constant_buffer, sizeof(impl->push_constant_buffer));
    }

    // Allocate per-output intermediate buffers to avoid ping-pong aliasing
    // Each intermediate tensor gets its own buffer from a pool
    impl->num_intermediate_buffers = 0;
    for (uint32_t i = 0; i < m->tensor_count; ++i) {
        if (m->tensors[i].is_intermediate && !m->tensors[i].is_output) {
            impl->num_intermediate_buffers++;
        }
    }
    if (impl->num_intermediate_buffers > 0) {
        impl->intermediate_buffers = new (std::nothrow) PneBuffer*[impl->num_intermediate_buffers];
        if (!impl->intermediate_buffers) return false;

        uint32_t buf_idx = 0;
        for (uint32_t i = 0; i < m->tensor_count; ++i) {
            if (m->tensors[i].is_intermediate && !m->tensors[i].is_output) {
                uint64_t size = calc_tensor_size(&m->tensors[i]);
                PneBuffer* buf = nullptr;
                if (!pne_compute_create_buffer(impl->compute_ctx, (uint32_t)size, 0,
                                                PNE_BUFFER_FLAG_GPU_ONLY | PNE_BUFFER_FLAG_STRUCTURED, &buf)) {
                    return false;
                }
                impl->intermediate_buffers[buf_idx] = buf;
                // Map tensor index to intermediate buffer index
                impl->tensor_bindings[i].buffer = buf;
                impl->tensor_bindings[i].gpu_va = buf->gnm_buffer.getGpuAddress();
                impl->tensor_bindings[i].is_bound = true;
                buf_idx++;
            }
        }
    }

    impl->plan_built = true;
    return true;
}

const PneExecutionPlan* pne_neural_get_plan(PneNeuralContext* ctx) {
    NeuralContextImpl* impl = (NeuralContextImpl*)ctx;
    if (!impl || !impl->plan_built) return nullptr;

    // Build execution plan from internal structures
    static PneExecutionPlan plan = {};
    plan.step_count = impl->num_steps;
    plan.persistent_vram_size = 0;
    plan.scratch_vram_size = 0;
    plan.num_ping_pong_buffers = impl->num_ping_pong;

    for (uint32_t i = 0; i < impl->num_weight_buffers; ++i) {
        if (impl->weight_buffers[i]) {
            plan.persistent_vram_size += impl->weight_buffers[i]->size;
        }
    }
    for (uint32_t i = 0; i < impl->num_intermediate_buffers; ++i) {
        if (impl->intermediate_buffers[i]) {
            plan.scratch_vram_size += impl->intermediate_buffers[i]->size;
        }
    }
    for (uint32_t i = 0; i < impl->num_ping_pong; ++i) {
        if (impl->ping_pong_buffers[i]) {
            plan.scratch_vram_size += impl->ping_pong_buffers[i]->size;
        }
    }

    return &plan;
}

// ============================================================================
// Inference Execution
// ============================================================================

bool pne_neural_bind_input(PneNeuralContext* ctx,
                            const char* tensor_name,
                            void* gpu_ptr,
                            uint64_t gpu_va,
                            uint32_t width, uint32_t height,
                            PneDataType dtype) {
    NeuralContextImpl* impl = (NeuralContextImpl*)ctx;
    if (!impl || !impl->manifest) return false;

    for (uint32_t i = 0; i < impl->num_tensors; ++i) {
        if (strcmp(impl->manifest->tensors[i].name, tensor_name) == 0) {
            impl->tensor_bindings[i].gpu_ptr = gpu_ptr;
            impl->tensor_bindings[i].gpu_va = gpu_va;
            impl->tensor_bindings[i].is_bound = true;
            return true;
        }
    }
    return false;
}

bool pne_neural_bind_output(PneNeuralContext* ctx,
                             const char* tensor_name,
                             void* gpu_ptr,
                             uint64_t gpu_va) {
    NeuralContextImpl* impl = (NeuralContextImpl*)ctx;
    if (!impl || !impl->manifest) return false;

    for (uint32_t i = 0; i < impl->num_tensors; ++i) {
        if (strcmp(impl->manifest->tensors[i].name, tensor_name) == 0) {
            impl->tensor_bindings[i].gpu_ptr = gpu_ptr;
            impl->tensor_bindings[i].gpu_va = gpu_va;
            impl->tensor_bindings[i].is_bound = true;
            return true;
        }
    }
    return false;
}

bool pne_neural_infer(PneNeuralContext* ctx,
                       void* compute_cmd_ctx,
                       const PneInferenceInput* input,
                       PneInferenceOutput* output) {
    NeuralContextImpl* impl = (NeuralContextImpl*)ctx;
    if (!impl || !impl->plan_built) return false;

    for (uint32_t i = 0; i < input->input_count; ++i) {
        pne_neural_bind_input(ctx, input->inputs[i].tensor_name,
                               input->inputs[i].gpu_ptr, input->inputs[i].gpu_va,
                               input->inputs[i].width, input->inputs[i].height,
                               input->inputs[i].dtype);
    }

    for (uint32_t i = 0; i < output->output_count; ++i) {
        pne_neural_bind_output(ctx, output->outputs[i].tensor_name,
                                output->outputs[i].gpu_ptr, output->outputs[i].gpu_va);
    }

    PneCommandContext* cmd_ctx = (PneCommandContext*)compute_cmd_ctx;

    // Allocate descriptor writes array (max bindings per step)
    const uint32_t MAX_WRITES = 32;
    PneDescriptorWrite writes[MAX_WRITES];

    for (uint32_t step_idx = 0; step_idx < impl->num_steps; ++step_idx) {
        BlockExecutionInfo* step = &impl->exec_steps[step_idx];
        if (!step->pipeline) continue;

        uint32_t write_idx = 0;

        // Bind input SRVs
        for (uint32_t i = 0; i < step->num_input_bindings && write_idx < MAX_WRITES; ++i) {
            uint32_t tensor_idx = step->input_binding_indices[i];
            TensorBinding* binding = &impl->tensor_bindings[tensor_idx];
            if (!binding->is_bound || !binding->buffer) continue;

            writes[write_idx++] = {
                step->desc_set,
                step->srv_base_binding + i,
                0, 0,
                {binding->buffer, 0, binding->buffer->size}
            };
        }

        // Bind output UAVs (use per-output intermediate buffers, frame outputs for final)
        for (uint32_t i = 0; i < step->num_output_bindings && write_idx < MAX_WRITES; ++i) {
            uint32_t tensor_idx = step->output_binding_indices[i];
            TensorBinding* binding = &impl->tensor_bindings[tensor_idx];

            PneBuffer* out_buffer = nullptr;
            if (binding->record->is_output) {
                // Final output - use frame-specific output buffer (already bound via pne_neural_bind_output)
                out_buffer = binding->buffer;
            } else if (binding->record->is_intermediate) {
                // Intermediate - use pre-allocated per-tensor buffer (no aliasing)
                out_buffer = binding->buffer;
            }

            if (out_buffer) {
                writes[write_idx++] = {
                    step->desc_set,
                    step->uav_base_binding + i,
                    0, 1,
                    {out_buffer, 0, out_buffer->size}
                };
            }
        }

        if (write_idx > 0) {
            pne_compute_update_descriptor_sets(impl->compute_ctx, writes, write_idx);
        }

        // Dispatch with step-specific push constants
        PneDispatchParams params = {};
        params.pipeline = step->pipeline;
        params.descriptor_sets[0] = step->desc_set;
        params.num_descriptor_sets = 1;
        params.push_constants = impl->push_constant_buffer + step->push_const_offset;
        params.push_constant_size = step->push_const_size;
        params.group_x = step->group_x;
        params.group_y = step->group_y;
        params.group_z = step->group_z;

        pne_compute_dispatch(cmd_ctx, &params);

        // Barrier between steps (required for read-after-write dependencies)
        Gnm::GlobalBarrier barrier;
        barrier.init(Gnm::kGlobalBarrierSyncAll, Gnm::kGlobalBarrierAccessAll);
        pne_compute_barrier(cmd_ctx, 0, nullptr, 0, nullptr, 1, &barrier);
    }

    // Legacy ping-pong index increment (kept for compat, no longer used for intermediates)
    impl->ping_pong_index = (impl->ping_pong_index + 1) % impl->num_ping_pong;
    impl->stats.total_inferences++;
    return true;
}

// ============================================================================
// Stats
// ============================================================================

void pne_neural_get_stats(PneNeuralContext* ctx, PneNeuralStats* out_stats) {
    NeuralContextImpl* impl = (NeuralContextImpl*)ctx;
    if (impl && out_stats) *out_stats = impl->stats;
}

void pne_neural_reset_stats(PneNeuralContext* ctx) {
    NeuralContextImpl* impl = (NeuralContextImpl*)ctx;
    if (impl) memset(&impl->stats, 0, sizeof(PneNeuralStats));
}

void pne_neural_dump_plan(PneNeuralContext* ctx, const char* output_path) {
    NeuralContextImpl* impl = (NeuralContextImpl*)ctx;
    if (!impl || !impl->plan_built || !output_path) return;

    FILE* f = fopen(output_path, "w");
    if (!f) return;

    fprintf(f, "# PS4 Neural Engine - Execution Plan Dump\n");
    fprintf(f, "# Generated: %llu\n\n", sceKernelGetProcessTime());

    const PneModelManifest* m = impl->manifest;
    fprintf(f, "Model: %s v%u.%u.%u\n", m->model_name, m->version_major, m->version_minor, m->version_patch);
    fprintf(f, "Blocks: %u, Tensors: %u, Steps: %u\n\n", m->block_count, m->tensor_count, impl->num_steps);

    fprintf(f, "=== Memory ===\n");
    fprintf(f, "Persistent VRAM: %llu MB\n", impl->weight_buffers ? 0 : 0);
    for (uint32_t i = 0; i < impl->num_weight_buffers; ++i) {
        if (impl->weight_buffers[i]) {
            fprintf(f, "  Weight[%u]: %u bytes\n", i, impl->weight_buffers[i]->size);
        }
    }
    for (uint32_t i = 0; i < impl->num_intermediate_buffers; ++i) {
        if (impl->intermediate_buffers[i]) {
            fprintf(f, "  Intermediate[%u]: %u bytes\n", i, impl->intermediate_buffers[i]->size);
        }
    }
    fprintf(f, "\n");

    fprintf(f, "=== Execution Steps (%u) ===\n", impl->num_steps);
    for (uint32_t step_idx = 0; step_idx < impl->num_steps; ++step_idx) {
        BlockExecutionInfo* step = &impl->exec_steps[step_idx];
        if (!step->block) continue;

        fprintf(f, "Step %u: Block %u (%s)\n", step_idx, step->block->block_id, step->block->name);
        fprintf(f, "  Op: %s\n", step->block->op_type);
        fprintf(f, "  Dispatch: %ux%ux%u\n", step->group_x, step->group_y, step->group_z);
        fprintf(f, "  Inputs: %u, Outputs: %u\n", step->num_input_bindings, step->num_output_bindings);
        fprintf(f, "  Push Const: %u bytes\n", step->push_const_size);

        for (uint32_t i = 0; i < step->num_input_bindings; ++i) {
            uint32_t idx = step->input_binding_indices[i];
            if (idx < m->tensor_count) {
                fprintf(f, "  In[%u]: %s [%ux%ux%u]\n", i, m->tensors[idx].name,
                        m->tensors[idx].shape.dims[3], m->tensors[idx].shape.dims[2],
                        m->tensors[idx].shape.dims[1]);
            }
        }
        for (uint32_t i = 0; i < step->num_output_bindings; ++i) {
            uint32_t idx = step->output_binding_indices[i];
            if (idx < m->tensor_count) {
                fprintf(f, "  Out[%u]: %s [%ux%ux%u]\n", i, m->tensors[idx].name,
                        m->tensors[idx].shape.dims[3], m->tensors[idx].shape.dims[2],
                        m->tensors[idx].shape.dims[1]);
            }
        }
        fprintf(f, "\n");
    }

    fclose(f);
}

}  // namespace neural
}  // namespace pne

// ============================================================================
// Kernel Registry Implementation
// ============================================================================

namespace pne {
namespace neural {

PneKernelRegistry* pne_kernel_registry_create(void* compute_ctx) {
    KernelRegistryImpl* reg = new (std::nothrow) KernelRegistryImpl();
    if (!reg) return nullptr;
    reg->compute_ctx = compute_ctx;
    return (PneKernelRegistry*)reg;
}

void pne_kernel_registry_destroy(PneKernelRegistry* registry) {
    KernelRegistryImpl* reg = (KernelRegistryImpl*)registry;
    delete reg;
}

bool pne_kernel_registry_register(PneKernelRegistry* registry,
                                   const char* op_type,
                                   PneComputePipelineHandle pipeline,
                                   void (*dispatch_func)(void*, const PneDispatchParams*)) {
    KernelRegistryImpl* reg = (KernelRegistryImpl*)registry;
    if (!reg || !op_type) return false;
    reg->kernels[op_type] = pipeline;
    if (dispatch_func) reg->custom_dispatch[op_type] = dispatch_func;
    return true;
}

PneComputePipelineHandle pne_kernel_registry_get(PneKernelRegistry* registry, const char* op_type) {
    KernelRegistryImpl* reg = (KernelRegistryImpl*)registry;
    if (!reg || !op_type) return nullptr;
    auto it = reg->kernels.find(op_type);
    return (it != reg->kernels.end()) ? it->second : nullptr;
}

}  // namespace neural
}  // namespace pne

// ============================================================================
// Built-in Kernel Handles (Extern declarations - defined when pipelines created)
// ============================================================================

PneComputePipelineHandle pne_kernel_conv2d = nullptr;
PneComputePipelineHandle pne_kernel_depthwise_conv2d = nullptr;
PneComputePipelineHandle pne_kernel_conv_transpose = nullptr;
PneComputePipelineHandle pne_kernel_add = nullptr;
PneComputePipelineHandle pne_kernel_mul = nullptr;
PneComputePipelineHandle pne_kernel_relu = nullptr;
PneComputePipelineHandle pne_kernel_sigmoid = nullptr;
PneComputePipelineHandle pne_kernel_tanh = nullptr;
PneComputePipelineHandle pne_kernel_gelu = nullptr;
PneComputePipelineHandle pne_kernel_silu = nullptr;
PneComputePipelineHandle pne_kernel_layernorm = nullptr;
PneComputePipelineHandle pne_kernel_groupnorm = nullptr;
PneComputePipelineHandle pne_kernel_instancenorm = nullptr;
PneComputePipelineHandle pne_kernel_upsample_bilinear = nullptr;
PneComputePipelineHandle pne_kernel_upsample_nearest = nullptr;
PneComputePipelineHandle pne_kernel_pixel_shuffle = nullptr;
PneComputePipelineHandle pne_kernel_avg_pool = nullptr;
PneComputePipelineHandle pne_kernel_max_pool = nullptr;
PneComputePipelineHandle pne_kernel_concat = nullptr;
PneComputePipelineHandle pne_kernel_split = nullptr;
PneComputePipelineHandle pne_kernel_reshape = nullptr;
PneComputePipelineHandle pne_kernel_transpose = nullptr;
PneComputePipelineHandle pne_kernel_attention_qkv = nullptr;
PneComputePipelineHandle pne_kernel_attention_scores = nullptr;
PneComputePipelineHandle pne_kernel_attention_output = nullptr;
PneComputePipelineHandle pne_kernel_fp8_quantize = nullptr;
PneComputePipelineHandle pne_kernel_fp8_dequantize = nullptr;