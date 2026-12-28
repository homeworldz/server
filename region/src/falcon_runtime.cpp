#include "homeworldz/falcon_runtime.h"

#include "homeworldz/script/compiler.h"
#include "homeworldz/script/lexer.h"
#include "homeworldz/script/vm.h"

#include <algorithm>
#include <chrono>
#include <deque>
#include <memory>
#include <cstring>
#include <set>
#include <stdexcept>
#include <unordered_map>
#include <unordered_set>
#include <utility>

namespace homeworldz::script {
namespace {

std::string instance_key(std::string_view object_id, std::string_view item_id) {
    return std::string(object_id) + '|' + std::string(item_id);
}

// What a value-returning host function gives a script when the region does not
// answer it. The compiler has already emitted code that expects a value on the
// stack after the call; leaving it short would fault the script on its next
// instruction, which is worse than a well-defined empty answer.
std::optional<Value> default_result(const std::string& name) {
    if (name == "llAvatarOnSitTarget" || name == "llAvatarOnLinkSitTarget" ||
        name == "llGetPermissionsKey")
        return Value::make_string("00000000-0000-0000-0000-000000000000");
    if (name == "llGetPermissions") return Value::make_integer(0);
    if (name == "llGetInventoryName") return Value::make_string("");
    return std::nullopt;
}

// A duration a script gave, in seconds. The compiler has already widened an
// integer, so anything else here is not a number.
double seconds_of(const Value& value) {
    return value.type == Type::Float ? value.number() : 0.0;
}

// A captured script: the VM's own snapshot, wrapped with what the runtime
// keeps around the VM. Times are written as what is left of them, because
// the clock they were counted on stays behind.
constexpr char state_magic[4] = {'H', 'W', 'Z', 'R'};
// Version 3 added the script's registered names; version 2 is still read.
constexpr std::uint8_t state_version = 3;
constexpr std::uint8_t state_version_without_names = 2;
constexpr std::size_t max_state_bytes = 256 * 1024;
constexpr std::uint8_t state_enabled = 1;
constexpr std::uint8_t state_trapped = 2;

class StateWriter {
public:
    void u8(std::uint8_t value) { bytes_.push_back(static_cast<char>(value)); }
    void u32(std::uint32_t value) {
        for (int shift = 0; shift < 32; shift += 8) u8(static_cast<std::uint8_t>(value >> shift));
    }
    void f64(double value) {
        char raw[sizeof value];
        std::memcpy(raw, &value, sizeof value);
        bytes_.append(raw, sizeof raw);
    }
    void text(std::string_view value) {
        u32(static_cast<std::uint32_t>(value.size()));
        bytes_.append(value);
    }
    void value(const Value& item) {
        u8(static_cast<std::uint8_t>(item.type));
        switch (item.type) {
        case Type::Integer: u32(static_cast<std::uint32_t>(item.integer)); break;
        case Type::String:
        case Type::Key: text(item.str); break;
        case Type::Float: f64(item.components[0]); break;
        case Type::Vector:
        case Type::Rotation:
            for (const auto component : item.components) f64(component);
            break;
        case Type::List:
            u32(static_cast<std::uint32_t>(item.items().size()));
            for (const auto& element : item.items()) value(element);
            break;
        case Type::Void: break;
        }
    }
    std::string take() { return std::move(bytes_); }

private:
    std::string bytes_;
};

// Reads what StateWriter wrote. Anything that does not fit throws, and the
// caller starts the script afresh.
class StateReader {
public:
    explicit StateReader(std::string_view bytes) : bytes_(bytes) {}
    std::uint8_t u8() { return static_cast<std::uint8_t>(take(1)[0]); }
    std::uint32_t u32() {
        const auto raw = take(4);
        std::uint32_t value = 0;
        for (int index = 3; index >= 0; --index)
            value = (value << 8) | static_cast<std::uint8_t>(raw[static_cast<std::size_t>(index)]);
        return value;
    }
    double f64() {
        double value{};
        std::memcpy(&value, take(sizeof value).data(), sizeof value);
        return value;
    }
    std::string text() { return std::string(take(u32())); }
    Value value(int depth = 0) {
        const auto type = static_cast<Type>(u8());
        switch (type) {
        case Type::Integer: return Value::make_integer(static_cast<std::int32_t>(u32()));
        case Type::String: return Value::make_string(text());
        case Type::Key: return Value::make_key(text());
        case Type::Float: return Value::make_float(f64());
        case Type::Vector:
        case Type::Rotation: {
            const double x = f64(), y = f64(), z = f64(), w = f64();
            return type == Type::Vector ? Value::make_vector(x, y, z)
                                        : Value::make_rotation(x, y, z, w);
        }
        case Type::List: {
            if (depth != 0) break; // a list never holds a list
            const auto count = u32();
            if (count > bytes_.size()) break;
            std::vector<Value> items;
            items.reserve(count);
            for (std::uint32_t index = 0; index < count; ++index) items.push_back(value(1));
            return Value::make_list(std::move(items));
        }
        case Type::Void: break;
        }
        throw std::runtime_error("script state holds a value of no known type");
    }
    bool done() const { return bytes_.empty(); }

