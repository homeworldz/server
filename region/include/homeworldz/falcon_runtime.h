#pragma once

#include "homeworldz/script_runtime.h"
#include "homeworldz/script/bytecode.h"
#include "homeworldz/script/vm.h"

#include <array>
#include <optional>
#include <vector>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <string_view>

namespace homeworldz::script {

struct FalconHostMessage {
    Identity identity;
    bool owner_only{};
    std::int32_t channel{};
    std::string text;
    // How far it carries, in metres: 10 for a whisper, 20 for llSay, 100 for
    // a shout, and zero or less for the whole region (llRegionSay).
    double range{20.0};
    // llRegionSayTo: the one avatar or object it is for. Empty for everyone
    // in range.
    std::string target;
};

// A seat a script set with llSitTarget on the prim it lives in. The runtime
// does not know what a prim is; it reports the call and the region applies it,
// which is the same split the chat sink already uses.
struct FalconSitTarget {
    Identity identity;
    std::array<double, 3> position{};
    std::array<double, 4> rotation{};
};

// What a script asks of the grid's register of names, or sends through the
// grid to an object in another region (ADR 0041). The region passes it on
// without waiting and gives what comes back to grid_answer().
struct FalconGridCall {
    enum class Kind { Register, Release, Find, SendName, SendObject };
    Kind kind{};
    // Which call of the script's this is; 0 when no script waits for it.
    std::uint64_t token{};
    Identity sender;
    // Register: the name answers only to its owner's objects.
    bool owner_only{};
    // The name, whose it is, and its scope: HW_SCOPE_GRID or HW_SCOPE_NEARBY.
    std::string owner;
    std::string name;
    std::int32_t scope{};
    // SendObject: the script, or every script when it is NULL_KEY.
    std::string region;
    std::string object;
    std::string script;
    std::string message;
};

// A name held here that other regions can send to.
struct FalconGridName {
    std::string owner;
    std::string name;
    std::string object;
    std::string script;
    bool owner_only{};
    std::int32_t scope{};
};

// A message the grid brought from another region.
struct FalconMessage {
    // Who sent it. The owner is NULL_KEY when the grid could not confirm it.
    std::string region;
    std::string object;
    std::string script;
    std::string owner;
    // Who it is for: a name, or when that is empty an object and script.
    std::string to_owner;
    std::string to_name;
    std::string to_object;
    std::string to_script;
    std::string text;
    std::int32_t to_scope{};
};

struct FalconDelivery {
    // One of the HW_ results.
    std::int32_t result{};
    // Whether what it was for is here. An object on its way to another
    // region is not, though its scripts have yet to be taken away.
    bool held{};
};

struct FalconRezResult {
    bool compiled{};
    bool running{};
    std::string diagnostic;
    // The same error as a viewer's script editor reads it,
    // "(row, column) : ERROR : message" with both counted from 0, which is
    // what lets a click on the error move the cursor to it. Without a known
    // position it is the diagnostic alone.
    std::string viewer_error;
    // Whether the script went on from a captured state instead of starting
    // at state_entry.
    bool restored{};
};

struct FalconTickResult {
    std::size_t scripts_visited{};
    std::uint64_t instructions{};
    std::size_t trapped{};
    // The objects holding a script that changed state this tick. The events a
    // state handles differ, so whether the object takes touches may have.
    std::vector<std::string> state_changed;
};

class FalconRuntime {
public:
    using HostSink = std::function<void(FalconHostMessage)>;
    using SitTargetSink = std::function<void(FalconSitTarget)>;
    // Every other host function: the calling script's identity, the function's
    // name, and its evaluated arguments. The region answers with a value for a
    // function that returns one, and nothing for one that does not. A function
    // the region does not answer that the compiler accepted returns its type's
    // default to the script rather than leaving its stack short. A function
    // that cannot answer at once returns HostResult::suspend(token) and calls
    // resume() when it can; one with a forced delay returns HostResult::sleep.
    using RegionCall = std::function<HostResult(
        const Identity&, const std::string& name, const std::vector<Value>& args)>;
    // Seconds on a clock that only moves forward. Sleeps and timers are
    // counted on it; the default is the machine's steady clock.
    using Clock = std::function<double()>;

