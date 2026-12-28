#include "homeworldz/script_http.h"

#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include <netinet/in.h>
#include <sys/socket.h>
#endif

#include <curl/curl.h>

#include <algorithm>
#include <cctype>
#include <deque>
#include <filesystem>
#include <mutex>
#include <thread>
#include <utility>

namespace homeworldz::region {

namespace {

std::string lowered(std::string_view text) {
    std::string result(text);
    for (auto& character : result)
        character = static_cast<char>(std::tolower(static_cast<unsigned char>(character)));
    return result;
}

bool ipv4_is_local(const std::uint8_t* a) {
    return a[0] == 0 || a[0] == 10 || a[0] == 127 ||          // this network, private, loopback
           (a[0] == 100 && (a[1] & 0xC0) == 64) ||           // 100.64/10, shared (carrier NAT)
           (a[0] == 169 && a[1] == 254) ||                   // link-local, cloud metadata
           (a[0] == 172 && (a[1] & 0xF0) == 16) ||           // 172.16/12, private
           (a[0] == 192 && a[1] == 0 && a[2] == 0) ||        // 192.0.0/24, protocol assignments
           (a[0] == 192 && a[1] == 168) ||                   // private
           (a[0] == 198 && (a[1] & 0xFE) == 18) ||           // 198.18/15, benchmarking
           a[0] >= 224;                                      // multicast, reserved, broadcast
}

} // namespace

HttpEgressPolicy parse_http_egress(std::string_view allowed_hosts, bool reject_local,
                                   bool https_only, bool require_post_quantum) {
    HttpEgressPolicy policy;
    policy.reject_local = reject_local;
    policy.https_only = https_only || require_post_quantum;
    policy.require_post_quantum = require_post_quantum;
    std::string name;
    const auto finish = [&] {
        if (!name.empty()) policy.allowed_hosts.push_back(lowered(name));
        name.clear();
    };
    for (const auto character : allowed_hosts) {
        if (character == ',' || std::isspace(static_cast<unsigned char>(character))) finish();
        else name.push_back(character);
    }
    finish();
    return policy;
}

bool http_post_quantum_enforceable() {
    // Only OpenSSL is known to honour the list of key exchange groups; a
    // library that ignored it would connect classically and look the same.
    const auto* built = curl_version_info(CURLVERSION_NOW);
    return built && built->ssl_version && std::string_view(built->ssl_version).starts_with("OpenSSL/");
}

bool http_host_allowed(const HttpEgressPolicy& policy, std::string_view host) {
    const auto name = lowered(host);
    if (name.empty()) return false;
    for (const auto& allowed : policy.allowed_hosts) {
        if (allowed == "*" || allowed == name) return true;
        // "*.example.com" is the hosts beneath example.com, not example.com
        // itself and not notexample.com.
        if (allowed.size() > 2 && allowed.starts_with("*.") && name.size() >= allowed.size() &&
            name.ends_with(std::string_view(allowed).substr(1)))
            return true;
    }
    return false;
}

bool http_address_is_local(std::span<const std::uint8_t> address) {
    if (address.size() == 4) return ipv4_is_local(address.data());
    if (address.size() != 16) return true;
    const auto* a = address.data();
    const bool leading_zeros = std::all_of(a, a + 10, [](std::uint8_t byte) { return byte == 0; });
    // ::, ::1 and the deprecated IPv4-compatible form.
    if (leading_zeros && a[10] == 0 && a[11] == 0) return true;
    // ::ffff:a.b.c.d, IPv4-mapped.
    if (leading_zeros && a[10] == 0xFF && a[11] == 0xFF) return ipv4_is_local(a + 12);
    // 64:ff9b::/96, NAT64.
    if (a[0] == 0 && a[1] == 0x64 && a[2] == 0xFF && a[3] == 0x9B &&
        std::all_of(a + 4, a + 12, [](std::uint8_t byte) { return byte == 0; }))
        return ipv4_is_local(a + 12);
    // 2002::/16, 6to4, which carries its IPv4 address next.
    if (a[0] == 0x20 && a[1] == 0x02) return ipv4_is_local(a + 2);
    return (a[0] & 0xFE) == 0xFC ||                 // fc00::/7, unique local
           (a[0] == 0xFE && (a[1] & 0xC0) == 0x80) || // fe80::/10, link-local
           a[0] == 0xFF;                            // multicast
}

std::optional<std::string> http_url_host(std::string_view url, bool https_only) {
    CURLU* parsed = curl_url();
    if (!parsed) return std::nullopt;
    std::optional<std::string> host;
    char* scheme = nullptr;
    char* name = nullptr;
    if (curl_url_set(parsed, CURLUPART_URL, std::string(url).c_str(), 0) == CURLUE_OK &&
        curl_url_get(parsed, CURLUPART_SCHEME, &scheme, 0) == CURLUE_OK &&
        curl_url_get(parsed, CURLUPART_HOST, &name, 0) == CURLUE_OK) {
        const auto protocol = lowered(scheme);
        if (protocol == "https" || (protocol == "http" && !https_only)) {
            host = lowered(name);
            if (host->size() > 2 && host->front() == '[' && host->back() == ']')
                host = host->substr(1, host->size() - 2);
            if (host->empty()) host.reset();
        }
    }
    curl_free(scheme);
    curl_free(name);
    curl_url_cleanup(parsed);
    return host;
}

namespace {

constexpr std::size_t most_at_once = 32;
constexpr int most_redirects = 5;

struct Transfer {
    ScriptHttpRequest request;
    const HttpEgressPolicy* policy{};
    CURL* easy{};
    curl_slist* headers{};
    std::string body;
    bool truncated{};
    bool refused_address{};
    int redirects{};
};

std::size_t on_body(char* data, std::size_t size, std::size_t count, void* user) {
    auto& transfer = *static_cast<Transfer*>(user);
    const auto arrived = size * count;
    const auto room = transfer.request.body_limit > transfer.body.size()
                          ? transfer.request.body_limit - transfer.body.size() : 0;
    transfer.body.append(data, (std::min)(arrived, room));
    if (arrived > room) {
        // Enough has been read; the rest is not fetched.
        transfer.truncated = true;
        return 0;
    }
    return arrived;
}

// Every connection a transfer makes is opened here, with the address it is
// about to connect to: the one place the address cannot differ from the one
// that was checked.
curl_socket_t on_socket(void* user, curlsocktype, curl_sockaddr* address) {
    auto& transfer = *static_cast<Transfer*>(user);
    if (transfer.policy->reject_local) {
        bool local = true;
        if (address->family == AF_INET && address->addrlen >= sizeof(sockaddr_in)) {
            const auto* v4 = reinterpret_cast<const sockaddr_in*>(&address->addr);
            const auto* bytes = reinterpret_cast<const std::uint8_t*>(&v4->sin_addr);
            local = http_address_is_local({bytes, 4});
        } else if (address->family == AF_INET6 && address->addrlen >= sizeof(sockaddr_in6)) {
            const auto* v6 = reinterpret_cast<const sockaddr_in6*>(&address->addr);
            const auto* bytes = reinterpret_cast<const std::uint8_t*>(&v6->sin6_addr);
            local = http_address_is_local({bytes, 16});
        }
        if (local) {
            transfer.refused_address = true;
            return CURL_SOCKET_BAD;
        }
    }
    return static_cast<curl_socket_t>(socket(address->family, address->socktype, address->protocol));
}

} // namespace

struct ScriptHttp::State {
    HttpEgressPolicy policy;
    CURLM* multi{};
    std::mutex mutex;
    std::deque<ScriptHttpRequest> incoming;
    std::vector<ScriptHttpResponse> finished;
    bool stopping{};
    std::thread worker;
    // The worker's own.
    std::deque<std::unique_ptr<Transfer>> waiting;
    std::vector<std::unique_ptr<Transfer>> active;

