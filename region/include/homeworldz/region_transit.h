#pragma once

#include "homeworldz/grid_client.h"
#include "homeworldz/scene.h"

#include <chrono>
#include <array>
#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace homeworldz::region {

// Where a thing that has left this region's extent goes next, and where it
// lands. The geometry is the same for an avatar and for a crate rolling off
// the edge — which border was crossed, which online neighbor owns the far
// side, and the same point expressed in that neighbor's coordinates — so one
// planner answers for both rather than two drifting apart.
struct BorderCrossing {
    grid::RegionNeighbor destination;
    std::array<float, 3> position{};
};

std::optional<BorderCrossing> plan_border_crossing(
    int source_grid_x, int source_grid_y, int source_size_x, int source_size_y,
    std::array<double, 3> source_position,
    std::span<const grid::RegionNeighbor> neighbors, double destination_inset = 0.3);

// Which sides an avatar standing at `position` may leave by: is there an online
// neighbour covering the map cell immediately beyond each one, from the cell it
// is standing on.
//
// Asked per position rather than per region because a rectangle's sides are not
// uniform — Nova B 2 lies south of Nova's western facet and nothing lies south
// of its eastern one — and answered from map coverage rather than a neighbour's
// compass word, which names where it sits relative to the whole region and says
// nothing about the cell an avatar actually stands on. Four faults in one
// evening came from those two shortcuts and from reading a neighbour's size,
// which is METRES, as a count of cells (2026-09-26).
struct OpenSides {
    bool west{};
    bool east{};
    bool south{};
    bool north{};
};

// `position` is clamped into the region (size in metres) before its cell is
// taken: an avatar a few centimetres past an open edge still stands in this
// region's cell. Taken unclamped, that position named the neighbour's cell,
// so the edge it was crossing read as closed and an adjacent one as open —
// containment pulled it back, the next tick reopened the edge, and the avatar
// bounced off the border twenty times a second until a step happened to
// overshoot by itself (the Nova/Lazy "wall", 2026-10-01).
OpenSides open_sides_at(int region_grid_x, int region_grid_y,
                        int region_size_x, int region_size_y,
                        std::array<double, 2> position,
                        std::span<const grid::RegionNeighbor> neighbors);

std::optional<std::array<float, 3>> resolve_region_teleport_position(
    int region_grid_x, int region_grid_y, int region_size_x, int region_size_y,
    std::uint64_t requested_handle, std::array<float, 3> requested_position);

// One thing a child circuit was shown: a rezzed object, or an avatar standing
// in the facet. `session_id` is the avatar's session and is empty for an
// object — which is what lets a farewell tell the recipient's own avatar apart
// from everything else it is looking at.
struct FacetOccupant {
    std::uint32_t local_id{};
    int facet{};
    std::string session_id;
};

// What a farewell to a child circuit on `facet` must name, so the viewer drops
// what this region will stop updating (ADR 0038).
//
// The recipient's own avatar is never named. Its object belongs to whichever
// circuit roots it, which is somewhere else by definition for a child, and a
// kill for it reads to that viewer as its own body being deleted. The
// codebase has made the neighbouring mistake before — a wearer's detaches
// broadcast to everyone including the wearer, which desynchronised Firestorm's
// attachment manager — so the exclusion is the rule's job, not each caller's.
std::vector<std::uint32_t> child_circuit_farewell_ids(
    std::span<const FacetOccupant> occupants, int facet,
    std::string_view recipient_session);

// What the scripts in a wearer's attachments were doing as it left, sent with
// the arrival preparation so they go on from there at the destination. A worn
// object has the same object id wherever it is worn, but its task items get new
// ids each time it is built, so a script is named by that object and the asset
// it runs: `item_id` here holds the script's asset id.
struct ArrivalScripts {
    // "crossing" or "teleport": what the scripts are told has changed.
    std::string kind;
    std::vector<scene::ScriptState> scripts;
    bool operator==(const ArrivalScripts&) const = default;
};
// The state carried for a script running `asset_id` in `object_id`, taken out
// of the set so two copies of one script in a prim each get their own, in
// order. Empty when none was carried.
std::string take_arrival_state(ArrivalScripts& arrival, std::string_view object_id,
                               std::string_view asset_id);
