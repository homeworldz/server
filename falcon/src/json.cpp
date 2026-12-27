#include "json.h"

#include <cstdint>
#include <cstdlib>
#include <string_view>
#include <utility>

#include "homeworldz/script/library.h"
#include "text.h"

namespace homeworldz::script::json {
namespace {

const std::string kInvalid = "\xEF\xB7\x90";
const std::string kObject = "\xEF\xB7\x91";
const std::string kArray = "\xEF\xB7\x92";
const std::string kNumber = "\xEF\xB7\x93";
const std::string kString = "\xEF\xB7\x94";
const std::string kNull = "\xEF\xB7\x95";
const std::string kTrue = "\xEF\xB7\x96";
const std::string kFalse = "\xEF\xB7\x97";
const std::string kDelete = "\xEF\xB7\x98";
constexpr std::int32_t kAppend = -1;
// How deep arrays and objects may nest in text that is read.
constexpr int kMaxDepth = 100;

enum class Kind { Null, True, False, Number, String, Array, Object };

struct Node {
    Kind kind = Kind::Null;
    std::string text; // a number as it was written, or a string's characters
    std::vector<Node> items;
    std::vector<std::pair<std::string, Node>> members; // in the order written
};

// A reader of one JSON text. Each read_ function leaves `at_` after what it
// read and answers whether it was well formed.
class Reader {
public:
    explicit Reader(std::string_view source) : source_(source) {}

    bool read_document(Node& out) {
        skip_space();
        if (!read_value(out, 0)) return false;
        skip_space();
        return at_ == source_.size();
    }

private:
    bool more() const { return at_ < source_.size(); }
    char here() const { return source_[at_]; }

    void skip_space() {
        while (more() && (here() == ' ' || here() == '\t' || here() == '\n' || here() == '\r')) ++at_;
    }

    bool take(std::string_view word) {
        if (source_.substr(at_, word.size()) != word) return false;
        at_ += word.size();
        return true;
    }

    bool read_hex4(std::uint32_t& out) {
        if (at_ + 4 > source_.size()) return false;
        std::uint32_t value = 0;
        for (int i = 0; i < 4; ++i) {
            const char c = source_[at_ + static_cast<std::size_t>(i)];
            const int digit = c >= '0' && c <= '9'   ? c - '0'
                              : c >= 'a' && c <= 'f' ? c - 'a' + 10
                              : c >= 'A' && c <= 'F' ? c - 'A' + 10
                                                     : -1;
            if (digit < 0) return false;
            value = (value << 4) | static_cast<std::uint32_t>(digit);
        }
        at_ += 4;
        out = value;
        return true;
    }

    bool read_string(std::string& out) {
        if (!more() || here() != '"') return false;
        ++at_;
        while (more()) {
            const char c = source_[at_++];
            if (c == '"') return true;
            if (static_cast<unsigned char>(c) < 0x20) return false;
            if (c != '\\') {
                out.push_back(c);
                continue;
            }
            if (!more()) return false;
            switch (source_[at_++]) {
            case '"': out.push_back('"'); break;
            case '\\': out.push_back('\\'); break;
            case '/': out.push_back('/'); break;
            case 'b': out.push_back('\b'); break;
            case 'f': out.push_back('\f'); break;
            case 'n': out.push_back('\n'); break;
            case 'r': out.push_back('\r'); break;
            case 't': out.push_back('\t'); break;
            case 'u': {
                std::uint32_t code = 0;
                if (!read_hex4(code)) return false;
                // Two \u escapes that are a surrogate pair make one character.
                if (code >= 0xD800 && code <= 0xDBFF && source_.substr(at_, 2) == "\\u") {
                    const std::size_t back = at_;
                    at_ += 2;
                    std::uint32_t low = 0;
                    if (read_hex4(low) && low >= 0xDC00 && low <= 0xDFFF) {
                        code = 0x10000 + ((code - 0xD800) << 10) + (low - 0xDC00);
                    } else {
                        at_ = back;
                    }
                }
                text::append(out, static_cast<char32_t>(code));
                break;
            }
            default:
                return false;
            }
        }
        return false;
    }

    bool digits() {
        const std::size_t start = at_;
        while (more() && here() >= '0' && here() <= '9') ++at_;
        return at_ > start;
    }

    bool read_number(std::string& out) {
        const std::size_t start = at_;
        if (more() && here() == '-') ++at_;
        if (more() && here() == '0') {
            ++at_;
        } else if (!digits()) {
            return false;
        }
        if (more() && here() == '.') {
            ++at_;
            if (!digits()) return false;
        }
        if (more() && (here() == 'e' || here() == 'E')) {
            ++at_;
            if (more() && (here() == '+' || here() == '-')) ++at_;
            if (!digits()) return false;
        }
        out.assign(source_.substr(start, at_ - start));
        return true;
    }