    std::string_view take(std::size_t count) {
        if (count > bytes_.size()) throw std::runtime_error("script state is cut short");
        const auto piece = bytes_.substr(0, count);
        bytes_.remove_prefix(count);
        return piece;
    }

private:
    std::string_view bytes_;
};

const std::string null_key_text = "00000000-0000-0000-0000-000000000000";

// A key as the region writes them, for comparing.
std::string lowered(std::string text) {
    for (auto& character : text)
        if (character >= 'A' && character <= 'Z') character = static_cast<char>(character - 'A' + 'a');
    return text;
}

// Messages between objects (ADR 0041). The values are the HW_* constants of
// falcon/tools/homeworldz.json.
constexpr std::int32_t scope_region = 2;
constexpr std::int32_t owner_only_flag = 0x100;
constexpr std::int32_t message_ok = 0;
constexpr std::int32_t message_not_found = -1;
constexpr std::int32_t message_busy = -2;
constexpr std::int32_t message_invalid = -3;
constexpr std::int32_t message_limit = -4;
constexpr std::int32_t message_unreachable = -6;
constexpr std::size_t max_message_bytes = 1024;
constexpr std::size_t max_name_bytes = 63;
constexpr std::size_t max_names = 16;

std::string name_key(const std::string& owner, const std::string& name) {
    return lowered(owner) + '|' + name;
}

} // namespace

struct FalconRuntime::Impl {
    struct LiveScript {
        struct PendingEvent {
            std::string name;
            std::vector<Value> args;
            // What the llDetected functions answer while it runs.
            std::vector<Value> detected;
        };
        // llListen: what a script is listening for. An empty name, key or
        // message is any.
        struct Listen {
            std::int32_t handle{};
            std::int32_t channel{};
            std::string name;
            std::string id;
            std::string message;
            bool active{true};
        };
        // hwRegisterName: a name other scripts can send to.
        struct Name {
            std::string name;
            bool owner_only{};
        };
        // Second Life's limit on one script's listens.
        static constexpr std::size_t max_listens = 65;

        // A single click can arrive while an earlier handler is still yielded
        // mid-slice. Events queue here and drain one at a time as the VM goes
        // idle so no in-flight handler is ever clobbered. Bounded so a script
        // that never keeps up cannot grow the queue without limit.
        static constexpr std::size_t max_pending = 0x40;

        Identity identity;
        // Shared with every other script compiled from the same source; the
        // VM holds a reference to it, so it is declared first.
        std::shared_ptr<const Program> program;
        VM vm;
        bool enabled{};
        bool trapped{};
        // Whether the script is in the runtime's ready queue.
        bool queued{};
        // Asleep until wake_at, by llSleep or a function's forced delay.
        bool asleep{};
        double wake_at{};
        // llSetTimerEvent: the interval, when it is next due, and whether a
        // timer event is already waiting, since at most one ever is.
        double timer_interval{};
        double timer_due{};
        bool timer_pending{};
        std::deque<PendingEvent> pending;
        // The detected data of the event that is running.
        std::vector<Value> detected;
        std::vector<Listen> listens;
        std::int32_t next_listen{1};
        // Kept across a state change, unlike listens.
        std::vector<Name> names;
        // The state the VM was in when last looked at.
        std::int32_t state_seen{};
        std::uint64_t resets_seen{};
        // The functions the script has been told are not implemented.
        std::unordered_set<std::string> warned;

        // Whether the script has changed state since it was last asked. The
        // events queued for the state it left are dropped, as LSL drops them;
        // a timer goes on running and only its waiting event is lost.
        bool state_changed() {
            if (vm.state() == state_seen) return false;
            state_seen = vm.state();
            pending.clear();
            timer_pending = false;
            // A state's listens end with it.
            listens.clear();
            return true;
        }

        // Whether the script has reset itself since it was last asked.
        bool was_reset() {
            if (vm.resets() == resets_seen) return false;
            resets_seen = vm.resets();
            return true;
        }

        // Whether it hears only from objects of its own owner: it does while
        // any name it holds says so.
        bool owner_only() const {
            return std::any_of(names.begin(), names.end(), [](const Name& n) { return n.owner_only; });
        }

        bool has_work() const { return !vm.finished() || !pending.empty(); }
        // Asleep, or in a host call that has not answered yet: there is work,
        // and none of it can run.
        bool blocked() const { return asleep || vm.waiting(); }

        bool queue_event(std::string event, std::vector<Value> args, std::vector<Value> about = {}) {
            if (!enabled || trapped || !vm.handles(event)) return false;
            if (pending.size() >= max_pending) return false;
            pending.push_back({std::move(event), std::move(args), std::move(about)});
            return true;
        }

        // The functions a script's own record answers: its listens, and what
        // the event it is running detected. Nothing for any other function.
        std::optional<HostResult> answer_here(const std::string& name, const std::vector<Value>& args) {
            if (name == "llListen" && args.size() == 4) {
                if (listens.size() >= max_listens) return HostResult::fail("Too many listens");
                listens.push_back({next_listen, args[0].integer, args[1].str,
                                   args[2].str == null_key_text ? std::string{} : lowered(args[2].str),
                                   args[3].str, true});
                return HostResult(Value::make_integer(next_listen++));
            }
            if (name == "llListenRemove" && args.size() == 1) {
                std::erase_if(listens, [&](const Listen& l) { return l.handle == args[0].integer; });
                return HostResult(std::nullopt);
            }
            if (name == "llListenControl" && args.size() == 2) {
                for (auto& l : listens)
                    if (l.handle == args[0].integer) l.active = args[1].integer != 0;
                return HostResult(std::nullopt);
            }
            if (name.rfind("llDetected", 0) != 0 || args.size() != 1) return std::nullopt;
            const auto index = args[0].integer;
            const auto* about = index >= 0 && static_cast<std::size_t>(index) < detected.size()
                                    ? &detected[static_cast<std::size_t>(index)].items() : nullptr;
            const auto field = [&](std::size_t at, Value otherwise) {
                return HostResult(about && at < about->size() ? (*about)[at] : std::move(otherwise));
            };
            if (name == "llDetectedKey") return field(0, Value::make_key(null_key_text));
            if (name == "llDetectedName") return field(1, Value::make_string({}));
            if (name == "llDetectedOwner") return field(2, Value::make_key(null_key_text));
            if (name == "llDetectedPos") return field(3, Value::make_vector(0, 0, 0));
            if (name == "llDetectedRot") return field(4, Value::make_rotation(0, 0, 0, 1));
            if (name == "llDetectedVel") return field(5, Value::make_vector(0, 0, 0));
            if (name == "llDetectedType") return field(6, Value::make_integer(0));
            if (name == "llDetectedLinkNumber") return field(7, Value::make_integer(0));
            if (name == "llDetectedGroup") return HostResult(Value::make_integer(0));
            // Where on the prim a touch landed, with Second Life's answers
            // for "not known" when the viewer did not say.
            if (name == "llDetectedTouchFace") return field(8, Value::make_integer(-1));
            if (name == "llDetectedTouchUV") return field(9, Value::make_vector(-1, -1, 0));
            if (name == "llDetectedTouchST") return field(10, Value::make_vector(-1, -1, 0));
            if (name == "llDetectedTouchPos") return field(11, Value::make_vector(0, 0, 0));
            if (name == "llDetectedTouchNormal") return field(12, Value::make_vector(0, 0, 0));
            if (name == "llDetectedTouchBinormal") return field(13, Value::make_vector(0, 0, 0));
            if (name == "llDetectedGrab") return HostResult(Value::make_vector(0, 0, 0));
            return std::nullopt;
        }