    void answer(const ScriptHttpRequest& request, int status, bool truncated, std::string body) {
        // A body cut in the middle of a character loses the pieces of it.
        if (truncated)
            while (!body.empty() && (static_cast<unsigned char>(body.back()) & 0x80) != 0) {
                const bool lead = (static_cast<unsigned char>(body.back()) & 0xC0) == 0xC0;
                body.pop_back();
                if (lead) break;
            }
        const std::lock_guard lock(mutex);
        finished.push_back({request.id, request.object_id, request.item_id, status, truncated,
                            std::move(body)});
    }

    void begin(std::unique_ptr<Transfer> transfer) {
        const auto host = http_url_host(transfer->request.url, policy.https_only);
        if (!host || !http_host_allowed(policy, *host)) {
            answer(transfer->request, 499, false,
                   host ? "This region does not let scripts reach " + *host
                        : std::string(policy.https_only ? "This region lets scripts reach https addresses only"
                                                        : "Not an http or https address"));
            return;
        }
        if (policy.require_post_quantum && !http_post_quantum_enforceable()) {
            answer(transfer->request, 499, false,
                   "This region requires post-quantum key exchange, which this build cannot enforce");
            return;
        }
        auto* easy = curl_easy_init();
        if (!easy) {
            answer(transfer->request, 499, false, {});
            return;
        }
        transfer->easy = easy;
        transfer->policy = &policy;
        const auto& request = transfer->request;
        curl_easy_setopt(easy, CURLOPT_URL, request.url.c_str());
        curl_easy_setopt(easy, CURLOPT_PROTOCOLS_STR, policy.https_only ? "https" : "http,https");
        curl_easy_setopt(easy, CURLOPT_PROXY, "");
        curl_easy_setopt(easy, CURLOPT_FOLLOWLOCATION, 0L);
        curl_easy_setopt(easy, CURLOPT_NOSIGNAL, 1L);
        curl_easy_setopt(easy, CURLOPT_CONNECTTIMEOUT, 10L);
        curl_easy_setopt(easy, CURLOPT_TIMEOUT, 60L);
        curl_easy_setopt(easy, CURLOPT_SSL_VERIFYPEER, request.verify_certificate ? 1L : 0L);
        curl_easy_setopt(easy, CURLOPT_SSL_VERIFYHOST, request.verify_certificate ? 2L : 0L);
        if (policy.require_post_quantum) {
            // The hybrid groups and nothing else: a server that offers none
            // of them fails the handshake, as does a library too old to
            // know their names.
            const bool held =
                curl_easy_setopt(easy, CURLOPT_SSLVERSION, static_cast<long>(CURL_SSLVERSION_TLSv1_3)) == CURLE_OK &&
                curl_easy_setopt(easy, CURLOPT_SSL_EC_CURVES,
                                 "X25519MLKEM768:SecP256r1MLKEM768:SecP384r1MLKEM1024") == CURLE_OK;
            if (!held) {
                answer(request, 499, false,
                       "This region requires post-quantum key exchange, which this build cannot enforce");
                curl_easy_cleanup(easy);
                return;
            }
        }
#ifndef _WIN32
        // A packaged build of the library may know no certificate store of
        // its own; the system's is named when it is where Debian keeps it.
        static const bool system_store = std::filesystem::exists("/etc/ssl/certs/ca-certificates.crt");
        if (system_store) curl_easy_setopt(easy, CURLOPT_CAINFO, "/etc/ssl/certs/ca-certificates.crt");
#endif
        curl_easy_setopt(easy, CURLOPT_WRITEFUNCTION, on_body);
        curl_easy_setopt(easy, CURLOPT_WRITEDATA, transfer.get());
        curl_easy_setopt(easy, CURLOPT_OPENSOCKETFUNCTION, on_socket);
        curl_easy_setopt(easy, CURLOPT_OPENSOCKETDATA, transfer.get());
        curl_easy_setopt(easy, CURLOPT_PRIVATE, transfer.get());
        if (request.method == "HEAD") {
            curl_easy_setopt(easy, CURLOPT_NOBODY, 1L);
        } else if (request.method != "GET" || !request.body.empty()) {
            curl_easy_setopt(easy, CURLOPT_POSTFIELDSIZE_LARGE,
                             static_cast<curl_off_t>(request.body.size()));
            curl_easy_setopt(easy, CURLOPT_COPYPOSTFIELDS, request.body.c_str());
            curl_easy_setopt(easy, CURLOPT_CUSTOMREQUEST, request.method.c_str());
        }
        for (const auto& line : request.headers)
            transfer->headers = curl_slist_append(transfer->headers, line.c_str());
        // The library adds this to a body of any size, and a server that
        // does not answer it stalls the request for a second.
        transfer->headers = curl_slist_append(transfer->headers, "Expect:");
        curl_easy_setopt(easy, CURLOPT_HTTPHEADER, transfer->headers);
        if (curl_multi_add_handle(multi, easy) != CURLM_OK) {
            answer(request, 499, false, {});
            curl_slist_free_all(transfer->headers);
            curl_easy_cleanup(easy);
            return;
        }
        active.push_back(std::move(transfer));
    }

