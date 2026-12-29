#include "homeworldz/object_messages.h"

#include "homeworldz/api_models.h"
#include "homeworldz/llsd_xml.h"

#include <openssl/crypto.h>
#include <openssl/evp.h>
#include <openssl/hmac.h>

#include <algorithm>
#include <charconv>
#include <utility>

namespace homeworldz::region {
namespace {

using script::FalconGridCall;

constexpr std::string_view no_key = "00000000-0000-0000-0000-000000000000";
// How far the grid's clock and this one may be apart, in seconds.
constexpr std::int64_t delivery_window = 120;

// Every value read here is a key, a number or base64, none of which JSON
// escapes.
std::string text_field(std::string_view body, std::string_view name) {
    const auto marker = "\"" + std::string(name) + "\":\"";
    const auto start = body.find(marker);
    if (start == std::string_view::npos) return {};
    const auto from = start + marker.size();
    const auto end = body.find('"', from);
    return end == std::string_view::npos ? std::string{} : std::string(body.substr(from, end - from));
}

std::string key_field(std::string_view body, std::string_view name) {
    auto key = text_field(body, name);
    return key.empty() ? std::string(no_key) : key;
}

std::optional<std::string> decoded_field(std::string_view body, std::string_view name) {
    const auto encoded = text_field(body, name);
    if (encoded.empty()) return std::string{};
    const auto bytes = llsd::decode_base64(encoded);
    if (!bytes) return std::nullopt;
    return std::string(reinterpret_cast<const char*>(bytes->data()), bytes->size());
}

std::optional<std::int64_t> number_at(std::string_view text) {
    std::int64_t value{};
    const auto read = std::from_chars(text.data(), text.data() + text.size(), value);
    if (read.ec != std::errc{}) return std::nullopt;
    return value;
}

std::optional<std::int64_t> number_field(std::string_view body, std::string_view name) {
    const auto marker = "\"" + std::string(name) + "\":";
    const auto at = body.find(marker);
    if (at == std::string_view::npos) return std::nullopt;
    return number_at(body.substr(at + marker.size()));
}

std::string pair(std::string_view name, std::string_view value) {
    return "\"" + std::string(name) + "\":" + api::json_string(value);
}

std::string route(std::string_view region_id, std::string_view what) {
    return "/api/v1/region-runtime/" + std::string(region_id) + '/' + std::string(what);
}

// Grid scope is 0, which is what leaving it out says.
std::string scope_field(std::int32_t scope) {
    return scope == 0 ? std::string{} : ",\"scope\":" + std::to_string(scope);
}

std::string name_body(const script::FalconGridName& name) {
    return '{' + pair("ownerId", name.owner) + ',' + pair("name", name.name) + ',' +
           pair("objectId", name.object) + ',' + pair("scriptId", name.script) +
           (name.owner_only ? ",\"ownerOnly\":true" : "") + scope_field(name.scope) + '}';
}

} // namespace

std::optional<GridAnswer> call_grid(grid::Transport& transport, std::string_view region_id,
                                    const FalconGridCall& call) {
    std::string path;
    std::string body;
    const auto sender = [&] {
        return pair("objectId", call.sender.object_id) + ',' +
               pair("scriptId", call.sender.inventory_item_id) + ',' +
               pair("ownerId", call.sender.owner_id);
    };
    switch (call.kind) {
    case FalconGridCall::Kind::Register:
    case FalconGridCall::Kind::Release:
        path = route(region_id, call.kind == FalconGridCall::Kind::Register ? "object-names/register"
                                                                            : "object-names/release");
        body = name_body({call.owner, call.name, call.sender.object_id,
                          call.sender.inventory_item_id, call.owner_only, call.scope});
        break;
    case FalconGridCall::Kind::Find:
        path = route(region_id, "object-names/find");
        body = '{' + pair("ownerId", call.owner) + ',' + pair("name", call.name) + ',' +
               pair("objectId", call.sender.object_id) + ',' +
               pair("objectOwnerId", call.sender.owner_id) + scope_field(call.scope) + '}';
        break;
    case FalconGridCall::Kind::SendName:
        path = route(region_id, "object-messages");
        body = '{' + sender() + ',' + pair("toOwnerId", call.owner) + ',' +
               pair("toName", call.name) + scope_field(call.scope) + ',' + pair("message", call.message) + '}';
        break;
    case FalconGridCall::Kind::SendObject:
        path = route(region_id, "object-messages");
        body = '{' + sender() + ',' + pair("toRegionId", call.region) + ',' +
               pair("toObjectId", call.object) + ',' + pair("toScriptId", call.script) + ',' +
               pair("message", call.message) + '}';
        break;
    }
    const auto response = transport.send("POST", path, body);
    if (response.status_code != 200) return std::nullopt;
    if (call.kind == FalconGridCall::Kind::Find) return GridAnswer{0, text_field(response.body, "objectId")};
    const auto result = number_field(response.body, "result");
    if (!result) return std::nullopt;
    return GridAnswer{static_cast<std::int32_t>(*result), {}};
}

int move_object_names(grid::Transport& transport, std::string_view region_id,
                       std::string_view destination_region_id,
                       std::span<const std::string> object_ids) {
    std::string body = '{' + pair("regionId", destination_region_id) + ",\"objectIds\":[";
    for (std::size_t index = 0; index < object_ids.size(); ++index)
        body += (index == 0 ? "" : ",") + api::json_string(object_ids[index]);
    return transport.send("POST", route(region_id, "object-names/move"), body + "]}").status_code;
}

std::optional<std::vector<script::FalconGridName>> sync_object_names(
    grid::Transport& transport, std::string_view region_id,
    const std::vector<script::FalconGridName>& names) {
    std::string body = "{\"names\":[";
    for (std::size_t index = 0; index < names.size(); ++index)
        body += (index == 0 ? "" : ",") + name_body(names[index]);
    const auto response = transport.send("POST", route(region_id, "object-names/sync"), body + "]}");
    constexpr std::string_view marker = "\"lost\":[";
    const auto at = response.body.find(marker);
    if (response.status_code != 200 || at == std::string::npos) return std::nullopt;
    std::vector<script::FalconGridName> lost;
    auto rest = std::string_view(response.body).substr(at + marker.size());
    while (!rest.empty() && rest.front() != ']') {
        const auto index = number_at(rest);
        if (!index || *index < 0 || static_cast<std::size_t>(*index) >= names.size()) return std::nullopt;
        lost.push_back(names[static_cast<std::size_t>(*index)]);
        rest.remove_prefix((std::min)(rest.size(), rest.find_first_not_of("0123456789")));
        if (!rest.empty() && rest.front() == ',') rest.remove_prefix(1);
    }
    return lost;
}

GridCallQueue::GridCallQueue(Connect connect, std::string region_id, std::chrono::milliseconds retry_after)
    : connect_(std::move(connect)), region_id_(std::move(region_id)), retry_after_(retry_after) {
    constexpr int message_workers = 8;
    workers_.emplace_back([this] { serve(names_); });
    for (int index = 0; index < message_workers; ++index)
        workers_.emplace_back([this] { serve(messages_); });
}

void GridCallQueue::push(std::deque<Job>& queue, Job job) {
    job.asked = std::chrono::steady_clock::now();
    {
        const std::lock_guard guard(mutex_);
        queue.push_back(std::move(job));
    }
    ready_.notify_all();
}

void GridCallQueue::call(FalconGridCall call) {
    const bool about_names = call.kind == FalconGridCall::Kind::Register ||
                             call.kind == FalconGridCall::Kind::Release;
    Job job;
    job.call = std::move(call);
    push(about_names ? names_ : messages_, std::move(job));
}

void GridCallQueue::move(std::string destination_region_id, std::vector<std::string> object_ids) {
    Job job;
    job.move = Move{std::move(destination_region_id), std::move(object_ids)};
    push(names_, std::move(job));
}

void GridCallQueue::sync(std::vector<script::FalconGridName> names) {
    Job job;
    job.names = std::move(names);
    push(names_, std::move(job));
}

std::vector<GridCallQueue::Outcome> GridCallQueue::take() {
    const std::lock_guard guard(mutex_);
    return std::exchange(outcomes_, {});
}

void GridCallQueue::finish(Outcome outcome) {
    const std::lock_guard guard(mutex_);
    outcomes_.push_back(std::move(outcome));
}

void GridCallQueue::stop() {
    {
        const std::lock_guard guard(mutex_);
        stopping_ = true;
    }
    ready_.notify_all();
    for (auto& worker : workers_)
        if (worker.joinable()) worker.join();
}

void GridCallQueue::serve(std::deque<Job>& queue) {
    for (;;) {
        Job job;
        {
            std::unique_lock guard(mutex_);
            ready_.wait(guard, [&] { return stopping_ || !queue.empty(); });
            if (stopping_) return;
            job = std::move(queue.front());
            queue.pop_front();
        }
        while (!run(job)) {
            std::unique_lock guard(mutex_);
            if (ready_.wait_for(guard, retry_after_, [&] { return stopping_; })) return;
        }
    }
}

bool GridCallQueue::run(const Job& job) {
    // Its script was told there was no answer.
    constexpr auto script_waits = std::chrono::seconds(5);
    // A call no script waits for matters until it is done. Past this, the
    // next sync puts right what it would have.
    constexpr auto worth_retrying = std::chrono::minutes(10);
    const auto age = std::chrono::steady_clock::now() - job.asked;
    const bool waits = job.call && job.call->token != 0;
    if (age > (waits ? std::chrono::steady_clock::duration(script_waits) : worth_retrying)) return true;
    // HW_ERR_UNREACHABLE, or HW_ERR_UNKNOWN once the grid may have acted.
    std::int32_t failure = -6;
    try {
        const auto transport = connect_();
        if (job.call) {
            if (auto answer = call_grid(*transport, region_id_, *job.call)) {
                finish({job.call, std::move(*answer), {}});
                return true;
            }
        } else if (job.move) {
            const auto status = move_object_names(*transport, region_id_, job.move->region_id,
                                                  job.move->object_ids);
            return status > 0 && status < 500;
        } else {
            finish({{}, {}, sync_object_names(*transport, region_id_, job.names)});
            return true;
        }
    } catch (const grid::ConnectError&) {
    } catch (const std::exception&) {
        failure = -7;
    }
    if (waits) {
        finish({job.call, {failure, {}}, {}});
        return true;
    }
    if (job.call || job.move) return false;
    finish({}); // a sync the grid did not answer
    return true;
}

std::optional<ObjectDelivery> parse_object_delivery(std::string_view body) {
    const auto kind = text_field(body, "kind");
    if (kind != "message" && kind != "lost") return std::nullopt;
    auto name = decoded_field(body, "toName");
    auto text = decoded_field(body, "message");
    if (!name || !text) return std::nullopt;
    ObjectDelivery delivery;
    delivery.lost_name = kind == "lost";
    delivery.message = {key_field(body, "regionId"), key_field(body, "objectId"),
                        key_field(body, "scriptId"), key_field(body, "ownerId"),
                        key_field(body, "toOwnerId"), std::move(*name),
                        key_field(body, "toObjectId"), key_field(body, "toScriptId"),
                        std::move(*text),
                        static_cast<std::int32_t>(number_field(body, "toScope").value_or(0))};
    if (delivery.lost_name && delivery.message.to_name.empty()) return std::nullopt;
    return delivery;
}

std::string encode_object_delivery_answer(const script::FalconDelivery& delivery) {
    return "{\"result\":" + std::to_string(delivery.result) +
           ",\"held\":" + (delivery.held ? "true" : "false") + '}';
}

ObjectDeliveryGuard::ObjectDeliveryGuard(std::string_view access_key,
                                         std::chrono::system_clock::time_point started)
    : key_(32, '\0'), started_(std::chrono::system_clock::to_time_t(started)) {
    if (EVP_Digest(access_key.data(), access_key.size(), reinterpret_cast<unsigned char*>(key_.data()),
                   nullptr, EVP_sha256(), nullptr) != 1)
        key_.clear();
}

bool ObjectDeliveryGuard::accept(std::string_view id, std::string_view time, std::string_view signature,
                                 std::string_view body, std::chrono::system_clock::time_point now) {
    const auto at = number_at(time);
    const auto current = static_cast<std::int64_t>(std::chrono::system_clock::to_time_t(now));
    // What was here before this process started, it cannot have seen.
    if (key_.empty() || id.empty() || !at || *at < current - delivery_window ||
        *at > current + delivery_window || *at < started_)
        return false;
    std::string signed_text = std::string(id) + '\n' + std::string(time) + '\n';
    signed_text += body;
    unsigned char mac[EVP_MAX_MD_SIZE];
    unsigned int size = 0;
    if (!HMAC(EVP_sha256(), key_.data(), static_cast<int>(key_.size()),
              reinterpret_cast<const unsigned char*>(signed_text.data()), signed_text.size(), mac, &size))
        return false;
    constexpr char digits[] = "0123456789abcdef";
    std::string expected;
    for (unsigned int index = 0; index < size; ++index) {
        expected.push_back(digits[mac[index] >> 4]);
        expected.push_back(digits[mac[index] & 0x0f]);
    }
    if (signature.size() != expected.size() ||
        CRYPTO_memcmp(signature.data(), expected.data(), expected.size()) != 0)
        return false;
    // Kept until the time check alone would refuse them.
    while (!order_.empty() && order_.front().first < current - 2 * delivery_window) {
        seen_.erase(order_.front().second);
        order_.pop_front();
    }
    if (!seen_.insert(std::string(id)).second) return false;
    order_.emplace_back(current, std::string(id));
    return true;
}

} // namespace homeworldz::region