        // The script and the runtime both outlive the host function: the VM
        // that holds it is a member of the script, and the runtime owns the
        // script.
        // `fresh` starts the script at state_entry; without it the script
        // waits to be given a captured state.
        LiveScript(Identity script_identity, std::shared_ptr<const Program> compiled,
                   bool start_enabled, Impl& runtime, bool fresh = true)
            : identity(std::move(script_identity)), program(std::move(compiled)), vm(*program),
              enabled(start_enabled) {
            const auto host_identity = identity;
            const auto& sink = runtime.sink;
            const auto& sit_target_sink = runtime.sit_target_sink;
            const auto& region_call = runtime.region_call;
            vm.set_host([this, &runtime, &sink, &sit_target_sink, &region_call, host_identity](
                            const std::string& name, const std::vector<Value>& args)
                            -> HostResult {
                if (name == "llSleep" && args.size() == 1)
                    return HostResult::sleep(std::nullopt, seconds_of(args[0]));
                if (name == "llResetScript") {
                    // The region is told, so it can let go of what it held
                    // for the script as it was.
                    if (region_call) static_cast<void>(region_call(host_identity, name, args));
                    runtime.set_timer(*this, 0.0);
                    pending.clear();
                    timer_pending = false;
                    listens.clear();
                    runtime.release_names(*this);
                    return std::nullopt;
                }
                if (auto answer = answer_here(name, args)) return std::move(*answer);
                if (name.starts_with("hw"))
                    if (auto answer = runtime.message_call(*this, name, args)) return std::move(*answer);
                if (name == "llSetTimerEvent" && args.size() == 1) {
                    runtime.set_timer(*this, seconds_of(args[0]));
                    return std::nullopt;
                }
                // A function Falcon compiles and nothing answers yet: the
                // owner is told once, and the script goes on with an empty
                // answer rather than stopping.
                if (!function_is_implemented(name)) {
                    if (sink && warned.insert(name).second)
                        sink({host_identity, true, 0,
                              name + " is not available on this grid yet; the script goes on without it."});
                    return std::nullopt;
                }
                // Chat: how far it carries is the only difference between
                // these.
                const bool to_one = name == "llRegionSayTo";
                if (((name == "llWhisper" || name == "llSay" || name == "llShout" ||
                      name == "llRegionSay") && args.size() == 2) ||
                    (to_one && args.size() == 3)) {
                    const auto channel = args[to_one ? 1 : 0].integer;
                    const bool region_wide = to_one || name == "llRegionSay";
                    // Second Life keeps region-wide chat off the public channel,
                    // except to one avatar.
                    if (!sink || (name == "llRegionSay" && channel == 0)) return std::nullopt;
                    FalconHostMessage message{host_identity, false, channel, args[to_one ? 2 : 1].str};
                    message.range = region_wide ? 0.0 : name == "llWhisper" ? 10.0
                                    : name == "llShout" ? 100.0 : 20.0;
                    if (to_one) message.target = lowered(args[0].str);
                    sink(std::move(message));
                    return std::nullopt;
                }
                if (name != "llSitTarget" && name != "llOwnerSay") {
                    auto answer = region_call ? region_call(host_identity, name, args) : HostResult{};
                    if (answer.kind != HostResult::Kind::Suspended &&
                        answer.kind != HostResult::Kind::Failed && !answer.value)
                        answer.value = default_result(name);
                    return answer;
                }
                if (name == "llSitTarget" && args.size() == 2 &&
                    args[0].type == Type::Vector && args[1].type == Type::Rotation) {
                    if (sit_target_sink)
                        sit_target_sink({host_identity,
                                         {args[0].components[0], args[0].components[1],
                                          args[0].components[2]},
                                         args[1].components});
                    return std::nullopt;
                }
                if (!sink) return std::nullopt;
                if (name == "llOwnerSay" && args.size() == 1 &&
                    args[0].type == Type::String) {
                    sink({host_identity, true, 0, args[0].str});
                }
                return std::nullopt;
            });
            if (fresh && enabled) vm.start();
        }
    };