std::string encode_arrival_scripts(const ArrivalScripts& arrival);
// Nothing for a document that is not one, which includes the empty body a
// source that carries no scripts sends. Never a partial set.
std::optional<ArrivalScripts> parse_arrival_scripts(std::string_view document);

class InboundTransitRegistry {
public:
    bool stage(const grid::AvatarTransit& transit, std::string_view local_region_id,
               std::chrono::steady_clock::time_point now,
               std::chrono::seconds lifetime = std::chrono::seconds(30));
    const grid::AvatarTransit* authorize(std::string_view agent_id, std::string_view session_id,
                                        std::chrono::steady_clock::time_point now);
    std::optional<grid::AvatarTransit> consume(std::string_view session_id,
                                               std::chrono::steady_clock::time_point now);
    void remove(std::string_view session_id);
    std::size_t size(std::chrono::steady_clock::time_point now);

private:
    struct Entry {
        grid::AvatarTransit transit;
        std::chrono::steady_clock::time_point expires_at;
    };

    void purge(std::chrono::steady_clock::time_point now);
    std::unordered_map<std::string, Entry> entries_;
};

// One avatar riding an object across a border: the prim it sits on, by object
// id since local ids do not survive the crossing, and its pose relative to the
// linkset's root, a rotation's imaginary part as every entity rotation is.
// Its animations travel too, as the source was playing them: seated with the
// default sit instead, the rider visibly changes pose until the seat's script,
// restarted on the far side, puts its own back.
struct RiderAnimation {
    std::string animation_id;
    std::string source_id;
};
struct ObjectTransitSitter {
    std::string agent_id;
    std::string prim_object_id;
    std::array<double, 3> position{};
    std::array<double, 3> rotation{};
    std::vector<RiderAnimation> animations;
};

// What one of its scripts may do to an avatar, and the controls it has taken.
struct ScriptGrant {
    std::string object_id;
    std::string item_id;
    std::string agent_id;
    std::int32_t mask{};
    std::int32_t controls{};
    bool accept{};
    bool pass_on{};
    std::int32_t held{};  // of its controls, the ones it knows are down
};

// An object handed across a macro border, as it travels.
//
// The `linkset` field is the very asset a take writes — one format carries an
// object into inventory and across a border, so a crossing can never lose a
// field that a take preserves. What the asset deliberately does not hold is
// everything that makes this *this* object rather than a copy of it: its
// identity, its owner, where it is, and how it is moving. Those ride beside
// it, and a crossing that dropped any of them would arrive as a new object
// wearing the old one's shape.
struct ObjectTransit {
    std::string id;
    std::string source_region_id;
    std::string destination_region_id;
    // Preserved, never reissued. A viewer, the grid's object-rez records, and
    // anything holding a reference all name the root by this id; a crossing
    // that minted a fresh one would be a rez of a lookalike.
    std::string object_id;
    // Child ids in the same order as the linkset asset's parts after the root.
    std::vector<std::string> child_object_ids;
    std::string owner_id;
    std::uint64_t creation_date{};
    // Destination-local: the source rebases before sending, because only the
    // source knows which border was crossed.
    std::array<double, 3> position{};
    // The grid corner `position` is measured from: the facet the source
    // resolved as the neighbour (ADR 0036), not necessarily the destination's
    // own south-west corner. Read without it, a position in Lazy 2 landed in
    // Lazy, 256 m west (2026-10-17). Absent from an older source, meaning the
    // destination's own corner.
    std::optional<std::array<int, 2>> facet_grid;
    std::array<double, 4> rotation{0.0, 0.0, 0.0, 1.0};
    std::array<double, 3> linear_velocity{};
    std::array<double, 3> angular_velocity{};
    // Everyone seated on the object (ADR 0040): which prim each sits on and
    // where, relative to the root, so the destination seats each one as its
    // avatar arrives by its own crossing.
    std::vector<ObjectTransitSitter> sitters;
    std::string linkset;
    // So that a vehicle's driver goes on driving it. Absent from an older
    // source.
    std::vector<ScriptGrant> grants;
};

