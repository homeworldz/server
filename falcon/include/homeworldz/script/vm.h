#pragma once

// The explicit-stack Falcon bytecode VM. Per ADR 0021 / SCRIPTING.md, script
// state lives entirely in data (instruction pointer, operand stack, locals, call
// frames, and persistent globals), never on the native C++ call stack, so execution can be
// suspended after any single instruction and resumed elsewhere. run() executes
// a bounded instruction slice and yields, which is how an infinite LSL loop is
// contained rather than hanging the region thread.
//
// A VM instance represents one script's live state. The region dispatches an
// event (state_entry on rez, touch_start on a click, ...) which seeds the event
// parameters and positions execution at that handler; run() then advances it
// under a budget. Globals persist across dispatches; locals do not.

#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <vector>

#include "homeworldz/script/bytecode.h"

namespace homeworldz::script {

enum class RunStatus {
    Finished, // the current event reached Halt (or none is active)
    Yielded,  // spent its instruction budget with work remaining
    Error,    // a runtime fault stopped the script
    Sleeping, // a host call put the script to sleep; wake() ends it
    Waiting,  // a host call is still in progress; resume() completes it
};

// What a host function did with a call. A function that answers at once
// returns its value, or nothing if it has none; an optional value converts to
// that, so most host functions never name this type.
struct HostResult {
    enum class Kind {
        Returned,  // the call is done
        Sleep,     // the call is done, and the script sleeps before it goes on
        Suspended, // the call is in progress; VM::resume() delivers its answer
        Failed,    // the call raises a runtime error that stops the script
    };
    Kind kind = Kind::Returned;
    std::optional<Value> value;  // Returned and Sleep
    double sleep_seconds = 0.0;  // Sleep
    std::uint64_t token = 0;     // Suspended: names the operation in progress
    std::string error;           // Failed

    HostResult() = default;
    HostResult(std::optional<Value> returned) : value(std::move(returned)) {}
    HostResult(std::nullopt_t) {}
    HostResult(Value returned) : value(std::move(returned)) {}

    // Second Life's forced delays, and llSleep itself.
    static HostResult sleep(std::optional<Value> returned, double seconds) {
        HostResult result(std::move(returned));
        result.kind = Kind::Sleep;
        result.sleep_seconds = seconds;
        return result;
    }
    // The token is the host's name for the operation. It is a number so it
    // can travel in a snapshot and be answered on another region.
    static HostResult suspend(std::uint64_t operation) {
        HostResult result;
        result.kind = Kind::Suspended;
        result.token = operation;
        return result;
    }
    static HostResult fail(std::string message) {
        HostResult result;
        result.kind = Kind::Failed;
        result.error = std::move(message);
        return result;
    }
};

// The host-function boundary. Given a bounded name and evaluated arguments, it
// performs bounded region work, or begins a longer operation and suspends the
// script until it is done. It must not touch the network, filesystem, clocks,
// or randomness directly.
using HostFunction =
    std::function<HostResult(const std::string& name, const std::vector<Value>& args)>;

class VM {
public:
    // The Program must outlive the VM (bytecode is a shared immutable asset).
    // Globals are seeded from the program's initial values.
    explicit VM(const Program& program);

    void set_host(HostFunction host) { host_ = std::move(host); }

    // The clocks the VM answers the time functions from: the time in seconds
    // since 1970 UTC, and a count of seconds that only goes forward, which
    // llGetTime measures the script's own time by. Without this they are the
    // machine's.
    void set_time_source(std::function<double()> unix_time, std::function<double()> seconds);

    // Starts the script from nothing: its globals as written, the default
    // state, the initializers that need code and then state_entry, all run by
    // run(). llResetScript does the same from inside: the host is called
    // with that name first, to let go of what it holds for the script, and
    // resets() counts them.
    void start();
    std::uint64_t resets() const { return resets_; }

    // What the script's variables hold, in bytes as Falcon counts them: 16
    // for each value and each list element, and the bytes of each string. A
    // string or list stored past the limit stops the event with Second
    // Life's "Stack-Heap Collision"; whoever runs the script decides what
    // follows. llGetUsedMemory, llGetFreeMemory and llGetMemoryLimit read
    // these.
    std::size_t memory_used() const;
    std::size_t memory_limit() const { return memory_limit_; }
    void set_memory_limit(std::size_t bytes) { memory_limit_ = memory_ceiling_ = bytes; }

    // Positions the VM at the current state's handler for an event and seeds
    // its parameters. Throws ScriptError if that state has no such handler or
    // the argument count/types do not match it. Globals are preserved; locals and the operand stack are
    // reset. Call run() afterward to execute.
    void dispatch(const std::string& event, const std::vector<Value>& args);