    HostSink sink;
    SitTargetSink sit_target_sink;
    RegionCall region_call;
    Clock clock = [] {
        return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch())
            .count();
    };
    std::unordered_map<std::string, std::unique_ptr<LiveScript>> scripts;
    // Who holds each registered name, by owner and name.
    std::unordered_map<std::string, LiveScript*> names;
    std::string region_id = null_key_text;
    // The scripts in each object, so an event for one object does not walk
    // every script in the region.
    std::unordered_map<std::string, std::vector<LiveScript*>> by_object;
    // Scripts with something to run, in the order they asked. A tick serves
    // the front of the queue and a script that still has work rejoins at the
    // back, so a script late in the region is never starved by ones ahead of
    // it that never finish.
    std::deque<LiveScript*> ready;
    // One compiled program per distinct source: a region holds the same door
    // script in hundreds of prims. Weak, so a program nothing runs is freed.
    std::unordered_map<std::string, std::weak_ptr<const Program>> programs;
    // Sleeping scripts by the time they wake, and scripts with a timer by the
    // time it is next due. Ordered, so a tick looks only at the ones whose
    // time has come and a region full of timers costs a tick nothing between
    // them.
    std::set<std::pair<double, LiveScript*>> sleepers;
    std::set<std::pair<double, LiveScript*>> timers;

    void mark_ready(LiveScript& script) {
        if (script.queued || !script.enabled || script.trapped || script.blocked() ||
            !script.has_work())
            return;
        script.queued = true;
        ready.push_back(&script);
    }

    // llSetTimerEvent: a timer event every `seconds` from now, replacing any
    // timer the script had; zero or less stops it.
    // A script that has faulted runs no more until it is reset or compiled
    // again, and its owner is told why.
    void trap(LiveScript& script) {
        script.trapped = true;
        if (!sink) return;
        std::string text = "Script run-time error: " + script.vm.error();
        if (script.vm.error_line() > 0) text += " (line " + std::to_string(script.vm.error_line()) + ")";
        sink({script.identity, true, 0, text + ". The script has stopped."});
    }

    void set_timer(LiveScript& script, double seconds) {
        if (script.timer_interval > 0.0) timers.erase({script.timer_due, &script});
        script.timer_interval = seconds > 0.0 ? seconds : 0.0;
        if (script.timer_interval <= 0.0) return;
        script.timer_due = clock() + script.timer_interval;
        timers.emplace(script.timer_due, &script);
    }

    // Timers that have come due, and sleepers whose time is up.
    void advance_clock(double now) {
        std::vector<LiveScript*> due;
        while (!timers.empty() && timers.begin()->first <= now) {
            due.push_back(timers.begin()->second);
            timers.erase(timers.begin());
        }
        for (auto* script : due) {
            // The next one is an interval from now, not from when this one
            // was due: a region that stalled does not fire the ones it missed.
            script->timer_due = now + script->timer_interval;
            timers.emplace(script->timer_due, script);
            // At most one timer event waits, however long the script takes.
            if (!script->timer_pending && queue_event(*script, "timer", {}))
                script->timer_pending = true;
        }
        while (!sleepers.empty() && sleepers.begin()->first <= now) {
            auto* script = sleepers.begin()->second;
            sleepers.erase(sleepers.begin());
            script->asleep = false;
            script->vm.wake();
            mark_ready(*script);
        }
    }

    bool queue_event(LiveScript& script, const std::string& event, const std::vector<Value>& args,
                     const std::vector<Value>& detected = {}) {
        if (!script.queue_event(event, args, detected)) return false;
        mark_ready(script);
        return true;
    }

    std::shared_ptr<const Program> compile(std::string_view source) {
        const std::string text(source);
        if (const auto found = programs.find(text); found != programs.end())
            if (auto program = found->second.lock()) return program;
        auto program = std::make_shared<const Program>(compile_source(text));
        // Entries whose scripts have all gone are swept when the table has
        // clearly outgrown the scripts that could be using it.
        if (programs.size() > scripts.size() + 0x40)
            std::erase_if(programs, [](const auto& entry) { return entry.second.expired(); });
        programs[text] = program;
        return program;
    }

    void release_names(LiveScript& script) {
        for (const auto& held : script.names) names.erase(name_key(script.identity.owner_id, held.name));
        script.names.clear();
    }

    // Offers a message to one script. Anything but "no" is remembered in
    // `result`, and one that took it outweighs one that was too busy.
    void deliver(LiveScript& target, const LiveScript& sender, const std::string& text,
                 std::int32_t& result) {
        if (!target.enabled || target.trapped || !target.vm.handles("object_message")) return;
        if (target.owner_only() &&
            lowered(target.identity.owner_id) != lowered(sender.identity.owner_id))
            return;
        if (queue_event(target, "object_message",
                        {Value::make_key(region_id), Value::make_key(lowered(sender.identity.object_id)),
                         Value::make_key(lowered(sender.identity.inventory_item_id)),
                         Value::make_key(lowered(sender.identity.owner_id)), Value::make_string(text)}))
            result = message_ok;
        else if (result != message_ok)
            result = message_busy;
    }

