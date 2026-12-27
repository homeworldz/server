#pragma once

// Digests, HMAC and Base64 for the library (llMD5String, llSHA1String,
// llSHA256String, llComputeHash, llHMAC, llStringToBase64 and the rest),
// written from the standards: MD5 (RFC 1321), SHA-1 and SHA-2 (FIPS 180-4),
// HMAC (RFC 2104), Base64 (RFC 4648).

#include <optional>
#include <string>
#include <string_view>

namespace homeworldz::script::digest {

enum class Kind { MD5, SHA1, SHA224, SHA256, SHA384, SHA512 };

// "md5", "sha1", "sha224", "sha256", "sha384", "sha512", in any case.
std::optional<Kind> kind_named(std::string_view name);

// The digest's bytes.
std::string hash(Kind kind, std::string_view message);
std::string hmac(Kind kind, std::string_view key, std::string_view message);
// Lower case.
std::string hex(std::string_view bytes);

std::string base64_encode(std::string_view bytes);
// Stops at the first character outside the alphabet, padding included; what
// is left of a group at the end gives the whole bytes it holds.
std::string base64_decode(std::string_view text);

} // namespace homeworldz::script::digest
