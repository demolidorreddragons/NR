#include "ceded_neural.h"

#include "packed_model_loader.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iterator>
#include <limits>
#include <map>
#include <set>
#include <utility>

namespace pne::gcn8::host {
namespace {

struct Json {
  enum T { Null, Bool, Num, Str, Arr, Obj } t = Null;
  bool b = false;
  double n = 0;
  std::string s;    // Str value
  std::string raw;  // Num token verbatim (no double round-trip)
  std::vector<Json> a;
  std::map<std::string, Json> o;
};

struct Parser {
  const char* p;
  const char* e;
  bool ok = true;
  void ws() {
    while (p < e && (*p == ' ' || *p == '\n' || *p == '\r' || *p == '\t'))
      p++;
  }
  Json val(int d = 0) {
    Json j;
    if (d > 64) { ok = false; return j; }
    ws();
    if (p >= e) { ok = false; return j; }
    if (*p == '{') {
      j.t = Json::Obj; p++; ws();
      if (p < e && *p == '}') { p++; return j; }
      while (ok) {
        ws();
        auto k = str();
        if (!ok) break;
        ws();
        if (p >= e || *p++ != ':') { ok = false; break; }
        auto v = val(d + 1);
        if (j.o.count(k.s)) ok = false;  // duplicate key: refuse
        j.o[k.s] = v;
        ws();
        if (p < e && *p == ',') { p++; continue; }
        if (p < e && *p == '}') { p++; break; }
        ok = false;
      }
      return j;
    }
    if (*p == '[') {
      j.t = Json::Arr; p++; ws();
      if (p < e && *p == ']') { p++; return j; }
      while (ok) {
        j.a.push_back(val(d + 1));
        ws();
        if (p < e && *p == ',') { p++; continue; }
        if (p < e && *p == ']') { p++; break; }
        ok = false;
      }
      return j;
    }
    if (*p == '"') return str();
    if (e - p >= 4 && !strncmp(p, "true", 4)) {
      p += 4; j.t = Json::Bool; j.b = true; return j;
    }
    if (e - p >= 5 && !strncmp(p, "false", 5)) {
      p += 5; j.t = Json::Bool; return j;
    }
    if (e - p >= 4 && !strncmp(p, "null", 4)) { p += 4; return j; }
    char* end = nullptr;
    j.n = strtod(p, &end);
    if (end == p) { ok = false; return j; }
    j.raw.assign(p, (const char*)end);
    p = end;
    j.t = Json::Num;
    return j;
  }
  Json str() {
    Json j;
    j.t = Json::Str;
    if (p >= e || *p++ != '"') { ok = false; return j; }
    while (p < e && *p != '"') {
      char c = *p++;
      if (c != '\\') { j.s += c; continue; }
      if (p >= e) { ok = false; break; }
      char x = *p++;
      switch (x) {
        case 'n': j.s += '\n'; break;
        case 't': j.s += '\t'; break;
        case 'r': j.s += '\r'; break;
        case 'b': j.s += '\b'; break;
        case 'f': j.s += '\f'; break;
        case '/': j.s += '/'; break;
        case '\\': j.s += '\\'; break;
        case '"': j.s += '"'; break;
        case 'u': {
          if (e - p < 4) { ok = false; break; }
          unsigned cp = 0;
          for (int i = 0; i < 4; i++) {
            char h = *p++;
            cp <<= 4;
            if (h >= '0' && h <= '9') cp += h - '0';
            else if (h >= 'a' && h <= 'f') cp += h - 'a' + 10;
            else if (h >= 'A' && h <= 'F') cp += h - 'A' + 10;
            else { ok = false; break; }
          }
          if (!ok) break;
          // Surrogate pair: combine when a low surrogate follows.
          if (cp >= 0xD800 && cp <= 0xDBFF && e - p >= 6 &&
              p[0] == '\\' && p[1] == 'u') {
            unsigned lo = 0;
            bool lok = true;
            for (int i = 0; i < 4; i++) {
              char h = p[2 + i];
              lo <<= 4;
              if (h >= '0' && h <= '9') lo += h - '0';
              else if (h >= 'a' && h <= 'f') lo += h - 'a' + 10;
              else if (h >= 'A' && h <= 'F') lo += h - 'A' + 10;
              else lok = false;
            }
            if (lok && lo >= 0xDC00 && lo <= 0xDFFF) {
              p += 6;
              cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00);
            }
          }
          if (cp < 0x80) {
            j.s += (char)cp;
          } else if (cp < 0x800) {
            j.s += (char)(0xC0 | (cp >> 6));
            j.s += (char)(0x80 | (cp & 0x3F));
          } else if (cp < 0x10000) {
            j.s += (char)(0xE0 | (cp >> 12));
            j.s += (char)(0x80 | ((cp >> 6) & 0x3F));
            j.s += (char)(0x80 | (cp & 0x3F));
          } else {
            j.s += (char)(0xF0 | (cp >> 18));
            j.s += (char)(0x80 | ((cp >> 12) & 0x3F));
            j.s += (char)(0x80 | ((cp >> 6) & 0x3F));
            j.s += (char)(0x80 | (cp & 0x3F));
          }
          break;
        }
        default: ok = false; break;
      }
    }
    if (p < e) p++; else ok = false;
    return j;
  }
};

const Json* get(const Json& j, const char* k) {
  auto i = j.o.find(k);
  return i == j.o.end() ? nullptr : &i->second;
}

// Exact unsigned integer: plain decimal token only, no sign, no
// fraction/exponent, no overflow. A double round-trip would
// silently accept values this loader must refuse.
bool uintv(const Json* j, std::uint64_t& v) {
  if (!j || j->t != Json::Num || j->raw.empty()) return false;
  std::uint64_t acc = 0;
  for (char c : j->raw) {
    if (c < '0' || c > '9') return false;
    unsigned digit = (unsigned)(c - '0');
    if (acc > (std::numeric_limits<std::uint64_t>::max() - digit) / 10)
      return false;
    acc = acc * 10 + digit;
  }
  v = acc;
  return true;
}

bool intv(const Json* j, std::int64_t& v) {
  if (!j || j->t != Json::Num || j->raw.empty()) return false;
  const char* r = j->raw.c_str();
  bool neg = *r == '-';
  if (neg) r++;
  if (!*r) return false;
  std::uint64_t acc = 0;
  for (; *r; r++) {
    if (*r < '0' || *r > '9') return false;
    acc = acc * 10 + (unsigned)(*r - '0');
    if (acc > (std::uint64_t)4e18) return false;
  }
  v = neg ? -(std::int64_t)acc : (std::int64_t)acc;
  return true;
}

std::string json_escape(const std::string& s) {
  std::string out = "\"";
  for (unsigned char c : s) {
    switch (c) {
      case '"': out += "\\\""; break;
      case '\\': out += "\\\\"; break;
      case '\n': out += "\\n"; break;
      case '\r': out += "\\r"; break;
      case '\t': out += "\\t"; break;
      case '\b': out += "\\b"; break;
      case '\f': out += "\\f"; break;
      default:
        if (c < 0x20) {
          char buf[8];
          std::snprintf(buf, sizeof buf, "\\u%04x", c);
          out += buf;
        } else {
          out += (char)c;
        }
    }
  }
  out += '"';
  return out;
}

// Verbatim compact JSON for a declared field value. Numbers keep
// their original token; strings are re-escaped losslessly.
std::string dump_json(const Json& j) {
  switch (j.t) {
    case Json::Null: return "null";
    case Json::Bool: return j.b ? "true" : "false";
    case Json::Num: return j.raw;
    case Json::Str: return json_escape(j.s);
    case Json::Arr: {
      std::string out = "[";
      for (size_t i = 0; i < j.a.size(); i++) {
        if (i) out += ',';
        out += dump_json(j.a[i]);
      }
      return out + ']';
    }
    case Json::Obj: {
      std::string out = "{";
      bool first = true;
      for (auto& kv : j.o) {
        if (!first) out += ',';
        first = false;
        out += json_escape(kv.first);
        out += ':';
        out += dump_json(kv.second);
      }
      return out + '}';
    }
  }
  return "null";
}

bool is_sha256_hex(const std::string& s) {
  if (s.size() != 64) return false;
  for (char c : s)
    if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f')))
      return false;
  return true;
}

std::vector<std::uint8_t> readfile(const char* path, bool& ok) {
  std::ifstream f(path, std::ios::binary);
  ok = !!f;
  if (!ok) return {};
  f.seekg(0, std::ios::end);
  auto n = f.tellg();
  if (n < 0) { ok = false; return {}; }
  f.seekg(0);
  std::vector<std::uint8_t> d((size_t)n);
  ok = n == 0 || !!f.read((char*)d.data(), n);
  return d;
}

const std::set<std::string>& top_keys() {
  static const std::set<std::string> keys = {
      "blocks", "max_dispatch_threads", "max_intermediate_size",
      "model_name", "source_commit", "tensors", "topo_order",
      "total_weights_size", "version_major", "version_minor",
      "version_patch", "weights_sha256"};
  return keys;
}
const std::set<std::string>& tensor_keys() {
  static const std::set<std::string> keys = {
      "block_id", "dtype", "is_input", "is_intermediate",
      "is_output", "is_weight", "layout", "name", "offset",
      "shape", "size"};
  return keys;
}

// inputs/outputs: array of tensor names (strings) or ids (uints),
// preserved as text. Anything else is a malformed block.
bool name_list(const Json* j, std::vector<std::string>& out) {
  if (!j) return true;  // not declared
  if (j->t != Json::Arr) return false;
  for (auto& v : j->a) {
    if (v.t == Json::Str) {
      out.push_back(v.s);
    } else {
      std::uint64_t id;
      if (!uintv(&v, id)) return false;
      out.push_back(std::to_string(id));
    }
  }
  return true;
}

}  // namespace

