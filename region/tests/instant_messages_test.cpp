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
    if (!outcome || outcome->delivered || !outcome->stored || outcome->online ||
        waiting.asked != "POST /api/v1/instant-messages" || waiting.sent != encode_personal_message(message))
        return 4;
    Canned refused(400, R"({"delivered":true})");
    if (send_personal_message(refused, message) || retrieve_kept_messages(refused, to)) return 5;

    // Braces and quotes in a message do not end it, and Go's own escapes of
    // the characters HTML minds are undone.
    Canned kept(200, R"({"messages":[{"id":"a","fromUserId":")" + from +
        R"(","fromName":"jim.tarber","message":"a } ] \" {b","sentAt":1000},{"id":"b","fromUserId":")" + from +
        R"(","fromName":"jim.tarber","message":"\u003c3 \u0026 more","sentAt":1764500000}]})");
    const auto got = retrieve_kept_messages(kept, to);
    if (kept.asked != "POST /api/v1/instant-messages/" + to + "/retrieve" || !got || got->size() != 2 ||
        (*got)[0].message != "a } ] \" {b" || (*got)[0].from_username != "jim.tarber" ||
        (*got)[0].sent_at != 1000 || (*got)[1].message != "<3 & more" || (*got)[1].sent_at != 1764500000 ||
        (*got)[1].from_id != from)
        return 6;
    Canned none(200, R"({"messages":[]})");
    const auto empty = retrieve_kept_messages(none, to);
    if (!empty || !empty->empty()) return 7;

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