    explicit FalconRuntime(HostSink host_sink = {}, SitTargetSink sit_target_sink = {},
                           RegionCall region_call = {});
    ~FalconRuntime();
    FalconRuntime(const FalconRuntime&) = delete;
    FalconRuntime& operator=(const FalconRuntime&) = delete;

    void set_clock(Clock clock);
    // This region's own key, which object_message gives as where a message
    // came from.
    void set_region_id(std::string region_id);
    // Takes the calls scripts make on the grid. It must not call back into the
    // runtime. Without one, whatever needs the grid cannot be reached.
    using GridSink = std::function<void(FalconGridCall)>;
    void set_grid(GridSink grid);
    // What came of one: a HW_ result, and for Find the object's key or
    // nothing. A script that has stopped waiting is not told, but its names
    // still follow what the grid did.
    void grid_answer(const FalconGridCall& call, std::int32_t result, const std::string& key = {});
    FalconDelivery deliver_message(const FalconMessage& message);
    // The names held here that other regions can send to, for the grid to check its own against.
    std::vector<FalconGridName> grid_names() const;
    // Whether they have changed in a way the grid has not been told of,
    // since this was last asked.
    bool take_names_changed();
    bool has_grid_names(std::string_view object_id) const;
    // Lets go of such a name when the grid says it is not here, unless it came
    // to be held here less than `held_for` seconds ago.
    void drop_grid_name(std::string_view owner, std::string_view name, std::int32_t scope,
                        double held_for = 0.0);
    // Completes a host call a script is suspended in, with the value the
    // function returns or nothing for one that returns none. False when that
    // script is not waiting on that token.
    bool resume(std::string_view object_id, std::string_view inventory_item_id,
                std::uint64_t token, std::optional<Value> value);