const char* ceded_error_string(CededError e) noexcept {
  switch (e) {
    case CededError::none: return "none";
    case CededError::null_argument: return "null_argument";
    case CededError::unreadable: return "unreadable";
    case CededError::parse: return "parse";
    case CededError::unknown_field: return "unknown_field";
    case CededError::profile_mismatch: return "profile_mismatch";
    case CededError::invalid_block: return "invalid_block";
    case CededError::invalid_graph: return "invalid_graph";
    case CededError::invalid_tensor: return "invalid_tensor";
    case CededError::duplicate_tensor: return "duplicate_tensor";
    case CededError::slice_out_of_bounds: return "slice_out_of_bounds";
    case CededError::overlapping_weight: return "overlapping_weight";
    case CededError::weights_mismatch: return "weights_mismatch";
  }
  return "unknown";
}

CededError load_ceded_model(const char* mp, const char* wp, bool profile,
                            CededModel* out, std::string* detail) {
  auto fail = [&](CededError e, const char* m) {
    if (out) *out = {};
    if (detail) *detail = m;
    return e;
  };
  if (!mp || !out) return fail(CededError::null_argument, "null argument");
  bool ok;
  auto bytes = readfile(mp, ok);
  if (!ok) return fail(CededError::unreadable, "manifest unreadable");
  Parser ps{(const char*)bytes.data(),
            (const char*)bytes.data() + bytes.size()};
  Json root = ps.val();
  ps.ws();
  if (!ps.ok || ps.p != ps.e || root.t != Json::Obj)
    return fail(CededError::parse, "manifest parse");
  for (auto& kv : root.o)
    if (!top_keys().count(kv.first))
      return fail(CededError::unknown_field, "unknown top-level field");

  CededModel m;
  auto* mn = get(root, "model_name");
  auto* sc = get(root, "source_commit");
  auto* sha = get(root, "weights_sha256");
  auto* blocks = get(root, "blocks");
  auto* topo = get(root, "topo_order");
  auto* tensors = get(root, "tensors");
  std::string sha_hex;
  if (sha && sha->t == Json::Str && is_sha256_hex(sha->s)) {
    sha_hex = sha->s;
  } else if (sha && sha->t == Json::Arr && sha->a.size() == 4) {
    // Real manifest: 4 uint64 words, big-endian hex = file SHA.
    for (auto& w : sha->a) {
      std::uint64_t v;
      if (!uintv(&w, v)) { sha_hex.clear(); break; }
      char buf[17];
      std::snprintf(buf, sizeof buf, "%016llx",
                    (unsigned long long)v);
      sha_hex += buf;
    }
  }
  if (!mn || mn->t != Json::Str || mn->s.empty() || !sc ||
      sc->t != Json::Str || sha_hex.size() != 64 || !blocks || blocks->t != Json::Arr ||
      blocks->a.empty() || !topo || topo->t != Json::Arr || !tensors ||
      tensors->t != Json::Arr || tensors->a.empty() ||
      !uintv(get(root, "version_major"), m.version_major) ||
      !uintv(get(root, "version_minor"), m.version_minor) ||
      !uintv(get(root, "version_patch"), m.version_patch) ||
      !uintv(get(root, "total_weights_size"), m.total_weights_size) ||
      !uintv(get(root, "max_dispatch_threads"),
             m.max_dispatch_threads) ||
      !uintv(get(root, "max_intermediate_size"),
             m.max_intermediate_size))
    return fail(CededError::parse, "missing/invalid top fields");
  m.model_name = mn->s;
  m.source_commit = sc->s;
  m.weights_sha256 = sha_hex;

  // Blocks: declared fields preserved verbatim; only the id (and
  // the typed op/inputs/outputs views, when declared) is checked.
  std::set<std::uint64_t> block_ids;
  for (auto& b : blocks->a) {
    if (b.t != Json::Obj)
      return fail(CededError::invalid_block, "block not an object");
    CededBlock blk;
    const Json* bid = get(b, "block_id") ? get(b, "block_id")
                                         : get(b, "id");
    if (!uintv(bid, blk.id))
      return fail(CededError::invalid_block, "block_id missing/invalid");
    if (!block_ids.insert(blk.id).second)
      return fail(CededError::invalid_block, "duplicate block id");
    const Json* op = get(b, "op_type") ? get(b, "op_type")
                                       : get(b, "op");
    if (!op) op = get(b, "type");
    if (op && op->t != Json::Str)
      return fail(CededError::invalid_block, "block op_type not a string");
    if (op) blk.op = op->s;
    const Json* nm = get(b, "name");
    if (nm && nm->t != Json::Str)
      return fail(CededError::invalid_block, "block name not a string");
    if (nm) blk.name = nm->s;
    const Json* at = get(b, "attrs");
    if (at) {
      if (at->t == Json::Arr) blk.attrs_count = at->a.size();
      else if (at->t == Json::Obj) blk.attrs_count = at->o.size();
      else return fail(CededError::invalid_block, "attrs not array/object");
    }
    if (!name_list(get(b, "inputs"), blk.inputs) ||
        !name_list(get(b, "outputs"), blk.outputs))
      return fail(CededError::invalid_block, "block inputs/outputs");
    for (auto& kv : b.o) blk.fields[kv.first] = dump_json(kv.second);
    m.blocks.push_back(std::move(blk));
  }

  // topo_order must be an exact permutation of the block ids:
  // same length, every id known, none repeated.
  if (topo->a.size() != m.blocks.size())
    return fail(CededError::invalid_graph, "topo_order length != blocks");
  {
    std::set<std::uint64_t> seen;
    for (auto& v : topo->a) {
      std::uint64_t id;
      if (!uintv(&v, id) || !block_ids.count(id) ||
          !seen.insert(id).second)
        return fail(CededError::invalid_graph,
                    "topo_order not a permutation of block ids");
      m.topo_order.push_back(id);
    }
  }

  std::set<std::string> names;
  std::uint64_t weight_bytes_total = 0;
  for (auto& t : tensors->a) {
    if (t.t != Json::Obj)
      return fail(CededError::invalid_tensor, "tensor not an object");
    for (auto& kv : t.o)
      if (!tensor_keys().count(kv.first))
        return fail(CededError::unknown_field, "unknown tensor field");
    CededTensor x;
    auto* name = get(t, "name");
    auto* dtype = get(t, "dtype");
    auto* layout = get(t, "layout");
    auto* shape = get(t, "shape");
    auto flag = [&](const char* k, bool& v) {
      const Json* j = get(t, k);
      if (!j || j->t != Json::Bool) return false;
      v = j->b;
      return true;
    };
    if (!name || name->t != Json::Str || name->s.empty() || !dtype ||
        dtype->t != Json::Str || !layout || layout->t != Json::Str ||
        !shape || shape->t != Json::Arr || shape->a.empty() ||
        shape->a.size() > 8 ||
        !intv(get(t, "block_id"), x.block_id) ||
        !uintv(get(t, "offset"), x.offset) ||
        !uintv(get(t, "size"), x.size) ||
        !flag("is_input", x.is_input) ||
        !flag("is_intermediate", x.is_intermediate) ||
        !flag("is_output", x.is_output) ||
        !flag("is_weight", x.is_weight))
      return fail(CededError::invalid_tensor, "tensor fields");
    x.name = name->s;
    x.dtype = dtype->s;
    x.layout = layout->s;
    if (!names.insert(x.name).second)
      return fail(CededError::duplicate_tensor, "duplicate tensor");
    // Real graph: inputs -1, output 71, weights carry the owner
    // block number (0..70), not the graph block_id. Only the
    // signed range is checked; mapping is documented, not assumed.
    if (x.block_id < -1 || x.block_id > 100000)
      return fail(CededError::invalid_tensor, "tensor block_id range");
    if (x.dtype != "float16" || x.layout != "nchw")
      return fail(CededError::invalid_tensor, "dtype/layout not evidenced");
    // Flags: at least one role, and a weight is not also an
    // activation. Input/output/intermediate may combine (a graph
    // input can be an intermediate of the whole model).
    int roles = (x.is_input ? 1 : 0) + (x.is_intermediate ? 1 : 0) +
                (x.is_output ? 1 : 0) + (x.is_weight ? 1 : 0);
    if (roles == 0 ||
        (x.is_weight && (x.is_input || x.is_intermediate || x.is_output)))
      return fail(CededError::invalid_tensor, "inconsistent flags");
    std::uint64_t prod = 1;
    for (auto& d : shape->a) {
      std::uint64_t v;
      if (!uintv(&d, v) || v == 0 ||
          prod > std::numeric_limits<std::uint64_t>::max() / v)
        return fail(CededError::invalid_tensor, "shape");
      prod *= v;
      x.shape.push_back(v);
    }
    if (x.is_weight) {
      // float16 weight payload: size is exactly shape * 2, and the
      // slice lies inside the declared total_weights_size.
      if (prod > std::numeric_limits<std::uint64_t>::max() / 2 ||
          x.size != prod * 2)
        return fail(CededError::invalid_tensor, "weight size != shape*2");
      // Offsets are stream coordinates with per-tensor headers
      // (real extent exceeds payload total and file by 24 B);
      // only non-overlap + payload sum are proven here.
      if (x.offset > std::numeric_limits<std::uint64_t>::max() - x.size)
        return fail(CededError::slice_out_of_bounds, "slice overflow");
      if (x.offset + x.size > m.weight_stream_extent)
        m.weight_stream_extent = x.offset + x.size;
      if (weight_bytes_total >
          std::numeric_limits<std::uint64_t>::max() - x.size)
        return fail(CededError::invalid_tensor, "weight total overflow");
      weight_bytes_total += x.size;
    } else if (x.is_intermediate && x.size != 0 &&
               m.max_intermediate_size != 0) {
      // Declared intermediate slice must fit the declared arena.
      if (x.offset > m.max_intermediate_size ||
          x.size > m.max_intermediate_size - x.offset)
        return fail(CededError::slice_out_of_bounds,
                    "intermediate slice outside max_intermediate_size");
    }
    m.tensors.push_back(std::move(x));
  }
  if (weight_bytes_total != m.total_weights_size)
    return fail(CededError::slice_out_of_bounds,
                "weight payload sum != total_weights_size");
  {  // declared slices must not overlap, weights file or not
    std::vector<std::pair<std::uint64_t, std::uint64_t>> sl;
    for (auto& t : m.tensors)
      if (t.is_weight) sl.emplace_back(t.offset, t.offset + t.size);
    std::sort(sl.begin(), sl.end());
    for (size_t i = 1; i < sl.size(); i++)
      if (sl[i].first < sl[i - 1].second)
        return fail(CededError::overlapping_weight, "weight overlap");
  }

  if (profile &&
      (m.blocks.size() != kCededBlockCount ||
       m.tensors.size() != kCededTensorCount ||
       m.model_name != "DLSS-NR" || m.source_commit != "9d08f41" ||
       m.version_major != 310 || m.version_minor != 8 ||
       m.version_patch != 3 ||
       m.total_weights_size != 147689898ull ||
       m.max_dispatch_threads != 1024 ||
       m.max_intermediate_size != 67108864ull ||
       m.weights_sha256 != kCededWeightsSha256))
    return fail(CededError::profile_mismatch,
                "106 blocks / 157 tensors / DLSS-NR 310.8.3 profile");
  if (profile) {
    // The profile is the exact graph measured in discovery
    // (docs/DLSZIKA.md), not just its counts: a manifest with
    // 106 arbitrary blocks and 157 arbitrary tensors summing
    // to the same total must not read as profile-verified.
    // Every fact below was emitted by that discovery: op
    // counts, empty attrs, topo_order 0..105, node 104 named
    // "block70" feeding output_block, the 3 input / 1 output
    // tensors with their shapes, and the container framing
    // (lexicographic slices, first offset 67, gaps of
    // 16 + len(next name), every record reference+40, extent
    // 147695434, the single blend_scale owner mismatch).
    bool graph_ok = true;
    for (std::uint64_t i = 0; i < m.topo_order.size(); i++)
      if (m.topo_order[i] != i) graph_ok = false;
    std::uint64_t conv = 0, attention = 0, linear = 0,
                  layernorm = 0, input = 0, output = 0;
    bool block70_named = false, output_edge = false;
    for (auto& b : m.blocks) {
      if (b.attrs_count != 0) graph_ok = false;
      if (b.op == "Conv") conv++;
      else if (b.op == "Attention") attention++;
      else if (b.op == "Linear") linear++;
      else if (b.op == "LayerNorm") layernorm++;
      else if (b.op == "Input") input++;
      else if (b.op == "Output") output++;
      else graph_ok = false;
      if (b.id == 104 && b.name == "block70")
        block70_named = true;
      if (b.name == "output_block")
        for (auto& ref : b.inputs)
          if (ref == "block70") output_edge = true;
    }
    graph_ok = graph_ok && conv == 64 && attention == 16 &&
               linear == 16 && layernorm == 8 && input == 1 &&
               output == 1 && block70_named && output_edge;
    std::uint64_t weights = 0, inputs = 0, outputs = 0;
    auto io_ok = [&](const char* name, std::int64_t block_id,
                     bool is_input,
                     std::vector<std::uint64_t> shape) {
      for (auto& t : m.tensors)
        if (t.name == name)
          return t.block_id == block_id &&
                 t.is_input == is_input &&
                 t.is_output == !is_input && !t.is_weight &&
                 t.shape == shape;
      return false;
    };
    for (auto& t : m.tensors) {
      weights += t.is_weight ? 1 : 0;
      inputs += t.is_input ? 1 : 0;
      outputs += t.is_output ? 1 : 0;
    }
    graph_ok = graph_ok && weights == 153 && inputs == 3 &&
               outputs == 1 &&
               io_ok("input_color", -1, true, {1, 3, 1080, 1920}) &&
               io_ok("input_depth", -1, true, {1, 1, 1080, 1920}) &&
               io_ok("input_motion_vectors", -1, true,
                     {1, 2, 1080, 1920}) &&
               io_ok("output_color", 71, false,
                     {1, 3, 2160, 3840});
    CededDerivation derivation;
    graph_ok = graph_ok && ceded_derive(m, &derivation) &&
               derivation.weight_tensors == 153 &&
               derivation.reference_matched == 153 &&
               derivation.delta_plus40 == 153 &&
               derivation.delta_zero == 0 &&
               derivation.delta_other == 0 &&
               derivation.owner_mismatch == 1 &&
               derivation.transition_records == 4 &&
               derivation.blend_scale_records == 1 &&
               derivation.first_offset == 67 &&
               derivation.lexicographic_order &&
               derivation.framing_gap_matches == 152 &&
               derivation.framing_gaps_total == 152 &&
               derivation.stream_extent == 147695434ull;
    if (!graph_ok)
      return fail(CededError::profile_mismatch,
                  "graph/framing differs from the evidenced "
                  "106-block DLSZIKA profile");
  }

  if (wp) {
    auto w = readfile(wp, ok);
    if (!ok) return fail(CededError::unreadable, "weights unreadable");
    m.weights_bytes = w.size();
    // total_weights_size is declared, not pinned: it must fit the
    // actual weights file (a header/padding may make the file
    // larger; nothing here assumes equality).
    if (m.total_weights_size > w.size())
      return fail(CededError::weights_mismatch,
                  "total_weights_size exceeds weights file");
    m.weight_slices_fit_file = m.weight_stream_extent <= w.size();
    if (profile &&
        (w.size() != kCededWeightsBytes ||
         packed_model_sha256_hex(w.data(), w.size()) !=
             kCededWeightsSha256))
      return fail(CededError::weights_mismatch, "weights size/sha");
    // Slice-vs-file fit is reported (weight_slices_fit_file),
    // not a load failure: real extent is file+24, layout
    // unproven, dispatch gated on it.
  }
  m.ceded_profile_verified = profile;
  *out = std::move(m);
  return CededError::none;
}

