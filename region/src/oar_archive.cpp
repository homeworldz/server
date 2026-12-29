#include "homeworldz/oar_archive.h"

#include <zlib.h>

#include <algorithm>
#include <array>
#include <memory>
#include <optional>
#include <stdexcept>

namespace homeworldz::oar {
namespace {

constexpr std::size_t block_size = 512;
constexpr std::size_t maximum_name = 4096;

[[noreturn]] void fail(const std::string& reason) {
    throw std::runtime_error("archive: " + reason);
}

struct GzipCloser {
    void operator()(gzFile_s* file) const { gzclose(file); }
};

class Stream {
public:
    Stream(const std::filesystem::path& path, std::uint64_t limit) : limit_(limit) {
#ifdef _WIN32
        file_.reset(gzopen_w(path.c_str(), "rb"));
#else
        file_.reset(gzopen(path.c_str(), "rb"));
#endif
        if (!file_) fail("cannot open " + path.string());
        gzbuffer(file_.get(), 1u << 18);
    }

    // Fills `size` bytes, or answers false at a clean end before the first.
    bool read(std::byte* target, std::size_t size) {
        if (size > limit_ - total_) fail("unpacks to more than the limit");
        std::size_t done = 0;
        while (done < size) {
            const auto wanted = static_cast<unsigned>((std::min)(size - done, std::size_t{1} << 20));
            const auto got = gzread(file_.get(), target + done, wanted);
            if (got < 0) fail("the compressed data is damaged");
            if (got == 0) {
                int status = Z_OK;
                gzerror(file_.get(), &status);
                if (status != Z_OK) fail("the compressed data ends early");
                if (done == 0) return false;
                fail("ends in the middle of an entry");
            }
            done += static_cast<std::size_t>(got);
        }
        total_ += size;
        return true;
    }

private:
    std::unique_ptr<gzFile_s, GzipCloser> file_;
    std::uint64_t limit_;
    std::uint64_t total_{};
};

using Header = std::array<std::byte, block_size>;

std::string field(const Header& header, std::size_t offset, std::size_t size) {
    std::string value;
    for (std::size_t index = offset; index < offset + size && header[index] != std::byte{}; ++index)
        value.push_back(static_cast<char>(header[index]));
    return value;
}

std::uint64_t number(const Header& header, std::size_t offset, std::size_t size) {
    // GNU's binary form, for sizes that do not fit in octal.
    if ((header[offset] & std::byte{0x80}) != std::byte{}) {
        std::uint64_t value = std::to_integer<std::uint64_t>(header[offset] & std::byte{0x7F});
        for (std::size_t index = offset + 1; index < offset + size; ++index) {
            if (value >> 55 != 0) fail("an entry's size is out of range");
            value = (value << 8) | std::to_integer<std::uint64_t>(header[index]);
        }
        return value;
    }
    std::uint64_t value = 0;
    for (const char digit : field(header, offset, size)) {
        if (digit == ' ') continue;
        if (digit < '0' || digit > '7') fail("a header field is not a number");
        value = value * 8 + static_cast<std::uint64_t>(digit - '0');
    }
    return value;
}

void check_sum(const Header& header) {
    std::uint64_t sum = 0;
    for (std::size_t index = 0; index < block_size; ++index)
        sum += index >= 148 && index < 156 ? 0x20u : std::to_integer<unsigned>(header[index]);
    // Six octal digits, which is all a block's bytes can add up to.
    std::uint64_t stated = 0;
    for (const char digit : field(header, 148, 8))
        if (digit >= '0' && digit <= '7') stated = stated * 8 + static_cast<std::uint64_t>(digit - '0');
    if (sum != stated) fail("a header's checksum is wrong; this is not a tar file, or it is damaged");
}

void check_name(const std::string& name) {
    if (name.empty()) fail("an entry has no name");
    if (name.front() == '/' || name.find('\\') != std::string::npos)
        fail("an entry's name is not a relative path");
    std::size_t start = 0;
    while (start <= name.size()) {
        const auto end = (std::min)(name.find('/', start), name.size());
        if (std::string_view(name).substr(start, end - start) == "..")
            fail("an entry's name leaves the archive");
        start = end + 1;
    }
}

// The "path" record of a pax header: "<length> path=<value>\n".
std::optional<std::string> pax_path(const std::vector<std::byte>& data) {
    const std::string_view text(reinterpret_cast<const char*>(data.data()), data.size());
    std::size_t at = 0;
    while (at < text.size()) {
        std::size_t length = 0;
        std::size_t digits = at;
        while (digits < text.size() && text[digits] >= '0' && text[digits] <= '9' && length < text.size())
            length = length * 10 + static_cast<std::size_t>(text[digits++] - '0');
        if (digits >= text.size() || text[digits] != ' ' || length <= digits - at + 1 ||
            length > text.size() - at)
            fail("a pax header is malformed");
        const auto record = text.substr(digits + 1, length - (digits + 1 - at) - 1);
        if (record.starts_with("path=")) return std::string(record.substr(5));
        at += length;
    }
    return std::nullopt;
}

} // namespace

void read_archive(const std::filesystem::path& path, const ArchiveLimits& limits,
                  const std::function<void(ArchiveEntry&)>& visit) {
    Stream stream(path, limits.total_bytes);
    std::optional<std::string> long_name;
    std::uint64_t entries = 0;
    Header header;
    while (stream.read(header.data(), header.size())) {
        if (std::all_of(header.begin(), header.end(), [](std::byte b) { return b == std::byte{}; }))
            return; // the end marker
        check_sum(header);
        if (++entries > limits.entries) fail("has more entries than the limit");
        const auto size = number(header, 124, 12);
        const auto type = static_cast<char>(header[156]);
        const bool describes_next = type == 'L' || type == 'x' || type == 'g';
        if (size > (describes_next ? std::uint64_t{maximum_name} * 4 : limits.entry_bytes))
            fail("an entry is larger than the limit");
        ArchiveEntry entry;
        entry.data.resize(static_cast<std::size_t>(size));
        if (size != 0 && !stream.read(entry.data.data(), entry.data.size()))
            fail("ends in the middle of an entry");
        if (const auto over = size % block_size; over != 0) {
            Header padding;
            if (!stream.read(padding.data(), block_size - static_cast<std::size_t>(over)))
                fail("ends in the middle of an entry");
        }
        if (type == 'g') continue;
        if (type == 'x') {
            if (auto name = pax_path(entry.data)) long_name = std::move(name);
            continue;
        }
        if (type == 'L') {
            long_name.emplace(reinterpret_cast<const char*>(entry.data.data()), entry.data.size());
            while (!long_name->empty() && long_name->back() == '\0') long_name->pop_back();
            continue;
        }
        if (long_name) {
            entry.name = std::move(*long_name);
            long_name.reset();
        } else {
            entry.name = field(header, 0, 100);
            if (field(header, 257, 5) == "ustar")
                if (const auto prefix = field(header, 345, 155); !prefix.empty())
                    entry.name = prefix + '/' + entry.name;
        }
        while (entry.name.starts_with("./")) entry.name.erase(0, 2);
        if (type == '5') continue;
        if (type != '0' && type != '\0') fail("holds a link or a device, which no archiver writes");
        check_name(entry.name);
        if (entry.name.find('\0') != std::string::npos) fail("an entry's name is not text");
        visit(entry);
    }
}

const XmlNode* XmlNode::find(std::string_view child) const {
    const auto found = std::find_if(children.begin(), children.end(),
                                    [&](const XmlNode& node) { return node.name == child; });
    return found == children.end() ? nullptr : &*found;
}

namespace {

class XmlReader {
public:
    explicit XmlReader(std::string_view text) : text_(text) {}

