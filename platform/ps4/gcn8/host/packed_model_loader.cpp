#include "packed_model_loader.h"

#include <algorithm>
#include <array>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
#include <set>
#include <system_error>
#include <utility>

namespace pne::gcn8 {
namespace {

namespace fs = std::filesystem;

// Manifests for 153 tensors are tens of KiB; cap far above that so a
// hostile/corrupt file cannot force an unbounded allocation.
constexpr std::size_t kMaxManifestBytes = 16u * 1024u * 1024u;
constexpr int kMaxJsonDepth = 64;

PackedModelError fail(PackedModelError error, std::string* detail,
                      std::string message) {
    if (detail) *detail = std::move(message);
    return error;
}

// ---------------------------------------------------------------- SHA-256
class Sha256 {
  public:
    Sha256() { reset(); }
    void reset() {
        state_ = {0x6a09e667u, 0xbb67ae85u, 0x3c6ef372u, 0xa54ff53au,
                  0x510e527fu, 0x9b05688cu, 0x1f83d9abu, 0x5be0cd19u};
        buffered_ = 0;
        total_ = 0;
    }
    void update(const std::uint8_t* data, std::size_t size) {
        total_ += size;
        if (buffered_ == 0) {
            while (size >= sizeof(block_)) {
                transform(data);
                data += sizeof(block_);
                size -= sizeof(block_);
            }
        }
        while (size > 0) {
            const std::size_t take =
                std::min(size, sizeof(block_) - buffered_);
            std::memcpy(block_.data() + buffered_, data, take);
            buffered_ += take;
            data += take;
            size -= take;
            if (buffered_ == sizeof(block_)) {
                transform(block_.data());
                buffered_ = 0;
            }
        }
    }
    std::array<std::uint8_t, 32> finish() {
        const std::uint64_t bit_length = total_ * 8u;
        const std::uint8_t pad = 0x80u;
        update_padding(&pad, 1);
        const std::uint8_t zero = 0;
        while (buffered_ != 56) update_padding(&zero, 1);
        std::uint8_t length[8];
        for (int i = 0; i < 8; ++i)
            length[i] = static_cast<std::uint8_t>(bit_length >> (56 - 8 * i));
        update_padding(length, 8);
        std::array<std::uint8_t, 32> digest{};
        for (int i = 0; i < 8; ++i)
            for (int j = 0; j < 4; ++j)
                digest[4 * i + j] =
                    static_cast<std::uint8_t>(state_[i] >> (24 - 8 * j));
        return digest;
    }

  private:
    void update_padding(const std::uint8_t* data, std::size_t size) {
        // Like update(), but must not count toward total_.
        while (size > 0) {
            const std::size_t take =
                std::min(size, sizeof(block_) - buffered_);
            std::memcpy(block_.data() + buffered_, data, take);
            buffered_ += take;
            data += take;
            size -= take;
            if (buffered_ == sizeof(block_)) {
                transform(block_.data());
                buffered_ = 0;
            }
        }
    }
    static std::uint32_t rotr(std::uint32_t x, int n) {
        return (x >> n) | (x << (32 - n));
    }
    void transform(const std::uint8_t* block) {
        static constexpr std::uint32_t k[64] = {
            0x428a2f98u, 0x71374491u, 0xb5c0fbcfu, 0xe9b5dba5u, 0x3956c25bu,
            0x59f111f1u, 0x923f82a4u, 0xab1c5ed5u, 0xd807aa98u, 0x12835b01u,
            0x243185beu, 0x550c7dc3u, 0x72be5d74u, 0x80deb1feu, 0x9bdc06a7u,
            0xc19bf174u, 0xe49b69c1u, 0xefbe4786u, 0x0fc19dc6u, 0x240ca1ccu,
            0x2de92c6fu, 0x4a7484aau, 0x5cb0a9dcu, 0x76f988dau, 0x983e5152u,
            0xa831c66du, 0xb00327c8u, 0xbf597fc7u, 0xc6e00bf3u, 0xd5a79147u,
            0x06ca6351u, 0x14292967u, 0x27b70a85u, 0x2e1b2138u, 0x4d2c6dfcu,
            0x53380d13u, 0x650a7354u, 0x766a0abbu, 0x81c2c92eu, 0x92722c85u,
            0xa2bfe8a1u, 0xa81a664bu, 0xc24b8b70u, 0xc76c51a3u, 0xd192e819u,
            0xd6990624u, 0xf40e3585u, 0x106aa070u, 0x19a4c116u, 0x1e376c08u,
            0x2748774cu, 0x34b0bcb5u, 0x391c0cb3u, 0x4ed8aa4au, 0x5b9cca4fu,
            0x682e6ff3u, 0x748f82eeu, 0x78a5636fu, 0x84c87814u, 0x8cc70208u,
            0x90befffau, 0xa4506cebu, 0xbef9a3f7u, 0xc67178f2u};
        std::uint32_t w[64];
        for (int i = 0; i < 16; ++i)
            w[i] = (static_cast<std::uint32_t>(block[4 * i]) << 24) |
                   (static_cast<std::uint32_t>(block[4 * i + 1]) << 16) |
                   (static_cast<std::uint32_t>(block[4 * i + 2]) << 8) |
                   static_cast<std::uint32_t>(block[4 * i + 3]);
        for (int i = 16; i < 64; ++i) {
            const std::uint32_t s0 = rotr(w[i - 15], 7) ^ rotr(w[i - 15], 18) ^
                                     (w[i - 15] >> 3);
            const std::uint32_t s1 = rotr(w[i - 2], 17) ^ rotr(w[i - 2], 19) ^
                                     (w[i - 2] >> 10);
            w[i] = w[i - 16] + s0 + w[i - 7] + s1;
        }
        std::uint32_t a = state_[0], b = state_[1], c = state_[2],
                      d = state_[3], e = state_[4], f = state_[5],
                      g = state_[6], h = state_[7];
        for (int i = 0; i < 64; ++i) {
            const std::uint32_t s1 = rotr(e, 6) ^ rotr(e, 11) ^ rotr(e, 25);
            const std::uint32_t ch = (e & f) ^ (~e & g);
            const std::uint32_t t1 = h + s1 + ch + k[i] + w[i];
            const std::uint32_t s0 = rotr(a, 2) ^ rotr(a, 13) ^ rotr(a, 22);
            const std::uint32_t maj = (a & b) ^ (a & c) ^ (b & c);
            const std::uint32_t t2 = s0 + maj;
            h = g; g = f; f = e; e = d + t1;
            d = c; c = b; b = a; a = t1 + t2;
        }
        state_[0] += a; state_[1] += b; state_[2] += c; state_[3] += d;
        state_[4] += e; state_[5] += f; state_[6] += g; state_[7] += h;
    }
    std::array<std::uint32_t, 8> state_{};
    std::array<std::uint8_t, 64> block_{};
    std::size_t buffered_ = 0;
    std::uint64_t total_ = 0;
};

// ------------------------------------------------------------- strict JSON
struct Json {
    enum class Type { null, boolean, number, string, array, object };
    Type type = Type::null;
    bool boolean = false;
    std::string str;         // string value, or raw number text
    std::vector<Json> array;
    std::vector<std::pair<std::string, Json>> object;