std::uint32_t ceded_semantics_blockers() noexcept {
  // Op/order proven 2026-12-12; these remain.
  return 4 | 8 | 16 | 32 | 64 | 128;
}
bool ceded_semantics_complete() noexcept { return false; }
// Canonical exact blocker names. tools/dlszika_dispatch_gate.py
// parses this array (single source) and blocks app generation
// while it is non-empty; clearing a blocker means removing its
// name here in the same change that evidences the semantics.
const char* const kCededDispatchBlockerNames[] = {
    "activation_wiring_undeclared",
    "activation_shapes_undeclared",
    "attrs_empty_106_of_106",
    "weight_internal_order_unproven",
    "record_framing_payload_unproven",
    "pre_post_process_undeclared",
    "boundary_vectors_unpinned",
};
std::vector<std::string> ceded_dispatch_blocker_names() {
  if (ceded_semantics_blockers() == 0) return {};
  return {std::begin(kCededDispatchBlockerNames),
          std::end(kCededDispatchBlockerNames)};
}

float f16_to_f32(std::uint16_t h) noexcept {
  int s = (h >> 15) & 1, e = (h >> 10) & 31, f = h & 1023;
  float v;
  if (e == 0) v = std::ldexp((float)f, -24);
  else if (e == 31) v = f ? NAN : INFINITY;
  else v = std::ldexp(1.0f + f / 1024.0f, e - 15);
  return s ? -v : v;
}
std::uint16_t f32_to_f16(float v) noexcept {
  if (std::isnan(v)) return 0x7e00;
  int s = std::signbit(v) ? 0x8000 : 0;
  v = std::fabs(v);
  if (v == 0) return (std::uint16_t)s;
  if (std::isinf(v)) return (std::uint16_t)(s | 0x7c00);
  if (v >= 65520) return (std::uint16_t)(s | 0x7c00);
  int e;
  float m = std::frexp(v, &e);  // v = m*2^e, m in [.5,1)
  int exp = e + 14;             // biased for the 1.f form
  if (exp <= 0) {
    float scaled = std::ldexp(v, 24);
    long f = lrintf(scaled);
    if (f >= 1024) return (std::uint16_t)(s | 0x0400);
    return (std::uint16_t)(s | (std::uint16_t)f);
  }
  float frac = (2 * m - 1) * 1024;
  long f = lrintf(frac);
  if (f == 1024) {
    f = 0;
    exp++;
    if (exp >= 31) return (std::uint16_t)(s | 0x7c00);
  }
  return (std::uint16_t)(s | (exp << 10) | (std::uint16_t)f);
}
float e4m3_to_f32(std::uint8_t x) noexcept {
  int s = (x >> 7) & 1, e = (x >> 3) & 15, f = x & 7;
  if (e == 15 && f == 7) return NAN;
  float v = e == 0 ? std::ldexp((float)f, -9)
                   : std::ldexp(1.0f + f / 8.0f, e - 7);
  return s ? -v : v;
}
std::uint8_t f32_to_e4m3(float v) noexcept {
  if (std::isnan(v)) return 0x7f;
  int s = std::signbit(v) ? 0x80 : 0;
  v = std::fabs(v);
  if (v >= 464) return (std::uint8_t)(s | 0x7e);
  int best = 0;
  float bd = 1e30f;
  for (int i = 0; i < 0x7f; i++) {
    float d = std::fabs(e4m3_to_f32((std::uint8_t)i) - v);
    if (d < bd || (d == bd && (i & 1) == 0 && (best & 1))) {
      bd = d;
      best = i;
    }
  }
  return (std::uint8_t)(s | (std::uint8_t)best);
}
bool ceded_transition_reference(const std::uint16_t* in,
                                const std::uint16_t* weight,
                                const std::uint16_t* skip,
                                std::uint16_t scale, std::uint32_t h,
                                std::uint32_t w, std::uint32_t c,
                                std::uint8_t* out) noexcept {
  if (!in || !weight || !skip || !out || !h || !w || !c) return false;
  float sc = f16_to_f32(scale);
  for (std::uint32_t y = 0; y < 2 * h; y++)
    for (std::uint32_t x = 0; x < 2 * w; x++)
      for (std::uint32_t oc = 0; oc < c; oc++) {
        const std::uint16_t* src =
            in + ((size_t)(y / 2) * w + (x / 2)) * 2 * c;
        float acc = 0;
        for (std::uint32_t ic = 0; ic < 2 * c; ic++)
          acc += f16_to_f32(src[ic]) *
                 f16_to_f32(weight[(size_t)oc * 2 * c + ic]);
        float gemm = f16_to_f32(f32_to_f16(acc));
        float merged = f16_to_f32(
            f32_to_f16(gemm + f16_to_f32(skip[((size_t)y * 2 * w + x) * c +
                                              oc]) *
                                  sc));
        out[((size_t)y * 2 * w + x) * c + oc] = f32_to_e4m3(merged);
      }
  return true;
}
CededTransitionCost ceded_transition_cost(std::uint32_t h, std::uint32_t w,
                                          std::uint32_t c) noexcept {
  CededTransitionCost r;
  r.macs = (std::uint64_t)h * w * 2 * c * c;
  r.output_elements = (std::uint64_t)4 * h * w * c;
  r.weight_bytes = (std::uint64_t)2 * c * c * 2;
  return r;
}