std::string encode_object_transit(const ObjectTransit& transit);
std::optional<ObjectTransit> parse_object_transit(std::string_view document);
// The object a source kept when it cancelled a crossing, from the cancel's
// body; empty when the body names none.
std::string object_cancel_object_id(std::string_view body);

// The destination half of an object crossing, which is two-phase for one
// reason: an object must never be alive in both regions at once, and must
// never be alive in neither.
//
// The source stages the object here first and only then removes its own copy;
// the removal is what authorizes activation. If the source dies in between,
// the staged entry expires having created nothing and the object is still at
// the source, which is the safe direction to fail. Arrivals are remembered
// past activation so that a retried activation — the source did not hear the
// reply — answers yes without rezzing a second object.
class InboundObjectRegistry {
public:
    bool stage(ObjectTransit transit, std::string_view local_region_id,
               std::chrono::steady_clock::time_point now,
               std::chrono::seconds lifetime = std::chrono::seconds(30));
    // The staged object, removed from staging. Empty for an unknown or expired
    // transit, and empty for one that already arrived — ask `arrived` to tell
    // those apart.
    std::optional<ObjectTransit> activate(std::string_view transit_id,
                                          std::chrono::steady_clock::time_point now);
    bool arrived(std::string_view transit_id) const;
    void note_arrival(std::string_view transit_id, std::chrono::steady_clock::time_point now,
                      std::chrono::seconds memory = std::chrono::seconds(300));
    // Drops a staged transit the source has given up on, so it cannot be
    // activated after all.
    void discard(std::string_view transit_id);
    std::size_t size(std::chrono::steady_clock::time_point now);

private:
    struct Entry {
        ObjectTransit transit;
        std::chrono::steady_clock::time_point expires_at;
    };

    void purge(std::chrono::steady_clock::time_point now);
    std::unordered_map<std::string, Entry> staged_;
    std::unordered_map<std::string, std::chrono::steady_clock::time_point> arrived_;
};

// A child agent (ADR 0038): a session this region knows whose avatar lives in a
// neighbour. It exists so that a crossing can *promote* it rather than build an
// avatar from nothing in the tick the viewer is told it has arrived — which is
// what a cold arrival does, and what no viewer was written to survive.
//
// `seed` is the capability seed this region minted for the child's own circuit.
// It is the field that makes establishment idempotent rather than repeatable:
// see establish().
struct ChildAgent {
    std::string agent_id;
    std::string session_id;
    std::uint32_t circuit_code{};
    // The region the avatar is actually in, so a child can tell a promotion it
    // expected from one it did not.
    std::string home_region_id;
    std::string seed;
    // Which facet of the *destination* this offer is for, named by that facet's
    // map corner because the source knows corners and not the destination's own
    // numbering. -1 means unstated, which resolves to facet 0.
    //
    // A faceted region is several sims to a viewer — a 2x1 is two region
    // objects with two handles and two ports — and each needs its own seed. One
    // seed per session per region handed the same URL to both, so whichever
    // region object received it second saw a seed it had never seen, cleared
    // its capabilities to refetch them, and was still empty when
    // AgentMovementComplete arrived. That is the crash (2026-09-07).
    int facet_grid_x{-1};
    int facet_grid_y{-1};
    // Resolved from the corner above by the destination, which is the only side
    // that knows its own facet numbering. Not carried on the wire.
    int facet{};
    // Where the avatar is, in absolute grid metres — its region's map corner
    // times 256 plus its local position. Absolute because a region-local number
    // needs both ends to agree *which* region, and they did not: the source was
    // measuring from a neighbour's facet corner and the destination reading it
    // against its own region corner, which put a viewer at the wrong facet
    // (2026-08-21). A single frame both ends already know cannot be misread.
    std::array<float, 3> position{};
    // Where the viewer is looking from, in the same absolute frame, and how far
    // it draws. A neighbour shows a child only what lies within draw distance
    // of the camera. Zero draw distance is "not stated" and shows everything,
    // which is what every child was shown before views existed.
    std::array<float, 3> camera{};
    float draw_distance{};
    // What the avatar is wearing, carried by the source rather than read here.
    // The source already holds it; a destination that fetched it would do one
    // grid read per neighbour per session, and those reads would land on the
    // sim tick, which already starves the viewer circuit under synchronous grid
    // I/O. Empty is a real answer — wearing nothing — which is why the parser
    // refuses a malformed set rather than returning a short one.
    std::vector<grid::WornAttachment> worn;
    // The appearance metadata, carried for the same reason the worn set is, and
    // stopping where Halcyon's JSON representation stops: it packs
    // `texture_entry`, `visual_params` and wearables into the interregion
    // message and leaves serialized attachment blobs to its protobuf path. The
    // texture entry is a list of asset ids and the visual params are a couple of
    // hundred bytes, so this carries what an appearance *is* and never the
    // assets it names — those the destination fetches like any other.
    //
    // Optional, but all-or-nothing: an avatar the source has not established an
    // appearance for yet sends none, and half an appearance is the same class of
    // fault as half a worn set.
    std::vector<std::byte> texture_entry;
    std::vector<std::uint8_t> visual_params;
    // The wire's CofVersion, named for what it is. A viewer discards an
    // appearance for its own avatar whose version does not exceed the highest it
    // has seen, so a promotion has to continue this number rather than restart
    // it — the mistake that made a crossing drop the seeded appearance.
    std::uint32_t cof_version{};
    // 0 = legacy (the viewer composites locally), 1 = server-side bake.
    std::uint8_t appearance_version{};

