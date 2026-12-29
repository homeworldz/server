#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_set>
#include <vector>

#include "homeworldz/grid_client.h"
#include "homeworldz/viewer_protocol.h"

namespace homeworldz::region {

// Instant messages between people, as the grid and the regions pass them on
// (POST /api/v1/instant-messages, the same document to either).
struct PersonalMessage {
    std::string from_id;
    std::string from_name;
    std::string to_id;
    std::string from_region_id;
    int dialog{};
    std::string message;
};

// The dialogs of a conversation between two people: the message, a do not
// disturb answer, and the two that say someone is typing.
bool is_personal_dialog(int dialog);
// The offer of friendship and its acceptance, which travel the same way.
constexpr int friendship_offered = 38;
constexpr int friendship_accepted = 39;

std::string encode_personal_message(const PersonalMessage& message);
// nullopt when it does not name two people or is not a dialog of theirs.
std::optional<PersonalMessage> parse_personal_message(std::string_view body);

// What the grid did with a message: handed it to the recipient's region, kept
// it for them, and whether they are online at all.
struct MessageOutcome {
    bool delivered{};
    bool stored{};
    bool online{};
    bool already_friends{};
    // They do not let the sender see when they are online, and are said to be
    // offline whatever became of it.
    bool status_hidden{};
};
// nullopt when the grid refused the message.
std::optional<MessageOutcome> send_personal_message(grid::Transport& grid, const PersonalMessage& message);

struct KeptMessage {
    std::string from_id;
    std::string from_username;
    std::string message;
    std::uint32_t sent_at{};
};
struct Kept {
    std::vector<KeptMessage> messages;
    std::vector<KeptMessage> offers; // of friendship
    std::vector<std::string> online_friends;
};
// Everything the grid kept for someone, oldest first. The grid gives a message
// once; at a login it also gives every offer not answered and who is online.
// nullopt when the grid did not answer as it should.
std::optional<Kept> retrieve_kept_messages(grid::Transport& grid, std::string_view user_id, bool login);

// What the grid tells a region of one user's friend.
struct FriendNotice {
    std::string to_id;
    std::string friend_id;
    std::string kind; // online, offline, removed or rights
    int rights{};
};
std::optional<FriendNotice> parse_friend_notice(std::string_view body);

// Does something to a friendship (accept, decline, remove), true when the grid
// did it.
bool change_friendship(grid::Transport& grid, std::string_view user_id, std::string_view friend_id,
                       std::string_view action, std::string_view name = {});
// Lets a friend do what `rights` says, and answers with the rights the grid
// kept. nullopt when it kept none of it.
std::optional<int> grant_friend_rights(grid::Transport& grid, std::string_view user_id,
                                       std::string_view friend_id, int rights);

// Where a friend is, in metres across the grid. `known` is false when the
// grid will not or cannot say; nullopt when it did not answer as it should.
struct FriendPlace {
    bool known{};
    double x{};
    double y{};
};
std::optional<FriendPlace> locate_friend(grid::Transport& grid, std::string_view user_id,
                                         std::string_view friend_id);

// The friends of a user who do not let them see when they are online. nullopt
// when the grid did not answer as it should.
std::optional<std::unordered_set<std::string>> friends_hiding(grid::Transport& grid, std::string_view user_id);

// Whether someone is online, as far as a user may know: a friend who hides from
// them is not. nullopt when the grid did not answer as it should.
std::optional<bool> seen_online(grid::Transport& grid, std::string_view user_id, std::string_view who);

// The conversation two people share, as a viewer names it.
viewer::Uuid conversation_id(const viewer::Uuid& one, const viewer::Uuid& other);

// A message in pieces no longer than a viewer takes, none cut inside a
// character.
std::vector<std::string> message_pieces(std::string_view message, std::size_t limit = 1023);

} // namespace homeworldz::region