bool ceded_linear_reference(const float* in, const float* weight,
                            const float* bias, std::uint32_t rows,
                            std::uint32_t in_c, std::uint32_t out_c,
                            float* out) noexcept {
  if (!in || !weight || !out || !rows || !in_c || !out_c) return false;
  for (std::uint32_t r = 0; r < rows; r++)
    for (std::uint32_t o = 0; o < out_c; o++) {
      float acc = bias ? bias[o] : 0.0f;
      for (std::uint32_t i = 0; i < in_c; i++)
        acc += in[(size_t)r * in_c + i] * weight[(size_t)o * in_c + i];
      out[(size_t)r * out_c + o] = acc;
    }
  return true;
}
bool ceded_layernorm_reference(const float* in, const float* gamma,
                               const float* beta, std::uint32_t rows,
                               std::uint32_t c, float eps,
                               float* out) noexcept {
  if (!in || !out || !rows || !c || !(eps > 0)) return false;
  for (std::uint32_t r = 0; r < rows; r++) {
    const float* x = in + (size_t)r * c;
    float mean = 0, var = 0;
    for (std::uint32_t i = 0; i < c; i++) mean += x[i];
    mean /= (float)c;
    for (std::uint32_t i = 0; i < c; i++) var += (x[i] - mean) * (x[i] - mean);
    var /= (float)c;
    float inv = 1.0f / std::sqrt(var + eps);
    for (std::uint32_t i = 0; i < c; i++)
      out[(size_t)r * c + i] =
          (x[i] - mean) * inv * (gamma ? gamma[i] : 1.0f) +
          (beta ? beta[i] : 0.0f);
  }
  return true;
}
bool ceded_attention_reference(const float* q, const float* k,
                               const float* v, std::uint32_t seq,
                               std::uint32_t c, float scale,
                               float* out) noexcept {
  if (!q || !k || !v || !out || !seq || !c || !std::isfinite(scale))
    return false;
  std::vector<float> score(seq);
  for (std::uint32_t i = 0; i < seq; i++) {
    float mx = -INFINITY;
    for (std::uint32_t j = 0; j < seq; j++) {
      float acc = 0;
      for (std::uint32_t d = 0; d < c; d++)
        acc += q[(size_t)i * c + d] * k[(size_t)j * c + d];
      score[j] = acc * scale;
      if (score[j] > mx) mx = score[j];
    }
    float sum = 0;
    for (std::uint32_t j = 0; j < seq; j++) {
      score[j] = std::exp(score[j] - mx);
      sum += score[j];
    }
    for (std::uint32_t d = 0; d < c; d++) {
      float acc = 0;
      for (std::uint32_t j = 0; j < seq; j++)
        acc += score[j] / sum * v[(size_t)j * c + d];
      out[(size_t)i * c + d] = acc;
    }
  }
  return true;
}
bool ceded_conv2d_reference(const float* in, const float* weight,
                            const float* bias, std::uint32_t in_c,
                            std::uint32_t h, std::uint32_t w,
                            std::uint32_t out_c, std::uint32_t kh,
                            std::uint32_t kw, std::uint32_t stride,
                            std::uint32_t pad, float* out) noexcept {
  if (!in || !weight || !out || !in_c || !h || !w || !out_c || !kh ||
      !kw || !stride)
    return false;
  if (h + 2 * pad < kh || w + 2 * pad < kw) return false;
  std::uint32_t oh = (h + 2 * pad - kh) / stride + 1;
  std::uint32_t ow = (w + 2 * pad - kw) / stride + 1;
  for (std::uint32_t oc = 0; oc < out_c; oc++)
    for (std::uint32_t y = 0; y < oh; y++)
      for (std::uint32_t x = 0; x < ow; x++) {
        float acc = bias ? bias[oc] : 0.0f;
        for (std::uint32_t ic = 0; ic < in_c; ic++)
          for (std::uint32_t ky = 0; ky < kh; ky++)
            for (std::uint32_t kx = 0; kx < kw; kx++) {
              std::int64_t iy = (std::int64_t)(y * stride + ky) - pad;
              std::int64_t ix = (std::int64_t)(x * stride + kx) - pad;
              if (iy < 0 || ix < 0 || iy >= (std::int64_t)h ||
                  ix >= (std::int64_t)w)
                continue;
              acc += in[((size_t)ic * h + iy) * w + ix] *
                     weight[(((size_t)oc * in_c + ic) * kh + ky) * kw + kx];
            }
        out[((size_t)oc * oh + y) * ow + x] = acc;
      }
  return true;
}
bool ceded_graph_plan(const CededModel& model, CededGraphPlan* out) noexcept {
  if (!out || model.blocks.empty() ||
      model.topo_order.size() != model.blocks.size())
    return false;
  CededGraphPlan plan;
  std::map<std::uint64_t, const CededBlock*> by_id;
  for (auto& b : model.blocks) by_id[b.id] = &b;
  for (auto id : model.topo_order) {
    auto it = by_id.find(id);
    if (it == by_id.end()) return false;
    const std::string& op = it->second->op;
    plan.blocks++;
    if (op == "Conv") plan.conv++;
    else if (op == "Attention") plan.attention++;
    else if (op == "Linear") plan.linear++;
    else if (op == "LayerNorm") plan.layernorm++;
    else if (op == "Input") plan.input++;
    else if (op == "Output") plan.output++;
    else return false;  // unknown op: fail closed
  }
  plan.dispatch_allowed = ceded_semantics_blockers() == 0;
  *out = plan;
  return true;
}

