#include "ceded_neural.h"

#include "packed_model_loader.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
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

// Real ceded schema: weights_sha256 is an array of 4 uint64.
// Staging run 49037045959 declared [9470863707722273509,
// 11221265459380296724, 3717437229125737629,
// 14411098613450361076], exactly the evidenced pin
// 836f445d...edd548f4 as four big-endian uint64 words (each
// word 16 hex digits, in order). Hex strings and any other
// shape are refused, fail-closed.
bool decode_weights_sha256(const Json* j, std::string& out) {
  if (!j || j->t != Json::Arr || j->a.size() != 4) return false;
  static const char* kHex = "0123456789abcdef";
  out.clear();
  for (auto& v : j->a) {
    std::uint64_t word;
    if (!uintv(&v, word)) return false;
    for (int shift = 60; shift >= 0; shift -= 4)
      out += kHex[(word >> shift) & 0xf];
  }
  return out.size() == 64;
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
  if (!mn || mn->t != Json::Str || mn->s.empty() || !sc ||
      sc->t != Json::Str ||
      !decode_weights_sha256(sha, m.weights_sha256) || !blocks || blocks->t != Json::Arr ||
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

  // Blocks: declared fields preserved verbatim; only the id (and
  // the typed op/inputs/outputs views, when declared) is checked.
  std::set<std::uint64_t> block_ids;
  for (auto& b : blocks->a) {
    if (b.t != Json::Obj)
      return fail(CededError::invalid_block, "block not an object");
    CededBlock blk;
    if (!uintv(get(b, "id"), blk.id))
      return fail(CededError::invalid_block, "block id missing/invalid");
    if (!block_ids.insert(blk.id).second)
      return fail(CededError::invalid_block, "duplicate block id");
    const Json* op = get(b, "op");
    const Json* type = get(b, "type");
    if ((op && op->t != Json::Str) || (type && type->t != Json::Str))
      return fail(CededError::invalid_block, "block op/type not a string");
    if (op) blk.op = op->s;
    else if (type) blk.op = type->s;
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
        !uintv(get(t, "block_id"), x.block_id) ||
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
    if (!block_ids.count(x.block_id))
      return fail(CededError::invalid_tensor,
                  "tensor block_id has no block");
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
      if (x.offset > m.total_weights_size ||
          x.size > m.total_weights_size - x.offset)
        return fail(CededError::slice_out_of_bounds,
                    "weight slice outside total_weights_size");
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
  if (weight_bytes_total > m.total_weights_size)
    return fail(CededError::slice_out_of_bounds,
                "weight sizes exceed total_weights_size");

  if (profile && (m.blocks.size() != kCededBlockCount ||
                  m.tensors.size() != kCededTensorCount ||
                  m.weights_sha256 != kCededWeightsSha256))
    return fail(CededError::profile_mismatch,
                "67 blocks / 157 tensors / weights_sha256 profile");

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
    if (profile &&
        (w.size() != kCededWeightsBytes ||
         packed_model_sha256_hex(w.data(), w.size()) !=
             kCededWeightsSha256))
      return fail(CededError::weights_mismatch, "weights size/sha");
    std::vector<std::pair<std::uint64_t, std::uint64_t>> slices;
    for (auto& t : m.tensors)
      if (t.is_weight) {
        if (t.offset > w.size() || t.size > w.size() - t.offset)
          return fail(CededError::slice_out_of_bounds, "weight slice");
        slices.emplace_back(t.offset, t.offset + t.size);
      }
    std::sort(slices.begin(), slices.end());
    for (size_t i = 1; i < slices.size(); i++)
      if (slices[i].first < slices[i - 1].second)
        return fail(CededError::overlapping_weight, "weight overlap");
  }
  m.ceded_profile_verified = profile;
  *out = std::move(m);
  return CededError::none;
}

std::uint32_t ceded_semantics_blockers() noexcept {
  return 1 | 2 | 4 | 8 | 16 | 32;
}
bool ceded_semantics_complete() noexcept { return false; }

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
}  // namespace pne::gcn8::host