    bool has_appearance() const {
        return !texture_entry.empty() && !visual_params.empty();
    }
};

// The establishment call, region to region (ADR 0038). The source describes the
// visitor; the destination answers with the seed it minted.
//
// `seed` is deliberately not part of the request, and the parser drops one if it
// is sent: the seed belongs to the region that will serve it, and a source that
// could name it could name a capability path on a region it does not run.
std::string encode_child_agent_request(const ChildAgent& agent);
// reason, when given, receives a short token naming the first thing that was
// wrong — the difference between a request this build cannot read and one it
// will not accept, which the caller cannot otherwise tell apart or report.
std::optional<ChildAgent> parse_child_agent_request(std::string_view document,
                                                   std::string* reason = nullptr);

// The seed the destination minted, or empty when it answered without one, which
// a source must treat as a refusal: announcing a neighbour whose seed does not
// answer stalls the viewer.
//
// It carries only the seed. Which facet of a neighbour borders you is already
// answered — the grid resolves a neighbour to its facet, corner, extent and
// port — and having the destination name it too was a second authority for one
// fact, which is how a viewer got pointed at the wrong half of a neighbour
// (2026-08-21).
//
// held says the viewer already has a live circuit to that facet, so the source
// must not announce it again: a re-announcement of a region the viewer holds
// makes it reconnect and refetch that region's capabilities (2026-11-17).
std::string encode_child_agent_acceptance(std::string_view seed, bool held = false);
std::string parse_child_agent_acceptance(std::string_view document);
bool parse_child_agent_held(std::string_view document);

// What the home region tells a neighbour as the avatar moves: where it is,
// where its camera is, and how far it draws, all in absolute grid metres like
// ChildAgent::position. The neighbour filters what it shows the child by it.
struct ChildAgentView {
    std::array<float, 3> position{};
    std::array<float, 3> camera{};
    float draw_distance{};

    bool operator==(const ChildAgentView&) const = default;
};
std::string encode_child_agent_view(const ChildAgentView& view);
// Nullopt unless all three are present and finite, and draw distance positive:
// a view the neighbour cannot read must not replace one it can.
std::optional<ChildAgentView> parse_child_agent_view(std::string_view document);

