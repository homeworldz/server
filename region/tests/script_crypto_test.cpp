#include "homeworldz/script_crypto.h"

#include <openssl/bio.h>
#include <openssl/evp.h>
#include <openssl/pem.h>
#include <openssl/rsa.h>

#include <iostream>

namespace region = homeworldz::region;

namespace {
int failures = 0;
void check(bool condition, const char* what) {
    if (condition) return;
    ++failures;
    std::cerr << "FAILED: " << what << '\n';
}

std::string pem_of(EVP_PKEY* key, bool secret) {
    BIO* out = BIO_new(BIO_s_mem());
    if (secret) PEM_write_bio_PrivateKey(out, key, nullptr, nullptr, 0, nullptr, nullptr);
    else PEM_write_bio_PUBKEY(out, key);
    char* data = nullptr;
    const auto size = BIO_get_mem_data(out, &data);
    std::string text(data, static_cast<std::size_t>(size));
    BIO_free(out);
    return text;
}
} // namespace

int main() {
    EVP_PKEY* key = EVP_RSA_gen(2048);
    EVP_PKEY* other = EVP_RSA_gen(2048);
    if (!key || !other) {
        std::cerr << "FAILED: no key could be made\n";
        return 1;
    }
    const auto secret = pem_of(key, true), open = pem_of(key, false), stranger = pem_of(other, false);
    EVP_PKEY_free(key);
    EVP_PKEY_free(other);

    for (const char* digest : {"sha1", "sha224", "sha256", "sha384", "sha512"}) {
        const auto signature = region::rsa_sign(secret, "a message", digest);
        check(signature.size() == 344, "a 2048-bit signature is 256 bytes, 344 in base64");
        check(region::rsa_verify(open, "a message", signature, digest), "a signature is its key's");
        check(!region::rsa_verify(open, "a messagf", signature, digest), "and not another message's");
        check(!region::rsa_verify(stranger, "a message", signature, digest), "nor another key's");
    }
    const auto signature = region::rsa_sign(secret, "a message", "sha256");
    check(!region::rsa_verify(open, "a message", signature, "sha512"), "nor another digest's");
    auto spoiled = signature;
    spoiled[10] = spoiled[10] == 'A' ? 'B' : 'A';
    check(!region::rsa_verify(open, "a message", spoiled, "sha256"), "a changed signature is refused");
    check(region::rsa_sign(secret, "a message", "md4").empty() &&
          region::rsa_sign("not a key", "a message", "sha256").empty() &&
          region::rsa_sign(open, "a message", "sha256").empty(),
          "nothing is signed without a private key and a known digest");
    check(!region::rsa_verify(open, "a message", "", "sha256") &&
          !region::rsa_verify(open, "a message", "!!!!", "sha256") &&
          !region::rsa_verify("not a key", "a message", signature, "sha256"),
          "and nothing is verified without a public key and a signature");
    if (failures == 0) std::cout << "script crypto: all checks passed\n";
    return failures == 0 ? 0 : 1;
}