    // Executes up to instruction_budget instructions, then returns.
    RunStatus run(std::uint64_t instruction_budget);

    bool finished() const { return finished_; }

    // The state the script is in, as an index into the program's state names;
    // 0 is `default`. `state x;` ends the event it is in, runs the old
    // state's state_exit and then the new state's state_entry, all inside
    // run(), and state() changes between the two. Whoever queues events for
    // the script watches for that change and drops the ones queued before it.
    std::int32_t state() const { return state_; }
    const std::string& state_name() const;
    // Whether the current state has a handler for an event.
    bool handles(const std::string& event) const { return program_.find_event(event, state_) != nullptr; }
    const std::string& error() const { return error_; }
    // The source line the last runtime error was raised on, from 1; 0 when
    // the program carries no line for it.
    int error_line() const { return error_line_; }
    std::uint64_t total_instructions() const { return total_; }

    // How long the script has left to sleep, in seconds; 0 when it is awake.
    // The VM has no clock: whoever drives it counts the time and calls wake().
    // Before a snapshot of a sleeping script, set_sleep_remaining() records
    // how much of the sleep is left, so the duration travels and not a time.
    double sleep_remaining() const { return sleep_seconds_; }
    void set_sleep_remaining(double seconds) { sleep_seconds_ = seconds > 0.0 ? seconds : 0.0; }
    void wake() { sleep_seconds_ = 0.0; }

    // Whether a host call is in progress, and the token it gave.
    bool waiting() const { return waiting_; }
    std::uint64_t waiting_token() const { return waiting_token_; }
    // Completes the host call in progress with its value, or with nothing for
    // a function that returns none. False when no call with that token waits.
    bool resume(std::uint64_t token, std::optional<Value> value);

    // Compact, versioned binary capture of the full runtime state (this PoC's
    // slice of the crossing snapshot in SCRIPTING.md): ip, operand stack,
    // locals, globals, the sleep left, the host call in progress, the
    // call frames, and the state. Bytecode
    // is referenced by ABI version, not embedded.
    std::vector<std::uint8_t> snapshot() const;

    // Restores state produced by snapshot() into this VM. Throws ScriptError if
    // the format, snapshot version, or bytecode ABI does not match.
    void restore(const std::vector<std::uint8_t>& bytes);

private:
    void step();
    // Starts a handler of the current state that takes no arguments; false
    // when the state has none by that name.
    bool begin(const char* event);
    // The handler that was running is over: the script is idle, or the state
    // change it asked for goes on.
    void end_event();

    // The functions the VM answers itself rather than passing to the host.
    enum class HostKind : std::uint8_t {
        Region,
        UnixTime,
        Timestamp,
        Date,
        GmtClock,
        Wallclock,
        GetTime,
        ResetTime,
        GetAndResetTime,
        ResetScript,
        UsedMemory,
        FreeMemory,
        MemoryLimit,
        SetMemoryLimit,
    };

    const Program& program_;
    HostFunction host_;
    std::vector<HostKind> host_kinds_; // one for each of the program's host names
    std::function<double()> unix_time_;
    std::function<double()> seconds_;
    // What seconds_ read when the script's own time was last zero.
    double time_origin_ = 0.0;
    // The global initializers are running; state_entry follows them.
    bool starting_ = false;
    std::uint64_t resets_ = 0;
    std::size_t memory_limit_ = 128 * 1024;
    // The most llSetMemoryLimit may ask for: what the host gave.
    std::size_t memory_ceiling_ = 128 * 1024;

    std::size_t ip_ = 0;
    std::vector<Value> stack_;
    // The locals of every function being run, the innermost last. A call adds
    // its function's slots at the end and a return takes them off; `base_` is
    // where the running function's begin.
    std::vector<Value> locals_;
    std::size_t base_ = 0;
    struct Frame {
        std::size_t return_ip = 0; // where the caller goes on
        std::size_t base = 0;      // where the caller's locals begin
    };
    std::vector<Frame> frames_;
    std::vector<Value> globals_;
    bool finished_ = true;
    std::int32_t state_ = 0;
    // The state a `state x;` asked for while the old state's state_exit runs;
    // -1 otherwise.
    std::int32_t pending_state_ = -1;
    std::string error_;
    int error_line_ = 0;
    std::uint64_t total_ = 0;
    double sleep_seconds_ = 0.0;
    bool waiting_ = false;
    std::uint64_t waiting_token_ = 0;
};

} // namespace homeworldz::script