bool ceded_wiring_plan(const CededModel& model, CededWiring* out) noexcept {
  if (!out || model.blocks.empty() ||
      model.topo_order.size() != model.blocks.size())
    return false;
  std::map<std::string, std::size_t> tensor_by_name;
  for (std::size_t i = 0; i < model.tensors.size(); i++)
    if (!tensor_by_name.emplace(model.tensors[i].name, i).second)
      return false;  // duplicate tensor name: fail closed
  std::map<std::uint64_t, const CededBlock*> by_id;
  std::set<std::string> block_names;
  for (auto& b : model.blocks) {
    by_id[b.id] = &b;
    block_names.insert(b.name);
  }
  CededWiring wiring;
  for (auto id : model.topo_order) {
    auto it = by_id.find(id);
    if (it == by_id.end()) return false;
    const CededBlock& b = *it->second;
    CededWiringNode node;
    node.block_id = b.id;
    node.op = b.op;
    using B = CededWiringBlocker;
    auto add = [&](B x) { node.blockers |= (std::uint32_t)x; };
    if (b.attrs_count == 0 && b.op != "Input" && b.op != "Output")
      add(B::attrs_empty);
    if (b.op == "Input") add(B::pre_post_process);
    else if (b.op == "Output") {
      add(B::pre_post_process); add(B::activation_source);
      add(B::activation_shape);
    } else if (b.op == "Conv") {
      add(B::kernel_geometry); add(B::activation_shape);
      add(B::activation_source); add(B::weight_internal_order);
    } else if (b.op == "Attention" || b.op == "Linear" ||
               b.op == "LayerNorm") {
      add(B::activation_shape); add(B::activation_source);
      add(B::weight_internal_order);
    } else return false;  // unknown op: fail closed
    // Resolve declared names; a weight listed in inputs and
    // outputs counts once per node.
    std::map<std::size_t, bool> seen_weight;
    auto resolve = [&](const std::string& name) {
      auto t = tensor_by_name.find(name);
      if (t == tensor_by_name.end()) {
        if (block_names.count(name)) {
          // Declared block name (real graph: output_block <-
          // "block70"): an activation edge, resolved.
          wiring.resolved_refs++;
          wiring.block_refs++;
          return;
        }
        wiring.unresolved_refs++;
        add(B::unresolved_reference);
        return;
      }
      wiring.resolved_refs++;
      const CededTensor& tensor = model.tensors[t->second];
      if (tensor.is_weight) {
        if (seen_weight.emplace(t->second, true).second) {
          node.weight_tensors.push_back(t->second);
          node.weight_bytes += tensor.size;
          wiring.weight_refs++;
        }
      } else if (tensor.is_input) wiring.input_refs++;
      else if (tensor.is_output) wiring.output_refs++;
    };
    for (auto& name : b.inputs) resolve(name);
    for (auto& name : b.outputs) resolve(name);
    wiring.nodes.push_back(std::move(node));
  }
  wiring.dispatch_allowed = ceded_semantics_blockers() == 0 &&
      wiring.unresolved_refs == 0;
  *out = std::move(wiring);
  return true;
}
std::string ceded_wiring_log_line(const CededWiring& wiring) {
  return "dlszika_wiring blocks=" +
      std::to_string(wiring.nodes.size()) +
      " resolved=" + std::to_string(wiring.resolved_refs) +
      " unresolved=" + std::to_string(wiring.unresolved_refs) +
      " weight_refs=" + std::to_string(wiring.weight_refs) +
      " block_refs=" + std::to_string(wiring.block_refs) +
      " dispatch=" + (wiring.dispatch_allowed ? "1" : "0");
}

