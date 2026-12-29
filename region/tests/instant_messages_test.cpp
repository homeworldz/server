#include "homeworldz/instant_messages.h"

#include <string>
#include <utility>

namespace {
class Canned final : public homeworldz::grid::Transport {
public:
    Canned(int status, std::string body) : status_(status), body_(std::move(body)) {}
    homeworldz::grid::HttpResponse send(std::string_view method, std::string_view path,
                                        std::string_view body) override {
        asked = std::string(method) + " " + std::string(path);
        sent = body;
        return {status_, body_};
    }
    std::string asked;
    std::string sent;

private:
    int status_;
    std::string body_;
};
} // namespace

int main() {
    using namespace homeworldz::region;
    const std::string from = "22222222-2222-4222-8222-222222222222";
    const std::string to = "11111111-1111-4111-8111-111111111111";

    // What one side writes the other reads, quotes and line breaks included.
    const PersonalMessage message{from, "Jim Tarber", to, {}, 0, "say \"hi\" \\ {there}\nr\xC3\xA9ply"};
    const auto read = parse_personal_message(encode_personal_message(message));
    if (!read || read->from_id != from || read->from_name != "Jim Tarber" || read->to_id != to ||
        read->dialog != 0 || read->message != message.message)
        return 1;
    auto other = message;
    other.dialog = 3; // a group invitation is not a conversation
    if (parse_personal_message(encode_personal_message(other))) return 2;
    other = message;
    other.to_id = "nobody";
    if (parse_personal_message(encode_personal_message(other)) || parse_personal_message("{}")) return 3;

    Canned waiting(200, R"({"delivered":false,"stored":true,"online":false})");
    const auto outcome = send_personal_message(waiting, message);
    if (!outcome || outcome->delivered || !outcome->stored || outcome->online || outcome->status_hidden ||
        waiting.asked != "POST /api/v1/instant-messages" || waiting.sent != encode_personal_message(message))
        return 4;
    Canned refused(400, R"({"delivered":true})");
    if (send_personal_message(refused, message) || retrieve_kept_messages(refused, to, false)) return 5;

    // Braces and quotes in a message do not end it, and Go's own escapes of
    // the characters HTML minds are undone.
    Canned kept(200, R"({"messages":[{"id":"a","fromUserId":")" + from +
        R"(","fromName":"jim.tarber","message":"a } ] \" {b","sentAt":1000},{"id":"b","fromUserId":")" + from +
        R"(","fromName":"jim.tarber","message":"\u003c3 \u0026 more","sentAt":1764500000}],"offers":[{"id":"","fromUserId":")" + from +
        R"(","fromName":"jim.tarber","message":"friends?","sentAt":7}],"onlineFriends":[{"userId":")" + from + R"("}]})");
    const auto all = retrieve_kept_messages(kept, to, true);
    if (!all || kept.asked != "POST /api/v1/instant-messages/" + to + "/retrieve?login=1" ||
        all->offers.size() != 1 || all->offers[0].message != "friends?" || all->offers[0].from_id != from ||
        all->online_friends != std::vector<std::string>{from})
        return 10;
    const auto got = std::optional(all->messages);
    if (got->size() != 2 ||
        (*got)[0].message != "a } ] \" {b" || (*got)[0].from_username != "jim.tarber" ||
        (*got)[0].sent_at != 1000 || (*got)[1].message != "<3 & more" || (*got)[1].sent_at != 1764500000 ||
        (*got)[1].from_id != from)
        return 6;
    Canned none(200, R"({"messages":[]})");
    const auto empty = retrieve_kept_messages(none, to, false);
    if (!empty || !empty->messages.empty() || !empty->offers.empty() || !empty->online_friends.empty() ||
        none.asked != "POST /api/v1/instant-messages/" + to + "/retrieve")
        return 7;

    // Friendship.
    other = message;
    other.dialog = friendship_offered;
    if (!parse_personal_message(encode_personal_message(other))) return 11;
    Canned friends(409, R"({"code":"already_friends"})");
    const auto again = send_personal_message(friends, other);
    if (!again || !again->already_friends || again->stored) return 12;
    const auto notice = parse_friend_notice(R"({"toUserId":")" + to + R"(","friendId":")" + from +
                                            R"(","kind":"rights","rights":1})");
    if (!notice || notice->to_id != to || notice->friend_id != from || notice->kind != "rights" ||
        notice->rights != 1 ||
        parse_friend_notice(R"({"toUserId":")" + to + R"(","friendId":")" + from + R"(","kind":"other"})"))
        return 13;
    Canned done(204, "");
    if (!change_friendship(done, to, from, "accept", "Spicy Chicken") ||
        done.asked != "POST /api/v1/friends/" + to + "/" + from + "/accept" ||
        done.sent != R"({"name":"Spicy Chicken"})" ||
        change_friendship(friends, to, from, "remove"))
        return 14;

    // Who hides, and a message to one of them.
    Canned hidden(200, R"({"delivered":false,"stored":true,"online":false,"statusHidden":true})");
    const auto quiet = send_personal_message(hidden, message);
    if (!quiet || !quiet->status_hidden || quiet->online) return 15;
    Canned hiding(200, R"({"friends":[{"userId":")" + from + R"("}]})");
    const auto who = friends_hiding(hiding, to);
    if (!who || *who != std::unordered_set<std::string>{from} ||
        hiding.asked != "GET /api/v1/friends/" + to + "/hiding" || friends_hiding(refused, to))
        return 16;
    Canned nobody(200, R"({"friends":[]})");
    if (const auto open = friends_hiding(nobody, to); !open || !open->empty()) return 17;

    Canned present(200, R"({"online":true})"), absent(200, R"({"online":false})");
    if (seen_online(present, to, from) != true || seen_online(absent, to, from) != false ||
        present.asked != "GET /api/v1/friends/" + to + "/" + from + "/online" || seen_online(refused, to, from))
        return 21;

    // Rights are what the grid kept, not what was asked.
    Canned kept_rights(200, R"({"rights":3})");
    if (grant_friend_rights(kept_rights, to, from, 2) != 3 || kept_rights.sent != R"({"rights":2})" ||
        kept_rights.asked != "POST /api/v1/friends/" + to + "/" + from + "/rights" ||
        grant_friend_rights(refused, to, from, 2))
        return 18;
    Canned placed(200, R"({"x":230528.5,"y":230410.25})");
    const auto place = locate_friend(placed, to, from);
    Canned unplaced(404, R"({"code":"location_unknown"})");
    const auto nowhere = locate_friend(unplaced, to, from);
    if (!place || !place->known || place->x != 230528.5 || place->y != 230410.25 ||
        placed.asked != "GET /api/v1/friends/" + to + "/" + from + "/location" ||
        !nowhere || nowhere->known || locate_friend(refused, to, from))
        return 19;

    // Both ends of a conversation call it by the same name.
    const auto one = *homeworldz::viewer::parse_uuid(from), two = *homeworldz::viewer::parse_uuid(to);
    if (conversation_id(one, two) != conversation_id(two, one) || conversation_id(one, two) == one ||
        homeworldz::viewer::format_uuid(conversation_id(one, two)) != "33333333-3333-0333-0333-333333333333" ||
        conversation_id(one, one) != one)
        return 8;

    const auto pieces = message_pieces("abcd\xC3\xA9" "f", 5);
    if (pieces.size() != 2 || pieces[0] != "abcd" || pieces[1] != "\xC3\xA9" "f" ||
        message_pieces("abc").size() != 1 || !message_pieces("").empty())
        return 9;
    return 0;
}
