#include "homeworldz/script_crypto.h"

#include <openssl/bio.h>
#include <openssl/evp.h>
#include <openssl/pem.h>

#include <memory>
#include <vector>

namespace homeworldz::region {

namespace {

struct KeyFree {
    void operator()(EVP_PKEY* key) const { EVP_PKEY_free(key); }
};
struct ContextFree {
    void operator()(EVP_MD_CTX* context) const { EVP_MD_CTX_free(context); }
};
struct BioFree {
    void operator()(BIO* bio) const { BIO_free(bio); }
};
using Key = std::unique_ptr<EVP_PKEY, KeyFree>;

const EVP_MD* digest_named(std::string_view name) {
    if (name == "sha1") return EVP_sha1();
    if (name == "sha224") return EVP_sha224();
    if (name == "sha256") return EVP_sha256();
    if (name == "sha384") return EVP_sha384();
    if (name == "sha512") return EVP_sha512();
    return nullptr;
}

Key read_key(std::string_view pem, bool secret) {
    const std::unique_ptr<BIO, BioFree> source(BIO_new_mem_buf(pem.data(), static_cast<int>(pem.size())));
    if (!source) return {};
    Key key(secret ? PEM_read_bio_PrivateKey(source.get(), nullptr, nullptr, nullptr)
                   : PEM_read_bio_PUBKEY(source.get(), nullptr, nullptr, nullptr));
    if (key && EVP_PKEY_base_id(key.get()) != EVP_PKEY_RSA) key.reset();
    return key;
}

} // namespace

std::string rsa_sign(std::string_view private_key, std::string_view message,
                     std::string_view digest) {
    const auto* hash = digest_named(digest);
    const auto key = read_key(private_key, true);
    const std::unique_ptr<EVP_MD_CTX, ContextFree> context(EVP_MD_CTX_new());
    if (!hash || !key || !context) return {};
    std::size_t size = 0;
    const auto* bytes = reinterpret_cast<const unsigned char*>(message.data());
    if (EVP_DigestSignInit(context.get(), nullptr, hash, nullptr, key.get()) != 1 ||
        EVP_DigestSign(context.get(), nullptr, &size, bytes, message.size()) != 1)
        return {};
    std::vector<unsigned char> signature(size);
    if (EVP_DigestSign(context.get(), signature.data(), &size, bytes, message.size()) != 1) return {};
    std::string encoded(4 * ((size + 2) / 3) + 1, '\0');
    const auto written = EVP_EncodeBlock(reinterpret_cast<unsigned char*>(encoded.data()),
                                         signature.data(), static_cast<int>(size));
    encoded.resize(written > 0 ? static_cast<std::size_t>(written) : 0);
    return encoded;
}

bool rsa_verify(std::string_view public_key, std::string_view message,
                std::string_view signature, std::string_view digest) {
    const auto* hash = digest_named(digest);
    const auto key = read_key(public_key, false);
    const std::unique_ptr<EVP_MD_CTX, ContextFree> context(EVP_MD_CTX_new());
    if (!hash || !key || !context || signature.empty() || signature.size() % 4 != 0) return false;
    std::vector<unsigned char> decoded(signature.size() / 4 * 3);
    const auto size = EVP_DecodeBlock(decoded.data(),
        reinterpret_cast<const unsigned char*>(signature.data()), static_cast<int>(signature.size()));
    if (size < 0) return false;
    // The decoder counts padding as bytes.
    std::size_t padding = 0;
    if (signature.ends_with("==")) padding = 2;
    else if (signature.ends_with("=")) padding = 1;
    return EVP_DigestVerifyInit(context.get(), nullptr, hash, nullptr, key.get()) == 1 &&
           EVP_DigestVerify(context.get(), decoded.data(), static_cast<std::size_t>(size) - padding,
                            reinterpret_cast<const unsigned char*>(message.data()),
                            message.size()) == 1;
}

} // namespace homeworldz::region