    // Starts a script. With `saved_state` (what capture() gave, here or in
    // another region) the script goes on from exactly there: its globals, the
    // instruction it had reached, a sleep or timer part-way through, and the
    // events still waiting for it. A state that does not fit, because it was
    // written for other source or by another bytecode ABI, is set aside and
    // the script starts at state_entry. The names it had registered
    // (hwRegisterName) come back only with `keep_names`: for the same object
    // after a restart or a crossing, and not for a copy of it, which would
    // take them from the original. A name another script holds here by now
    // stays with that one. A script captured waiting for the grid goes on as
    // if it had not been told what happened (HW_ERR_UNKNOWN).
    FalconRezResult rez(Identity identity, std::string_view source, bool enabled,
                        std::string_view saved_state = {}, bool keep_names = false);
    // Everything one script would need to go on elsewhere, as opaque bytes;
    // empty when there is no such script or its state is too large to carry.
    // The script itself is untouched and keeps running.
    std::string capture(std::string_view object_id, std::string_view inventory_item_id);
    bool set_enabled(std::string_view object_id, std::string_view inventory_item_id,
                     bool enabled);
    bool erase(std::string_view object_id, std::string_view inventory_item_id);
    // Whether a script is there and running: started, and not stopped by an
    // error.
    bool running(std::string_view object_id, std::string_view inventory_item_id) const;
    // llResetOtherScript: a script started over from its default state, as
    // llResetScript does for the script that calls it.
    bool reset(std::string_view object_id, std::string_view inventory_item_id);
    // Stops every script in an object that has left the scene. Returns how
    // many there were. `moving` is for one that goes on in another region:
    // its names go with it, so the grid is not told they are free.
    std::size_t erase_object(std::string_view object_id, bool moving = false);
    // Holds an object's scripts still while the land does not let them run, or
    // lets them go on from where they were. One its owner has stopped stays
    // stopped. True when that changed anything.
    bool hold_object(std::string_view object_id, bool held);
    // Stops an object's running scripts where they are, for a hand-off that
    // may yet be called off, and returns the inventory items of the ones it
    // stopped. set_enabled starts each again from where it was.
    std::vector<std::string> suspend_object(std::string_view object_id);
    // Whether an object carries scripts and whether any enabled script declares a
    // touch handler. The region advertises these to Firestorm as the SCRIPTED and
    // HANDLE_TOUCH object-update flags so the viewer enables the Touch action and
    // sends ObjectGrab in the first place.
    struct ScriptStatus {
        bool scripted{};
        bool handles_touch{};
    };
    ScriptStatus object_script_status(std::string_view object_id) const;
    // Queues touch_start(total_number) for every enabled compiled script in the
    // named object whose program declares that handler. Events are queued rather
    // than dispatched immediately so an in-flight handler is never clobbered;
    // run_tick() drains one queued event per idle script. Returns the number of
    // scripts that accepted the event.
    std::size_t dispatch_touch_start(std::string_view object_id,
                                     std::int32_t total_number = 1,
                                     const std::vector<Value>& detected = {});
    // What the llDetected functions answer for one avatar or object an event
    // is about: a list of its key, name, owner, position, rotation, velocity,
    // type (AGENT, ACTIVE and so on) and the link number touched.
    static Value detected(std::string key, std::string name, std::string owner,
                          const std::array<double, 3>& position,
                          const std::array<double, 4>& rotation,
                          const std::array<double, 3>& velocity, std::int32_t type,
                          std::int32_t link);
    // The same with where a touch landed added to it: the face, the texture
    // (UV) and surface (ST) coordinates, and the point, its normal and its
    // binormal in the region. The llDetectedTouch functions answer from it.
    static Value with_touch(Value detected, std::int32_t face, const std::array<double, 3>& uv,
                            const std::array<double, 3>& st,
                            const std::array<double, 3>& position,
                            const std::array<double, 3>& normal,
                            const std::array<double, 3>& binormal);
    // Chat, for the scripts listening for it (llListen): each script with a
    // listen the chat fits, which `audible` lets hear it, gets a listen
    // event. A prim never hears itself. Returns how many scripts heard.
    std::size_t hear(std::int32_t channel, const std::string& name, const std::string& id,
                     const std::string& message,
                     const std::function<bool(const Identity&)>& audible = {});
    // Queues an event for every script in an object that declares it — how
    // changed(CHANGED_LINK) reaches a seat's scripts. Returns how many accepted.
    std::size_t dispatch_event(std::string_view object_id, const std::string& event,
                               const std::vector<Value>& args,
                               const std::vector<Value>& detected = {});
    // Raises an event in an object that is about to go, as attach(NULL_KEY)
    // in one being taken off: each idle script that declares it runs the
    // handler now, for at most `budget` instructions, so what it did is in
    // the state the object leaves with. A script still busy with something
    // else has the event queued behind that instead, and a handler that
    // outlasts the budget goes on from where it stopped the next time the
    // script runs. Returns how many scripts took the event.
    std::size_t raise_now(std::string_view object_id, const std::string& event,
                          const std::vector<Value>& args, std::uint64_t budget = 0x4000);
    // Queues an event for one script, as run_time_permissions answers only the
    // script that asked.
    bool dispatch_to_script(std::string_view object_id, std::string_view inventory_item_id,
                            const std::string& event, const std::vector<Value>& args,
                            const std::vector<Value>& detected = {});
    // Tells a script's owner what it did wrong, as the debug channel does.
    void complain(const Identity& script, const std::string& text);
    // dispatch_to_script for an event that repeats, as control does while a key is held:
    // not queued while one of its name is already waiting, so a slow script is
    // told how things stand and not how they stood.
    bool dispatch_repeat(std::string_view object_id, std::string_view inventory_item_id,
                         const std::string& event, const std::vector<Value>& args);
    // How many times a script has started over, or nothing when it is gone.
    std::optional<std::uint64_t> times_reset(std::string_view object_id,
                                             std::string_view inventory_item_id) const;
    // Runs the scripts that have work, in the order they came to have it, one
    // slice each, until the tick's budget is spent. Scripts the budget did not
    // reach are first in line on the next tick; one that still has work after
    // its slice goes to the back.
    FalconTickResult run_tick(std::uint64_t total_instruction_budget = 0x00010000,
                              std::uint64_t per_script_slice = 0x00000400);
    std::size_t size() const;
    // How many distinct programs the running scripts share: scripts with the
    // same source are compiled once.
    std::size_t compiled_programs() const;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace homeworldz::script