    bool read_value(Node& out, int depth) {
        if (!more() || depth > kMaxDepth) return false;
        const char c = here();
        if (c == '{') {
            ++at_;
            out.kind = Kind::Object;
            skip_space();
            if (more() && here() == '}') {
                ++at_;
                return true;
            }
            for (;;) {
                skip_space();
                std::string name;
                if (!read_string(name)) return false;
                skip_space();
                if (!more() || here() != ':') return false;
                ++at_;
                skip_space();
                Node member;
                if (!read_value(member, depth + 1)) return false;
                out.members.emplace_back(std::move(name), std::move(member));
                skip_space();
                if (more() && here() == ',') {
                    ++at_;
                    continue;
                }
                if (more() && here() == '}') {
                    ++at_;
                    return true;
                }
                return false;
            }
        }
        if (c == '[') {
            ++at_;
            out.kind = Kind::Array;
            skip_space();
            if (more() && here() == ']') {
                ++at_;
                return true;
            }
            for (;;) {
                skip_space();
                Node item;
                if (!read_value(item, depth + 1)) return false;
                out.items.push_back(std::move(item));
                skip_space();
                if (more() && here() == ',') {
                    ++at_;
                    continue;
                }
                if (more() && here() == ']') {
                    ++at_;
                    return true;
                }
                return false;
            }
        }
        if (c == '"') {
            out.kind = Kind::String;
            return read_string(out.text);
        }
        if (take("true")) {
            out.kind = Kind::True;
            return true;
        }
        if (take("false")) {
            out.kind = Kind::False;
            return true;
        }
        if (take("null")) {
            out.kind = Kind::Null;
            return true;
        }
        out.kind = Kind::Number;
        return read_number(out.text);
    }