    // The hw functions. Only region scope is answered here so far; the wider
    // scopes need the grid, and say it cannot be reached.
    std::optional<HostResult> message_call(LiveScript& caller, const std::string& name,
                                           const std::vector<Value>& args) {
        const auto answer = [](std::int32_t result) { return HostResult(Value::make_integer(result)); };
        const auto known_scope = [](std::int32_t scope) {
            const auto reach = scope & ~owner_only_flag;
            return reach >= 0 && reach <= scope_region;
        };
        const auto in_region = [](std::int32_t scope) { return (scope & ~owner_only_flag) == scope_region; };
        const auto good_name = [](const std::string& text) {
            return !text.empty() && text.size() <= max_name_bytes;
        };
        if (name == "hwRegisterName" && args.size() == 2) {
            const auto& wanted = args[0].str;
            const auto scope = args[1].integer;
            if (!good_name(wanted) || !known_scope(scope)) return answer(message_invalid);
            if (!in_region(scope)) return answer(message_unreachable);
            const bool owner_only = (scope & owner_only_flag) != 0;
            const auto key = name_key(caller.identity.owner_id, wanted);
            const auto holder = names.find(key);
            const auto matches = [&](const LiveScript::Name& held) { return held.name == wanted; };
            if (holder != names.end() && holder->second == &caller) {
                std::find_if(caller.names.begin(), caller.names.end(), matches)->owner_only = owner_only;
                return answer(message_ok);
            }
            if (caller.names.size() >= max_names) return answer(message_limit);
            if (holder != names.end()) std::erase_if(holder->second->names, matches);
            names.insert_or_assign(key, &caller);
            caller.names.push_back({wanted, owner_only});
            return answer(message_ok);
        }
        if (name == "hwDeregisterName" && args.size() == 2) {
            if (!good_name(args[0].str) || !known_scope(args[1].integer)) return answer(message_invalid);
            if (!in_region(args[1].integer)) return answer(message_unreachable);
            const auto holder = names.find(name_key(caller.identity.owner_id, args[0].str));
            if (holder == names.end() || holder->second != &caller) return answer(message_not_found);
            names.erase(holder);
            std::erase_if(caller.names, [&](const auto& held) { return held.name == args[0].str; });
            return answer(message_ok);
        }
        if (name == "hwGetRegistrationKey" && args.size() == 3) {
            const auto holder = names.find(name_key(args[0].str, args[1].str));
            if (!in_region(args[2].integer) || holder == names.end() ||
                (holder->second->owner_only() && lowered(holder->second->identity.owner_id) !=
                                                     lowered(caller.identity.owner_id)))
                return HostResult(Value::make_key(null_key_text));
            return HostResult(Value::make_key(lowered(holder->second->identity.object_id)));
        }
        if (name == "hwMessageName" && args.size() == 4) {
            if (!good_name(args[1].str) || !known_scope(args[2].integer) ||
                args[3].str.size() > max_message_bytes)
                return answer(message_invalid);
            if (!in_region(args[2].integer)) return answer(message_unreachable);
            auto result = message_not_found;
            const auto holder = names.find(name_key(args[0].str, args[1].str));
            if (holder != names.end()) deliver(*holder->second, caller, args[3].str, result);
            return answer(result);
        }
        const bool remote = name == "hwMessageRemoteObject" && args.size() == 4;
        if (!remote && !(name == "hwMessageObject" && args.size() == 2)) return std::nullopt;
        const auto& text = args.back().str;
        if (text.size() > max_message_bytes) return answer(message_invalid);
        if (remote) {
            const auto region = lowered(args[0].str);
            if (region != null_key_text && region != region_id) return answer(message_unreachable);
        }
        const auto script_id = remote ? lowered(args[2].str) : null_key_text;
        auto result = message_not_found;
        const auto object = by_object.find(lowered(args[remote ? 1 : 0].str));
        if (object != by_object.end())
            for (auto* script : object->second)
                if (script_id == null_key_text || lowered(script->identity.inventory_item_id) == script_id)
                    deliver(*script, caller, text, result);
        return answer(result);
    }

    // One script's state, for restore() to read here or in another region.
    std::string capture(LiveScript& script) {
        const double now = clock();
        StateWriter out;
        for (const auto character : state_magic) out.u8(static_cast<std::uint8_t>(character));
        out.u8(state_version);
        out.text(script.identity.asset_id);
        out.u8(static_cast<std::uint8_t>((script.enabled ? state_enabled : 0) |
                                         (script.trapped ? state_trapped : 0)));
        out.f64(script.timer_interval);
        out.f64(script.timer_interval > 0.0 ? (std::max)(0.0, script.timer_due - now) : 0.0);
        out.u32(static_cast<std::uint32_t>(script.pending.size()));
        for (const auto& event : script.pending) {
            out.text(event.name);
            out.u32(static_cast<std::uint32_t>(event.args.size()));
            for (const auto& arg : event.args) out.value(arg);
            out.value(Value::make_list(event.detected));
        }
        out.value(Value::make_list(script.detected));
        out.u32(static_cast<std::uint32_t>(script.next_listen));
        out.u32(static_cast<std::uint32_t>(script.listens.size()));
        for (const auto& listen : script.listens) {
            out.u32(static_cast<std::uint32_t>(listen.handle));
            out.u32(static_cast<std::uint32_t>(listen.channel));
            out.text(listen.name);
            out.text(listen.id);
            out.text(listen.message);
            out.u8(listen.active ? 1 : 0);
        }
        out.u32(static_cast<std::uint32_t>(script.names.size()));
        for (const auto& held : script.names) {
            out.text(held.name);
            out.u8(held.owner_only ? 1 : 0);
        }
        // The VM records a sleep as what is left of it, and only the runtime
        // knows how much that is by now.
        if (script.asleep) script.vm.set_sleep_remaining((std::max)(0.0, script.wake_at - now));
        const auto vm_state = script.vm.snapshot();
        out.u32(static_cast<std::uint32_t>(vm_state.size()));
        auto bytes = out.take();
        bytes.append(reinterpret_cast<const char*>(vm_state.data()), vm_state.size());
        if (bytes.size() > max_state_bytes) return {};
        return bytes;
    }