    const Json* find(const char* key) const {
        if (type != Type::object) return nullptr;
        for (const auto& entry : object)
            if (entry.first == key) return &entry.second;
        return nullptr;
    }
};

bool valid_utf8(const std::string& s) {
    std::size_t i = 0;
    while (i < s.size()) {
        const auto c = static_cast<unsigned char>(s[i]);
        if (c < 0x80) { ++i; continue; }
        std::uint32_t cp = 0;
        std::size_t extra = 0;
        if ((c & 0xE0) == 0xC0) { cp = c & 0x1F; extra = 1; }
        else if ((c & 0xF0) == 0xE0) { cp = c & 0x0F; extra = 2; }
        else if ((c & 0xF8) == 0xF0) { cp = c & 0x07; extra = 3; }
        else return false;
        if (i + extra >= s.size()) return false;
        for (std::size_t j = 1; j <= extra; ++j) {
            const auto cc = static_cast<unsigned char>(s[i + j]);
            if ((cc & 0xC0) != 0x80) return false;
            cp = (cp << 6) | (cc & 0x3F);
        }
        const std::uint32_t minimum =
            extra == 1 ? 0x80u : extra == 2 ? 0x800u : 0x10000u;
        if (cp < minimum || cp > 0x10FFFFu ||
            (cp >= 0xD800u && cp <= 0xDFFFu))
            return false;
        i += extra + 1;
    }
    return true;
}

void append_utf8(std::string* out, std::uint32_t cp) {
    if (cp < 0x80) {
        out->push_back(static_cast<char>(cp));
    } else if (cp < 0x800) {
        out->push_back(static_cast<char>(0xC0 | (cp >> 6)));
        out->push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    } else if (cp < 0x10000) {
        out->push_back(static_cast<char>(0xE0 | (cp >> 12)));
        out->push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
        out->push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    } else {
        out->push_back(static_cast<char>(0xF0 | (cp >> 18)));
        out->push_back(static_cast<char>(0x80 | ((cp >> 12) & 0x3F)));
        out->push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
        out->push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    }
}

class JsonParser {
  public:
    explicit JsonParser(const std::string& text) : text_(text) {}
    bool parse(Json* out) {
        skip_ws();
        if (!parse_value(out, 0)) return false;
        skip_ws();
        return pos_ == text_.size();
    }

