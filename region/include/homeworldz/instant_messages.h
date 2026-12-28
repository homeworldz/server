#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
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

std::string encode_personal_message(const PersonalMessage& message);
// nullopt when it does not name two people or is not a dialog of theirs.
std::optional<PersonalMessage> parse_personal_message(std::string_view body);

// What the grid did with a message: handed it to the recipient's region, kept
// it for them, and whether they are online at all.
struct MessageOutcome {
    bool delivered{};
    bool stored{};
    bool online{};
};
// nullopt when the grid refused the message.
std::optional<MessageOutcome> send_personal_message(grid::Transport& grid, const PersonalMessage& message);

struct KeptMessage {
    std::string from_id;
    std::string from_username;
    std::string message;
    std::uint32_t sent_at{};
};
// Everything the grid kept for someone, oldest first. The grid gives it once.
// nullopt when the grid did not answer as it should.
std::optional<std::vector<KeptMessage>> retrieve_kept_messages(grid::Transport& grid,
                                                              std::string_view user_id);

// The conversation two people share, as a viewer names it.
viewer::Uuid conversation_id(const viewer::Uuid& one, const viewer::Uuid& other);

// A message in pieces no longer than a viewer takes, none cut inside a
// character.
std::vector<std::string> message_pieces(std::string_view message, std::size_t limit = 1023);

} // namespace homeworldz::region