    void end(CURL* easy, CURLcode result) {
        const auto found = std::find_if(active.begin(), active.end(),
            [&](const auto& candidate) { return candidate->easy == easy; });
        if (found == active.end()) return;
        auto transfer = std::move(*found);
        active.erase(found);
        long status = 0;
        curl_easy_getinfo(easy, CURLINFO_RESPONSE_CODE, &status);
        char* onward = nullptr;
        curl_easy_getinfo(easy, CURLINFO_REDIRECT_URL, &onward);
        const std::string next = onward ? onward : "";
        curl_multi_remove_handle(multi, easy);
        curl_easy_cleanup(easy);
        curl_slist_free_all(transfer->headers);
        transfer->easy = nullptr;
        transfer->headers = nullptr;
        const bool answered = result == CURLE_OK || (result == CURLE_WRITE_ERROR && transfer->truncated);
        if (!answered || status == 0) {
            answer(transfer->request, 499, false,
                   transfer->refused_address
                       ? std::string("This region does not let scripts reach local addresses")
                       : policy.require_post_quantum && result == CURLE_SSL_CONNECT_ERROR
                             ? std::string("No post-quantum key exchange could be agreed, which this region requires")
                             : std::string(curl_easy_strerror(result)));
            return;
        }
        // A redirect is followed here rather than by the library, so that
        // where it leads is put to the allow list like the first address.
        const bool redirect = status == 301 || status == 302 || status == 303 || status == 307 ||
                              status == 308;
        if (redirect && !next.empty() && transfer->redirects < most_redirects) {
            auto follow = std::make_unique<Transfer>();
            follow->request = std::move(transfer->request);
            // What a script told one host in confidence is not passed to
            // another.
            if (http_url_host(follow->request.url) != http_url_host(next))
                std::erase_if(follow->request.headers, [](const std::string& line) {
                    const auto name = lowered(line.substr(0, line.find(':')));
                    return name == "authorization" || name == "cookie";
                });
            follow->request.url = next;
            follow->redirects = transfer->redirects + 1;
            if (status != 307 && status != 308 && follow->request.method != "HEAD") {
                follow->request.method = "GET";
                follow->request.body.clear();
            }
            begin(std::move(follow));
            return;
        }
        answer(transfer->request, static_cast<int>(status), transfer->truncated,
               std::move(transfer->body));
    }

