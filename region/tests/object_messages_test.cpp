#undef NDEBUG
#include "homeworldz/object_messages.h"

#include <atomic>
#include <cassert>
#include <chrono>
#include <string>
#include <thread>

using namespace homeworldz;
using script::FalconGridCall;

namespace {

const std::string signature = "44bff95879f5154271bb3a40ae2fd3ce3dcd74be9c36e3f75233bc925a3a31d8";

struct Grid {
    std::mutex mutex;
    std::vector<std::string> asked;
    std::string body;
    int status{200};
    int failures{};
    bool gone{};
};

class FakeTransport final : public grid::Transport {
public:
    explicit FakeTransport(Grid& grid) : grid_(grid) {}
    grid::HttpResponse send(std::string_view method, std::string_view path, std::string_view body) override {
        const std::lock_guard guard(grid_.mutex);
        grid_.asked.push_back(std::string(method) + ' ' + std::string(path) + ' ' + std::string(body));
        if (grid_.gone) throw grid::ConnectError("gone");
        if (grid_.failures > 0) {
            --grid_.failures;
            throw std::runtime_error("no answer");
        }
        return {grid_.status, grid_.body};
    }

private:
    Grid& grid_;
};

} // namespace

int main() {
    // The grid's signature, on the same example the grid's tests sign.
    {
        using std::chrono::seconds;
        const auto at = std::chrono::system_clock::from_time_t(1800000000);
        const std::string id = "11111111-1111-4111-8111-111111111111", time = "1800000000",
                          body = R"({"kind":"lost"})";
        const auto fresh = [&] { return region::ObjectDeliveryGuard("region-key", at - seconds(10)); };
        auto guard = fresh();
        assert(!guard.accept(id, time, "", body, at));
        assert(!guard.accept(id, time, std::string(64, '0'), body, at));
        assert(!guard.accept("other", time, signature, body, at));
        assert(!guard.accept(id, "1800000001", signature, body, at));
        assert(!guard.accept(id, time, signature, body + " ", at));
        assert(!guard.accept(id, time, signature, body, at + seconds(121)));
        assert(!guard.accept(id, time, signature, body, at - seconds(121)));
        assert(guard.accept(id, time, signature, body, at + seconds(119)));
        // Once only.
        assert(!guard.accept(id, time, signature, body, at));
        assert(!region::ObjectDeliveryGuard("another-key", at).accept(id, time, signature, body, at));
        // Before this process, so it cannot tell whether it was here.
        assert(!region::ObjectDeliveryGuard("region-key", at + seconds(1)).accept(id, time, signature, body, at));
    }
    // What the grid sends.
    {
        const auto message = region::parse_object_delivery(
            R"({"kind":"message","regionId":"r","objectId":"o","scriptId":"s","toOwnerId":"w","toName":"RG9vcg==","message":"YSJi"})");
        assert(message && !message->lost_name && message->message.region == "r" && message->message.object == "o" &&
               message->message.script == "s" && message->message.to_owner == "w" &&
               message->message.to_name == "Door" && message->message.text == "a\"b");
        // An owner the grid could not confirm.
        assert(message->message.owner == "00000000-0000-0000-0000-000000000000");
        const auto lost = region::parse_object_delivery(R"({"kind":"lost","toOwnerId":"w","toName":"RG9vcg=="})");
        assert(lost && lost->lost_name && lost->message.to_name == "Door");
        assert(!region::parse_object_delivery(R"({"kind":"lost","toOwnerId":"w"})"));
        assert(!region::parse_object_delivery(R"({"kind":"other"})"));
        assert(message->message.to_scope == 0 &&
               region::parse_object_delivery(R"({"kind":"message","toName":"RG9vcg==","toScope":1})")->message.to_scope == 1);
        assert(region::encode_object_delivery_answer({-2, true}) == R"({"result":-2,"held":true})");
    }
    // What is asked of the grid.
    {
        Grid grid;
        FakeTransport transport(grid);
        FalconGridCall call;
        call.kind = FalconGridCall::Kind::Register;
        call.sender = {"asset", "script", "object", "owner"};
        call.owner = "owner";
        call.name = "a\"b";
        call.owner_only = true;
        grid.body = R"({"result":-5})";
        assert(region::call_grid(transport, "here", call)->result == -5);
        assert(grid.asked.back() == R"(POST /api/v1/region-runtime/here/object-names/register {"ownerId":"owner","name":"a\"b","objectId":"object","scriptId":"script","ownerOnly":true})");
        call.kind = FalconGridCall::Kind::Find;
        grid.body = R"({"objectId":"found"})";
        assert(region::call_grid(transport, "here", call)->key == "found");
        call.kind = FalconGridCall::Kind::SendName;
        call.message = "hi";
        grid.body = R"({"result":0})";
        assert(region::call_grid(transport, "here", call)->result == 0);
        assert(grid.asked.back() == R"(POST /api/v1/region-runtime/here/object-messages {"objectId":"object","scriptId":"script","ownerId":"owner","toOwnerId":"owner","toName":"a\"b","message":"hi"})");
        call.scope = 1;
        assert(region::call_grid(transport, "here", call));
        assert(grid.asked.back().find(R"("toName":"a\"b","scope":1,)") != std::string::npos);
        grid.status = 503;
        assert(!region::call_grid(transport, "here", call));
        grid.status = 200;
        const std::vector<script::FalconGridName> names{{"o", "a", "x", "y", false, 1}, {"o", "b", "x", "y", true}};
        grid.body = R"({"lost":[]})";
        assert(region::sync_object_names(transport, "here", names)->empty());
        assert(grid.asked.back() == R"(POST /api/v1/region-runtime/here/object-names/sync {"names":[{"ownerId":"o","name":"a","objectId":"x","scriptId":"y","scope":1},{"ownerId":"o","name":"b","objectId":"x","scriptId":"y","ownerOnly":true}]})");
        grid.body = R"({"lost":[0,1]})";
        const auto lost = region::sync_object_names(transport, "here", names);
        assert(lost && lost->size() == 2 && (*lost)[1].name == "b");
        grid.body = R"({"lost":[2]})";
        assert(!region::sync_object_names(transport, "here", names));
        const std::vector<std::string> objects{"x", "z"};
        assert(region::move_object_names(transport, "here", "there", objects) == 200);
        assert(grid.asked.back() == R"(POST /api/v1/region-runtime/here/object-names/move {"regionId":"there","objectIds":["x","z"]})");
    }
    // Calls from other threads: what a script waits for is asked once and
    // answered; the rest is asked until the grid takes it, in order.
    {
        Grid grid;
        grid.body = R"({"result":0})";
        grid.failures = 2;
        region::GridCallQueue queue([&] { return std::make_shared<FakeTransport>(grid); }, "here",
                                    std::chrono::milliseconds(1));
        std::deque<region::GridCallQueue::Outcome> outcomes;
        const auto next = [&] {
            for (int i = 0; i < 5000; ++i) {
                for (auto& outcome : queue.take()) outcomes.push_back(std::move(outcome));
                if (!outcomes.empty()) {
                    auto first = std::move(outcomes.front());
                    outcomes.pop_front();
                    return first;
                }
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
            }
            assert(false && "no outcome");
            return region::GridCallQueue::Outcome{};
        };
        FalconGridCall call;
        call.kind = FalconGridCall::Kind::Release;
        call.name = "old";
        queue.call(call);
        call.kind = FalconGridCall::Kind::Register;
        call.name = "new";
        call.token = 7;
        queue.call(call);
        auto outcome = next();
        assert(outcome.call && outcome.call->name == "old"); // the first two tries failed
        outcome = next();
        assert(outcome.call && outcome.call->token == 7 && outcome.answer.result == 0);
        assert(grid.asked.size() == 4 && grid.asked[2].find("/release") != std::string::npos);
        // Once the grid may have acted, what it did is not known.
        {
            const std::lock_guard guard(grid.mutex);
            grid.failures = 1;
        }
        call.kind = FalconGridCall::Kind::SendName;
        queue.call(call);
        assert(next().answer.result == -7);
        {
            const std::lock_guard guard(grid.mutex);
            grid.gone = true;
        }
        queue.call(call);
        assert(next().answer.result == -6);
        queue.sync({});
        outcome = next();
        assert(!outcome.call && !outcome.lost);
    }
    return 0;
}