// Whether a view has changed enough since `sent` to tell the neighbours again:
// the camera moved `camera_metres` or more, or the draw distance changed. Rate
// limited by the caller, so that a camera swept back and forth is not a stream
// of region-to-region calls.
bool child_view_changed(const ChildAgentView& sent, const ChildAgentView& current,
                        double camera_metres = 8.0);

// One thing a neighbour could show a child: an object linkset by its root, or
// an avatar. `requires_id` is non-zero for a subject that cannot be shown
// without another — a seated avatar without its seat — and is shown only when
// that one is.
struct InterestCandidate {
    std::uint32_t id{};
    std::array<double, 3> position{};
    double radius{};
    std::uint32_t requires_id{};
};

// What to introduce and what to remove so that a child holds exactly the
// candidates within draw distance of its camera. `camera` is in the same frame
// as the candidates. Draw distance zero or less shows everything.
//
// Entering is in candidate order with dependants after what they depend on, so
// a seat reaches the viewer before its rider. Leaving lists dependants first
// for the same reason in reverse, and includes known ids that are no longer
// candidates at all.
struct InterestChanges {
    std::vector<std::uint32_t> entering;
    std::vector<std::uint32_t> leaving;
};
InterestChanges child_interest_changes(std::span<const InterestCandidate> candidates,
                                       const std::unordered_set<std::uint32_t>& known,
                                       std::array<double, 3> camera, double draw_distance);

// How long a child agent survives without being heard from. Long enough that a
// quiet neighbour is not dropped, short enough that a session which ended stops
// being counted within minutes.
inline constexpr std::chrono::seconds default_child_lifetime{300};

class ChildAgentRegistry {
public:
    // Establish, or refresh what is already there, and return the child as this
    // region now holds it.
    //
    // Idempotent by session, and deliberately keeps the seed it first minted: a
    // source that retries — which it may, the call is a region-to-region POST —
    // must not be handed a second seed, because the viewer already opened a
    // circuit against the first and a replacement strands it. A neighbour that
    // restarted has no entry, mints a new seed, and answers with that; the
    // source cannot tell the difference and does not need to.
    const ChildAgent& establish(ChildAgent agent,
                                std::chrono::steady_clock::time_point now,
                                std::chrono::seconds lifetime = default_child_lifetime);
    // The session was heard from, so its child lives on. Answers whether there
    // was one to renew.
    //
    // This is what keeps a standing child alive. Without it the entry expired
    // on a fixed clock while the viewer still held the circuit it authorizes:
    // event polls to the neighbour began answering 404 about six minutes after
    // login, and Firestorm cancels a poll coroutine permanently on 404, so the
    // neighbour went dark with no way back short of a crossing (seen live,
    // 2026-08-22). The viewer's own traffic is the proof it is still there;
    // nothing else needs to send anything.
    bool renew(std::string_view session_id, std::chrono::steady_clock::time_point now,
               std::chrono::seconds lifetime = default_child_lifetime);
    // The home region said where the avatar is looking now. Renews as well:
    // the home only sends a view for a session that is still there. Answers
    // whether there was a child to update.
    bool update_view(std::string_view session_id, const ChildAgentView& view,
                     std::chrono::steady_clock::time_point now,
                     std::chrono::seconds lifetime = default_child_lifetime);
    const ChildAgent* find(std::string_view session_id,
                           std::chrono::steady_clock::time_point now);
    // The crossing arrived: this session is not a child here any more. Returns
    // what was held, once. A second promotion of one session finds nothing,
    // because an avatar cannot arrive twice and a retry that seemed to work
    // would leave a child and a root for the same session.
    std::optional<ChildAgent> promote(std::string_view session_id,
                                      std::chrono::steady_clock::time_point now);
    // The seed held for each facet this session is a child on, by facet; empty
    // when it is not a child here. Read before promote(), which drops them: a
    // crossing promotes onto a facet the viewer reached with one of these.
    std::map<int, std::string> seeds_of(std::string_view session_id,
                                        std::chrono::steady_clock::time_point now);
    void remove(std::string_view session_id);
    std::size_t size(std::chrono::steady_clock::time_point now);
    // Every live child. The region that owns an object is the region that must
    // say it moved, and that includes saying so to viewers whose avatar is
    // somewhere else — which is what a child circuit is for.
    std::vector<ChildAgent> live(std::chrono::steady_clock::time_point now);

private:
    struct Entry {
        ChildAgent agent;
        std::chrono::steady_clock::time_point expires_at;
        // Minted seeds by facet. One record per session is right — one avatar,
        // one presence — but a session can be a child on several facets of this
        // region at once, and each of those is a separate sim to the viewer
        // with a separate seed. Keeping one seed per record handed both facets
        // the same URL.
        std::map<int, std::string> seeds;
    };

