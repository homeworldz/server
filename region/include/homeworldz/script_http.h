#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace homeworldz::region {

// Where this region's scripts may send HTTP requests (llHTTPRequest). A
// script runs on the region's own machine, behind whatever that machine can
// reach, so the rule is the operator's and it starts closed.
struct HttpEgressPolicy {
    // The hosts scripts may name: "example.com" for that host alone,
    // "*.example.com" for the hosts beneath it, "*" for any. Empty reaches
    // nothing.
    std::vector<std::string> allowed_hosts;
    // Refuse a connection to an address that is not a public one, whatever
    // name led to it. Judged on the address being connected to, so a public
    // name that resolves inward is refused like any other.
    bool reject_local{true};
    // Refuse plain http, so that nothing a script sends or is sent crosses
    // the network in the clear. A redirect to http is refused too.
    bool https_only{false};
    // Refuse any connection whose TLS key exchange is not a post-quantum
    // hybrid, so that what is recorded today cannot be read by a quantum
    // computer later. Plain http is refused with it. A build whose TLS
    // library cannot hold a connection to that sends nothing at all.
    bool require_post_quantum{false};
};

// The allow list as the region's settings give it: names parted by commas
// or spaces.
HttpEgressPolicy parse_http_egress(std::string_view allowed_hosts, bool reject_local,
                                   bool https_only = false,
                                   bool require_post_quantum = false);

// Whether this build's TLS library can be held to a post-quantum key
// exchange.
bool http_post_quantum_enforceable();

bool http_host_allowed(const HttpEgressPolicy& policy, std::string_view host);

// Whether an address, 4 or 16 bytes in network order, is anything but a
// public unicast one: loopback, private, link-local, shared, multicast,
// reserved, or an IPv6 form that carries such an IPv4 address. Any other
// length is taken as local.
bool http_address_is_local(std::span<const std::uint8_t> address);

// The host of an http or https URL as the transfer library reads it, in
// lower case and without the brackets of an IPv6 literal; nullopt for
// anything else, and for http when only https will do.
std::optional<std::string> http_url_host(std::string_view url, bool https_only = false);

struct ScriptHttpRequest {
    std::string id;
    std::string object_id;
    std::string item_id;
    std::string url;
    std::string method{"GET"};
    std::string body;
    // Whole header lines, "Name: value".
    std::vector<std::string> headers;
    std::size_t body_limit{2048};
    bool verify_certificate{true};
};

struct ScriptHttpResponse {
    std::string id;
    std::string object_id;
    std::string item_id;
    // The server's status, or 499 when there was no answer to give.
    int status{};
    bool truncated{};
    std::string body;
};

// Carries requests out on a thread of its own and holds the answers until
// they are taken.
class ScriptHttp {
public:
    explicit ScriptHttp(HttpEgressPolicy policy);
    ~ScriptHttp();
    ScriptHttp(const ScriptHttp&) = delete;
    ScriptHttp& operator=(const ScriptHttp&) = delete;

    void submit(ScriptHttpRequest request);
    std::vector<ScriptHttpResponse> take();

private:
    struct State;
    std::unique_ptr<State> state_;
};

} // namespace homeworldz::region
