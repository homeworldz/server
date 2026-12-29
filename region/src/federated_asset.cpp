#include "homeworldz/federated_asset.h"

#include "homeworldz/api_models.h"
#include "homeworldz/sha256.h"

#include <span>
#include <stdexcept>
#include <utility>

namespace homeworldz::region {
namespace {

// Assets this region has looked for and the grid does not have.
//
// Two things went wrong without this, and only one of them was expensive.
//
// The cheap one first: nothing said which asset was missing. Every caller
// reaches this through a catch that swallows the exception, so a texture a
// viewer could not be served produced silence here and a grey or black
// object there — the only evidence was in the viewer's own log, on someone
// else's machine. An object whose creator has the texture cached renders
// perfectly for the one person able to report it, so silence on this side
// meant nobody could see the fault at all (found 2026-08-26: a worn mesh
// named four textures that exist nowhere on the deployment).
//
// The expensive one: a miss re-asked the grid every time. find_asset is a
// synchronous HTTP call on the region's loop, and a viewer re-requests an image it
// has not received, so an unresolvable texture bought a grid round-trip per
// request forever. On this deployment the grid is the same machine and
// answers in under a millisecond, which is exactly why it was invisible
// rather than why it was harmless: the same code with the grid a network
// hop away spends the region's main loop waiting.
//
// Short-lived on purpose. An asset can arrive after it was asked for — an
// upload completing, a peer coming back, a vault restore — so this must
// expire rather than decide once and for all.
constexpr auto missing_asset_ttl = std::chrono::seconds(60);

}  // namespace

FederatedAssets::FederatedAssets(storage::RegionStorage& storage, grid::Client* grid,
                                 std::string region_public_endpoint, std::string service_token,
                                 LogLine log)
    : storage_(storage), grid_(grid), region_public_endpoint_(std::move(region_public_endpoint)),
      service_token_(std::move(service_token)), log_(std::move(log)) {}

void FederatedAssets::note_missing(const std::string& asset_id, std::string_view why) {
    const auto [entry, fresh] =
        missing_.insert_or_assign(asset_id, std::chrono::steady_clock::now() + missing_asset_ttl);
    static_cast<void>(entry);
    // Once per asset per window: the point is to name it, not to reproduce
    // the request storm in the log.
    if (fresh)
        log_(true, "{\"level\":\"warning\",\"message\":\"asset could not be served\",\"assetId\":" +
                       api::json_string(asset_id) + ",\"reason\":" + api::json_string(why) + "}");
}

std::vector<std::byte> FederatedAssets::read(std::string_view asset_id) {
    try {
        return storage_.read_asset(asset_id);
    } catch (const std::exception&) {
        if (!grid_) throw;
    }
    const auto key = std::string(asset_id);
    if (const auto known = missing_.find(key); known != missing_.end()) {
        if (std::chrono::steady_clock::now() < known->second)
            throw std::runtime_error("asset is known to be absent");
        missing_.erase(known);
    }
    const auto metadata = grid_->find_asset(asset_id);
    if (!metadata) {
        note_missing(key, "the grid holds no such asset");
        throw std::runtime_error("asset federation metadata was not found");
    }
    const auto normalized_region_endpoint = [&] {
        auto endpoint = region_public_endpoint_;
        while (!endpoint.empty() && endpoint.back() == '/') endpoint.pop_back();
        return endpoint;
    }();
    for (const auto& location : metadata->locations) {
        auto endpoint = location.endpoint;
        while (!endpoint.empty() && endpoint.back() == '/') endpoint.pop_back();
        if (endpoint == normalized_region_endpoint) continue;
        grid::HttpResponse response;
        try {
            response = grid::fetch_asset_from(
                endpoint, service_token_, metadata->asset_id);
        } catch (const std::exception&) {
            continue;
        }
        if (response.status_code != 200 || response.body.size() != metadata->size) continue;
        const auto content = std::span(
            reinterpret_cast<const std::byte*>(response.body.data()), response.body.size());
        if (crypto::sha256_hex(content) != metadata->sha256) continue;
        const auto stored = storage_.store_asset(
            metadata->asset_id, metadata->creator_id, content);
        if (!grid_->register_asset(
                stored.viewer_id, stored.creator_id, stored.sha256, stored.size,
                region_public_endpoint_, false))
            throw std::runtime_error("register replicated asset failed");
        log_(false, "{\"level\":\"info\",\"message\":\"region asset replicated\",\"assetId\":" +
                        api::json_string(stored.viewer_id) + ",\"source\":" +
                        api::json_string(endpoint) + "}");
        return {content.begin(), content.end()};
    }
    // The vault is the location of last resort and, for anything inventory
    // references, the one that is always there (ADR 0026): peer regions are
    // an optimization, and a region being unreachable — or gone for good —
    // must not be the reason a user's own content cannot be read. The bytes
    // are verified exactly as a peer's are; the vault is trusted storage,
    // not a trusted source.
    if (const auto vaulted = grid_->fetch_vault_asset(metadata->asset_id)) {
        const auto content = std::span(
            reinterpret_cast<const std::byte*>(vaulted->data()), vaulted->size());
        if (vaulted->size() == metadata->size &&
            crypto::sha256_hex(content) == metadata->sha256) {
            const auto stored = storage_.store_asset(
                metadata->asset_id, metadata->creator_id, content);
            if (!grid_->register_asset(
                    stored.viewer_id, stored.creator_id, stored.sha256, stored.size,
                    region_public_endpoint_, false))
                throw std::runtime_error("register vault-restored asset failed");
            log_(false, "{\"level\":\"info\",\"message\":\"region asset restored from vault\",\"assetId\":" +
                            api::json_string(stored.viewer_id) + "}");
            return {content.begin(), content.end()};
        }
        log_(true, "{\"level\":\"error\",\"message\":\"vault asset failed verification\",\"assetId\":" +
                       api::json_string(metadata->asset_id) + "}");
    }
    // The grid knows the asset but no source produced verified bytes. Worth
    // saying differently from "no such asset": this one names a real
    // record, so it is a replication or vault fault rather than content
    // that was never stored, and it is the case that can heal on its own.
    note_missing(key, "no verified replica was available");
    throw std::runtime_error("no verified asset replica was available");
}

}  // namespace homeworldz::region
