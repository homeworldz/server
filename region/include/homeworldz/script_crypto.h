#pragma once

#include <string>
#include <string_view>

namespace homeworldz::region {

// llSignRSA: a message signed with a PEM RSA private key, in base64. The
// digest is one of sha1, sha224, sha256, sha384 or sha512. Empty when the
// key or the digest is not one that can be used.
std::string rsa_sign(std::string_view private_key, std::string_view message,
                     std::string_view digest);

// llVerifyRSA: whether a base64 signature is the message's under a PEM RSA
// public key.
bool rsa_verify(std::string_view public_key, std::string_view message,
                std::string_view signature, std::string_view digest);

} // namespace homeworldz::region