    // Puts a captured state into a script made without `fresh`. Throws when
    // the state does not fit this script; the script is then of no use and
    // the caller makes another. Nothing is entered in the runtime's tables
    // here, so a script that failed leaves nothing behind.
    void restore(LiveScript& script, std::string_view state) {
        StateReader in(state);
        for (const auto character : state_magic)
            if (in.u8() != static_cast<std::uint8_t>(character))
                throw std::runtime_error("not a script state");
        const auto version = in.u8();
        if (version != state_version && version != state_version_without_names)
            throw std::runtime_error("script state of another version");
        // The state belongs to the source it ran: the same asset, or nothing.
        if (in.text() != script.identity.asset_id)
            throw std::runtime_error("script state is for other source");
        const auto flags = in.u8();
        const double timer_interval = in.f64();
        const double timer_left = in.f64();
        const auto event_count = in.u32();
        if (event_count > LiveScript::max_pending) throw std::runtime_error("too many events");
        std::deque<LiveScript::PendingEvent> pending;
        for (std::uint32_t index = 0; index < event_count; ++index) {
            LiveScript::PendingEvent event;
            event.name = in.text();
            const auto arg_count = in.u32();
            if (arg_count > 0x40 ||
                std::none_of(script.program->events.begin(), script.program->events.end(),
                             [&event](const EventEntry& entry) { return entry.name == event.name; }))
                throw std::runtime_error("script state holds an event the script has not");
            for (std::uint32_t arg = 0; arg < arg_count; ++arg) event.args.push_back(in.value());
            event.detected = in.value().items();
            pending.push_back(std::move(event));
        }
        auto detected = in.value().items();
        const auto next_listen = static_cast<std::int32_t>(in.u32());
        const auto listen_count = in.u32();
        if (listen_count > LiveScript::max_listens) throw std::runtime_error("too many listens");
        std::vector<LiveScript::Listen> listens;
        for (std::uint32_t index = 0; index < listen_count; ++index) {
            LiveScript::Listen listen;
            listen.handle = static_cast<std::int32_t>(in.u32());
            listen.channel = static_cast<std::int32_t>(in.u32());
            listen.name = in.text();
            listen.id = in.text();
            listen.message = in.text();
            listen.active = in.u8() != 0;
            listens.push_back(std::move(listen));
        }
        std::vector<LiveScript::Name> held_names;
        if (version != state_version_without_names) {
            const auto name_count = in.u32();
            if (name_count > max_names) throw std::runtime_error("too many names");
            for (std::uint32_t index = 0; index < name_count; ++index) {
                LiveScript::Name held;
                held.name = in.text();
                held.owner_only = in.u8() != 0;
                held_names.push_back(std::move(held));
            }
        }
        const auto vm_size = in.u32();
        const auto vm_bytes = in.take(vm_size);
        if (!in.done()) throw std::runtime_error("script state runs on past its end");
        script.vm.restore(std::vector<std::uint8_t>(vm_bytes.begin(), vm_bytes.end()));
        script.state_seen = script.vm.state();
        // A host call in progress was being answered by the region the script
        // left, and nobody here will ever answer it.
        if (script.vm.waiting()) throw std::runtime_error("script state is inside a host call");
        const double now = clock();
        script.enabled = script.enabled && (flags & state_enabled) != 0;
        script.trapped = (flags & state_trapped) != 0;
        script.pending = std::move(pending);
        script.detected = std::move(detected);
        script.listens = std::move(listens);
        script.names = std::move(held_names);
        script.next_listen = next_listen;
        script.timer_pending = std::any_of(script.pending.begin(), script.pending.end(),
                                           [](const auto& event) { return event.name == "timer"; });
        if (timer_interval > 0.0 && timer_left >= 0.0 && timer_left <= timer_interval) {
            script.timer_interval = timer_interval;
            script.timer_due = now + timer_left;
        }
        if (script.vm.sleep_remaining() > 0.0) {
            script.asleep = true;
            script.wake_at = now + script.vm.sleep_remaining();
        }
    }

    bool erase(const std::string& key) {
        const auto found = scripts.find(key);
        if (found == scripts.end()) return false;
        auto* script = found->second.get();
        release_names(*script);
        if (script->queued) std::erase(ready, script);
        if (script->asleep) sleepers.erase({script->wake_at, script});
        if (script->timer_interval > 0.0) timers.erase({script->timer_due, script});
        const auto object = by_object.find(script->identity.object_id);
        if (object != by_object.end()) {
            std::erase(object->second, script);
            if (object->second.empty()) by_object.erase(object);
        }
        scripts.erase(found);
        return true;
    }
};

FalconRuntime::FalconRuntime(HostSink host_sink, SitTargetSink sit_target_sink,
                             RegionCall region_call)
    : impl_(std::make_unique<Impl>()) {
    impl_->sink = std::move(host_sink);
    impl_->sit_target_sink = std::move(sit_target_sink);
    impl_->region_call = std::move(region_call);
}

FalconRuntime::~FalconRuntime() = default;

void FalconRuntime::set_clock(Clock clock) { impl_->clock = std::move(clock); }

void FalconRuntime::set_region_id(std::string region_id) { impl_->region_id = lowered(std::move(region_id)); }

bool FalconRuntime::resume(std::string_view object_id, std::string_view inventory_item_id,
                           std::uint64_t token, std::optional<Value> value) {
    const auto found = impl_->scripts.find(instance_key(object_id, inventory_item_id));
    if (found == impl_->scripts.end() || !found->second->vm.resume(token, std::move(value)))
        return false;
    impl_->mark_ready(*found->second);
    return true;
}

