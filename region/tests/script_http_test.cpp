#include "homeworldz/script_http.h"

#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
using socket_handle = SOCKET;
constexpr socket_handle no_socket = INVALID_SOCKET;
void close_socket(socket_handle handle) { closesocket(handle); }
#else
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>
using socket_handle = int;
constexpr socket_handle no_socket = -1;
void close_socket(socket_handle handle) { close(handle); }
#endif

#include <array>
#include <atomic>
#include <chrono>
#include <cstdlib>
#include <iostream>
#include <mutex>
#include <thread>

namespace region = homeworldz::region;

namespace {
int failures = 0;
void check(bool condition, const char* what) {
    if (condition) return;
    ++failures;
    std::cerr << "FAILED: " << what << '\n';
}

// A web server on the loopback address, answering by path.
struct Listener {
    socket_handle listening{no_socket};
    int port{};
    std::atomic<int> connections{0};
    std::mutex mutex;
    std::string last_request;
    std::thread thread;

    Listener() {
        listening = socket(AF_INET, SOCK_STREAM, 0);
        sockaddr_in address{};
        address.sin_family = AF_INET;
        address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        socklen_t size = sizeof(address);
        if (listening == no_socket ||
            bind(listening, reinterpret_cast<sockaddr*>(&address), sizeof(address)) != 0 ||
            listen(listening, 8) != 0 ||
            getsockname(listening, reinterpret_cast<sockaddr*>(&address), &size) != 0)
            return;
        port = ntohs(address.sin_port);
        thread = std::thread([this] { serve(); });
    }
    ~Listener() {
        // A last connection wakes the accept, which then finds the door shut.
        const auto port_was = port;
        port = 0;
        const auto knock = socket(AF_INET, SOCK_STREAM, 0);
        sockaddr_in address{};
        address.sin_family = AF_INET;
        address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        address.sin_port = htons(static_cast<std::uint16_t>(port_was));
        connect(knock, reinterpret_cast<sockaddr*>(&address), sizeof(address));
        if (thread.joinable()) thread.join();
        close_socket(knock);
        close_socket(listening);
    }
    void serve() {
        for (;;) {
            const auto client = accept(listening, nullptr, nullptr);
            if (client == no_socket || port == 0) {
                if (client != no_socket) close_socket(client);
                return;
            }
            ++connections;
            std::string request;
            std::array<char, 2048> buffer{};
            while (request.find("\r\n\r\n") == std::string::npos) {
                const auto got = recv(client, buffer.data(), static_cast<int>(buffer.size()), 0);
                if (got <= 0) break;
                request.append(buffer.data(), static_cast<std::size_t>(got));
            }
            std::string answer;
            if (request.starts_with("GET /elsewhere"))
                answer = "HTTP/1.1 302 Found\r\nLocation: http://localhost:" + std::to_string(port) +
                         "/\r\nContent-Length: 0\r\nConnection: close\r\n\r\n";
            else if (request.starts_with("GET /same"))
                answer = "HTTP/1.1 302 Found\r\nLocation: /\r\nContent-Length: 0\r\n"
                         "Connection: close\r\n\r\n";
            else if (request.starts_with("GET /long"))
                answer = "HTTP/1.1 200 OK\r\nContent-Length: 5000\r\nConnection: close\r\n\r\n" +
                         std::string(5000, 'x');
            else
                answer = "HTTP/1.1 200 OK\r\nContent-Length: 5\r\nConnection: close\r\n\r\nhello";
            {
                const std::lock_guard lock(mutex);
                last_request = request;
            }
            send(client, answer.data(), static_cast<int>(answer.size()), 0);
            close_socket(client);
        }
    }
    std::string url(const std::string& path) const {
        return "http://127.0.0.1:" + std::to_string(port) + path;
    }
};

region::ScriptHttpResponse fetch(region::ScriptHttp& http, region::ScriptHttpRequest request) {
    http.submit(std::move(request));
    const auto until = std::chrono::steady_clock::now() + std::chrono::seconds(20);
    while (std::chrono::steady_clock::now() < until) {
        auto answers = http.take();
        if (!answers.empty()) return answers.front();
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    return {};
}

std::array<std::uint8_t, 4> v4(int a, int b, int c, int d) {
    return {static_cast<std::uint8_t>(a), static_cast<std::uint8_t>(b), static_cast<std::uint8_t>(c),
            static_cast<std::uint8_t>(d)};
}
std::array<std::uint8_t, 16> v6(std::initializer_list<int> leading, std::initializer_list<int> trailing = {}) {
    std::array<std::uint8_t, 16> bytes{};
    std::size_t at = 0;
    for (const auto byte : leading) bytes[at++] = static_cast<std::uint8_t>(byte);
    at = 16 - trailing.size();
    for (const auto byte : trailing) bytes[at++] = static_cast<std::uint8_t>(byte);
    return bytes;
}
} // namespace

int main() {
#ifdef _WIN32
    WSADATA winsock{};
    WSAStartup(MAKEWORD(2, 2), &winsock);
#endif
    // The allow list.
    const auto listed = region::parse_http_egress(" Example.com, *.api.example.org\tother.test ", true);
    check(listed.allowed_hosts.size() == 3 && listed.reject_local, "names are parted by commas and spaces");
    check(region::http_host_allowed(listed, "example.com") &&
          region::http_host_allowed(listed, "EXAMPLE.COM"), "a listed host is allowed, in any case");
    check(!region::http_host_allowed(listed, "www.example.com") &&
          !region::http_host_allowed(listed, "example.com.evil.test") &&
          !region::http_host_allowed(listed, "notexample.com"), "and only that host");
    check(region::http_host_allowed(listed, "v1.api.example.org") &&
          !region::http_host_allowed(listed, "api.example.org") &&
          !region::http_host_allowed(listed, "evilapi.example.org"),
          "a starred name is the hosts beneath it");
    check(!region::http_host_allowed(region::parse_http_egress("", true), "example.com") &&
          !region::http_host_allowed(listed, ""), "an empty list reaches nothing");
    check(region::http_host_allowed(region::parse_http_egress("*", true), "anything.test"),
          "a star alone is any host");

    // Local addresses.
    for (const auto& local : {v4(127, 0, 0, 1), v4(10, 1, 2, 3), v4(172, 16, 0, 1), v4(172, 31, 255, 255),
                              v4(192, 168, 1, 1), v4(169, 254, 169, 254), v4(100, 64, 0, 1),
                              v4(0, 0, 0, 0), v4(224, 0, 0, 1), v4(255, 255, 255, 255), v4(198, 18, 0, 1)})
        check(region::http_address_is_local(local), "an inward IPv4 address is local");
    for (const auto& open : {v4(8, 8, 8, 8), v4(172, 32, 0, 1), v4(172, 15, 0, 1), v4(100, 128, 0, 1),
                             v4(192, 169, 0, 1), v4(198, 20, 0, 1), v4(1, 1, 1, 1)})
        check(!region::http_address_is_local(open), "a public IPv4 address is not");
    check(region::http_address_is_local(v6({}, {1})) && region::http_address_is_local(v6({})) &&
          region::http_address_is_local(v6({0xFE, 0x80}, {1})) &&
          region::http_address_is_local(v6({0xFD, 0x12}, {1})) &&
          region::http_address_is_local(v6({0xFF, 0x02}, {1})), "inward IPv6 addresses are local");
    check(region::http_address_is_local(v6({}, {0xFF, 0xFF, 127, 0, 0, 1})) &&
          region::http_address_is_local(v6({0, 0x64, 0xFF, 0x9B}, {10, 0, 0, 1})) &&
          region::http_address_is_local(v6({0x20, 0x02, 192, 168, 0, 1})),
          "as is an IPv6 address that carries an inward IPv4 one");
    check(!region::http_address_is_local(v6({0x20, 0x01, 0x48, 0x60, 0x48, 0x60}, {0x88, 0x88})) &&
          !region::http_address_is_local(v6({}, {0xFF, 0xFF, 8, 8, 8, 8})), "public IPv6 addresses are not");
    check(region::http_address_is_local(std::span<const std::uint8_t>{}), "no address at all is local");

    // The host of an address.
    check(region::http_url_host("https://Example.com:8443/a?b") == "example.com" &&
          region::http_url_host("http://user@example.com/") == "example.com" &&
          region::http_url_host("http://[::1]:80/") == "::1", "the host is read from the address");
    check(!region::http_url_host("ftp://example.com/") && !region::http_url_host("file:///etc/passwd") &&
          !region::http_url_host("example.com") && !region::http_url_host(""),
          "only http and https addresses have one");

    // Requests, against a server on the loopback address.
    Listener listener;
    check(listener.port != 0, "the test's server listens");
    {
        region::ScriptHttp http(region::parse_http_egress("127.0.0.1", false));
        region::ScriptHttpRequest request;
        request.id = "one";
        request.object_id = "object";
        request.item_id = "item";
        request.url = listener.url("/");
        request.headers = {"X-Test: yes"};
        const auto answer = fetch(http, request);
        std::string seen;
        {
            const std::lock_guard lock(listener.mutex);
            seen = listener.last_request;
        }
        check(answer.id == "one" && answer.object_id == "object" && answer.item_id == "item" &&
              answer.status == 200 && answer.body == "hello" && !answer.truncated,
              "an allowed request is answered");
        check(seen.find("X-Test: yes\r\n") != std::string::npos, "with the headers it was given");

        request.url = listener.url("/long");
        request.body_limit = 100;
        const auto cut = fetch(http, request);
        check(cut.status == 200 && cut.truncated && cut.body == std::string(100, 'x'),
              "a long body is cut at the limit");

        request.url = listener.url("/same");
        const auto followed = fetch(http, request);
        check(followed.status == 200 && followed.body == "hello", "a redirect to an allowed host is followed");

        // The redirect leads to "localhost", which the list does not name.
        const auto before = listener.connections.load();
        request.url = listener.url("/elsewhere");
        const auto strayed = fetch(http, request);
        check(strayed.status == 499 && listener.connections.load() == before + 1,
              "a redirect to a host off the list is not followed");

        request.url = "http://localhost:" + std::to_string(listener.port) + "/";
        const auto unlisted = fetch(http, request);
        check(unlisted.status == 499 && listener.connections.load() == before + 1,
              "a host off the list is not reached");

        request.url = "file:///etc/hostname";
        check(fetch(http, request).status == 499, "nor anything that is not http");
    }
    {
        // The same server, allowed by name, with local addresses refused.
        region::ScriptHttp http(region::parse_http_egress("*", true));
        const auto before = listener.connections.load();
        region::ScriptHttpRequest request;
        request.id = "two";
        request.url = listener.url("/");
        const auto refused = fetch(http, request);
        check(refused.status == 499 && listener.connections.load() == before,
              "a local address is refused before any connection");
        request.url = "http://localhost:" + std::to_string(listener.port) + "/";
        const auto named = fetch(http, request);
        check(named.status == 499 && listener.connections.load() == before,
              "as is a name that resolves to one");
    }
    {
        // The same server again, where only https will do: it speaks http.
        region::ScriptHttp http(region::parse_http_egress("*", false, true));
        const auto before = listener.connections.load();
        region::ScriptHttpRequest request;
        request.id = "three";
        request.url = listener.url("/");
        const auto plain = fetch(http, request);
        check(plain.status == 499 && listener.connections.load() == before,
              "plain http is refused where only https will do");
        check(region::http_url_host("https://example.com/", true) == "example.com" &&
              !region::http_url_host("http://example.com/", true) &&
              !region::http_url_host("HTTP://example.com/", true), "and an https address is not");
    }
    {
        // Where the key exchange must be post-quantum, plain http has none.
        const auto policy = region::parse_http_egress("*", false, false, true);
        check(policy.https_only && policy.require_post_quantum,
              "requiring post-quantum key exchange refuses plain http with it");
        region::ScriptHttp http(policy);
        const auto before = listener.connections.load();
        region::ScriptHttpRequest request;
        request.id = "four";
        request.url = listener.url("/");
        check(fetch(http, request).status == 499 && listener.connections.load() == before,
              "so a plain http server is not reached");
    }
    // Out to the real web, with certificates checked, only when asked: a
    // build machine may have no way out.
    if (std::getenv("HOMEWORLDZ_TEST_LIVE_HTTP")) {
        region::ScriptHttp http(region::parse_http_egress("example.com", true));
        region::ScriptHttpRequest request;
        request.id = "live";
        request.url = "https://example.com/";
        const auto answer = fetch(http, request);
        check(answer.status == 200 && !answer.body.empty(), "a public https address is reached");
        std::cout << "live: status " << answer.status << ", " << answer.body.size() << " bytes"
                  << (answer.status == 499 ? ", " + answer.body : std::string{}) << '\n';
    }
    if (std::getenv("HOMEWORLDZ_TEST_LIVE_HTTP")) {
        // A host known to offer a hybrid key exchange is reached where the
        // build can insist on one, and nothing is where it cannot. The
        // second host is printed, not judged: who offers what changes.
        region::ScriptHttp http(region::parse_http_egress("*", true, false, true));
        const bool enforceable = region::http_post_quantum_enforceable();
        region::ScriptHttpRequest request;
        request.id = "quantum";
        request.url = "https://pq.cloudflareresearch.com/";
        const auto hybrid = fetch(http, request);
        check(hybrid.status == (enforceable ? 200 : 499),
              "post-quantum key exchange is agreed where it can be required, and nothing sent where it cannot");
        std::cout << "post-quantum enforceable: " << enforceable << ", hybrid host: status "
                  << hybrid.status << (hybrid.status == 499 ? ", " + hybrid.body : std::string{}) << '\n';
        if (const char* other = std::getenv("HOMEWORLDZ_TEST_CLASSICAL_HOST")) {
            request.url = std::string("https://") + other + "/";
            const auto classical = fetch(http, request);
            std::cout << other << ": status " << classical.status
                      << (classical.status == 499 ? ", " + classical.body : std::string{}) << '\n';
        }
    }
    if (failures == 0) std::cout << "script http: all checks passed\n";
    return failures == 0 ? 0 : 1;
}