    XmlNode document() {
        if (text_.starts_with("\xEF\xBB\xBF")) at_ = 3;
        skip_misc();
        XmlNode root;
        element(root, 0);
        skip_misc();
        // Some writers pad the end with NULs.
        while (at_ < text_.size() && text_[at_] == '\0') ++at_;
        if (at_ != text_.size()) bad("text after the document");
        return root;
    }

private:
    static constexpr std::size_t maximum_depth = 64;
    static constexpr std::size_t maximum_nodes = 2'000'000;

    [[noreturn]] static void bad(const std::string& reason) {
        throw std::runtime_error("XML: " + reason);
    }

    static bool space(char c) { return c == ' ' || c == '\t' || c == '\r' || c == '\n'; }

    void skip_space() {
        while (at_ < text_.size() && space(text_[at_])) ++at_;
    }

    bool starts(std::string_view expected) const { return text_.substr(at_).starts_with(expected); }

    void skip_past(std::string_view end) {
        const auto found = text_.find(end, at_);
        if (found == std::string_view::npos) bad("an unfinished comment or instruction");
        at_ = found + end.size();
    }

    // Comments and instructions. True when it moved.
    bool skip_ignored() {
        if (starts("<!--")) skip_past("-->");
        else if (starts("<?")) skip_past("?>");
        else return false;
        return true;
    }

    void skip_misc() {
        do skip_space(); while (skip_ignored());
        if (starts("<!")) bad("a document type declaration, which is not accepted");
    }

    std::string_view name() {
        const auto start = at_;
        while (at_ < text_.size() && !space(text_[at_]) &&
               std::string_view("<>/=\"'&").find(text_[at_]) == std::string_view::npos)
            ++at_;
        if (at_ == start) bad("a name is missing");
        return text_.substr(start, at_ - start);
    }