FalconRezResult FalconRuntime::rez(Identity identity, std::string_view source,
                                   bool enabled, std::string_view saved_state,
                                   bool keep_names) {
    try {
        // Firestorm terminates script-editor uploads with a wire-format NUL.
        // It is not part of the LSL source and must not reach the lexer.
        while (!source.empty() && source.back() == '\0') source.remove_suffix(1);
        auto program = impl_->compile(source);
        std::unique_ptr<Impl::LiveScript> live;
        if (!saved_state.empty()) {
            try {
                auto resumed = std::make_unique<Impl::LiveScript>(identity, program, enabled, *impl_, false);
                impl_->restore(*resumed, saved_state);
                live = std::move(resumed);
            } catch (const std::exception&) {
                // The state does not fit this script: start it afresh.
            }
        }
        const bool restored = live != nullptr;
        if (!live)
            live = std::make_unique<Impl::LiveScript>(identity, std::move(program), enabled, *impl_);
        // A failed compile has already thrown, so a script being replaced
        // keeps running until its replacement is ready.
        const auto key = instance_key(identity.object_id, identity.inventory_item_id);
        impl_->erase(key);
        auto& stored = *impl_->scripts.emplace(key, std::move(live)).first->second;
        impl_->by_object[identity.object_id].push_back(&stored);
        // The names it came with are entered now that the script it may have
        // replaced has let go of its own.
        std::erase_if(stored.names, [&](const auto& held) {
            return !keep_names ||
                   !impl_->names.emplace(name_key(identity.owner_id, held.name), &stored).second;
        });
        // A restored script may be part-way through a sleep or a timer.
        if (stored.asleep) impl_->sleepers.emplace(stored.wake_at, &stored);
        if (stored.timer_interval > 0.0) impl_->timers.emplace(stored.timer_due, &stored);
        impl_->mark_ready(stored);
        return {true, stored.enabled, {}, {}, restored};
    } catch (const ScriptError& error) {
        if (error.line == 0) return {false, false, error.what(), error.what()};
        return {false, false, error.what(),
                "(" + std::to_string(error.line - 1) + ", " + std::to_string(error.column - 1) +
                    ") : ERROR : " + error.message};
    } catch (const std::exception& error) {
        return {false, false, error.what(), error.what()};
    }
}

bool FalconRuntime::set_enabled(std::string_view object_id,
                                std::string_view inventory_item_id, bool enabled) {
    const auto found = impl_->scripts.find(instance_key(object_id, inventory_item_id));
    if (found == impl_->scripts.end()) return false;
    found->second->enabled = enabled;
    // A script stopped part-way through an event, or with events waiting,
    // picks up where it was.
    impl_->mark_ready(*found->second);
    return true;
}

bool FalconRuntime::erase(std::string_view object_id, std::string_view inventory_item_id) {
    return impl_->erase(instance_key(object_id, inventory_item_id));
}

bool FalconRuntime::running(std::string_view object_id,
                            std::string_view inventory_item_id) const {
    const auto found = impl_->scripts.find(instance_key(object_id, inventory_item_id));
    return found != impl_->scripts.end() && found->second->enabled && !found->second->trapped;
}

bool FalconRuntime::reset(std::string_view object_id, std::string_view inventory_item_id) {
    const auto found = impl_->scripts.find(instance_key(object_id, inventory_item_id));
    if (found == impl_->scripts.end()) return false;
    auto& script = *found->second;
    impl_->set_timer(script, 0.0);
    if (script.asleep) {
        impl_->sleepers.erase({script.wake_at, &script});
        script.asleep = false;
    }
    script.pending.clear();
    script.timer_pending = false;
    script.listens.clear();
    impl_->release_names(script);
    script.detected.clear();
    script.trapped = false;
    script.vm.start();
    impl_->mark_ready(script);
    return true;
}

std::size_t FalconRuntime::erase_object(std::string_view object_id) {
    const auto object = impl_->by_object.find(std::string(object_id));
    if (object == impl_->by_object.end()) return 0;
    std::vector<std::string> keys;
    for (const auto* script : object->second)
        keys.push_back(instance_key(script->identity.object_id, script->identity.inventory_item_id));
    for (const auto& key : keys) impl_->erase(key);
    return keys.size();
}

std::vector<std::string> FalconRuntime::suspend_object(std::string_view object_id) {
    std::vector<std::string> stopped;
    const auto object = impl_->by_object.find(std::string(object_id));
    if (object == impl_->by_object.end()) return stopped;
    for (auto* script : object->second) {
        if (!script->enabled) continue;
        script->enabled = false;
        stopped.push_back(script->identity.inventory_item_id);
    }
    return stopped;
}

std::string FalconRuntime::capture(std::string_view object_id, std::string_view inventory_item_id) {
    const auto found = impl_->scripts.find(instance_key(object_id, inventory_item_id));
    if (found == impl_->scripts.end()) return {};
    return impl_->capture(*found->second);
}

FalconRuntime::ScriptStatus FalconRuntime::object_script_status(
    std::string_view object_id) const {
    ScriptStatus status;
    const auto object = impl_->by_object.find(std::string(object_id));
    if (object == impl_->by_object.end()) return status;
    for (const auto* script : object->second) {
        status.scripted = true;
        if (script->enabled && !script->trapped &&
            (script->vm.handles("touch_start") || script->vm.handles("touch") ||
             script->vm.handles("touch_end")))
            status.handles_touch = true;
    }
    return status;
}

std::size_t FalconRuntime::dispatch_touch_start(std::string_view object_id,
                                                std::int32_t total_number,
                                                const std::vector<Value>& detected) {
    return dispatch_event(object_id, "touch_start", {Value::make_integer(total_number)}, detected);
}

Value FalconRuntime::detected(std::string key, std::string name, std::string owner,
                              const std::array<double, 3>& position,
                              const std::array<double, 4>& rotation,
                              const std::array<double, 3>& velocity, std::int32_t type,
                              std::int32_t link) {
    return Value::make_list({Value::make_key(std::move(key)), Value::make_string(std::move(name)),
                             Value::make_key(std::move(owner)),
                             Value::make_vector(position[0], position[1], position[2]),
                             Value::make_rotation(rotation[0], rotation[1], rotation[2], rotation[3]),
                             Value::make_vector(velocity[0], velocity[1], velocity[2]),
                             Value::make_integer(type), Value::make_integer(link)});
}

Value FalconRuntime::with_touch(Value detected, std::int32_t face, const std::array<double, 3>& uv,
                                const std::array<double, 3>& st,
                                const std::array<double, 3>& position,
                                const std::array<double, 3>& normal,
                                const std::array<double, 3>& binormal) {
    auto fields = detected.items();
    fields.push_back(Value::make_integer(face));
    for (const auto* part : {&uv, &st, &position, &normal, &binormal})
        fields.push_back(Value::make_vector((*part)[0], (*part)[1], (*part)[2]));
    return Value::make_list(std::move(fields));
}