namespace {
// Formulas de tamanho do layout de referencia, decompostas nos
// segmentos nomeados pelos proprios offsets das formulas em
// packed_model_loader.cpp (ffn_skip/qkv/relative/scale/
// projection/attention_skip/transition_scale). Coordenadas de
// referencia (packed); o container cedido tem +40 B/registro de
// posicao nao provada (ver ceded_neural.h).
std::uint64_t align_up64(std::uint64_t v, std::uint64_t a) {
  return (v + a - 1) / a * a;
}
// The two additive terms of the ported weights_end formula,
// kept as separate segments (names are positional only; the
// expand/contract reading is conditional on the pinned graph).
void add_ffn_weights(CededRecordLayout& l, std::uint64_t c);
void add_seg(CededRecordLayout& l, const char* name,
             std::uint64_t size) {
  std::uint64_t off = 0;
  if (!l.segments.empty())
    off = l.segments.back().offset + l.segments.back().size;
  if (size) l.segments.push_back({name, off, size});
}
void add_ffn_weights(CededRecordLayout& l, std::uint64_t c) {
  const bool expert = c >= 64;
  const std::uint64_t count = expert ? c / 32 : 0;
  add_seg(l, "ffn_weights_a", expert ? count * c * 128 : c * 128);
  add_seg(l, "ffn_weights_b",
          expert ? count * 128 * 32 + count * 32 * c : 128 * c);
}
// Segmentos comuns apos qkv: relative/scale/projection/skip.
void add_attention_tail(CededRecordLayout& l, std::uint64_t c) {
  const std::uint64_t heads = c / 32;
  add_seg(l, "relative", heads * 8192);
  add_seg(l, "attn_scale", align_up64(heads * 4, 16));
  add_seg(l, "projection", c * c);
  add_seg(l, "attention_skip", c * 2);
}
std::uint32_t fused_channels(std::int64_t owner) {
  if (owner >= 1 && owner <= 4) return 32;
  if (owner >= 5 && owner <= 8) return 64;
  if (owner >= 9 && owner <= 14) return 128;
  if (owner >= 15 && owner <= 22) return 256;
  if (owner >= 48 && owner <= 55) return 256;
  if (owner >= 56 && owner <= 61) return 128;
  if (owner >= 62 && owner <= 65) return 64;
  if (owner >= 66 && owner <= 69) return 32;
  return 0;
}
bool parse_record_name(const std::string& name, std::int64_t* owner,
                       std::int64_t* layer, std::string* param) {
  // block<N>.layer<L>.<param>
  if (name.rfind("block", 0) != 0) return false;
  std::size_t i = 5;
  auto num = [&](std::int64_t* v) {
    if (i >= name.size() || name[i] < '0' || name[i] > '9')
      return false;
    std::int64_t x = 0;
    while (i < name.size() && name[i] >= '0' && name[i] <= '9')
      x = x * 10 + (name[i++] - '0');
    *v = x;
    return true;
  };
  if (!num(owner)) return false;
  if (name.compare(i, 6, ".layer") != 0) return false;
  i += 6;
  if (!num(layer)) return false;
  if (i >= name.size() || name[i] != '.') return false;
  *param = name.substr(i + 1);
  return !param->empty() &&
         param->find('.') == std::string::npos;
}
}  // namespace

