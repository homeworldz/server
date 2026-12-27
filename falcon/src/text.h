#pragma once

// UTF-8 text for the string functions. An LSL string is UTF-8 here, and
// Second Life's string functions count code points, not bytes.

#include <cstddef>
#include <string>
#include <string_view>
#include <vector>

namespace homeworldz::script::text {

// The code points of a string; a malformed byte reads as U+FFFD.
std::u32string decode(std::string_view utf8);
std::string encode(std::u32string_view code_points);
// Adds one code point; a surrogate or a value past U+10FFFF goes in as U+FFFD.
void append(std::string& out, char32_t code_point);

// The byte offset at which each code point starts, and the string's length
// last, so there is one more entry than there are code points.
std::vector<std::size_t> offsets(std::string_view utf8);
std::size_t length(std::string_view utf8);

std::string upper(std::string_view utf8);
std::string lower(std::string_view utf8);

// What .NET's Char.IsWhiteSpace calls white space, which is what Second
// Life's llStringTrim removes.
bool is_whitespace(char32_t c);
std::string trim(std::string_view utf8, bool head, bool tail);

// Bytes as a string: each malformed byte becomes '?', and the string ends at
// the first NUL. llBase64ToString's rule for what it decodes.
std::string sanitize(std::string_view bytes);

} // namespace homeworldz::script::text
