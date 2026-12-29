#pragma once

#include <cstdint>

// Which of an avatar's controls a script has taken (llTakeControls), what it
// hears of them, and what is left for the avatar itself.
//
// LSL's CONTROL_ bits are the viewer's own, apart from the short taps the
// viewer reports as bits of their own and the mouse buttons, which it reports
// as they go down and come up.
namespace homeworldz::region {

inline constexpr std::uint32_t control_keys = 0x0000033F;   // move, up, down, turn
inline constexpr std::uint32_t control_lbutton = 0x10000000;
inline constexpr std::uint32_t control_ml_lbutton = 0x40000000;
inline constexpr std::uint32_t all_controls = control_keys | control_lbutton | control_ml_lbutton;
inline constexpr std::uint32_t agent_mouselook = 0x00040000;

struct ControlGrab {
    bool taken{};
    std::uint32_t controls{};
    bool accept{};
    bool pass_on{};
};

// The controls an avatar is holding down. `buttons` keeps the mouse buttons
// between one update and the next.
inline std::uint32_t held_controls(std::uint32_t flags, std::uint32_t& buttons) {
    std::uint32_t held = flags & control_keys;
    // A tap too short for an update of its own: forward, back, left, right,
    // up and down, from bit 19.
    held |= (flags >> 19) & 0x3F;
    if ((flags & 0x10000000) != 0) buttons |= control_lbutton;
    if ((flags & 0x40000000) != 0) buttons |= control_ml_lbutton;
    held |= buttons;
    if ((flags & 0x20000000) != 0) buttons &= ~control_lbutton;
    if ((flags & 0x80000000) != 0) buttons &= ~control_ml_lbutton;
    return held;
}

// What the script is told of. The driver of a seat whose script takes the
// walking and turning keys and also passes them on is never told of those.
inline std::uint32_t heard_controls(const ControlGrab& grab, bool seated_on_it) {
    if (!grab.taken || !grab.accept) return 0;
    const std::uint32_t heard = grab.controls & all_controls;
    return grab.pass_on && seated_on_it ? heard & ~0x303U : heard;
}

// What no longer does what it usually does. Neither accepted nor passed on is
// Second Life's odd case: every control but the ones named goes dead.
inline std::uint32_t blocked_controls(const ControlGrab& grab) {
    if (!grab.taken || grab.pass_on) return 0;
    return (grab.accept ? grab.controls : ~grab.controls) & all_controls;
}

inline std::uint32_t without_controls(std::uint32_t flags, std::uint32_t blocked) {
    flags &= ~(blocked & control_keys);
    flags &= ~((blocked & 0x3F) << 19);
    return flags;
}

} // namespace homeworldz::region