    void purge(std::chrono::steady_clock::time_point now);
    std::unordered_map<std::string, Entry> entries_;
};

// Which facet holds a region-local position in metres, for a region of
// `columns` x `rows` 256 m tiles whose facets are numbered row by row from its
// corner (ADR 0036). Each axis is clamped onto the region, so a position a
// little outside it still names the nearest facet, and the result is never
// beyond `facet_count - 1`. Choosing by one axis only — what this replaced —
// put every point of a 4x2's northern row in its southern row.
int facet_at_position(double x, double y, int columns, int rows, int facet_count);

// Whether `region_id` is one of `neighbors`. A departure keeps its viewer
// circuit here, as a child, only when the avatar went next door: a child
// circuit exists so a neighbour's viewer can see across the line, and a
// viewer that teleported away holds the region it left as a stale copy. On a
// return, Firestorm reuses that copy, clears its capabilities for the new seed
// but leaves them marked received, and its first appearance request finds
// nothing (2026-10-14).
bool region_borders(const std::vector<grid::RegionNeighbor>& neighbors,
                    std::string_view region_id);

// A home region telling a neighbour that a session's child there is finished.
// `home_region_id` and `destination_region_id` are empty when the session
// ended, as on logout; both are set when it moved somewhere that does not
// border the home.
struct ChildRelease {
    std::string session_id;
    std::string home_region_id;
    std::string destination_region_id;
};

// The target after "/api/v1/child-agents/": a session id, optionally followed
// by "?home=<region id>&destination=<region id>". Nullopt for an empty session.
std::optional<ChildRelease> parse_child_release_target(std::string_view target);
std::string child_release_target(const ChildRelease& release);

enum class ChildReleaseAction {
    // The session ended: drop the record, as a release always did.
    forget,
    // Not this home's to release: nothing held, the avatar is here, or another
    // region has claimed the child since.
    ignore,
    // The avatar's new region borders this one, or is this one, and is about
    // to claim the child. Closing it would hand the viewer a second seed for a
    // region it already holds when that claim arrives.
    keep,
    // Nothing that borders here holds the avatar any more: tell the viewer to
    // drop this region, and drop the circuit.
    close,
};

// `destination_borders_here` is whether the release's destination is this
// region or one of its neighbours; the caller holds the neighbour list.
ChildReleaseAction decide_child_release(const ChildRelease& release, const ChildAgent* held,
                                        bool avatar_here, bool destination_borders_here);

// Whether the delayed close of a far departure goes ahead. Not if the avatar is
// back, and not if the child here has been claimed since by a region other than
// the one the avatar left for, or by one that borders here: either way this
// region is somewhere the viewer should still see.
bool far_departure_closes(const ChildAgent* held, std::string_view destination_region_id,
                          bool avatar_here, const std::vector<grid::RegionNeighbor>& neighbors);

class CapabilityArrivalGate {
public:
    bool mark_seed_served(std::string_view session_id, std::string_view visit_id);
    bool consume_seed(std::string_view session_id, std::string_view visit_id);
    // Whether that seed has been served, leaving it served.
    bool seed_served(std::string_view session_id, std::string_view visit_id) const;
    void clear_session(std::string_view session_id);
    std::size_t size() const;

private:
    static std::string key(std::string_view session_id, std::string_view visit_id);
    std::unordered_set<std::string> served_seeds_;
};

} // namespace homeworldz::region
