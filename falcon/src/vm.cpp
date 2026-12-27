#include "homeworldz/script/vm.h"

#include "homeworldz/script/lexer.h" // ScriptError
#include "homeworldz/script/library.h"

#include <array>
#include <cctype>
#include <chrono>
#include <cstring>
#include <algorithm>
#include <stdexcept>
#include <string>

namespace homeworldz::script {
namespace {

// A runtime fault (stack underflow, bad index, host error). Caught inside run()
// so a faulting script stops without unwinding into the caller. This is C++
// error handling, not script state; the VM's own state stays in data.
struct VmFault : std::runtime_error {
    using std::runtime_error::runtime_error;
};

// v3 records vectors and rotations as themselves; v2 wrote them as integers.
// v4 adds floats, the sleep left, and the host call in progress.
// v5 adds keys and lists. v6 adds call frames. v7 adds the state, whether the
// script is still starting, and its own time.
constexpr std::uint16_t kSnapshotVersion = 7;
// How deep calls may nest. Recursion with no end stops here, with the error
// Second Life gives a script that runs out of memory that way.
constexpr std::size_t kMaxCallDepth = 1024;
// The largest string or list a script may build, which is the whole of the
// memory Second Life gives a Mono script. It bounds one value and not their
// sum: a loop that grows a list without end stops here.
constexpr std::size_t kMaxValueBytes = 64 * 1024;

// What a value built at run time weighs against kMaxValueBytes.
std::size_t value_bytes(const Value& value) {
    std::size_t bytes = value.str.size();
    for (const Value& item : value.items()) bytes += 16 + item.str.size();
    return bytes;
}

// A value a script has just built, refused when it is too large to keep.
Value sized(Value value) {
    if (value_bytes(value) > kMaxValueBytes) throw VmFault("Stack-Heap Collision");
    return value;
}
constexpr unsigned char kMagic[4] = {'H', 'W', 'Z', 'S'};
constexpr std::uint32_t kMaxSnapshotValues = 1'000'000; // corrupt-input guard

class ByteWriter {
public:
    void u8(std::uint8_t v) { bytes_.push_back(v); }
    void u16(std::uint16_t v) {
        u8(static_cast<std::uint8_t>(v & 0xff));
        u8(static_cast<std::uint8_t>((v >> 8) & 0xff));
    }
    void u32(std::uint32_t v) {
        for (int i = 0; i < 4; ++i) {
            u8(static_cast<std::uint8_t>((v >> (8 * i)) & 0xff));
        }
    }
    void u64(std::uint64_t v) {
        for (int i = 0; i < 8; ++i) {
            u8(static_cast<std::uint8_t>((v >> (8 * i)) & 0xff));
        }
    }
    void f64(double v) {
        std::uint64_t bits = 0;
        std::memcpy(&bits, &v, sizeof bits);
        u64(bits);
    }
    void values(const std::vector<Value>& vs) {
        u32(static_cast<std::uint32_t>(vs.size()));
        for (const Value& v : vs) {
            value(v);
        }
    }
    std::vector<std::uint8_t> take() { return std::move(bytes_); }

private:
    void value(const Value& v) {
        if (v.type == Type::List) {
            u8(7);
            values(v.items());
        } else if (v.is_text()) {
            u8(v.type == Type::Key ? 6 : 2);
            u32(static_cast<std::uint32_t>(v.str.size()));
            for (char c : v.str) {
                u8(static_cast<std::uint8_t>(c));
            }
        } else if (v.type == Type::Float) {
            u8(5);
            f64(v.number());
        } else if (v.type == Type::Vector || v.type == Type::Rotation) {
            // A vector waiting on the operand stack for a host call is as much
            // script state as an integer is; written as one, it came back 0.
            u8(v.type == Type::Vector ? 3 : 4);
            for (double component : v.components) {
                std::uint64_t bits = 0;
                std::memcpy(&bits, &component, sizeof bits);
                u64(bits);
            }
        } else {
            u8(1);
            u32(static_cast<std::uint32_t>(v.integer));
        }
    }
    std::vector<std::uint8_t> bytes_;
};

class ByteReader {
public:
    explicit ByteReader(const std::vector<std::uint8_t>& bytes) : bytes_(bytes) {}