std::size_t FalconRuntime::dispatch_event(std::string_view object_id, const std::string& event,
                                          const std::vector<Value>& args,
                                          const std::vector<Value>& detected) {
    std::size_t accepted = 0;
    const auto object = impl_->by_object.find(std::string(object_id));
    if (object == impl_->by_object.end()) return accepted;
    for (auto* script : object->second)
        if (impl_->queue_event(*script, event, args, detected)) ++accepted;
    return accepted;
}

std::size_t FalconRuntime::hear(std::int32_t channel, const std::string& name, const std::string& id,
                                const std::string& message,
                                const std::function<bool(const Identity&)>& audible) {
    std::size_t heard = 0;
    const auto speaker = lowered(id);
    const std::vector<Value> args{Value::make_integer(channel), Value::make_string(name),
                                  Value::make_key(speaker), Value::make_string(message)};
    for (const auto& [key, script] : impl_->scripts) {
        static_cast<void>(key);
        if (script->listens.empty() || script->identity.object_id == speaker) continue;
        const bool fits = std::any_of(script->listens.begin(), script->listens.end(), [&](const auto& l) {
            return l.active && l.channel == channel && (l.name.empty() || l.name == name) &&
                   (l.id.empty() || l.id == speaker) && (l.message.empty() || l.message == message);
        });
        if (!fits || (audible && !audible(script->identity))) continue;
        if (impl_->queue_event(*script, "listen", args)) ++heard;
    }
    return heard;
}

std::size_t FalconRuntime::raise_now(std::string_view object_id, const std::string& event,
                                     const std::vector<Value>& args, std::uint64_t budget) {
    std::size_t accepted = 0;
    const auto object = impl_->by_object.find(std::string(object_id));
    if (object == impl_->by_object.end()) return accepted;
    const double now = impl_->clock();
    for (auto* script : object->second) {
        if (!script->enabled || script->trapped || !script->vm.handles(event)) continue;
        if (script->has_work() || script->blocked()) {
            if (impl_->queue_event(*script, event, args)) ++accepted;
            continue;
        }
        ++accepted;
        script->detected.clear();
        script->vm.dispatch(event, args);
        const auto status = script->vm.run(budget);
        static_cast<void>(script->state_changed());
        static_cast<void>(script->was_reset());
        if (status == RunStatus::Error) {
            impl_->trap(*script);
        } else if (status == RunStatus::Sleeping) {
            script->asleep = true;
            script->wake_at = now + script->vm.sleep_remaining();
            impl_->sleepers.emplace(script->wake_at, script);
        }
        impl_->mark_ready(*script);
    }
    return accepted;
}

bool FalconRuntime::dispatch_to_script(std::string_view object_id,
                                       std::string_view inventory_item_id,
                                       const std::string& event, const std::vector<Value>& args,
                                       const std::vector<Value>& detected) {
    const auto found = impl_->scripts.find(instance_key(object_id, inventory_item_id));
    return found != impl_->scripts.end() &&
           impl_->queue_event(*found->second, event, args, detected);
}

FalconTickResult FalconRuntime::run_tick(std::uint64_t total_instruction_budget,
                                         std::uint64_t per_script_slice) {
    FalconTickResult result;
    if (total_instruction_budget == 0 || per_script_slice == 0) return result;
    const double now = impl_->clock();
    impl_->advance_clock(now);
    auto remaining = total_instruction_budget;
    // Only the scripts waiting when the tick began: one that rejoins the queue
    // gets its next slice on a later tick, so each runs at most one slice per
    // tick. When the budget runs out, the rest stay at the front for the next.
    for (auto waiting = impl_->ready.size(); waiting != 0 && remaining != 0; --waiting) {
        auto* script = impl_->ready.front();
        impl_->ready.pop_front();
        script->queued = false;
        if (!script->enabled || script->trapped) continue;
        if (script->vm.finished()) {
            // Idle: seed the next queued event, or skip if nothing is pending.
            if (script->pending.empty()) continue;
            auto event = std::move(script->pending.front());
            script->pending.pop_front();
            if (event.name == "timer") script->timer_pending = false;
            // Restored state may hold an event for a state the script has left.
            if (!script->vm.handles(event.name)) {
                impl_->mark_ready(*script);
                continue;
            }
            script->detected = std::move(event.detected);
            script->vm.dispatch(event.name, event.args);
        }
        ++result.scripts_visited;
        const auto slice = (std::min)(remaining, per_script_slice);
        const auto before = script->vm.total_instructions();
        const auto status = script->vm.run(slice);
        const auto consumed = script->vm.total_instructions() - before;
        const bool reset = script->was_reset();
        if (script->state_changed() || reset) result.state_changed.push_back(script->identity.object_id);
        result.instructions += consumed;
        remaining -= (std::min)(remaining, consumed);
        if (status == RunStatus::Error) {
            impl_->trap(*script);
            ++result.trapped;
        } else if (status == RunStatus::Sleeping) {
            script->asleep = true;
            script->wake_at = now + script->vm.sleep_remaining();
            impl_->sleepers.emplace(script->wake_at, script);
        }
        impl_->mark_ready(*script);
    }
    return result;
}

std::size_t FalconRuntime::size() const { return impl_->scripts.size(); }

std::size_t FalconRuntime::compiled_programs() const {
    return static_cast<std::size_t>(
        std::count_if(impl_->programs.begin(), impl_->programs.end(),
                      [](const auto& entry) { return !entry.second.expired(); }));
}

} // namespace homeworldz::script