  private:
    void skip_ws() {
        while (pos_ < text_.size() &&
               (text_[pos_] == ' ' || text_[pos_] == '\t' ||
                text_[pos_] == '\n' || text_[pos_] == '\r'))
            ++pos_;
    }
    bool consume(char c) {
        if (pos_ < text_.size() && text_[pos_] == c) { ++pos_; return true; }
        return false;
    }
    bool literal(const char* word) {
        const std::size_t n = std::strlen(word);
        if (text_.compare(pos_, n, word) != 0) return false;
        pos_ += n;
        return true;
    }
    bool parse_value(Json* out, int depth) {
        if (depth > kMaxJsonDepth || pos_ >= text_.size()) return false;
        switch (text_[pos_]) {
            case '{': return parse_object(out, depth);
            case '[': return parse_array(out, depth);
            case '"':
                out->type = Json::Type::string;
                return parse_string(&out->str);
            case 't':
                if (!literal("true")) return false;
                out->type = Json::Type::boolean; out->boolean = true;
                return true;
            case 'f':
                if (!literal("false")) return false;
                out->type = Json::Type::boolean; out->boolean = false;
                return true;
            case 'n':
                if (!literal("null")) return false;
                out->type = Json::Type::null;
                return true;
            default: return parse_number(out);
        }
    }
    bool parse_object(Json* out, int depth) {
        ++pos_;  // {
        out->type = Json::Type::object;
        skip_ws();
        if (consume('}')) return true;
        while (true) {
            skip_ws();
            std::string key;
            if (pos_ >= text_.size() || text_[pos_] != '"' ||
                !parse_string(&key))
                return false;
            for (const auto& entry : out->object)
                if (entry.first == key) return false;  // duplicate key
            skip_ws();
            if (!consume(':')) return false;
            skip_ws();
            Json value;
            if (!parse_value(&value, depth + 1)) return false;
            out->object.emplace_back(std::move(key), std::move(value));
            skip_ws();
            if (consume('}')) return true;
            if (!consume(',')) return false;
        }
    }
    bool parse_array(Json* out, int depth) {
        ++pos_;  // [
        out->type = Json::Type::array;
        skip_ws();
        if (consume(']')) return true;
        while (true) {
            skip_ws();
            Json value;
            if (!parse_value(&value, depth + 1)) return false;
            out->array.push_back(std::move(value));
            skip_ws();
            if (consume(']')) return true;
            if (!consume(',')) return false;
        }
    }
    bool parse_hex4(std::uint32_t* out) {
        if (pos_ + 4 > text_.size()) return false;
        std::uint32_t value = 0;
        for (int i = 0; i < 4; ++i) {
            const char c = text_[pos_++];
            value <<= 4;
            if (c >= '0' && c <= '9') value |= static_cast<std::uint32_t>(c - '0');
            else if (c >= 'a' && c <= 'f') value |= static_cast<std::uint32_t>(c - 'a' + 10);
            else if (c >= 'A' && c <= 'F') value |= static_cast<std::uint32_t>(c - 'A' + 10);
            else return false;
        }
        *out = value;
        return true;
    }
    bool parse_string(std::string* out) {
        if (!consume('"')) return false;
        out->clear();
        while (true) {
            if (pos_ >= text_.size()) return false;
            const auto c = static_cast<unsigned char>(text_[pos_++]);
            if (c == '"') return true;
            if (c < 0x20) return false;  // unescaped control character
            if (c != '\\') { out->push_back(static_cast<char>(c)); continue; }
            if (pos_ >= text_.size()) return false;
            switch (text_[pos_++]) {
                case '"': out->push_back('"'); break;
                case '\\': out->push_back('\\'); break;
                case '/': out->push_back('/'); break;
                case 'b': out->push_back('\b'); break;
                case 'f': out->push_back('\f'); break;
                case 'n': out->push_back('\n'); break;
                case 'r': out->push_back('\r'); break;
                case 't': out->push_back('\t'); break;
                case 'u': {
                    std::uint32_t cp = 0;
                    if (!parse_hex4(&cp)) return false;
                    if (cp >= 0xD800 && cp <= 0xDBFF) {
                        if (pos_ + 2 > text_.size() || text_[pos_] != '\\' ||
                            text_[pos_ + 1] != 'u')
                            return false;  // lone high surrogate
                        pos_ += 2;
                        std::uint32_t low = 0;
                        if (!parse_hex4(&low) || low < 0xDC00 ||
                            low > 0xDFFF)
                            return false;
                        cp = 0x10000 + ((cp - 0xD800) << 10) + (low - 0xDC00);
                    } else if (cp >= 0xDC00 && cp <= 0xDFFF) {
                        return false;  // lone low surrogate
                    }
                    append_utf8(out, cp);
                    break;
                }
                default: return false;
            }
        }
    }
    bool parse_number(Json* out) {
        const std::size_t start = pos_;
        consume('-');
        if (pos_ >= text_.size()) return false;
        if (text_[pos_] == '0') {
            ++pos_;
        } else if (text_[pos_] >= '1' && text_[pos_] <= '9') {
            while (pos_ < text_.size() && text_[pos_] >= '0' &&
                   text_[pos_] <= '9')
                ++pos_;
        } else {
            return false;
        }
        if (pos_ < text_.size() && text_[pos_] == '.') {
            ++pos_;
            if (pos_ >= text_.size() || text_[pos_] < '0' ||
                text_[pos_] > '9')
                return false;
            while (pos_ < text_.size() && text_[pos_] >= '0' &&
                   text_[pos_] <= '9')
                ++pos_;
        }
        if (pos_ < text_.size() &&
            (text_[pos_] == 'e' || text_[pos_] == 'E')) {
            ++pos_;
            if (pos_ < text_.size() &&
                (text_[pos_] == '+' || text_[pos_] == '-'))
                ++pos_;
            if (pos_ >= text_.size() || text_[pos_] < '0' ||
                text_[pos_] > '9')
                return false;
            while (pos_ < text_.size() && text_[pos_] >= '0' &&
                   text_[pos_] <= '9')
                ++pos_;
        }
        out->type = Json::Type::number;
        out->str = text_.substr(start, pos_ - start);
        return true;
    }
    const std::string& text_;
    std::size_t pos_ = 0;
};

// Python integer(): JSON int (not bool, not float), >= minimum.
bool json_integer(const Json* value, std::uint64_t minimum,
                  std::uint64_t* out) {
    if (!value || value->type != Json::Type::number) return false;
    const std::string& raw = value->str;
    std::size_t i = 0;
    bool negative = false;
    if (i < raw.size() && raw[i] == '-') { negative = true; ++i; }
    if (i >= raw.size()) return false;
    std::uint64_t magnitude = 0;
    for (; i < raw.size(); ++i) {
        const char c = raw[i];
        if (c < '0' || c > '9') return false;  // fraction/exponent
        const auto digit = static_cast<std::uint64_t>(c - '0');
        if (magnitude > (UINT64_MAX - digit) / 10) return false;
        magnitude = magnitude * 10 + digit;
    }
    if (negative && magnitude != 0) return false;
    if (magnitude < minimum) return false;
    *out = magnitude;
    return true;
}

bool json_string(const Json* value, std::string* out) {
    if (!value || value->type != Json::Type::string) return false;
    *out = value->str;
    return true;
}

bool read_small_file(const fs::path& path, std::string* out) {
    std::error_code ec;
    const auto size = fs::file_size(path, ec);
    if (ec || size > kMaxManifestBytes) return false;
    std::ifstream in(path, std::ios::binary);
    if (!in) return false;
    out->assign(static_cast<std::size_t>(size), '\0');
    if (size > 0 &&
        !in.read(out->data(), static_cast<std::streamsize>(size)))
        return false;
    return in.peek() == std::char_traits<char>::eof();
}

bool is_sha256_hex(const std::string& s) {
    if (s.size() != 64) return false;
    for (const char c : s)
        if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f')))
            return false;
    return true;
}

// block<digits>.layer<digits>.<parameter>, ASCII only (Python's \d also
// matches Unicode digits; the real manifest is ASCII).
bool parse_tensor_name(const std::string& name, std::uint64_t* block,
                       std::uint64_t* layer, std::string* parameter) {
    auto digits = [&name](std::size_t* pos, std::uint64_t* value) {
        const std::size_t start = *pos;
        std::uint64_t v = 0;
        while (*pos < name.size() && name[*pos] >= '0' &&
               name[*pos] <= '9') {
            const auto digit = static_cast<std::uint64_t>(name[*pos] - '0');
            if (v > (UINT64_MAX - digit) / 10) return false;
            v = v * 10 + digit;
            ++*pos;
        }
        if (*pos == start) return false;
        *value = v;
        return true;
    };
    std::size_t pos = 0;
    if (name.compare(pos, 5, "block") != 0) return false;
    pos += 5;
    if (!digits(&pos, block)) return false;
    if (name.compare(pos, 6, ".layer") != 0) return false;
    pos += 6;
    if (!digits(&pos, layer)) return false;
    if (pos >= name.size() || name[pos] != '.') return false;
    ++pos;
    if (pos >= name.size()) return false;
    for (std::size_t i = pos; i < name.size(); ++i) {
        const char c = name[i];
        if (!((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
              (c >= '0' && c <= '9') || c == '_'))
            return false;
    }
    *parameter = name.substr(pos);
    return true;
}

bool path_within(const fs::path& base, const fs::path& path) {
    const std::string b = base.string();
    const std::string p = path.string();
    if (p == b) return true;
    return p.size() > b.size() && p.compare(0, b.size(), b) == 0 &&
           p[b.size()] == '/';
}

}  // namespace

const char* packed_model_error_string(PackedModelError error) noexcept {
    switch (error) {
        case PackedModelError::none: return "none";
        case PackedModelError::null_argument: return "null argument";
        case PackedModelError::manifest_unreadable:
            return "manifest unreadable";
        case PackedModelError::manifest_parse: return "manifest parse error";
        case PackedModelError::format_mismatch: return "format mismatch";
        case PackedModelError::invalid_totals: return "invalid totals";
        case PackedModelError::block_count_mismatch:
            return "block count mismatch";
        case PackedModelError::tensor_count_mismatch:
            return "tensor count mismatch";
        case PackedModelError::invalid_stages: return "invalid stages";
        case PackedModelError::duplicate_stage: return "duplicate stage";
        case PackedModelError::unsafe_stage_path: return "unsafe stage path";
        case PackedModelError::stage_missing_or_symlink:
            return "stage file missing or symlink";
        case PackedModelError::invalid_stage_size:
            return "invalid stage size";
        case PackedModelError::invalid_sha256: return "invalid SHA-256";
        case PackedModelError::stage_size_mismatch:
            return "stage size mismatch";
        case PackedModelError::sha256_mismatch: return "SHA-256 mismatch";
        case PackedModelError::invalid_tensors: return "invalid tensors";
        case PackedModelError::invalid_tensor_name:
            return "invalid tensor name";
        case PackedModelError::duplicate_tensor: return "duplicate tensor";
        case PackedModelError::tensor_metadata_mismatch:
            return "tensor metadata mismatch";
        case PackedModelError::unknown_stage: return "unknown stage";
        case PackedModelError::slice_out_of_bounds:
            return "tensor slice exceeds stage";
        case PackedModelError::missing_block: return "missing block";
        case PackedModelError::overlapping_slice:
            return "overlapping tensor slice";
        case PackedModelError::unreferenced_bytes:
            return "unreferenced stage bytes";
        case PackedModelError::inventory_unreadable:
            return "inventory unreadable";
        case PackedModelError::inventory_parse:
            return "inventory parse error";
        case PackedModelError::inventory_mismatch:
            return "inventory mismatch";
        case PackedModelError::reference_layout_mismatch:
            return "reference layout mismatch";
        case PackedModelError::audited_export_mismatch:
            return "not the audited DLSS-NR export";
        case PackedModelError::io_error: return "I/O error";
    }
    return "unknown";
}

std::string packed_model_sha256_hex(const std::uint8_t* data,
                                    std::size_t size) {
    Sha256 hash;
    if (data && size > 0) hash.update(data, size);
    const auto digest = hash.finish();
    static constexpr char kHex[] = "0123456789abcdef";
    std::string out;
    out.reserve(64);
    for (const std::uint8_t byte : digest) {
        out.push_back(kHex[byte >> 4]);
        out.push_back(kHex[byte & 0x0F]);
    }
    return out;
}

const PackedTensor* PackedModel::find_tensor(
    const std::string& name) const noexcept {
    for (const PackedTensor& tensor : tensors)
        if (tensor.name == name) return &tensor;
    return nullptr;
}

const std::uint8_t* PackedModel::tensor_data(
    const PackedTensor& tensor, std::size_t* out_size) const noexcept {
    for (const PackedStage& stage : stages) {
        if (stage.id != tensor.stage) continue;
        if (tensor.stage_offset > stage.data.size() ||
            tensor.byte_length > stage.data.size() - tensor.stage_offset)
            return nullptr;
        if (out_size)
            *out_size = static_cast<std::size_t>(tensor.byte_length);
        return stage.data.data() +
               static_cast<std::size_t>(tensor.stage_offset);
    }
    return nullptr;
}

// Ported from validate_model_manifest.py:reference_layout_sizes().
std::vector<std::pair<std::string, std::uint64_t>>
packed_reference_layout_sizes() {
    auto align_up = [](std::uint64_t v, std::uint64_t a) {
        return (v + a - 1) / a * a;
    };
    auto weights_end = [](std::uint64_t c) {
        const bool expert = c >= 64;
        const std::uint64_t count = expert ? c / 32 : 0;
        const std::uint64_t expand = expert ? count * c * 128 : c * 128;
        return expand + (expert ? count * 128 * 32 + count * 32 * c
                                : 128 * c);
    };
    auto fused_end = [&](std::uint64_t c) {
        const std::uint64_t heads = c / 32;
        const std::uint64_t ffn_skip = weights_end(c) + 16;
        const std::uint64_t qkv = ffn_skip + c * 2 + 16;
        const std::uint64_t relative = qkv + 3 * c * c;
        const std::uint64_t scale = relative + heads * 8192;
        const std::uint64_t projection =
            scale + align_up(heads * 4, 16);
        const std::uint64_t attention_skip = projection + c * c;
        return attention_skip + c * 2;
    };
    auto upsample_size = [&](std::uint64_t input_channels, std::uint64_t c) {
        const std::uint64_t heads = c / 32;
        const std::uint64_t narrow_padding = c == 32 ? 16 : 0;
        const std::uint64_t ffn_skip =
            weights_end(c) + input_channels * c + narrow_padding;
        const std::uint64_t transition_scale =
            ffn_skip + c * 2 + narrow_padding;
        const std::uint64_t qkv = transition_scale + c * 2;
        const std::uint64_t relative = qkv + 3 * c * c;
        const std::uint64_t scale = relative + heads * 8192;
        const std::uint64_t projection =
            scale + align_up(heads * 4, 16);
        const std::uint64_t attention_skip = projection + c * c;
        return attention_skip + c * 2 + 16;
    };

    std::map<std::string, std::uint64_t> sizes;
    auto name = [](int block, int layer, const char* parameter) {
        return "block" + std::to_string(block) + ".layer" +
               std::to_string(layer) + "." + parameter;
    };
    sizes[name(0, 0, "layer")] = 21696;
    for (int b = 1; b <= 4; ++b)
        sizes[name(b, 0, "layer")] =
            fused_end(32) + 16 + (b == 4 ? 32 * 64 : 0);
    for (int b = 5; b <= 8; ++b)
        sizes[name(b, 0, "layer")] =
            fused_end(64) + (b == 8 ? 64 * 128 : 16);
    for (int b = 9; b <= 14; ++b)
        sizes[name(b, 0, "layer")] =
            fused_end(128) + (b == 14 ? 128 * 256 : 16);
    for (int b = 15; b <= 22; ++b)
        sizes[name(b, 0, "layer")] =
            fused_end(256) + (b == 22 ? 256 * 512 : 16);
    const std::uint64_t split_sizes[4] = {524288, 263168, 917568, 263168};
    for (int b = 23; b <= 30; ++b)
        for (int layer = 0; layer < 4; ++layer)
            sizes[name(b, layer, "layer")] = split_sizes[layer];
    for (int b = 40; b <= 47; ++b)
        for (int layer = 0; layer < 4; ++layer)
            sizes[name(b, layer, "layer")] = split_sizes[layer];
    sizes[name(30, 4, "layer")] = 512 * 1024 + 16;
    const std::uint64_t vit_sizes[5] = {1024 * 4096 + 16,
                                        1024 * 4096 + 2048,
                                        3 * 1024 * 1024 + 32 * 4, 2,
                                        1024 * 1024 + 2048};
    for (int b = 31; b <= 38; ++b)
        for (int layer = 0; layer < 5; ++layer)
            sizes[name(b, layer, "layer")] = vit_sizes[layer];
    sizes[name(39, 0, "layer")] = 1024 * 512 + 512 * 2;
    const struct {
        std::uint64_t channels;
        int first, last;
    } upsample_ranges[4] = {{256, 48, 55}, {128, 56, 61},
                            {64, 62, 65}, {32, 66, 69}};
    for (const auto& range : upsample_ranges)
        for (int b = range.first; b <= range.last; ++b)
            sizes[name(b, 0, "layer")] =
                b == range.first
                    ? upsample_size(range.channels * 2, range.channels)
                    : fused_end(range.channels) + 16;
    sizes[name(70, 0, "layer")] = 21808;
    sizes[name(70, 0, "blend_scale")] = 2;
    return {sizes.begin(), sizes.end()};
}

PackedModelOptions audited_dlssnr_packed_model_options() {
    PackedModelOptions options;
    options.has_expected_blocks = true;
    options.expected_blocks = kAuditedDlssnrBlockCount;
    options.has_expected_tensors = true;
    options.expected_tensors = kAuditedDlssnrTensorCount;
    options.require_full_coverage = true;
    options.check_reference_layout = true;
    options.require_audited_dlssnr_export = true;
    return options;
}

PackedModelError load_packed_model(const char* manifest_path,
                                   const PackedModelOptions& requested,
                                   PackedModel* out,
                                   std::string* error_detail) {
    // The audited profile implies every stricter check; a caller
    // cannot weaken it by clearing the other fields.
    PackedModelOptions options = requested;
    if (options.require_audited_dlssnr_export) {
        const char* inventory_path = options.inventory_path;
        options = audited_dlssnr_packed_model_options();
        options.inventory_path = inventory_path;
    }
    if (!manifest_path || !*manifest_path || !out)
        return fail(PackedModelError::null_argument, error_detail,
                    "manifest_path/out must be non-null");
    *out = PackedModel{};
    if (error_detail) error_detail->clear();

    const fs::path manifest_fs(manifest_path);
    std::string text;
    if (!read_small_file(manifest_fs, &text))
        return fail(PackedModelError::manifest_unreadable, error_detail,
                    std::string("cannot read manifest: ") + manifest_path);
    if (!valid_utf8(text))
        return fail(PackedModelError::manifest_parse, error_detail,
                    "manifest is not valid UTF-8");
    Json manifest;
    if (!JsonParser(text).parse(&manifest) ||
        manifest.type != Json::Type::object)
        return fail(PackedModelError::manifest_parse, error_detail,
                    "manifest is not a strict JSON object");

    std::string format;
    if (!json_string(manifest.find("format"), &format) ||
        format != kPackedModelFormat)
        return fail(PackedModelError::format_mismatch, error_detail,
                    std::string("manifest format must be ") +
                        kPackedModelFormat);

    const Json* totals = manifest.find("totals");
    std::uint64_t block_count = 0;
    if (!totals || totals->type != Json::Type::object ||
        !json_integer(totals->find("blockCount"), 1, &block_count))
        return fail(PackedModelError::invalid_totals, error_detail,
                    "totals.blockCount must be an integer >= 1");
    if (options.has_expected_blocks &&
        block_count != options.expected_blocks)
        return fail(PackedModelError::block_count_mismatch, error_detail,
                    "blockCount != expected");

    std::error_code ec;
    fs::path root = manifest_fs.parent_path();
    if (root.empty()) root = ".";
    root = fs::canonical(root, ec);
    if (ec)
        return fail(PackedModelError::manifest_unreadable, error_detail,
                    "cannot resolve manifest directory");
    const fs::path model_base = fs::weakly_canonical(root / "model", ec);
    if (ec)
        return fail(PackedModelError::io_error, error_detail,
                    "cannot resolve model directory");

    const Json* stages = manifest.find("stages");
    if (!stages || stages->type != Json::Type::array ||
        stages->array.empty())
        return fail(PackedModelError::invalid_stages, error_detail,
                    "stages must be a non-empty array");

    PackedModel model;
    model.block_count = block_count;
    std::map<std::string, std::size_t> stage_index;
    for (const Json& entry : stages->array) {
        if (entry.type != Json::Type::object)
            return fail(PackedModelError::invalid_stages, error_detail,
                        "stage entry must be an object");
        PackedStage stage;
        if (!json_string(entry.find("id"), &stage.id) || stage.id.empty())
            return fail(PackedModelError::invalid_stages, error_detail,
                        "invalid stage id");
        if (stage_index.count(stage.id))
            return fail(PackedModelError::duplicate_stage, error_detail,
                        "duplicate stage id: " + stage.id);
        if (!json_string(entry.find("file"), &stage.file) ||
            stage.file.empty())
            return fail(PackedModelError::unsafe_stage_path, error_detail,
                        stage.id + ": missing file path");
        const std::string& rel = stage.file;
        bool unsafe = rel.front() == '/' ||
                      rel.find('\\') != std::string::npos ||
                      rel.find(':') != std::string::npos ||
                      rel.find('\0') != std::string::npos;
        fs::path stage_path = root / "model";
        std::size_t begin = 0;
        while (!unsafe && begin <= rel.size()) {
            const std::size_t slash = rel.find('/', begin);
            const std::string part = rel.substr(
                begin, slash == std::string::npos ? slash : slash - begin);
            if (part.empty() || part == "." || part == "..")
                unsafe = true;
            else
                stage_path /= part;
            if (slash == std::string::npos) break;
            begin = slash + 1;
        }
        if (unsafe)
            return fail(PackedModelError::unsafe_stage_path, error_detail,
                        stage.id + ": unsafe stage path " + rel);
        const fs::path resolved = fs::weakly_canonical(stage_path, ec);
        if (ec || !path_within(model_base, resolved) ||
            resolved == model_base)
            return fail(PackedModelError::unsafe_stage_path, error_detail,
                        stage.id + ": path escapes model directory");
        if (fs::is_symlink(stage_path, ec) || ec ||
            !fs::is_regular_file(stage_path, ec) || ec)
            return fail(PackedModelError::stage_missing_or_symlink,
                        error_detail,
                        stage.id + ": stage file missing or symlink");
        if (!json_integer(entry.find("packedByteLength"), 1,
                          &stage.packed_byte_length) ||
            stage.packed_byte_length >
                static_cast<std::uint64_t>(SIZE_MAX))
            return fail(PackedModelError::invalid_stage_size, error_detail,
                        stage.id +
                            ".packedByteLength must be an integer >= 1");
        if (!json_string(entry.find("sha256"), &stage.sha256) ||
            !is_sha256_hex(stage.sha256))
            return fail(PackedModelError::invalid_sha256, error_detail,
                        stage.id + ": invalid SHA-256");
        if (options.require_audited_dlssnr_export &&
            (stages->array.size() != 1 ||
             stage.packed_byte_length != kAuditedDlssnrStageBytes ||
             stage.sha256 != kAuditedDlssnrStageSha256))
            return fail(
                PackedModelError::audited_export_mismatch, error_detail,
                stage.id +
                    ": audited export is one stage of " +
                    std::to_string(kAuditedDlssnrStageBytes) +
                    " bytes with SHA-256 " + kAuditedDlssnrStageSha256 +
                    " (models/test/weights.bin, " +
                    std::to_string(kKnownWeightsBinBytes) +
                    " bytes, is the source resource, not this stage)");
        const auto file_size = fs::file_size(stage_path, ec);
        if (ec || file_size != stage.packed_byte_length)
            return fail(PackedModelError::stage_size_mismatch, error_detail,
                        stage.id + ": stage size mismatch");
        std::ifstream in(stage_path, std::ios::binary);
        if (!in)
            return fail(PackedModelError::io_error, error_detail,
                        stage.id + ": cannot open stage file");
        stage.data.resize(
            static_cast<std::size_t>(stage.packed_byte_length));
        if (!in.read(reinterpret_cast<char*>(stage.data.data()),
                     static_cast<std::streamsize>(stage.data.size())) ||
            in.peek() != std::char_traits<char>::eof())
            return fail(PackedModelError::stage_size_mismatch, error_detail,
                        stage.id + ": stage changed size while reading");
        const std::string actual =
            packed_model_sha256_hex(stage.data.data(), stage.data.size());
        if (actual != stage.sha256)
            return fail(PackedModelError::sha256_mismatch, error_detail,
                        stage.id + ": SHA-256 mismatch (" + actual + ")");
        stage_index[stage.id] = model.stages.size();
        model.stages.push_back(std::move(stage));
    }

    const Json* tensors = manifest.find("tensors");
    if (!tensors || tensors->type != Json::Type::array ||
        tensors->array.empty())
        return fail(PackedModelError::invalid_tensors, error_detail,
                    "tensors must be a non-empty array");
    if (options.has_expected_tensors &&
        tensors->array.size() != options.expected_tensors)
        return fail(PackedModelError::tensor_count_mismatch, error_detail,
                    "tensor count != expected");

    std::set<std::string> seen_names;
    std::set<std::uint64_t> present_blocks;
    std::vector<std::vector<std::pair<std::uint64_t, std::uint64_t>>> spans(
        model.stages.size());
    for (const Json& entry : tensors->array) {
        if (entry.type != Json::Type::object)
            return fail(PackedModelError::invalid_tensors, error_detail,
                        "tensor entry must be an object");
        PackedTensor tensor;
        std::uint64_t name_block = 0, name_layer = 0;
        std::string name_parameter;
        if (!json_string(entry.find("name"), &tensor.name) ||
            !parse_tensor_name(tensor.name, &name_block, &name_layer,
                               &name_parameter))
            return fail(PackedModelError::invalid_tensor_name, error_detail,
                        "invalid tensor name: " + tensor.name);
        if (!seen_names.insert(tensor.name).second)
            return fail(PackedModelError::duplicate_tensor, error_detail,
                        "duplicate tensor " + tensor.name);
        if (!json_integer(entry.find("block"), 0, &tensor.block) ||
            !json_integer(entry.find("layer"), 0, &tensor.layer) ||
            tensor.block >= block_count || tensor.block != name_block ||
            tensor.layer != name_layer ||
            !json_string(entry.find("parameter"), &tensor.parameter) ||
            tensor.parameter != name_parameter)
            return fail(PackedModelError::tensor_metadata_mismatch,
                        error_detail,
                        tensor.name + ": block/layer/parameter mismatch");
        if (!json_string(entry.find("stage"), &tensor.stage) ||
            !stage_index.count(tensor.stage))
            return fail(PackedModelError::unknown_stage, error_detail,
                        tensor.name + ": unknown stage " + tensor.stage);
        const PackedStage& stage = model.stages[stage_index[tensor.stage]];
        if (!json_integer(entry.find("stageOffset"), 0,
                          &tensor.stage_offset) ||
            !json_integer(entry.find("byteLength"), 1,
                          &tensor.byte_length) ||
            tensor.stage_offset > stage.packed_byte_length ||
            tensor.byte_length >
                stage.packed_byte_length - tensor.stage_offset)
            return fail(PackedModelError::slice_out_of_bounds, error_detail,
                        tensor.name + ": tensor slice exceeds stage");
        spans[stage_index[tensor.stage]].emplace_back(
            tensor.stage_offset, tensor.stage_offset + tensor.byte_length);
        present_blocks.insert(tensor.block);
        model.tensor_payload_bytes += tensor.byte_length;
        model.tensors.push_back(std::move(tensor));
    }

    // Every block in [0, block_count) must be present; present_blocks is
    // a subset of that range, so equal cardinality proves coverage
    // without allocating block_count entries.
    if (present_blocks.size() != block_count)
        return fail(PackedModelError::missing_block, error_detail,
                    "manifest is missing tensor records for some blocks");

    for (std::size_t i = 0; i < model.stages.size(); ++i) {
        auto& stage_spans = spans[i];
        std::sort(stage_spans.begin(), stage_spans.end());
        std::uint64_t end = 0, gaps = 0;
        for (const auto& span : stage_spans) {
            if (span.first < end)
                return fail(PackedModelError::overlapping_slice,
                            error_detail,
                            model.stages[i].id +
                                ": overlapping tensor slice");
            gaps += span.first - end;
            end = span.second;
        }
        gaps += model.stages[i].packed_byte_length - end;
        model.stages[i].unreferenced_bytes = gaps;
        if (options.require_full_coverage && gaps != 0)
            return fail(PackedModelError::unreferenced_bytes, error_detail,
                        model.stages[i].id + ": " + std::to_string(gaps) +
                            " unreferenced stage bytes");
    }

    std::map<std::string, std::uint64_t> actual_sizes;
    for (const PackedTensor& tensor : model.tensors)
        actual_sizes[tensor.name] = tensor.byte_length;

    if (options.inventory_path) {
        std::string inventory_text;
        if (!read_small_file(fs::path(options.inventory_path),
                             &inventory_text))
            return fail(PackedModelError::inventory_unreadable,
                        error_detail, "cannot read inventory");
        Json inventory;
        if (!valid_utf8(inventory_text) ||
            !JsonParser(inventory_text).parse(&inventory) ||
            inventory.type != Json::Type::object)
            return fail(PackedModelError::inventory_parse, error_detail,
                        "inventory is not a strict JSON object");
        const Json* records = inventory.find("records");
        if (!records || records->type != Json::Type::array)
            return fail(PackedModelError::inventory_parse, error_detail,
                        "inventory.records must be an array");
        std::map<std::string, std::uint64_t> expected;
        for (const Json& record : records->array) {
            std::string name;
            std::uint64_t payload = 0;
            if (record.type != Json::Type::object ||
                !json_string(record.find("name"), &name) ||
                !json_integer(record.find("payload_bytes"), 1, &payload) ||
                !expected.emplace(name, payload).second)
                return fail(PackedModelError::inventory_parse, error_detail,
                            "malformed/duplicate inventory record");
        }
        if (expected != actual_sizes)
            return fail(PackedModelError::inventory_mismatch, error_detail,
                        "manifest tensor names/byte lengths differ from "
                        "source inventory");
        model.inventory_compared = true;
    }

    if (options.check_reference_layout) {
        const auto reference = packed_reference_layout_sizes();
        const std::map<std::string, std::uint64_t> expected(
            reference.begin(), reference.end());
        if (expected != actual_sizes)
            return fail(PackedModelError::reference_layout_mismatch,
                        error_detail, "reference layout mismatch");
        model.reference_layout_checked = true;
        // ViT layer3 records are present but unread by the reference
        // graph (validate_model_manifest.py:reference_consumed_names).
        for (const auto& entry : expected) {
            bool unread = false;
            for (int b = 31; b <= 38 && !unread; ++b)
                unread = entry.first == "block" + std::to_string(b) +
                                            ".layer3.layer";
            if (unread)
                model.reference_unread_names.push_back(entry.first);
            else
                ++model.reference_consumed_records;
        }
    }

    model.audited_export_verified =
        options.require_audited_dlssnr_export;
    *out = std::move(model);
    return PackedModelError::none;
}

bool packed_model_verify_audited_export(const PackedModel& model) {
    if (!model.audited_export_verified ||
        model.block_count != kAuditedDlssnrBlockCount ||
        model.tensors.size() != kAuditedDlssnrTensorCount ||
        model.stages.size() != 1 ||
        model.tensor_payload_bytes != kAuditedDlssnrStageBytes ||
        !model.reference_layout_checked ||
        model.reference_consumed_records != 145 ||
        model.reference_unread_names.size() != 8)
        return false;
    const PackedStage& stage = model.stages.front();
    if (stage.packed_byte_length != kAuditedDlssnrStageBytes ||
        stage.data.size() != kAuditedDlssnrStageBytes ||
        stage.unreferenced_bytes != 0 ||
        stage.sha256 != kAuditedDlssnrStageSha256)
        return false;
    return packed_model_sha256_hex(stage.data.data(),
                                   stage.data.size()) ==
           kAuditedDlssnrStageSha256;
}

}  // namespace pne::gcn8