    std::uint8_t u8() {
        if (pos_ >= bytes_.size()) {
            throw ScriptError("snapshot truncated");
        }
        return bytes_[pos_++];
    }
    std::uint16_t u16() {
        std::uint16_t lo = u8();
        std::uint16_t hi = u8();
        return static_cast<std::uint16_t>(lo | (hi << 8));
    }
    std::uint32_t u32() {
        std::uint32_t v = 0;
        for (int i = 0; i < 4; ++i) {
            v |= static_cast<std::uint32_t>(u8()) << (8 * i);
        }
        return v;
    }
    std::uint64_t u64() {
        std::uint64_t v = 0;
        for (int i = 0; i < 8; ++i) {
            v |= static_cast<std::uint64_t>(u8()) << (8 * i);
        }
        return v;
    }
    double f64() {
        const std::uint64_t bits = u64();
        double v = 0.0;
        std::memcpy(&v, &bits, sizeof v);
        return v;
    }
    std::vector<Value> values() {
        const std::uint32_t count = u32();
        if (count > kMaxSnapshotValues) {
            throw ScriptError("snapshot value count is implausibly large");
        }
        std::vector<Value> result;
        result.reserve(count);
        for (std::uint32_t i = 0; i < count; ++i) {
            result.push_back(value());
        }
        return result;
    }

private:
    Value value() {
        const std::uint8_t tag = u8();
        if (tag == 7) {
            std::vector<Value> items = values();
            for (const Value& item : items) {
                if (item.type == Type::List) throw ScriptError("snapshot has a list inside a list");
            }
            return Value::make_list(std::move(items));
        }
        if (tag == 2 || tag == 6) {
            const std::uint32_t len = u32();
            if (len > kMaxSnapshotValues) {
                throw ScriptError("snapshot string is implausibly large");
            }
            std::string s;
            s.reserve(len);
            for (std::uint32_t i = 0; i < len; ++i) {
                s.push_back(static_cast<char>(u8()));
            }
            return tag == 6 ? Value::make_key(std::move(s)) : Value::make_string(std::move(s));
        }
        if (tag == 1) {
            return Value::make_integer(static_cast<std::int32_t>(u32()));
        }
        if (tag == 3 || tag == 4) {
            std::array<double, 4> components{};
            for (double& component : components) {
                const std::uint64_t bits = u64();
                std::memcpy(&component, &bits, sizeof component);
            }
            Value result = tag == 3
                ? Value::make_vector(components[0], components[1], components[2])
                : Value::make_rotation(components[0], components[1], components[2], components[3]);
            return result;
        }
        if (tag == 5) {
            return Value::make_float(f64());
        }
        throw ScriptError("snapshot has an unknown value tag");
    }