    void append_utf8(std::string& out, std::uint32_t code) {
        if (code == 0 || code > 0x10FFFF || (code >= 0xD800 && code < 0xE000))
            bad("a character reference is out of range");
        if (code < 0x80) out.push_back(static_cast<char>(code));
        else if (code < 0x800) {
            out.push_back(static_cast<char>(0xC0 | (code >> 6)));
            out.push_back(static_cast<char>(0x80 | (code & 0x3F)));
        } else if (code < 0x10000) {
            out.push_back(static_cast<char>(0xE0 | (code >> 12)));
            out.push_back(static_cast<char>(0x80 | ((code >> 6) & 0x3F)));
            out.push_back(static_cast<char>(0x80 | (code & 0x3F)));
        } else {
            out.push_back(static_cast<char>(0xF0 | (code >> 18)));
            out.push_back(static_cast<char>(0x80 | ((code >> 12) & 0x3F)));
            out.push_back(static_cast<char>(0x80 | ((code >> 6) & 0x3F)));
            out.push_back(static_cast<char>(0x80 | (code & 0x3F)));
        }
    }

    void reference(std::string& out) {
        const auto end = text_.substr(at_, 12).find(';');
        if (end == std::string_view::npos) bad("an unfinished character reference");
        const auto body = text_.substr(at_ + 1, end - 1);
        at_ += end + 1;
        if (body == "lt") out.push_back('<');
        else if (body == "gt") out.push_back('>');
        else if (body == "amp") out.push_back('&');
        else if (body == "quot") out.push_back('"');
        else if (body == "apos") out.push_back('\'');
        else if (body.size() > 1 && body[0] == '#') {
            const bool hex = body[1] == 'x';
            std::uint32_t code = 0;
            const auto digits = body.substr(hex ? 2 : 1);
            if (digits.empty()) bad("an empty character reference");
            for (const char c : digits) {
                std::uint32_t digit = 0;
                if (c >= '0' && c <= '9') digit = static_cast<std::uint32_t>(c - '0');
                else if (hex && c >= 'a' && c <= 'f') digit = static_cast<std::uint32_t>(c - 'a' + 10);
                else if (hex && c >= 'A' && c <= 'F') digit = static_cast<std::uint32_t>(c - 'A' + 10);
                else bad("a character reference is not a number");
                code = code * (hex ? 16 : 10) + digit;
                if (code > 0x10FFFF) bad("a character reference is out of range");
            }
            append_utf8(out, code);
        } else bad("an entity that is not one of XML's own");
    }

    void element(XmlNode& node, std::size_t depth) {
        if (depth >= maximum_depth) bad("nested too deeply");
        if (++nodes_ > maximum_nodes) bad("too many elements");
        if (at_ >= text_.size() || text_[at_] != '<') bad("an element is missing");
        ++at_;
        node.name = name();
        while (true) {
            skip_space();
            if (at_ >= text_.size()) bad("an unfinished tag");
            if (text_[at_] == '>') {
                ++at_;
                break;
            }
            if (starts("/>")) {
                at_ += 2;
                return;
            }
            static_cast<void>(name());
            skip_space();
            if (at_ >= text_.size() || text_[at_] != '=') bad("an attribute has no value");
            ++at_;
            skip_space();
            if (at_ >= text_.size() || (text_[at_] != '"' && text_[at_] != '\''))
                bad("an attribute's value is not quoted");
            const auto end = text_.find(text_[at_], at_ + 1);
            if (end == std::string_view::npos) bad("an unfinished attribute");
            at_ = end + 1;
        }
        while (true) {
            const auto next = text_.find_first_of("<&", at_);
            if (next == std::string_view::npos) bad("an element is not closed");
            node.text.append(text_.substr(at_, next - at_));
            at_ = next;
            if (text_[at_] == '&') {
                reference(node.text);
            } else if (starts("</")) {
                at_ += 2;
                if (name() != node.name) bad("a closing tag does not match");
                skip_space();
                if (at_ >= text_.size() || text_[at_] != '>') bad("an unfinished closing tag");
                ++at_;
                return;
            } else if (starts("<![CDATA[")) {
                at_ += 9;
                const auto end = text_.find("]]>", at_);
                if (end == std::string_view::npos) bad("an unfinished CDATA section");
                node.text.append(text_.substr(at_, end - at_));
                at_ = end + 3;
            } else if (!skip_ignored()) {
                if (starts("<!")) bad("a declaration inside the document");
                element(node.children.emplace_back(), depth + 1);
            }
        }
    }

    std::string_view text_;
    std::size_t at_{};
    std::size_t nodes_{};
};

} // namespace

XmlNode parse_xml(std::string_view text) { return XmlReader(text).document(); }

} // namespace homeworldz::oar