bool ceded_record_layout(const std::string& tensor_name,
                         CededRecordLayout* out) {
  if (!out) return false;
  std::uint64_t reference_size = 0;
  bool found = false;
  for (auto& kv : pne::gcn8::packed_reference_layout_sizes())
    if (kv.first == tensor_name) {
      reference_size = kv.second;
      found = true;
      break;
    }
  if (!found) return false;
  CededRecordLayout l;
  l.tensor_name = tensor_name;
  l.reference_size = reference_size;
  if (!parse_record_name(tensor_name, &l.owner, &l.layer, &l.param))
    return false;
  l.channels = fused_channels(l.owner);
  l.transition = l.owner == 48 || l.owner == 56 || l.owner == 62 ||
                 l.owner == 66;
  l.downsample = l.owner == 4 || l.owner == 8 || l.owner == 14 ||
                 l.owner == 22;
  const std::uint64_t c = l.channels;
  if (l.param == "blend_scale") {
    add_seg(l, "blend_scale", reference_size);  // 2 B = 1 f16
  } else if (l.transition && c) {
    const std::uint64_t narrow = c == 32 ? 16 : 0;
    add_ffn_weights(l, c);
    // 2c*c bytes: projecao 2c->c a 1 byte/elemento.
    add_seg(l, "transition_projection", 2 * c * c);
    add_seg(l, "pad", narrow);
    add_seg(l, "ffn_skip", c * 2);
    add_seg(l, "pad", narrow);
    // c*2 bytes = c elementos f16: scale por canal, nao escalar.
    add_seg(l, "transition_scale", c * 2);
    add_seg(l, "qkv", 3 * c * c);
    add_attention_tail(l, c);
    add_seg(l, "tail_pad", 16);
  } else if (c) {  // fused (encoder/decoder nao-transicao)
    add_ffn_weights(l, c);
    add_seg(l, "pad", 16);
    add_seg(l, "ffn_skip", c * 2);
    add_seg(l, "pad", 16);
    add_seg(l, "qkv", 3 * c * c);
    add_attention_tail(l, c);
    std::uint64_t used = 0;
    for (auto& s : l.segments) used += s.size;
    if (used > reference_size) return false;
    // Cauda: 16 B de pad, ou projecao de downsample c->2c
    // (2c*c bytes; no dono 4 soma tambem os 16 B, ordem entre
    // projecao e pad nao provada, por isso um segmento so).
    add_seg(l, l.downsample ? "downsample_tail" : "tail_pad",
            reference_size - used);
  } else if (l.owner >= 31 && l.owner <= 38) {  // ViT
    if (l.layer == 3) {
      add_seg(l, "unread_metadata", reference_size);  // 2 B
    } else {
      const std::uint64_t tail = l.layer == 0   ? 16
                                 : l.layer == 2 ? 128
                                                : 2048;
      if (reference_size <= tail) return false;
      add_seg(l, "matrix", reference_size - tail);
      add_seg(l, "tail", tail);
    }
  } else if (l.owner == 39) {
    add_seg(l, "matrix", 1024ull * 512);
    add_seg(l, "tail", reference_size - 1024ull * 512);
  } else {
    // block0, split-512 (23-30/40-47), block70: sem decomposicao
    // nomeada nas formulas; um segmento so, ordem interna aberta.
    add_seg(l, "unsegmented_record", reference_size);
  }
  std::uint64_t total = 0;
  for (auto& s : l.segments) total += s.size;
  if (total != reference_size) return false;  // particao exata
  *out = std::move(l);
  return true;
}
const CededSegment* ceded_find_segment(const CededRecordLayout& layout,
                                       const char* name) noexcept {
  if (!name) return nullptr;
  for (auto& s : layout.segments)
    if (s.name == name) return &s;
  return nullptr;
}