    void run() {
        for (;;) {
            {
                const std::lock_guard lock(mutex);
                if (stopping) break;
                for (auto& request : incoming) {
                    auto transfer = std::make_unique<Transfer>();
                    transfer->request = std::move(request);
                    waiting.push_back(std::move(transfer));
                }
                incoming.clear();
            }
            while (!waiting.empty() && active.size() < most_at_once) {
                auto transfer = std::move(waiting.front());
                waiting.pop_front();
                begin(std::move(transfer));
            }
            int running = 0;
            curl_multi_perform(multi, &running);
            int left = 0;
            while (const auto* message = curl_multi_info_read(multi, &left))
                if (message->msg == CURLMSG_DONE) end(message->easy_handle, message->data.result);
            curl_multi_poll(multi, nullptr, 0, 500, nullptr);
        }
        for (auto& transfer : active) {
            curl_multi_remove_handle(multi, transfer->easy);
            curl_easy_cleanup(transfer->easy);
            curl_slist_free_all(transfer->headers);
        }
        active.clear();
    }
};

ScriptHttp::ScriptHttp(HttpEgressPolicy policy) : state_(std::make_unique<State>()) {
    static std::once_flag once;
    std::call_once(once, [] { curl_global_init(CURL_GLOBAL_DEFAULT); });
    state_->policy = std::move(policy);
    state_->multi = curl_multi_init();
    if (state_->multi) state_->worker = std::thread([state = state_.get()] { state->run(); });
}

ScriptHttp::~ScriptHttp() {
    {
        const std::lock_guard lock(state_->mutex);
        state_->stopping = true;
    }
    if (state_->multi) curl_multi_wakeup(state_->multi);
    if (state_->worker.joinable()) state_->worker.join();
    if (state_->multi) curl_multi_cleanup(state_->multi);
}

void ScriptHttp::submit(ScriptHttpRequest request) {
    if (!state_->multi) {
        state_->answer(request, 499, false, {});
        return;
    }
    {
        const std::lock_guard lock(state_->mutex);
        state_->incoming.push_back(std::move(request));
    }
    curl_multi_wakeup(state_->multi);
}

std::vector<ScriptHttpResponse> ScriptHttp::take() {
    const std::lock_guard lock(state_->mutex);
    return std::exchange(state_->finished, {});
}

} // namespace homeworldz::region