    const std::vector<std::uint8_t>& bytes_;
    std::size_t pos_ = 0;
};

} // namespace

VM::VM(const Program& program) : program_(program), globals_(program.global_defaults) {
    for (const std::string& name : program_.host_names) {
        host_kinds_.push_back(name == "llGetUnixTime"       ? HostKind::UnixTime
                              : name == "llGetTimestamp"    ? HostKind::Timestamp
                              : name == "llGetDate"         ? HostKind::Date
                              : name == "llGetGMTclock"     ? HostKind::GmtClock
                              : name == "llGetWallclock"    ? HostKind::Wallclock
                              : name == "llGetTime"         ? HostKind::GetTime
                              : name == "llResetTime"       ? HostKind::ResetTime
                              : name == "llGetAndResetTime" ? HostKind::GetAndResetTime
                              : name == "llResetScript"     ? HostKind::ResetScript
                              : name == "llGetUsedMemory"   ? HostKind::UsedMemory
                              : name == "llGetFreeMemory"   ? HostKind::FreeMemory
                              : name == "llGetMemoryLimit"  ? HostKind::MemoryLimit
                              : name == "llGetSPMaxMemory"  ? HostKind::UsedMemory
                              : name == "llSetMemoryLimit"  ? HostKind::SetMemoryLimit
                                                            : HostKind::Region);
    }
    unix_time_ = [] {
        return std::chrono::duration<double>(std::chrono::system_clock::now().time_since_epoch()).count();
    };
    seconds_ = [] {
        return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
    };
    time_origin_ = seconds_();
}

void VM::set_time_source(std::function<double()> unix_time, std::function<double()> seconds) {
    const double elapsed = seconds_() - time_origin_;
    unix_time_ = std::move(unix_time);
    seconds_ = std::move(seconds);
    time_origin_ = seconds_() - elapsed;
}

std::size_t VM::memory_used() const {
    std::size_t bytes = 0;
    for (const Value& value : globals_) bytes += 16 + value_bytes(value);
    for (const Value& value : locals_) bytes += 16 + value_bytes(value);
    return bytes;
}

void VM::start() {
    globals_ = program_.global_defaults;
    state_ = 0;
    pending_state_ = -1;
    stack_.clear();
    frames_.clear();
    locals_.clear();
    base_ = 0;
    sleep_seconds_ = 0.0;
    waiting_ = false;
    error_.clear();
    time_origin_ = seconds_();
    starting_ = program_.init_ip >= 0;
    if (starting_) {
        locals_.assign(static_cast<std::size_t>(program_.init_local_count), Value::make_integer(0));
        ip_ = static_cast<std::size_t>(program_.init_ip);
        finished_ = false;
    } else if (!begin("state_entry")) {
        finished_ = true;
    }
}

const std::string& VM::state_name() const {
    static const std::string unnamed = "default";
    const auto index = static_cast<std::size_t>(state_);
    return index < program_.state_names.size() ? program_.state_names[index] : unnamed;
}

bool VM::begin(const char* event) {
    const EventEntry* entry = program_.find_event(event, state_);
    if (entry == nullptr || !entry->param_types.empty()) return false;
    locals_.assign(static_cast<std::size_t>(entry->local_count), Value::make_integer(0));
    stack_.clear();
    frames_.clear();
    base_ = 0;
    ip_ = static_cast<std::size_t>(entry->entry_ip);
    finished_ = false;
    return true;
}

void VM::end_event() {
    frames_.clear();
    if (starting_) {
        starting_ = false;
        if (!begin("state_entry")) finished_ = true;
        return;
    }
    if (pending_state_ < 0) {
        finished_ = true;
        return;
    }
    state_ = pending_state_;
    pending_state_ = -1;
    if (!begin("state_entry")) finished_ = true;
}

void VM::dispatch(const std::string& event, const std::vector<Value>& args) {
    const EventEntry* entry = program_.find_event(event, state_);
    if (entry == nullptr) {
        throw ScriptError("no such event handler '" + event + "'");
    }
    if (args.size() != entry->param_types.size()) {
        throw ScriptError("event '" + event + "' expects " +
                          std::to_string(entry->param_types.size()) + " argument(s)");
    }
    for (std::size_t i = 0; i < args.size(); ++i) {
        // A key and a string are the same text; the handler says which it wants.
        if (args[i].type != entry->param_types[i] &&
            !(args[i].is_text() && (entry->param_types[i] == Type::String || entry->param_types[i] == Type::Key))) {
            throw ScriptError("argument " + std::to_string(i + 1) + " to event '" + event +
                              "' has the wrong type");
        }
    }
    locals_.assign(static_cast<std::size_t>(entry->local_count), Value::make_integer(0));
    for (std::size_t i = 0; i < args.size(); ++i) {
        locals_[i] = args[i];
        locals_[i].type = entry->param_types[i];
    }
    stack_.clear();
    frames_.clear();
    base_ = 0;
    ip_ = static_cast<std::size_t>(entry->entry_ip);
    finished_ = false;
    error_.clear();
}

RunStatus VM::run(std::uint64_t instruction_budget) {
    try {
        std::uint64_t used = 0;
        // A script asleep or waiting on a host call runs nothing until it is
        // woken or resumed, and stops the moment an instruction puts it there.
        while (!finished_ && !waiting_ && sleep_seconds_ <= 0.0 && used < instruction_budget) {
            step();
            ++used;
            ++total_;
        }
    } catch (const VmFault& fault) {
        error_ = fault.what();
        // step() has moved past the instruction that faulted.
        error_line_ = ip_ > 0 && ip_ - 1 < program_.lines.size() ? program_.lines[ip_ - 1] : 0;
        finished_ = true;
        starting_ = false;
        // A fault in state_exit does not undo the change that was under way.
        if (pending_state_ >= 0) {
            state_ = pending_state_;
            pending_state_ = -1;
        }
        return RunStatus::Error;
    }
    if (waiting_) return RunStatus::Waiting;
    if (sleep_seconds_ > 0.0) return RunStatus::Sleeping;
    return finished_ ? RunStatus::Finished : RunStatus::Yielded;
}

bool VM::resume(std::uint64_t token, std::optional<Value> value) {
    if (!waiting_ || token != waiting_token_) return false;
    waiting_ = false;
    waiting_token_ = 0;
    if (value) stack_.push_back(std::move(*value));
    return true;
}

void VM::step() {
    if (ip_ >= program_.code.size()) {
        throw VmFault("instruction pointer out of range");
    }
    const Instruction instr = program_.code[ip_];
    ++ip_;

    const auto pop = [this]() -> Value {
        if (stack_.empty()) {
            throw VmFault("operand stack underflow");
        }
        Value v = std::move(stack_.back());
        stack_.pop_back();
        return v;
    };
    const auto pop_int = [&pop]() -> std::int32_t {
        Value v = pop();
        if (v.type != Type::Integer) {
            throw VmFault("expected an integer on the stack");
        }
        return v.integer;
    };
    // Integer arithmetic wraps at 32 bits in LSL. Done unsigned it wraps in
    // C++ too; signed overflow would be undefined.
    const auto wrap = [](std::int32_t v) { return static_cast<std::uint32_t>(v); };
    // An operand of a float operator: a float, or an integer to widen.
    const auto pop_number = [&pop]() -> float {
        Value v = pop();
        if (v.type == Type::Float) return v.real();
        if (v.type == Type::Integer) return static_cast<float>(v.integer);
        throw VmFault("expected a number on the stack");
    };
    const auto pop_float = [&pop]() -> float {
        Value v = pop();
        if (v.type != Type::Float) {
            throw VmFault("expected a float on the stack");
        }
        return v.real();
    };
    // Text: a string or a key.
    const auto pop_string = [&pop]() -> std::string {
        Value v = pop();
        if (!v.is_text()) {
            throw VmFault("expected a string on the stack");
        }
        return std::move(v.str);
    };
    // A vector or a rotation.
    const auto pop_vec = [&pop]() -> Value {
        Value v = pop();
        if (v.type != Type::Vector && v.type != Type::Rotation) {
            throw VmFault("expected a vector or rotation on the stack");
        }
        return v;
    };
    const auto pop_typed = [&pop](Type type, const char* what) -> Value {
        Value v = pop();
        if (v.type != type) throw VmFault(std::string("expected a ") + what + " on the stack");
        return v;
    };
    const auto pop_list = [&pop]() -> Value {
        Value v = pop();
        if (v.type != Type::List) {
            throw VmFault("expected a list on the stack");
        }
        return v;
    };
    // A slot of the globals, or of the running function's locals.
    const auto slot_ref = [](std::vector<Value>& bank, std::size_t base, std::int32_t slot,
                             const char* which) -> Value& {
        if (slot < 0 || base + static_cast<std::size_t>(slot) >= bank.size()) {
            throw VmFault(std::string(which) + " slot out of range");
        }
        return bank[base + static_cast<std::size_t>(slot)];
    };

    switch (instr.op) {
    case Op::PushConst: {
        if (instr.a < 0 || static_cast<std::size_t>(instr.a) >= program_.constants.size()) {
            throw VmFault("constant index out of range");
        }
        stack_.push_back(program_.constants[static_cast<std::size_t>(instr.a)]);
        break;
    }
    case Op::LoadLocal:
        stack_.push_back(slot_ref(locals_, base_, instr.a, "local"));
        break;
    case Op::StoreLocal: {
        Value value = pop();
        const bool grows = value.type == Type::String || value.type == Type::List;
        slot_ref(locals_, base_, instr.a, "local") = std::move(value);
        if (grows && memory_used() > memory_limit_) throw VmFault("Stack-Heap Collision");
        break;
    }
    case Op::LoadGlobal:
        stack_.push_back(slot_ref(globals_, 0, instr.a, "global"));
        break;
    case Op::StoreGlobal: {
        Value value = pop();
        const bool grows = value.type == Type::String || value.type == Type::List;
        slot_ref(globals_, 0, instr.a, "global") = std::move(value);
        if (grows && memory_used() > memory_limit_) throw VmFault("Stack-Heap Collision");
        break;
    }
    case Op::AddInt: {
        std::int32_t b = pop_int();
        std::int32_t a = pop_int();
        stack_.push_back(Value::make_integer(wrap(a) + wrap(b)));
        break;
    }
    case Op::SubInt: {
        std::int32_t b = pop_int();
        std::int32_t a = pop_int();
        stack_.push_back(Value::make_integer(wrap(a) - wrap(b)));
        break;
    }
    case Op::MulInt: {
        std::int32_t b = pop_int();
        std::int32_t a = pop_int();
        stack_.push_back(Value::make_integer(wrap(a) * wrap(b)));
        break;
    }
    case Op::ConcatStr: {
        const std::string b = pop_string();
        stack_.push_back(sized(Value::make_string(pop_string() + b)));
        break;
    }
    case Op::LessInt: {
        std::int32_t b = pop_int();
        std::int32_t a = pop_int();
        stack_.push_back(Value::make_integer(a < b ? 1 : 0));
        break;
    }
    case Op::GreaterInt: {
        std::int32_t b = pop_int();
        std::int32_t a = pop_int();
        stack_.push_back(Value::make_integer(a > b ? 1 : 0));
        break;
    }
    case Op::EqualInt: {
        std::int32_t b = pop_int();
        std::int32_t a = pop_int();
        stack_.push_back(Value::make_integer(a == b ? 1 : 0));
        break;
    }
    case Op::CastIntToStr: {
        std::int32_t v = pop_int();
        stack_.push_back(Value::make_string(std::to_string(v)));
        break;
    }
    case Op::Jump:
        ip_ = static_cast<std::size_t>(instr.a);
        break;
    case Op::JumpIfZero: {
        if (pop_int() == 0) {
            ip_ = static_cast<std::size_t>(instr.a);
        }
        break;
    }
    case Op::CallHost: {
        if (instr.a < 0 || static_cast<std::size_t>(instr.a) >= program_.host_names.size()) {
            throw VmFault("host index out of range");
        }
        const std::int32_t argc = instr.b;
        if (argc < 0 || static_cast<std::size_t>(argc) > stack_.size()) {
            throw VmFault("host call argument underflow");
        }
        std::vector<Value> args(static_cast<std::size_t>(argc));
        for (std::int32_t i = argc - 1; i >= 0; --i) {
            args[static_cast<std::size_t>(i)] = pop();
        }
        const HostKind kind = host_kinds_[static_cast<std::size_t>(instr.a)];
        if (kind == HostKind::ResetScript) {
            // The host hears of it first, so that what it holds for the
            // script (a timer, queued events) goes before the new state_entry
            // runs and may ask for them again. Its answer is not wanted.
            ++resets_;
            if (host_) static_cast<void>(host_(program_.host_names[static_cast<std::size_t>(instr.a)], args));
            start();
            break;
        }
        if (kind != HostKind::Region) {
            const double now = unix_time_();
            const double elapsed = seconds_() - time_origin_;
            if (kind == HostKind::ResetTime || kind == HostKind::GetAndResetTime) time_origin_ = seconds_();
            switch (kind) {
            case HostKind::UnixTime:
                stack_.push_back(Value::make_integer(static_cast<std::int32_t>(static_cast<std::int64_t>(now))));
                break;
            case HostKind::Timestamp:
                stack_.push_back(Value::make_string(timestamp_text(now)));
                break;
            case HostKind::Date:
                stack_.push_back(Value::make_string(date_text(now)));
                break;
            case HostKind::GmtClock:
                stack_.push_back(Value::make_float(gmt_clock(now)));
                break;
            case HostKind::Wallclock:
                stack_.push_back(Value::make_float(wall_clock(now)));
                break;
            case HostKind::GetTime:
            case HostKind::GetAndResetTime:
                stack_.push_back(Value::make_float(elapsed));
                break;
            case HostKind::UsedMemory:
                stack_.push_back(Value::make_integer(static_cast<std::int32_t>(memory_used())));
                break;
            case HostKind::FreeMemory: {
                const std::size_t used = memory_used();
                stack_.push_back(
                    Value::make_integer(static_cast<std::int32_t>(used < memory_limit_ ? memory_limit_ - used : 0)));
                break;
            }
            case HostKind::MemoryLimit:
                stack_.push_back(Value::make_integer(static_cast<std::int32_t>(memory_limit_)));
                break;
            case HostKind::SetMemoryLimit: {
                // A script may lower its own limit, never below what it holds
                // now and never above what it was given.
                const std::int64_t wanted = args.empty() ? 0 : args[0].integer;
                const bool taken = wanted > 0 && static_cast<std::size_t>(wanted) >= memory_used() &&
                                   static_cast<std::size_t>(wanted) <= memory_ceiling_;
                if (taken) memory_limit_ = static_cast<std::size_t>(wanted);
                stack_.push_back(Value::make_integer(taken ? 1 : 0));
                break;
            }
            default:
                break;
            }
            break;
        }
        if (!host_) {
            throw VmFault("no host function boundary is installed");
        }
        HostResult result = host_(program_.host_names[static_cast<std::size_t>(instr.a)], args);
        if (result.kind == HostResult::Kind::Failed) {
            throw VmFault(result.error);
        }
        if (result.kind == HostResult::Kind::Suspended) {
            // The instruction is complete as far as the VM's own state goes:
            // the arguments are consumed, and the value arrives with resume().
            waiting_ = true;
            waiting_token_ = result.token;
            break;
        }
        if (result.value) {
            stack_.push_back(std::move(*result.value));
        } else if (static_cast<std::size_t>(instr.a) < program_.host_results.size()) {
            // A host that has no answer for a function that returns a value:
            // the script goes on with that type's empty value.
            switch (program_.host_results[static_cast<std::size_t>(instr.a)]) {
            case Type::Void:
                break;
            case Type::Integer:
                stack_.push_back(Value::make_integer(0));
                break;
            case Type::Float:
                stack_.push_back(Value::make_float(0.0));
                break;
            case Type::String:
                stack_.push_back(Value::make_string(""));
                break;
            case Type::Key:
                stack_.push_back(Value::make_string("00000000-0000-0000-0000-000000000000"));
                break;
            case Type::Vector:
                stack_.push_back(Value::make_vector(0.0, 0.0, 0.0));
                break;
            case Type::Rotation:
                stack_.push_back(Value::make_rotation(0.0, 0.0, 0.0, 1.0));
                break;
            case Type::List:
                stack_.push_back(Value::make_list({}));
                break;
            }
        }
        if (result.kind == HostResult::Kind::Sleep && result.sleep_seconds > 0.0) {
            sleep_seconds_ = result.sleep_seconds;
        }
        break;
    }
    case Op::IntToFloat:
        stack_.push_back(Value::make_float(static_cast<double>(pop_int())));
        break;
    case Op::DivInt:
    case Op::ModInt: {
        const std::int32_t b = pop_int();
        const std::int32_t a = pop_int();
        if (b == 0) throw VmFault("Math Error");
        // INT_MIN / -1 does not fit; LSL gives INT_MIN, and 0 for the remainder.
        if (b == -1) {
            stack_.push_back(Value::make_integer(
                instr.op == Op::DivInt ? static_cast<std::int32_t>(0u - static_cast<std::uint32_t>(a)) : 0));
            break;
        }
        stack_.push_back(Value::make_integer(instr.op == Op::DivInt ? a / b : a % b));
        break;
    }
    case Op::AddFloat:
    case Op::SubFloat:
    case Op::MulFloat:
    case Op::DivFloat: {
        const float b = pop_number();
        const float a = pop_number();
        if (instr.op == Op::DivFloat && b == 0.0f) throw VmFault("Math Error");
        const float result = instr.op == Op::AddFloat   ? a + b
                             : instr.op == Op::SubFloat ? a - b
                             : instr.op == Op::MulFloat ? a * b
                                                        : a / b;
        stack_.push_back(Value::make_float(result));
        break;
    }
    case Op::NegFloat:
        stack_.push_back(Value::make_float(-pop_float()));
        break;
    case Op::LessFloat:
    case Op::GreaterFloat:
    case Op::LessEqFloat:
    case Op::GreaterEqFloat:
    case Op::EqualFloat: {
        const float b = pop_number();
        const float a = pop_number();
        const bool result = instr.op == Op::LessFloat        ? a < b
                            : instr.op == Op::GreaterFloat   ? a > b
                            : instr.op == Op::LessEqFloat    ? a <= b
                            : instr.op == Op::GreaterEqFloat ? a >= b
                                                             : a == b;
        stack_.push_back(Value::make_integer(result ? 1 : 0));
        break;
    }
    case Op::CastFloatToStr:
        stack_.push_back(Value::make_string(float_to_string(pop_float())));
        break;
    case Op::CastFloatToInt:
        stack_.push_back(Value::make_integer(float_to_integer(pop_float())));
        break;
    case Op::CastStrToInt:
        stack_.push_back(Value::make_integer(string_to_integer(pop_string())));
        break;
    case Op::CastStrToFloat:
        stack_.push_back(Value::make_float(string_to_float(pop_string())));
        break;
    case Op::ToKey:
        stack_.push_back(Value::make_key(pop_string()));
        break;
    case Op::ToStr:
        stack_.push_back(Value::make_string(pop_string()));
        break;
    case Op::MakeList: {
        const std::int32_t count = instr.a;
        if (count < 0 || static_cast<std::size_t>(count) > stack_.size()) {
            throw VmFault("list element underflow");
        }
        std::vector<Value> items(stack_.end() - count, stack_.end());
        stack_.resize(stack_.size() - static_cast<std::size_t>(count));
        for (const Value& item : items) {
            if (item.type == Type::List) throw VmFault("a list cannot hold a list");
        }
        stack_.push_back(sized(Value::make_list(std::move(items))));
        break;
    }
    case Op::ConcatList: {
        // Either side may be a single value, which joins as one element.
        const Value b = pop();
        const Value a = pop();
        std::vector<Value> items;
        for (const Value* side : {&a, &b}) {
            if (side->type == Type::List) {
                items.insert(items.end(), side->items().begin(), side->items().end());
            } else {
                items.push_back(*side);
            }
        }
        stack_.push_back(sized(Value::make_list(std::move(items))));
        break;
    }
    case Op::EqualList:
    case Op::NotEqualList: {
        // LSL compares lists by length alone, and != gives the difference.
        const auto b = static_cast<std::int32_t>(pop_list().items().size());
        const auto a = static_cast<std::int32_t>(pop_list().items().size());
        stack_.push_back(Value::make_integer(instr.op == Op::EqualList ? (a == b ? 1 : 0) : a - b));
        break;
    }
    case Op::CastListToStr: {
        std::string joined;
        const Value list = pop_list(); // held: a list off the stack may have no other owner
        for (const Value& item : list.items()) joined += element_string(item);
        stack_.push_back(sized(Value::make_string(std::move(joined))));
        break;
    }
    case Op::CallBuiltin: {
        const Builtin* function = builtin_at(instr.a);
        if (function == nullptr) {
            throw VmFault("built-in index out of range");
        }
        const std::int32_t argc = instr.b;
        if (argc < 0 || static_cast<std::size_t>(argc) > stack_.size()) {
            throw VmFault("built-in call argument underflow");
        }
        const std::vector<Value> args(stack_.end() - argc, stack_.end());
        stack_.resize(stack_.size() - static_cast<std::size_t>(argc));
        stack_.push_back(sized(function->call(args)));
        break;
    }
    case Op::Pop:
        (void)pop();
        break;
    case Op::Dup:
        if (stack_.empty()) throw VmFault("operand stack underflow");
        stack_.push_back(stack_.back());
        break;
    case Op::Swap: {
        if (stack_.size() < 2) throw VmFault("operand stack underflow");
        std::swap(stack_[stack_.size() - 1], stack_[stack_.size() - 2]);
        break;
    }
    case Op::Call: {
        if (instr.a < 0 || static_cast<std::size_t>(instr.a) >= program_.functions.size()) {
            throw VmFault("function index out of range");
        }
        const FunctionEntry& function = program_.functions[static_cast<std::size_t>(instr.a)];
        if (frames_.size() >= kMaxCallDepth) throw VmFault("Stack-Heap Collision");
        const auto params = static_cast<std::size_t>(function.param_count);
        if (function.param_count < 0 || function.local_count < function.param_count ||
            params > stack_.size()) {
            throw VmFault("call argument underflow");
        }
        // The arguments leave the operand stack for the first local slots.
        const std::size_t base = locals_.size();
        locals_.resize(base + static_cast<std::size_t>(function.local_count), Value::make_integer(0));
        std::move(stack_.end() - static_cast<std::ptrdiff_t>(params), stack_.end(), locals_.begin() + static_cast<std::ptrdiff_t>(base));
        stack_.resize(stack_.size() - params);
        frames_.push_back(Frame{ip_, base_});
        base_ = base;
        ip_ = static_cast<std::size_t>(function.entry_ip);
        break;
    }
    case Op::Return: {
        // Outside any function this is an event handler's `return;`.
        if (frames_.empty()) {
            end_event();
            break;
        }
        locals_.resize(base_);
        ip_ = frames_.back().return_ip;
        base_ = frames_.back().base;
        frames_.pop_back();
        break;
    }
    case Op::CastVecToStr: {
        const Value v = pop();
        if (v.type != Type::Vector && v.type != Type::Rotation) {
            throw VmFault("expected a vector or rotation on the stack");
        }
        stack_.push_back(Value::make_string(element_string(v)));
        break;
    }
    case Op::Halt:
        end_event();
        break;
    case Op::State: {
        if (instr.a < 0 || static_cast<std::size_t>(instr.a) >= program_.state_names.size()) {
            throw VmFault("state index out of range");
        }
        // The state it is already in, or one asked for from state_exit while
        // a change is under way: the event simply ends.
        if (pending_state_ >= 0 || instr.a == state_) {
            end_event();
            break;
        }
        pending_state_ = instr.a;
        if (!begin("state_exit")) end_event();
        break;
    }
    case Op::MakeVec: {
        if (instr.a != 3 && instr.a != 4) throw VmFault("a vector has 3 components and a rotation 4");
        std::array<double, 4> parts{};
        for (std::int32_t i = instr.a - 1; i >= 0; --i) parts[static_cast<std::size_t>(i)] = pop_number();
        stack_.push_back(instr.a == 3 ? Value::make_vector(parts[0], parts[1], parts[2])
                                      : Value::make_rotation(parts[0], parts[1], parts[2], parts[3]));
        break;
    }
    case Op::VecAdd:
    case Op::VecSub: {
        const Value b = pop_vec();
        Value a = pop_vec();
        if (a.type != b.type) throw VmFault("expected two vectors or two rotations on the stack");
        const double sign = instr.op == Op::VecAdd ? 1.0 : -1.0;
        const std::size_t count = a.type == Type::Vector ? 3 : 4;
        for (std::size_t i = 0; i < count; ++i) {
            a.components[i] = Value::single(a.components[i] + sign * b.components[i]);
        }
        stack_.push_back(std::move(a));
        break;
    }
    case Op::VecNeg: {
        Value a = pop_vec();
        const std::size_t count = a.type == Type::Vector ? 3 : 4;
        for (std::size_t i = 0; i < count; ++i) a.components[i] = -a.components[i];
        stack_.push_back(std::move(a));
        break;
    }
    case Op::VecScale: {
        Value first = pop();
        Value second = pop();
        if (first.type != Type::Vector) std::swap(first, second);
        if (first.type != Type::Vector) throw VmFault("expected a vector on the stack");
        stack_.push_back(std::move(second));
        const double by = pop_number();
        stack_.push_back(Value::make_vector(first.components[0] * by, first.components[1] * by,
                                            first.components[2] * by));
        break;
    }
    case Op::VecDivNum: {
        const double by = pop_number();
        const Value a = pop_typed(Type::Vector, "vector");
        if (by == 0.0) throw VmFault("Math Error");
        stack_.push_back(Value::make_vector(a.components[0] / by, a.components[1] / by, a.components[2] / by));
        break;
    }
    case Op::VecDot: {
        const Value b = pop_typed(Type::Vector, "vector");
        const Value a = pop_typed(Type::Vector, "vector");
        stack_.push_back(Value::make_float(a.components[0] * b.components[0] + a.components[1] * b.components[1] +
                                           a.components[2] * b.components[2]));
        break;
    }
    case Op::VecCross: {
        const Value b = pop_typed(Type::Vector, "vector");
        const Value a = pop_typed(Type::Vector, "vector");
        stack_.push_back(Value::make_vector(a.components[1] * b.components[2] - a.components[2] * b.components[1],
                                            a.components[2] * b.components[0] - a.components[0] * b.components[2],
                                            a.components[0] * b.components[1] - a.components[1] * b.components[0]));
        break;
    }
    case Op::VecRotate:
    case Op::VecUnrotate: {
        const Value b = pop_typed(Type::Rotation, "rotation");
        const Value a = pop_typed(Type::Vector, "vector");
        stack_.push_back(rotate_vector(a, instr.op == Op::VecRotate ? b : conjugate(b)));
        break;
    }
    case Op::RotMul:
    case Op::RotDiv: {
        const Value b = pop_typed(Type::Rotation, "rotation");
        const Value a = pop_typed(Type::Rotation, "rotation");
        stack_.push_back(multiply_rotations(a, instr.op == Op::RotMul ? b : conjugate(b)));
        break;
    }
    case Op::VecEqual: {
        const Value b = pop_vec();
        const Value a = pop_vec();
        stack_.push_back(Value::make_integer(a.type == b.type && a.components == b.components ? 1 : 0));
        break;
    }
    case Op::LoadMember: {
        const Value a = pop_vec();
        if (instr.a < 0 || instr.a >= (a.type == Type::Vector ? 3 : 4)) throw VmFault("no such member");
        stack_.push_back(Value::make_float(a.components[static_cast<std::size_t>(instr.a)]));
        break;
    }
    case Op::StoreMember: {
        Value a = pop_vec();
        if (instr.a < 0 || instr.a >= (a.type == Type::Vector ? 3 : 4)) throw VmFault("no such member");
        a.components[static_cast<std::size_t>(instr.a)] = static_cast<double>(pop_number());
        stack_.push_back(std::move(a));
        break;
    }
    case Op::CastStrToVec:
        stack_.push_back(string_to_vector(pop_string()));
        break;
    case Op::CastStrToRot:
        stack_.push_back(string_to_rotation(pop_string()));
        break;
    case Op::BitXor: {
        std::int32_t b = pop_int();
        std::int32_t a = pop_int();
        stack_.push_back(Value::make_integer(a ^ b));
        break;
    }
    case Op::BitNot:
        stack_.push_back(Value::make_integer(~pop_int()));
        break;
    case Op::ShiftLeft: {
        // The count is taken from its low five bits, as Mono takes it.
        const auto b = static_cast<std::uint32_t>(pop_int()) & 31u;
        const auto a = static_cast<std::uint32_t>(pop_int());
        stack_.push_back(Value::make_integer(static_cast<std::int32_t>(a << b)));
        break;
    }
    case Op::ShiftRight: {
        const auto b = static_cast<std::uint32_t>(pop_int()) & 31u;
        const std::int32_t a = pop_int();
        // An arithmetic shift, written without relying on what >> does to a
        // negative number.
        stack_.push_back(Value::make_integer(a < 0 ? ~(~a >> b) : a >> b));
        break;
    }
    case Op::NotEqualInt: {
        std::int32_t b = pop_int();
        std::int32_t a = pop_int();
        stack_.push_back(Value::make_integer(a != b ? 1 : 0));
        break;
    }
    case Op::EqualStr:
    case Op::NotEqualStr: {
        const std::string b = pop_string();
        const bool equal = pop_string() == b;
        stack_.push_back(Value::make_integer((instr.op == Op::EqualStr) == equal ? 1 : 0));
        break;
    }
    case Op::BitAnd: {
        std::int32_t b = pop_int();
        std::int32_t a = pop_int();
        stack_.push_back(Value::make_integer(a & b));
        break;
    }
    case Op::BitOr: {
        std::int32_t b = pop_int();
        std::int32_t a = pop_int();
        stack_.push_back(Value::make_integer(a | b));
        break;
    }
    case Op::LogicalAnd: {
        std::int32_t b = pop_int();
        std::int32_t a = pop_int();
        stack_.push_back(Value::make_integer((a != 0 && b != 0) ? 1 : 0));
        break;
    }
    case Op::LogicalOr: {
        std::int32_t b = pop_int();
        std::int32_t a = pop_int();
        stack_.push_back(Value::make_integer((a != 0 || b != 0) ? 1 : 0));
        break;
    }
    case Op::NegInt: {
        // Unsigned negation wraps as LSL's -(-2147483648) does, without the
        // undefined behaviour signed overflow would be in C++.
        const auto a = static_cast<std::uint32_t>(pop_int());
        stack_.push_back(Value::make_integer(static_cast<std::int32_t>(0u - a)));
        break;
    }
    case Op::NotInt:
        stack_.push_back(Value::make_integer(pop_int() == 0 ? 1 : 0));
        break;
    case Op::StrTruth: {
        stack_.push_back(Value::make_integer(pop_string().empty() ? 0 : 1));
        break;
    }
    case Op::KeyTruth: {
        // A key is true when it is a well-formed uuid other than NULL_KEY.
        const std::string key = pop_string();
        bool valid = key.size() == 36 && key != "00000000-0000-0000-0000-000000000000";
        for (std::size_t i = 0; valid && i < key.size(); ++i) {
            const char c = key[i];
            valid = (i == 8 || i == 13 || i == 18 || i == 23)
                        ? c == '-'
                        : std::isxdigit(static_cast<unsigned char>(c)) != 0;
        }
        stack_.push_back(Value::make_integer(valid ? 1 : 0));
        break;
    }
    }
}

std::vector<std::uint8_t> VM::snapshot() const {
    ByteWriter w;
    for (unsigned char c : kMagic) {
        w.u8(c);
    }
    w.u16(kSnapshotVersion);
    w.u32(program_.abi_version);
    w.u64(static_cast<std::uint64_t>(ip_));
    w.u8(finished_ ? 1 : 0);
    w.u64(total_);
    w.values(stack_);
    w.values(locals_);
    w.values(globals_);
    w.f64(sleep_seconds_);
    w.u8(waiting_ ? 1 : 0);
    w.u64(waiting_token_);
    w.u64(static_cast<std::uint64_t>(base_));
    w.u32(static_cast<std::uint32_t>(frames_.size()));
    for (const Frame& frame : frames_) {
        w.u64(static_cast<std::uint64_t>(frame.return_ip));
        w.u64(static_cast<std::uint64_t>(frame.base));
    }
    w.u32(static_cast<std::uint32_t>(state_));
    w.u32(static_cast<std::uint32_t>(pending_state_));
    w.u8(starting_ ? 1 : 0);
    w.f64(seconds_() - time_origin_);
    return w.take();
}

void VM::restore(const std::vector<std::uint8_t>& bytes) {
    ByteReader r(bytes);
    for (unsigned char expected : kMagic) {
        if (r.u8() != expected) {
            throw ScriptError("snapshot has a bad magic header");
        }
    }
    if (r.u16() != kSnapshotVersion) {
        throw ScriptError("unsupported snapshot version");
    }
    if (r.u32() != program_.abi_version) {
        throw ScriptError("snapshot bytecode ABI does not match this program");
    }
    ip_ = static_cast<std::size_t>(r.u64());
    finished_ = r.u8() != 0;
    total_ = r.u64();
    stack_ = r.values();
    locals_ = r.values();
    std::vector<Value> globals = r.values();
    if (globals.size() != program_.global_defaults.size()) {
        throw ScriptError("snapshot global count does not match this program");
    }
    globals_ = std::move(globals);
    sleep_seconds_ = r.f64();
    waiting_ = r.u8() != 0;
    waiting_token_ = r.u64();
    // A frame's locals lie inside the locals that came with it, each frame's
    // after its caller's.
    base_ = static_cast<std::size_t>(r.u64());
    const std::uint32_t depth = r.u32();
    if (depth > kMaxCallDepth || base_ > locals_.size()) {
        throw ScriptError("snapshot call frames are not plausible");
    }
    frames_.clear();
    std::size_t outer = 0;
    for (std::uint32_t i = 0; i < depth; ++i) {
        Frame frame;
        frame.return_ip = static_cast<std::size_t>(r.u64());
        frame.base = static_cast<std::size_t>(r.u64());
        if (frame.base < outer || frame.base > base_) {
            throw ScriptError("snapshot call frames are not plausible");
        }
        outer = frame.base;
        frames_.push_back(frame);
    }
    const auto states = static_cast<std::int64_t>(program_.state_names.size());
    state_ = static_cast<std::int32_t>(r.u32());
    pending_state_ = static_cast<std::int32_t>(r.u32());
    if (state_ < 0 || state_ >= states || pending_state_ < -1 || pending_state_ >= states) {
        throw ScriptError("snapshot state is not one this program has");
    }
    starting_ = r.u8() != 0;
    time_origin_ = seconds_() - r.f64();
}

} // namespace homeworldz::script