bool ceded_derive(const CededModel& model, CededDerivation* out) noexcept {
  if (!out) return false;
  CededDerivation d;
  struct Slice { std::uint64_t begin, end; std::string name; };
  std::vector<Slice> slices;
  std::string prev_name;
  bool have_prev = false;
  d.lexicographic_order = true;
  for (auto& t : model.tensors) {
    if (!t.is_weight) continue;
    d.weight_tensors++;
    if (have_prev && !(prev_name < t.name))
      d.lexicographic_order = false;
    prev_name = t.name;
    have_prev = true;
    slices.push_back({t.offset, t.offset + t.size, t.name});
    CededRecordLayout l;
    if (!ceded_record_layout(t.name, &l)) {
      d.delta_other++;
      continue;
    }
    d.reference_matched++;
    if (t.block_id != l.owner) d.owner_mismatch++;
    if (l.transition) d.transition_records++;
    if (l.param == "blend_scale") d.blend_scale_records++;
    if (t.size == l.reference_size) d.delta_zero++;
    else if (t.size == l.reference_size + 40) d.delta_plus40++;
    else d.delta_other++;
  }
  std::sort(slices.begin(), slices.end(),
            [](const Slice& a, const Slice& b) {
              return a.begin < b.begin;
            });
  if (!slices.empty()) {
    d.first_offset = slices.front().begin;
    // Extent is the maximum slice end, not the end of the
    // slice with the largest begin: a nested/overlapping
    // slice (which the loader refuses, but derive also runs
    // on hand-built models) must not shrink the extent.
    d.stream_extent = 0;
    for (auto& slice : slices)
      if (slice.end > d.stream_extent)
        d.stream_extent = slice.end;
    d.slices_contiguous = true;
    for (std::size_t i = 1; i < slices.size(); i++) {
      d.framing_gaps_total++;
      // Real-manifest framing: gap == 16 + len(next name).
      if (slices[i].begin >= slices[i - 1].end &&
          slices[i].begin - slices[i - 1].end ==
              16 + slices[i].name.size())
        d.framing_gap_matches++;
      if (slices[i].begin > slices[i - 1].end) {
        const std::uint64_t gap = slices[i].begin - slices[i - 1].end;
        d.slice_gaps++;
        if (gap > d.max_gap) d.max_gap = gap;
        d.slices_contiguous = false;
      } else if (slices[i].begin < slices[i - 1].end) {
        d.slices_contiguous = false;  // overlap: loader ja recusa
      }
    }
  }
  if (model.weights_bytes &&
      d.stream_extent <=
          (std::uint64_t)std::numeric_limits<std::int64_t>::max() &&
      model.weights_bytes <=
          (std::uint64_t)std::numeric_limits<std::int64_t>::max()) {
    d.extent_minus_file =
        (std::int64_t)d.stream_extent - (std::int64_t)model.weights_bytes;
    d.extent_minus_file_valid = true;
  }
  std::set<std::string> tensor_names, block_names;
  for (auto& t : model.tensors) tensor_names.insert(t.name);
  for (auto& b : model.blocks) block_names.insert(b.name);
  for (auto& b : model.blocks) {
    auto check = [&](const std::string& ref) {
      if (tensor_names.count(ref)) return;
      if (block_names.count(ref)) d.block_refs_resolved++;
      else d.unresolved_refs++;
    };
    for (auto& r : b.inputs) check(r);
    for (auto& r : b.outputs) check(r);
  }
  using B = CededDerivedBlocker;
  d.blockers = (std::uint32_t)B::segment_internal_order |
               (std::uint32_t)B::activation_wiring |
               (std::uint32_t)B::activation_function |
               (std::uint32_t)B::pre_post_process |
               (std::uint32_t)B::spatial_dims;
  if (d.delta_plus40 || d.delta_other)
    d.blockers |= (std::uint32_t)B::record_header_position;
  d.dispatch_allowed = false;  // gate honesto: blockers abertos
  *out = d;
  return true;
}
std::string ceded_derivation_log_line(const CededDerivation& d) {
  return "dlszika_derive weights=" + std::to_string(d.weight_tensors) +
      " ref=" + std::to_string(d.reference_matched) +
      " plus40=" + std::to_string(d.delta_plus40) +
      " other=" + std::to_string(d.delta_other) +
      " contiguous=" + (d.slices_contiguous ? "1" : "0") +
      " first_offset=" + std::to_string(d.first_offset) +
      " framing=" + std::to_string(d.framing_gap_matches) + "/" +
      std::to_string(d.framing_gaps_total) +
      " lex=" + (d.lexicographic_order ? "1" : "0") +
      " block_refs=" + std::to_string(d.block_refs_resolved) +
      " unresolved=" + std::to_string(d.unresolved_refs) +
      " dispatch=" + (d.dispatch_allowed ? "1" : "0");
}
bool ceded_transition_reference_per_channel(
    const std::uint16_t* in, const std::uint16_t* weight,
    const std::uint16_t* skip, const std::uint16_t* scale_c,
    std::uint32_t h, std::uint32_t w, std::uint32_t c,
    std::uint8_t* out) noexcept {
  if (!in || !weight || !skip || !scale_c || !out || !h || !w || !c)
    return false;
  for (std::uint32_t y = 0; y < 2 * h; y++)
    for (std::uint32_t x = 0; x < 2 * w; x++)
      for (std::uint32_t oc = 0; oc < c; oc++) {
        const std::uint16_t* src =
            in + ((size_t)(y / 2) * w + (x / 2)) * 2 * c;
        float acc = 0;
        for (std::uint32_t ic = 0; ic < 2 * c; ic++)
          acc += f16_to_f32(src[ic]) *
                 f16_to_f32(weight[(size_t)oc * 2 * c + ic]);
        float gemm = f16_to_f32(f32_to_f16(acc));
        float merged = f16_to_f32(f32_to_f16(
            gemm + f16_to_f32(skip[((size_t)y * 2 * w + x) * c + oc]) *
                       f16_to_f32(scale_c[oc])));
        out[((size_t)y * 2 * w + x) * c + oc] = f32_to_e4m3(merged);
      }
  return true;
}
namespace {
std::uint32_t align_up32(std::uint32_t v, std::uint32_t a) {
  return (v + a - 1) / a * a;
}
std::uint32_t field_alignment(std::uint32_t valid) {
  std::uint32_t reductions = 0, size = valid;
  for (int level = 0; level < 6; level++) {
    std::uint32_t half = align_up32((size + 1) / 2, 4);
    if (half < size) reductions++;
    if (level == 0 && half % 8) reductions++;
    size = half;
  }
  return 1u << reductions;
}
}  // namespace
bool ceded_transition_geometry(std::uint32_t valid_w,
                               std::uint32_t valid_h,
                               CededTransitionGeometry* out) noexcept {
  if (!out || !valid_w || !valid_h) return false;
  const std::uint32_t align_w = field_alignment(valid_w);
  const std::uint32_t align_h = field_alignment(valid_h);
  std::uint32_t full_w = std::max(320u, align_up32(valid_w, align_w));
  std::uint32_t full_h = std::max(320u, align_up32(valid_h, align_h));
  if (full_w % (4 * align_w) == 0 && full_h % (4 * align_h) == 0)
    full_w += align_w;
  std::uint32_t level_w[6], level_h[6], w = full_w, h = full_h;
  for (int i = 0; i < 6; i++) {
    w = align_up32((w + 1) / 2, 4);
    h = align_up32((h + 1) / 2, 4);
    level_w[i] = w;
    level_h[i] = h;
  }
  if (level_w[0] % 8 || level_h[0] % 8) return false;
  struct Stage { std::uint32_t block, c, low, high, skip; };
  const Stage stages[4] = {{48, 256, 4, 3, 22},
                           {56, 128, 3, 2, 14},
                           {62, 64, 2, 1, 8},
                           {66, 32, 1, 0, 4}};
  CededTransitionGeometry g;
  g.field_w = full_w;
  g.field_h = full_h;
  for (int i = 0; i < 4; i++) {
    auto& st = g.stages[i];
    st.block = stages[i].block;
    st.channels = stages[i].c;
    st.skip_source_block = stages[i].skip;
    st.in_w = level_w[stages[i].low];
    st.in_h = level_h[stages[i].low];
    st.out_w = level_w[stages[i].high];
    st.out_h = level_h[stages[i].high];
  }
  *out = g;
  return true;
}
}  // namespace pne::gcn8::host
