#include "homeworldz/instant_messages.h"

#include "homeworldz/api_models.h"
#include "homeworldz/session_protocol.h"

namespace homeworldz::region {
namespace {

// The objects of a flat array of objects, by their braces; braces inside a
// string are the string's.
std::vector<std::string_view> objects_of(std::string_view body, std::string_view name) {
    std::vector<std::string_view> objects;
    const auto marker = "\"" + std::string(name) + "\":[";
    const auto start = body.find(marker);
    if (start == std::string_view::npos) return objects;
    bool quoted = false;
    int depth = 0;
    std::size_t opened = 0;
    for (auto at = start + marker.size(); at < body.size(); ++at) {
        const char character = body[at];
        if (quoted) {
            if (character == '\\') ++at;
            else if (character == '"') quoted = false;
        } else if (character == '"') {
            quoted = true;
        } else if (character == '{') {
            if (depth++ == 0) opened = at;
        } else if (character == '}') {
            if (--depth == 0) objects.push_back(body.substr(opened, at - opened + 1));
        } else if (character == ']' && depth == 0) {
            break;
        }
    }
    return objects;
}

} // namespace

bool is_personal_dialog(int dialog) {
    return dialog == 0 || dialog == 20 || dialog == 41 || dialog == 42;
}

std::string encode_personal_message(const PersonalMessage& message) {
    return "{\"fromUserId\":" + api::json_string(message.from_id) +
           ",\"fromName\":" + api::json_string(message.from_name) +
           ",\"toUserId\":" + api::json_string(message.to_id) +
           ",\"fromRegionId\":" + api::json_string(message.from_region_id) +
           ",\"dialog\":" + std::to_string(message.dialog) +
           ",\"message\":" + api::json_string(message.message) + "}";
}

std::optional<PersonalMessage> parse_personal_message(std::string_view body) {
    PersonalMessage message;
    message.from_id = session::json_field(body, "fromUserId");
    message.from_name = session::json_field(body, "fromName");
    message.to_id = session::json_field(body, "toUserId");
    message.from_region_id = session::json_field(body, "fromRegionId");
    message.message = session::json_field(body, "message");
    const auto dialog = session::json_number(body, "dialog");
    if (!dialog || !viewer::parse_uuid(message.from_id) || !viewer::parse_uuid(message.to_id))
        return std::nullopt;
    message.dialog = static_cast<int>(*dialog);
    if (!is_personal_dialog(message.dialog) && message.dialog != friendship_offered &&
        message.dialog != friendship_accepted)
        return std::nullopt;
    return message;
}

std::optional<MessageOutcome> send_personal_message(grid::Transport& grid, const PersonalMessage& message) {
    const auto response = grid.send("POST", "/api/v1/instant-messages", encode_personal_message(message));
    if (response.status_code == 409) return MessageOutcome{.already_friends = true};
    if (response.status_code != 200) return std::nullopt;
    const auto said = [&](std::string_view name) {
        return response.body.find("\"" + std::string(name) + "\":true") != std::string::npos;
    };
    return MessageOutcome{said("delivered"), said("stored"), said("online"), false, said("statusHidden")};
}

std::optional<Kept> retrieve_kept_messages(grid::Transport& grid, std::string_view user_id, bool login) {
    const auto response = grid.send("POST", "/api/v1/instant-messages/" + std::string(user_id) +
                                                "/retrieve" + (login ? "?login=1" : ""), {});
    if (response.status_code != 200) return std::nullopt;
    const auto read = [&](std::string_view name) {
        std::vector<KeptMessage> list;
        for (const auto object : objects_of(response.body, name))
            list.push_back({session::json_field(object, "fromUserId"), session::json_field(object, "fromName"),
                            session::json_field(object, "message"),
                            static_cast<std::uint32_t>(session::json_number(object, "sentAt").value_or(0.0))});
        return list;
    };
    Kept kept{read("messages"), read("offers"), {}};
    for (const auto object : objects_of(response.body, "onlineFriends"))
        kept.online_friends.push_back(session::json_field(object, "userId"));
    return kept;
}

std::optional<FriendNotice> parse_friend_notice(std::string_view body) {
    FriendNotice notice{session::json_field(body, "toUserId"), session::json_field(body, "friendId"),
                        session::json_field(body, "kind"),
                        static_cast<int>(session::json_number(body, "rights").value_or(0.0))};
    if (!viewer::parse_uuid(notice.to_id) || !viewer::parse_uuid(notice.friend_id) ||
        (notice.kind != "online" && notice.kind != "offline" && notice.kind != "removed" &&
         notice.kind != "rights"))
        return std::nullopt;
    return notice;
}

bool change_friendship(grid::Transport& grid, std::string_view user_id, std::string_view friend_id,
                       std::string_view action, std::string_view name) {
    const auto status = grid.send("POST", "/api/v1/friends/" + std::string(user_id) + "/" +
                                              std::string(friend_id) + "/" + std::string(action),
                                  "{\"name\":" + api::json_string(name) + "}").status_code;
    return status == 200 || status == 204;
}

std::optional<int> grant_friend_rights(grid::Transport& grid, std::string_view user_id,
                                       std::string_view friend_id, int rights) {
    const auto response = grid.send("POST", "/api/v1/friends/" + std::string(user_id) + "/" +
                                                std::string(friend_id) + "/rights",
                                    "{\"rights\":" + std::to_string(rights) + "}");
    const auto kept = session::json_number(response.body, "rights");
    if (response.status_code != 200 || !kept) return std::nullopt;
    return static_cast<int>(*kept);
}

std::optional<FriendPlace> locate_friend(grid::Transport& grid, std::string_view user_id,
                                         std::string_view friend_id) {
    const auto response = grid.send("GET", "/api/v1/friends/" + std::string(user_id) + "/" +
                                               std::string(friend_id) + "/location", {});
    if (response.status_code == 404) return FriendPlace{};
    const auto x = session::json_number(response.body, "x"), y = session::json_number(response.body, "y");
    if (response.status_code != 200 || !x || !y) return std::nullopt;
    return FriendPlace{true, *x, *y};
}

std::optional<std::unordered_set<std::string>> friends_hiding(grid::Transport& grid, std::string_view user_id) {
    const auto response = grid.send("GET", "/api/v1/friends/" + std::string(user_id) + "/hiding", {});
    if (response.status_code != 200) return std::nullopt;
    std::unordered_set<std::string> hiding;
    for (const auto object : objects_of(response.body, "friends"))
        hiding.insert(session::json_field(object, "userId"));
    return hiding;
}

std::optional<bool> seen_online(grid::Transport& grid, std::string_view user_id, std::string_view who) {
    const auto response = grid.send("GET", "/api/v1/friends/" + std::string(user_id) + "/" +
                                               std::string(who) + "/online", {});
    if (response.status_code != 200) return std::nullopt;
    return response.body.find("\"online\":true") != std::string::npos;
}

viewer::Uuid conversation_id(const viewer::Uuid& one, const viewer::Uuid& other) {
    if (one == other) return one;
    viewer::Uuid shared{};
    for (std::size_t at = 0; at < shared.size(); ++at) shared[at] = one[at] ^ other[at];
    return shared;
}

std::vector<std::string> message_pieces(std::string_view message, std::size_t limit) {
    std::vector<std::string> pieces;
    while (!message.empty()) {
        std::size_t cut = message.size();
        if (cut > limit) {
            cut = limit;
            while (cut > 0 && (static_cast<unsigned char>(message[cut]) & 0xC0) == 0x80) --cut;
            if (cut == 0) cut = limit;
        }
        pieces.emplace_back(message.substr(0, cut));
        message.remove_prefix(cut);
    }
    return pieces;
}

} // namespace homeworldz::region