    std::string_view source_;
    std::size_t at_ = 0;
};

bool parse(std::string_view source, Node& out) { return Reader(source).read_document(out); }

void write_string(const std::string& s, std::string& out) {
    static const char digits[] = "0123456789abcdef";
    out.push_back('"');
    for (const char c : s) {
        switch (c) {
        case '"': out += "\\\""; break;
        case '\\': out += "\\\\"; break;
        case '\b': out += "\\b"; break;
        case '\f': out += "\\f"; break;
        case '\n': out += "\\n"; break;
        case '\r': out += "\\r"; break;
        case '\t': out += "\\t"; break;
        default:
            if (static_cast<unsigned char>(c) < 0x20) {
                out += "\\u00";
                out.push_back(digits[static_cast<unsigned char>(c) >> 4]);
                out.push_back(digits[static_cast<unsigned char>(c) & 0x0F]);
            } else {
                out.push_back(c);
            }
        }
    }
    out.push_back('"');
}

void write(const Node& node, std::string& out) {
    switch (node.kind) {
    case Kind::Null: out += "null"; break;
    case Kind::True: out += "true"; break;
    case Kind::False: out += "false"; break;
    case Kind::Number: out += node.text; break;
    case Kind::String: write_string(node.text, out); break;
    case Kind::Array:
        out.push_back('[');
        for (std::size_t i = 0; i < node.items.size(); ++i) {
            if (i != 0) out.push_back(',');
            write(node.items[i], out);
        }
        out.push_back(']');
        break;
    case Kind::Object:
        out.push_back('{');
        for (std::size_t i = 0; i < node.members.size(); ++i) {
            if (i != 0) out.push_back(',');
            write_string(node.members[i].first, out);
            out.push_back(':');
            write(node.members[i].second, out);
        }
        out.push_back('}');
        break;
    }
}

std::string written(const Node& node) {
    std::string out;
    write(node, out);
    return out;
}

std::string without_bom(std::string s) {
    while (s.size() >= 3 && s.compare(0, 3, "\xEF\xBB\xBF") == 0) s.erase(0, 3);
    return s;
}

bool wrapped(const std::string& s, char open, char close) {
    return s.size() >= 2 && s.front() == open && s.back() == close;
}

Node of_kind(Kind kind, std::string text = {}) {
    Node node;
    node.kind = kind;
    node.text = std::move(text);
    return node;
}

// A list element as a JSON value, for llList2Json. A string that is itself
// an array or an object goes in as that, and one in quotes as the string
// inside them. False for text framed as JSON that is not well formed.
bool node_of_element(const Value& value, Node& out) {
    switch (value.type) {
    case Type::Integer:
        out = of_kind(Kind::Number, std::to_string(value.integer));
        return true;
    case Type::Float: {
        const double f = value.number();
        // JSON has no way to write these.
        if (f != f || f - f != 0.0) {
            out = of_kind(Kind::Null);
        } else {
            out = of_kind(Kind::Number, float_to_string(value.real()));
        }
        return true;
    }
    case Type::Vector:
    case Type::Rotation:
    case Type::Key:
        out = of_kind(Kind::String, element_string(value));
        return true;
    case Type::String: {
        const std::string& s = value.str;
        if (s == kTrue) {
            out = of_kind(Kind::True);
            return true;
        }
        if (s == kFalse) {
            out = of_kind(Kind::False);
            return true;
        }
        if (s == kNull) {
            out = of_kind(Kind::Null);
            return true;
        }
        const std::string trimmed = text::trim(s, true, true);
        if (wrapped(trimmed, '[', ']') || wrapped(trimmed, '{', '}')) {
            out = Node();
            return parse(trimmed, out);
        }
        if (wrapped(s, '"', '"')) {
            Node quoted;
            out = parse(s, quoted) && quoted.kind == Kind::String ? std::move(quoted)
                                                                  : of_kind(Kind::String, s.substr(1, s.size() - 2));
            return true;
        }
        out = of_kind(Kind::String, s);
        return true;
    }
    default:
        return false;
    }
}

// A JSON value as a list element, for llJson2List.
Value element_of_node(const Node& node) {
    switch (node.kind) {
    case Kind::Null: return Value::make_string(kNull);
    case Kind::True: return Value::make_string(kTrue);
    case Kind::False: return Value::make_string(kFalse);
    case Kind::String: return Value::make_string(node.text);
    case Kind::Number: {
        if (node.text.find_first_of(".eE") == std::string::npos) {
            const long long whole = std::strtoll(node.text.c_str(), nullptr, 10);
            if (whole >= INT32_MIN && whole <= INT32_MAX) return Value::make_integer(static_cast<std::int32_t>(whole));
        }
        return Value::make_float(static_cast<double>(string_to_float(node.text)));
    }
    case Kind::Array:
    case Kind::Object:
        return Value::make_string(written(node));
    }
    return Value::make_string(kInvalid);
}

bool names(const Value& step) { return step.type == Type::String || step.type == Type::Key; }

// The value a path leads to, or null where it leads nowhere. Where an object
// has a name twice, the later one is the one found.
const Node* walk(const Node& root, const std::vector<Value>& path) {
    const Node* node = &root;
    for (const Value& step : path) {
        if (node->kind == Kind::Array && step.type == Type::Integer) {
            if (step.integer < 0 || static_cast<std::size_t>(step.integer) >= node->items.size()) return nullptr;
            node = &node->items[static_cast<std::size_t>(step.integer)];
        } else if (node->kind == Kind::Object && names(step)) {
            const Node* found = nullptr;
            for (const auto& member : node->members) {
                if (member.first == step.str) found = &member.second;
            }
            if (found == nullptr) return nullptr;
            node = found;
        } else {
            return nullptr;
        }
    }
    return node;
}

// What llJsonSetValue's value stands for: one of the markers, JSON text, or
// otherwise a plain string.
Node node_of_setting(const std::string& value) {
    if (value == kTrue) return of_kind(Kind::True);
    if (value == kFalse) return of_kind(Kind::False);
    if (value == kNull) return of_kind(Kind::Null);
    const std::string trimmed = text::trim(value, true, true);
    Node node;
    if (!trimmed.empty() && parse(trimmed, node)) return node;
    return of_kind(Kind::String, value);
}

// The arrays and objects the rest of a path asks for, round the value.
Node built(const std::vector<Value>& path, std::size_t from, const std::string& value) {
    if (from >= path.size()) return node_of_setting(value);
    Node node;
    if (path[from].type == Type::Integer) {
        node.kind = Kind::Array;
        node.items.push_back(built(path, from + 1, value));
    } else if (names(path[from])) {
        node.kind = Kind::Object;
        node.members.emplace_back(path[from].str, built(path, from + 1, value));
    }
    return node;
}

bool set(Node& node, const std::vector<Value>& path, std::size_t at, const std::string& value) {
    const Value& step = path[at];
    const bool last = at + 1 == path.size();
    const bool remove = value == kDelete;
    if (node.kind == Kind::Array) {
        // A name where an array is: the array gives way to an object.
        if (step.type != Type::Integer) {
            if (remove) return false;
            node = built(path, at, value);
            return true;
        }
        const std::size_t size = node.items.size();
        if (step.integer == kAppend || (step.integer >= 0 && static_cast<std::size_t>(step.integer) == size)) {
            if (remove) return false;
            node.items.push_back(built(path, at + 1, value));
            return true;
        }
        if (step.integer < 0 || static_cast<std::size_t>(step.integer) > size) return false;
        const auto index = static_cast<std::size_t>(step.integer);
        if (!last) return set(node.items[index], path, at + 1, value);
        if (remove) {
            node.items.erase(node.items.begin() + static_cast<std::ptrdiff_t>(index));
        } else {
            node.items[index] = node_of_setting(value);
        }
        return true;
    }
    if (node.kind == Kind::Object) {
        if (!names(step)) {
            if (remove) return false;
            node = built(path, at, value);
            return true;
        }
        for (std::size_t m = node.members.size(); m-- > 0;) {
            if (node.members[m].first != step.str) continue;
            if (!last) return set(node.members[m].second, path, at + 1, value);
            if (remove) {
                node.members.erase(node.members.begin() + static_cast<std::ptrdiff_t>(m));
            } else {
                node.members[m].second = node_of_setting(value);
            }
            return true;
        }
        if (remove) return false;
        node.members.emplace_back(step.str, built(path, at + 1, value));
        return true;
    }
    // A path that goes on into a number, a string, a boolean or null.
    return false;
}

} // namespace

std::string from_list(const std::string& type, const std::vector<Value>& values) {
    Node root;
    if (type == kArray) {
        root.kind = Kind::Array;
        for (const Value& value : values) {
            Node item;
            if (!node_of_element(value, item)) return kInvalid;
            root.items.push_back(std::move(item));
        }
        return written(root);
    }
    if (type == kObject && values.size() % 2 == 0) {
        root.kind = Kind::Object;
        for (std::size_t i = 0; i < values.size(); i += 2) {
            Node member;
            if (!names(values[i]) || !node_of_element(values[i + 1], member)) return kInvalid;
            root.members.emplace_back(values[i].str, std::move(member));
        }
        return written(root);
    }
    return kInvalid;
}

std::vector<Value> to_list(const std::string& input) {
    const std::string source = without_bom(input);
    const std::string trimmed = text::trim(source, true, true);
    if (trimmed.empty()) return {};
    Node root;
    if (!parse(trimmed, root)) {
        if (wrapped(trimmed, '[', ']') || wrapped(trimmed, '{', '}')) return {Value::make_string(kInvalid)};
        // Text that is not JSON at all is one string.
        return {Value::make_string(source)};
    }
    std::vector<Value> out;
    if (root.kind == Kind::Array) {
        for (const Node& item : root.items) out.push_back(element_of_node(item));
    } else if (root.kind == Kind::Object) {
        for (const auto& member : root.members) {
            out.push_back(Value::make_string(member.first));
            out.push_back(element_of_node(member.second));
        }
    } else {
        out.push_back(element_of_node(root));
    }
    return out;
}

std::string get_value(const std::string& input, const std::vector<Value>& path) {
    Node root;
    if (!parse(without_bom(input), root)) return kInvalid;
    const Node* node = walk(root, path);
    if (node == nullptr) return kInvalid;
    switch (node->kind) {
    case Kind::Null: return kNull;
    case Kind::True: return kTrue;
    case Kind::False: return kFalse;
    case Kind::String:
    case Kind::Number: return node->text;
    case Kind::Array:
    case Kind::Object: return written(*node);
    }
    return kInvalid;
}

std::string value_type(const std::string& input, const std::vector<Value>& path) {
    Node root;
    if (!parse(without_bom(input), root)) return kInvalid;
    const Node* node = walk(root, path);
    if (node == nullptr) return kInvalid;
    switch (node->kind) {
    case Kind::Null: return kNull;
    case Kind::True: return kTrue;
    case Kind::False: return kFalse;
    case Kind::Number: return kNumber;
    case Kind::String: return kString;
    case Kind::Array: return kArray;
    case Kind::Object: return kObject;
    }
    return kInvalid;
}

std::string set_value(const std::string& input, const std::vector<Value>& path, const std::string& value) {
    const std::string source = without_bom(input);
    Node root;
    // Nothing at all is taken as an empty array to build in.
    if (text::trim(source, true, true).empty()) {
        root.kind = Kind::Array;
    } else if (!parse(source, root)) {
        return kInvalid;
    }
    if (path.empty()) return value == kDelete ? kInvalid : written(node_of_setting(value));
    if (!set(root, path, 0, value)) return kInvalid;
    return written(root);
}

} // namespace homeworldz::script::json
