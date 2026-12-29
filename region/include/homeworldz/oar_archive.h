#pragma once

// Reading a region archive (OAR): the gzipped tar around it and the XML inside.
//
// An archive is a file from somewhere else, so nothing here trusts it. Entries
// are handed over one at a time and never written under the name the archive
// gives them; every size is bounded before it is allocated; and the XML reader
// takes elements and text only. It refuses a DOCTYPE outright, so there are no
// entity definitions to expand and nothing external to fetch.

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

namespace homeworldz::oar {

struct ArchiveLimits {
    // Everything the archive unpacks to, which is what bounds a decompression
    // bomb: reading stops here however small the file on disk is.
    std::uint64_t total_bytes = 16ull << 30;
    std::uint64_t entry_bytes = 64ull << 20;
    std::uint64_t entries = 2'000'000;
};

struct ArchiveEntry {
    std::string name;
    std::vector<std::byte> data;
};

// Calls `visit` with each regular file, in archive order. Throws
// std::runtime_error on anything malformed, over a limit, or named with an
// absolute path or a "..". Links and devices are refused too: no archiver
// writes them.
void read_archive(const std::filesystem::path& path, const ArchiveLimits& limits,
                  const std::function<void(ArchiveEntry&)>& visit);

struct XmlNode {
    std::string name;
    std::string text;
    std::vector<XmlNode> children;

    // The first child of this name, or null.
    const XmlNode* find(std::string_view child) const;
};

// Parses one document, attributes dropped. Throws std::runtime_error on
// anything not well formed, on a DOCTYPE, and past the depth and node limits.
XmlNode parse_xml(std::string_view text);

} // namespace homeworldz::oar
