#include "homeworldz/outfit_baker.h"

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <filesystem>
#include <iostream>
#include <mutex>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

using homeworldz::region::LogLine;
using homeworldz::region::OutfitBakeQueue;
using homeworldz::region::WornAppearance;

namespace {

bool ok = true;

void expect(bool passed, const char* what) {
    if (passed) return;
    std::cerr << "FAIL: " << what << '\n';
    ok = false;
}

std::vector<OutfitBakeQueue::Result> wait_for(OutfitBakeQueue& queue, std::size_t count) {
    std::vector<OutfitBakeQueue::Result> results;
    const auto give_up = std::chrono::steady_clock::now() + std::chrono::seconds(20);
    while (results.size() < count && std::chrono::steady_clock::now() < give_up) {
        for (auto& result : queue.take_completed()) results.push_back(std::move(result));
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    return results;
}

// A door a bake waits behind until the test opens it.
struct Door {
    std::mutex mutex;
    std::condition_variable opened;
    bool open{};
    void wait() {
        std::unique_lock lock(mutex);
        opened.wait(lock, [this] { return open; });
    }
    void release() {
        {
            std::lock_guard lock(mutex);
            open = true;
        }
        opened.notify_all();
    }
};

void bakes_off_the_calling_thread_and_in_order() {
    Door door;
    std::atomic<bool> elsewhere{true};
    const auto caller = std::this_thread::get_id();
    OutfitBakeQueue queue([&](LogLine log) -> OutfitBakeQueue::Bake {
        return [&, log](const std::string& user, const std::vector<std::string>& wearables) -> std::optional<WornAppearance> {
            door.wait();
            if (std::this_thread::get_id() == caller) elsewhere = false;
            log(false, "baking " + user);
            if (user == "broken") throw std::runtime_error("no grid");
            if (user == "nothing") return std::nullopt;
            WornAppearance worn;
            worn.slots = user.size() + wearables.size();
            return worn;
        };
    });
    const auto first = queue.submit("abc");
    const auto second = queue.submit("broken");
    const auto third = queue.submit("nothing");
    const auto fourth = queue.submit("abc", {"shape", "skin"});
    // Reached while the first bake is held, so submitting waited for nothing.
    expect(queue.take_completed().empty(), "nothing is finished before a bake is");
    door.release();
    const auto results = wait_for(queue, 4);
    expect(results.size() == 4, "every bake comes back once, failed ones too");
    if (results.size() != 4) return;
    expect(elsewhere, "bakes run off the calling thread");
    expect(results[0].id == first && results[1].id == second && results[2].id == third &&
               results[3].id == fourth, "results come back in the order asked");
    expect(results[0].appearance && results[0].appearance->slots == 3, "the first bake's result");
    expect(!results[1].appearance && results[1].log.size() == 2 && results[1].log[1].first,
           "a bake that throws comes back empty, with its reason logged as a problem");
    expect(!results[2].appearance, "a bake of nothing comes back empty");
    expect(results[3].appearance && results[3].appearance->slots == 5,
           "a bake after a failed one still works");
    expect(results[3].log.size() == 1, "each result carries only its own log lines");
}

void opening_is_tried_again() {
    int opens = 0;
    OutfitBakeQueue queue([&](LogLine) -> OutfitBakeQueue::Bake {
        if (++opens == 1) throw std::runtime_error("the store is busy");
        return [](const std::string&, const std::vector<std::string>&) { return std::optional<WornAppearance>(WornAppearance{}); };
    });
    queue.submit("one");
    queue.submit("two");
    const auto results = wait_for(queue, 2);
    expect(results.size() == 2 && !results[0].appearance && results[1].appearance,
           "connections that would not open are tried again for the next bake");
}

void stopping_forgets_what_is_waiting() {
    std::atomic<int> baked{0};
    Door door;
    {
        OutfitBakeQueue queue([&](LogLine) -> OutfitBakeQueue::Bake {
            return [&](const std::string&, const std::vector<std::string>&) -> std::optional<WornAppearance> {
                ++baked;
                door.wait();
                return WornAppearance{};
            };
        });
        queue.submit("one");
        while (baked == 0) std::this_thread::sleep_for(std::chrono::milliseconds(1));
        queue.submit("two");
        std::thread opener([&] {
            std::this_thread::sleep_for(std::chrono::milliseconds(100));
            door.release();
        });
        opener.detach();
    }
    expect(baked == 1, "stopping finishes the bake in hand and starts no other");
}

// Two connections to one store, each on its own thread, storing the same content.
void two_threads_store_the_same_content() {
    const auto path = std::filesystem::temp_directory_path() /
        ("homeworldz-outfit-baker-" +
         std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    std::atomic<int> failed{0};
    {
        homeworldz::storage::RegionStorage one(path), two(path);
        std::atomic<int> ready{0};
        const auto store = [&](homeworldz::storage::RegionStorage& storage, char last) {
            for (int round = 0; round < 40; ++round) {
                std::vector<std::byte> content(200000, static_cast<std::byte>(round));
                const auto number = std::to_string(100 + round);
                const auto unique = "bbbbbbbb-0000-4000-8000-00000000" + number + last;
                ++ready;
                while (ready < (round + 1) * 2) std::this_thread::yield();
                try {
                    storage.store_asset(unique, "00000000-0000-0000-0000-000000000000", content);
                    if (storage.read_asset(unique) != content) ++failed;
                } catch (const std::exception& error) {
                    std::cerr << error.what() << '\n';
                    ++failed;
                }
            }
        };
        std::thread other([&] { store(two, 'b'); });
        store(one, 'a');
        other.join();
    }
    std::error_code ignored;
    std::filesystem::remove_all(path, ignored);
    expect(failed == 0, "content stored by two threads at once is whole");
}

}  // namespace

int main() {
    bakes_off_the_calling_thread_and_in_order();
    opening_is_tried_again();
    stopping_forgets_what_is_waiting();
    two_threads_store_the_same_content();
    if (ok) std::cerr << "outfit baker OK\n";
    return ok ? 0 : 1;
}
