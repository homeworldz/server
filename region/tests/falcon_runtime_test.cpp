#include "homeworldz/falcon_runtime.h"

// Every check here is an assert, and a release build would compile them all
// away, calls and all, leaving a test that passes having run nothing.
#undef NDEBUG
#include <algorithm>
#include <cassert>
#include <string>
#include <vector>

int main() {
    using namespace std::string_literals;
    using homeworldz::script::FalconHostMessage;
    using homeworldz::script::FalconRuntime;
    using homeworldz::script::FalconSitTarget;
    using homeworldz::script::Identity;

    std::vector<FalconHostMessage> messages;
    std::vector<FalconSitTarget> seats;
    FalconRuntime runtime([&](FalconHostMessage message) {
        messages.push_back(std::move(message));
    }, [&](FalconSitTarget seat) {
        seats.push_back(std::move(seat));
    });
    const Identity identity{
        "asset", "item", "object", "owner"};
    const auto loaded = runtime.rez(identity, R"LSL(
        default { state_entry() { llSay(7, "Hello, Avatar!"); } }
    )LSL", true);
    assert(loaded.compiled && loaded.running && runtime.size() == 1);
    const auto tick = runtime.run_tick(1000, 100);
    assert(tick.scripts_visited == 1 && tick.instructions != 0 && tick.trapped == 0);
    assert(messages.size() == 1 && !messages[0].owner_only && messages[0].channel == 7 &&
           messages[0].text == "Hello, Avatar!" &&
           messages[0].identity.inventory_item_id == "item");

    messages.clear();
    const std::string firestorm_source =
        "default { state_entry() { llOwnerSay(\"saved\"); } }\0"s;
    const auto firestorm_upload = runtime.rez(
        {"firestorm-asset", "firestorm-item", "firestorm-object", "owner"},
        firestorm_source, true);
    assert(firestorm_upload.compiled && firestorm_upload.running);
    runtime.run_tick();
    assert(messages.size() == 1 && messages[0].owner_only &&
           messages[0].text == "saved");

    messages.clear();
    const auto stopped = runtime.rez(
        {"asset2", "item2", "object", "owner"},
        "default { state_entry() { llOwnerSay(\"not yet\"); } }", false);
    assert(stopped.compiled && !stopped.running && runtime.size() == 3);
    runtime.run_tick();
    assert(messages.empty());
    assert(runtime.set_enabled("object", "item2", true));
    runtime.run_tick();
    assert(messages.empty()); // enabling does not synthesize state_entry after an inactive rez

    const auto invalid = runtime.rez(
        {"bad", "bad", "object", "owner"},
        "default { state_entry() { integer value = \"bad\"; } }", true);
    assert(!invalid.compiled && !invalid.diagnostic.empty() && runtime.size() == 3);
    // The viewer's script editor reads the position from the front of the
    // error, counted from 0, and moves the cursor there on a click.
    const auto placed = runtime.rez(
        {"bad", "bad", "object", "owner"},
        "default\n{\n    state_entry()\n    {\n        llNoSuchThing();\n    }\n}", true);
    assert(!placed.compiled && runtime.size() == 3);
    assert(placed.viewer_error == "(4, 8) : ERROR : unknown function 'llNoSuchThing'");
    assert(placed.diagnostic == "unknown function 'llNoSuchThing' (line 5, column 9)");

    assert(runtime.erase("object", "item") && runtime.size() == 2);

    // touch_start dispatch: an enabled script in the touched object receives the
    // event and fires it on the next tick.
    messages.clear();
    const auto touch_rez = runtime.rez(
        {"touch-asset", "touch-item", "touch-object", "owner"},
        "default { touch_start(integer n) { llOwnerSay(\"Touched!\"); } }", true);
    assert(touch_rez.compiled && touch_rez.running);
    // The object now advertises as scripted and touch-handling so Firestorm
    // enables its Touch action.
    {
        const auto status = runtime.object_script_status("touch-object");
        assert(status.scripted && status.handles_touch);
        const auto none = runtime.object_script_status("no-such-object");
        assert(!none.scripted && !none.handles_touch);
    }
    runtime.run_tick(); // drains the ctor-dispatched state_entry (there is none here)
    assert(messages.empty());
    // A non-matching object id reaches no script; the touched object reaches one.
    assert(runtime.dispatch_touch_start("no-such-object", 1) == 0);
    assert(runtime.dispatch_touch_start("touch-object", 1) == 1);
    runtime.run_tick();
    assert(messages.size() == 1 && messages[0].owner_only &&
           messages[0].text == "Touched!" &&
           messages[0].identity.inventory_item_id == "touch-item");

    // Queued touches drain one per idle tick rather than clobbering each other.
    messages.clear();
    assert(runtime.dispatch_touch_start("touch-object", 1) == 1);
    assert(runtime.dispatch_touch_start("touch-object", 1) == 1);
    runtime.run_tick();
    assert(messages.size() == 1);
    runtime.run_tick();
    assert(messages.size() == 2);

    // A disabled script accepts no touch, and a script without a touch_start
    // handler is not counted as a recipient.
    messages.clear();
    const auto silent = runtime.rez(
        {"silent-asset", "silent-item", "silent-object", "owner"},
        "default { state_entry() { llOwnerSay(\"ready\"); } }", true);
    assert(silent.compiled && silent.running);
    runtime.run_tick();
    messages.clear();
    // A script without a touch handler is scripted but not touch-handling.
    {
        const auto status = runtime.object_script_status("silent-object");
        assert(status.scripted && !status.handles_touch);
    }
    assert(runtime.dispatch_touch_start("silent-object", 1) == 0);
    assert(runtime.set_enabled("touch-object", "touch-item", false));
    assert(runtime.dispatch_touch_start("touch-object", 1) == 0);
    runtime.run_tick();
    assert(messages.empty());
    // Disabling the only touch script clears HANDLE_TOUCH but the object stays
    // scripted.
    {
        const auto status = runtime.object_script_status("touch-object");
        assert(status.scripted && !status.handles_touch);
    }

    // llSitTarget: a vector and a rotation literal reach the region as the
    // seat the script asked for, attributed to the prim the script lives in.
    messages.clear();
    const auto seated = runtime.rez({"seat-asset", "seat-item", "seat-object", "owner"},
        R"LSL(
        default { state_entry() { llSitTarget(<0.0, 0.25, .5>, <0, 0, -0.5, 1>); } }
    )LSL", true);
    assert(seated.compiled && seated.running);
    runtime.run_tick();
    assert(seats.size() == 1 && seats[0].identity.object_id == "seat-object");
    assert(seats[0].position[0] == 0.0 && seats[0].position[1] == 0.25 &&
           seats[0].position[2] == 0.5);
    assert(seats[0].rotation[2] == -0.5 && seats[0].rotation[3] == 1.0);
    // The call is not chat, and must not arrive as any.
    assert(messages.empty());

    // The argument types are checked, not coerced: a rotation is four
    // components and a vector three, and passing one for the other is the
    // mistake most worth catching at compile time.
    const auto swapped = runtime.rez({"bad-asset", "bad-item", "bad-object", "owner"},
        R"LSL(
        default { state_entry() { llSitTarget(<0, 0, 0, 1>, <0, 0, 0>); } }
    )LSL", true);
    assert(!swapped.compiled && !swapped.diagnostic.empty());
    // A float where a string is wanted is refused; it takes a cast.
    const auto stray_float = runtime.rez({"f-asset", "f-item", "f-object", "owner"},
        R"LSL(
        default { state_entry() { llSay(0, 1.5); } }
    )LSL", true);
    assert(!stray_float.compiled);
    // A three-component rotation or a five-component vector is a mistake, not
    // a shape to guess at.
    const auto miscounted = runtime.rez({"m-asset", "m-item", "m-object", "owner"},
        R"LSL(
        default { state_entry() { llSitTarget(<0, 0, 0, 0, 0>, <0, 0, 0, 1>); } }
    )LSL", true);
    assert(!miscounted.compiled);

    // Scheduling. Four scripts that never finish, and a tick budget that
    // reaches only one of them: every one must still get its turn. Walking the
    // scripts in a fixed order from the start gave every tick to the same one.
    {
        std::vector<FalconHostMessage> said;
        FalconRuntime fair([&](FalconHostMessage message) { said.push_back(std::move(message)); });
        const std::string looper = R"LSL(
            default { state_entry() { integer i = 0; while (i < 1) { llOwnerSay("turn"); } } }
        )LSL";
        const std::vector<std::string> items{"loop-a", "loop-b", "loop-c", "loop-d"};
        for (const auto& item : items)
            assert(fair.rez({"loop-asset", item, "loop-object-" + item, "owner"}, looper, true).running);
        // One source, one program.
        assert(fair.size() == 4 && fair.compiled_programs() == 1);
        for (int tick = 0; tick < 4; ++tick) {
            const auto ran = fair.run_tick(64, 64);
            assert(ran.scripts_visited == 1 && ran.instructions == 64);
        }
        for (const auto& item : items) {
            bool spoke = false;
            for (const auto& message : said)
                if (message.identity.inventory_item_id == item) spoke = true;
            assert(spoke);
        }
        // With budget for all four, each runs one slice a tick, no more.
        const auto all = fair.run_tick(1000, 64);
        assert(all.scripts_visited == 4 && all.instructions == 256);

        // A script stopped part-way through an event is skipped, and picks up
        // where it was when it is started again.
        assert(fair.set_enabled("loop-object-loop-a", "loop-a", false));
        assert(fair.run_tick(1000, 64).scripts_visited == 3);
        assert(fair.set_enabled("loop-object-loop-a", "loop-a", true));
        assert(fair.run_tick(1000, 64).scripts_visited == 4);

        // Removing a script that is waiting its turn leaves the rest running,
        // and the program stays while any script uses it.
        assert(fair.erase("loop-object-loop-b", "loop-b"));
        assert(fair.run_tick(1000, 64).scripts_visited == 3 && fair.compiled_programs() == 1);
        // Saving a different source into an item replaces the script there.
        assert(fair.rez({"other-asset", "loop-c", "loop-object-loop-c", "owner"},
                        "default { state_entry() { llOwnerSay(\"replaced\"); } }", true).running);
        assert(fair.size() == 3 && fair.compiled_programs() == 2);
        said.clear();
        assert(fair.run_tick(1000, 64).scripts_visited == 3);
        bool replaced = false;
        for (const auto& message : said)
            if (message.text == "replaced" && message.identity.inventory_item_id == "loop-c") replaced = true;
        assert(replaced);
        // The last scripts on the looping source go, and so does its program.
        assert(fair.erase("loop-object-loop-a", "loop-a") && fair.erase("loop-object-loop-d", "loop-d"));
        assert(fair.size() == 1 && fair.compiled_programs() == 1);
        // An idle region costs a tick nothing.
        fair.run_tick();
        assert(fair.run_tick().scripts_visited == 0);
    }

    // Sleeps and timers, on a clock the test moves.
    {
        using homeworldz::script::HostResult;
        using homeworldz::script::Value;
        double now = 100.0;
        std::vector<FalconHostMessage> said;
        FalconRuntime timed(
            [&](FalconHostMessage message) { said.push_back(std::move(message)); }, {},
            [&](const Identity&, const std::string& name, const std::vector<Value>&) -> HostResult {
                if (name == "llGetInventoryName") return HostResult::suspend(7);
                if (name == "llGetPermissions") return HostResult::fail("refused");
                return std::nullopt;
            });
        timed.set_clock([&] { return now; });
        const auto texts = [&] {
            std::vector<std::string> out;
            for (const auto& message : said) out.push_back(message.text);
            return out;
        };
        using Texts = std::vector<std::string>;

        // llSleep: the script stops for the time it asked and costs nothing
        // while it sleeps.
        assert(timed.rez({"a", "sleeper", "sleep-object", "owner"}, R"LSL(
            default { state_entry() { llOwnerSay("before"); llSleep(1.0); llOwnerSay("after"); } }
        )LSL", true).running);
        timed.run_tick();
        assert(texts() == Texts{"before"});
        assert(timed.run_tick().scripts_visited == 0);
        now = 100.9;
        assert(timed.run_tick().scripts_visited == 0);
        now = 101.0;
        timed.run_tick();
        assert((texts() == Texts{"before", "after"}));

        // llSetTimerEvent: an event each interval, and none for intervals a
        // stalled region missed.
        said.clear();
        now = 200.0;
        assert(timed.rez({"a", "ticker", "timer-object", "owner"}, R"LSL(
            default {
                state_entry() { llSetTimerEvent(0.5); }
                timer() { llOwnerSay("tick"); }
                touch_start(integer n) { llSetTimerEvent(0); }
            }
        )LSL", true).running);
        timed.run_tick();
        now = 200.4;
        timed.run_tick();
        assert(said.empty());
        now = 200.5;
        timed.run_tick();
        assert(said.size() == 1);
        now = 203.0;
        timed.run_tick();
        timed.run_tick();
        assert(said.size() == 2);
        now = 203.4;
        timed.run_tick();
        assert(said.size() == 2);
        now = 203.5;
        timed.run_tick();
        assert(said.size() == 3);
        // Zero stops it.
        assert(timed.dispatch_touch_start("timer-object", 1) == 1);
        timed.run_tick();
        now = 210.0;
        timed.run_tick();
        timed.run_tick();
        assert(said.size() == 3);

        // A handler slower than its timer: one timer event waits for it, not
        // one for every interval that passed.
        said.clear();
        now = 300.0;
        // The first run sleeps through nine more intervals; the second stops
        // the timer, so anything after it was queued while the first slept.
        assert(timed.rez({"a", "slow", "slow-object", "owner"}, R"LSL(
            integer runs;
            default {
                state_entry() { llSetTimerEvent(1.0); }
                timer() {
                    runs = runs + 1;
                    llOwnerSay("slow tick");
                    if (runs == 1) { llSleep(10.0); }
                    if (runs == 2) { llSetTimerEvent(0); }
                }
            }
        )LSL", true).running);
        timed.run_tick();
        now = 301.0;
        timed.run_tick(); // the first run, and the handler goes to sleep
        assert(said.size() == 1);
        for (now = 302.0; now < 311.0; now += 1.0) timed.run_tick();
        assert(said.size() == 1);
        now = 311.0;
        timed.run_tick(); // the handler wakes and finishes
        timed.run_tick(); // the one waiting timer event runs, and stops the timer
        assert(said.size() == 2);
        for (int tick = 0; tick < 12; ++tick) timed.run_tick();
        assert(said.size() == 2);

        // A script asleep with a timer running can be removed.
        assert(timed.rez({"a", "doomed", "doomed-object", "owner"}, R"LSL(
            default {
                state_entry() { llSetTimerEvent(1.0); llSleep(50.0); llOwnerSay("woke"); }
                timer() { llOwnerSay("doomed tick"); }
            }
        )LSL", true).running);
        timed.run_tick();
        assert(timed.erase("doomed-object", "doomed"));
        now = 400.0;
        timed.run_tick();
        timed.run_tick();
        assert(said.size() == 2);

        // A region function that cannot answer at once: the script waits, and
        // goes on when the region resumes it with the answer.
        said.clear();
        assert(timed.rez({"a", "asker", "ask-object", "owner"}, R"LSL(
            default { state_entry() { llOwnerSay(llGetInventoryName(INVENTORY_ALL, 0)); } }
        )LSL", true).running);
        timed.run_tick();
        assert(said.empty() && timed.run_tick().scripts_visited == 0);
        assert(!timed.resume("ask-object", "asker", 8, Value::make_string("wrong")));
        assert(!timed.resume("ask-object", "no-such-item", 7, Value::make_string("wrong")));
        assert(timed.resume("ask-object", "asker", 7, Value::make_string("a notecard")));
        timed.run_tick();
        assert(texts() == Texts{"a notecard"});

        // A region function that fails stops the script.
        assert(timed.rez({"a", "failer", "fail-object", "owner"}, R"LSL(
            default { state_entry() { integer p = llGetPermissions(); llOwnerSay("unreached"); } }
        )LSL", true).running);
        assert(timed.run_tick().trapped == 1);
        // And its owner is told what stopped it, and where.
        assert(texts().size() == 2 && texts()[0] == "a notecard" &&
               texts()[1].rfind("Script run-time error: ", 0) == 0 &&
               texts()[1].find("(line 2). The script has stopped.") != std::string::npos);
    }
    // A script's state, captured in one runtime and carried to another: what
    // a take and a rez, a copy, and a region crossing all do.
    {
        using Texts = std::vector<std::string>;
        Texts said;
        const auto sink = [&](FalconHostMessage message) { said.push_back(message.text); };
        double now = 50.0;
        FalconRuntime here(sink);
        here.set_clock([&] { return now; });
        const std::string source = R"LSL(
            integer count;
            default {
                state_entry() {
                    count = 5;
                    llSetTimerEvent(10.0);
                    llOwnerSay("start");
                    llSleep(4.0);
                    llOwnerSay("woke " + (string)count);
                }
                touch_start(integer n) { count += n; llOwnerSay("touch " + (string)count); }
                timer() { llOwnerSay("timer " + (string)(++count)); }
            }
        )LSL";
        assert(here.rez({"asset-1", "item", "object", "owner"}, source, true).running);
        here.run_tick();
        assert(said == Texts{"start"});
        // Asleep inside state_entry, a second into a four-second sleep and a
        // ten-second timer, with a touch waiting.
        assert(here.dispatch_touch_start("object", 2) == 1);
        now = 51.0;
        const std::string state = here.capture("object", "item");
        assert(!state.empty());
        assert(here.capture("object", "no-such-item").empty());
        // The object leaves: its scripts stop here, and say nothing more.
        assert(here.erase_object("object") == 1 && here.size() == 0);
        assert(here.erase_object("object") == 0);
        now = 500.0;
        here.run_tick();
        assert(said == Texts{"start"});

        // Elsewhere, under other ids and on another clock, it goes on: no
        // second state_entry, the three seconds of sleep that were left, the
        // touch that was waiting, and the timer nine seconds on.
        double there_now = 9000.0;
        FalconRuntime there(sink);
        there.set_clock([&] { return there_now; });
        said.clear();
        const auto resumed =
            there.rez({"asset-1", "new-item", "new-object", "owner"}, source, true, state);
        assert(resumed.compiled && resumed.running && resumed.restored);
        there.run_tick();
        there_now = 9002.9;
        there.run_tick();
        assert(said.empty());
        there_now = 9003.1;
        there.run_tick();
        assert(said == Texts{"woke 5"});
        there.run_tick();
        assert((said == Texts{"woke 5", "touch 7"}));
        there_now = 9008.9;
        there.run_tick();
        assert(said.size() == 2);
        there_now = 9009.1;
        there.run_tick();
        there.run_tick();
        assert((said == Texts{"woke 5", "touch 7", "timer 8"}));
        there_now = 9019.2;
        there.run_tick();
        there.run_tick();
        assert(said.size() == 4 && said.back() == "timer 9");

        // A state for other source, a damaged one, and every state cut
        // short are set aside, and the script starts at state_entry.
        said.clear();
        const auto other = there.rez({"asset-2", "i2", "o2", "owner"}, source, true, state);
        assert(other.running && !other.restored);
        there.run_tick();
        assert(said == Texts{"start"});
        auto damaged = state;
        damaged[0] = 'X';
        assert(!there.rez({"asset-1", "i3", "o3", "owner"}, source, true, damaged).restored);
        for (std::size_t length = 0; length < state.size(); ++length) {
            const auto cut = there.rez({"asset-1", "i4", "o4", "owner"}, source, true,
                                       state.substr(0, length));
            assert(cut.running && !cut.restored);
        }
        assert(there.rez({"asset-1", "i4", "o4", "owner"}, source, true, state + "x").restored == false);

        // Captured part-way through a loop, the script finishes it with the
        // same answer, and the one it was captured from is undisturbed.
        const std::string loop = R"LSL(
            default { state_entry() {
                integer i; integer sum;
                for (i = 1; i <= 2000; ++i) sum += i;
                llOwnerSay((string)sum);
            } }
        )LSL";
        said.clear();
        FalconRuntime first(sink);
        assert(first.rez({"loop", "item", "object", "owner"}, loop, true).running);
        first.run_tick(0x200, 0x200);
        const std::string midway = first.capture("object", "item");
        FalconRuntime second(sink);
        assert(second.rez({"loop", "item", "copy", "owner"}, loop, true, midway).restored);
        for (int tick = 0; tick < 200; ++tick) second.run_tick();
        assert(said == Texts{"2001000"});
        for (int tick = 0; tick < 200; ++tick) first.run_tick();
        assert((said == Texts{"2001000", "2001000"}));
    }
    // A hand-off that may be called off: the scripts of an object are caught
    // as they are and stopped there, and go on if it is.
    {
        using Texts = std::vector<std::string>;
        Texts said;
        const auto sink = [&](FalconHostMessage message) { said.push_back(message.text); };
        const std::string source = R"LSL(
            integer count;
            default {
                touch_start(integer n) { llOwnerSay("touch " + (string)(++count)); }
                attach(key wearer) { llOwnerSay("worn by " + (string)wearer); }
            }
        )LSL";
        FalconRuntime here(sink);
        assert(here.rez({"asset", "running", "object", "owner"}, source, true).running);
        assert(here.rez({"asset", "stopped", "object", "owner"}, source, false).compiled);
        assert(here.dispatch_event("object", "attach", {homeworldz::script::Value::make_key("wearer-id")}) == 1);
        here.run_tick();
        assert(said == Texts{"worn by wearer-id"});
        assert(here.dispatch_touch_start("object", 1) == 1);
        here.run_tick();
        const std::string state = here.capture("object", "running");
        // Only the one that was running is stopped, so only it is started again.
        assert(here.suspend_object("object") == Texts{"running"});
        assert(here.suspend_object("object").empty());
        assert(here.suspend_object("no-such-object").empty());
        assert(here.dispatch_touch_start("object", 1) == 0);
        here.run_tick();
        assert((said == Texts{"worn by wearer-id", "touch 1"}));
        // What was caught before the stop starts running elsewhere.
        FalconRuntime there(sink);
        const auto arrived = there.rez({"asset", "running", "object", "owner"}, source, true, state);
        assert(arrived.restored && arrived.running);
        assert(there.dispatch_touch_start("object", 1) == 1);
        there.run_tick();
        assert(said.back() == "touch 2");
        // Called off: it goes on here from where it stopped.
        assert(here.set_enabled("object", "running", true));
        assert(here.dispatch_touch_start("object", 1) == 1);
        here.run_tick();
        assert(said.size() == 4 && said.back() == "touch 2");
    }
    // An event for an object about to go runs at once, so what the handler
    // did leaves with the object; a script busy with something else gets
    // it after that instead.
    {
        using Texts = std::vector<std::string>;
        Texts said;
        const auto sink = [&](FalconHostMessage message) { said.push_back(message.text); };
        const std::string source = R"LSL(
            integer taken_off;
            default {
                on_rez(integer start) { llOwnerSay("rezzed " + (string)start); }
                attach(key wearer) {
                    if (wearer == NULL_KEY) ++taken_off;
                    llOwnerSay("off " + (string)taken_off);
                }
                touch_start(integer n) { llSleep(5.0); llOwnerSay("touched"); }
            }
        )LSL";
        const std::vector<homeworldz::script::Value> nobody{
            homeworldz::script::Value::make_key("00000000-0000-0000-0000-000000000000")};
        double now = 10.0;
        FalconRuntime here(sink);
        here.set_clock([&] { return now; });
        assert(here.rez({"asset", "idle", "object", "owner"}, source, true).running);
        assert(here.rez({"asset", "busy", "object", "owner"}, source, true).running);
        assert(here.dispatch_event("object", "on_rez",
                                   {homeworldz::script::Value::make_integer(0)}) == 2);
        here.run_tick();
        assert((said == Texts{"rezzed 0", "rezzed 0"}));
        assert(here.dispatch_to_script("object", "busy", "touch_start",
                                       {homeworldz::script::Value::make_integer(1)}));
        here.run_tick();
        said.clear();
        // No tick: the idle one has run its handler by the time this returns.
        assert(here.raise_now("object", "attach", nobody) == 2);
        assert(said == Texts{"off 1"});
        assert(here.raise_now("no-such-object", "attach", nobody) == 0);
        const std::string idle = here.capture("object", "idle");
        const std::string busy = here.capture("object", "busy");
        // Worn again elsewhere: the idle one remembers it was taken off, and
        // the busy one finishes its sleep and then hears of it.
        double there_now = 100.0;
        FalconRuntime there(sink);
        there.set_clock([&] { return there_now; });
        said.clear();
        assert(there.rez({"asset", "idle", "object", "owner"}, source, true, idle).restored);
        assert(there.rez({"asset", "busy", "object", "owner"}, source, true, busy).restored);
        assert(there.raise_now("object", "attach", nobody) == 2);
        assert(said == Texts{"off 2"});
        there_now = 106.0;
        for (int tick = 0; tick < 4; ++tick) there.run_tick();
        assert((said == Texts{"off 2", "touched", "off 1", "off 2"}));
        // Put on from inventory: a script going on from its saved state hears
        // on_rez and then attach, in that order.
        said.clear();
        FalconRuntime wearing(sink);
        assert(wearing.rez({"asset", "idle", "worn", "owner"}, source, true, idle).restored);
        assert(wearing.dispatch_event("worn", "on_rez",
                                      {homeworldz::script::Value::make_integer(0)}) == 1);
        assert(wearing.dispatch_event("worn", "attach",
                                      {homeworldz::script::Value::make_key("wearer")}) == 1);
        for (int tick = 0; tick < 4; ++tick) wearing.run_tick();
        assert((said == Texts{"rezzed 0", "off 1"}));
    }
    // A state change: state_exit, then the new state's state_entry; the touch
    // queued behind the one that changed state is dropped; the object stops
    // taking touches because the new state has no handler for them; and the
    // state travels with the script.
    {
        using Texts = std::vector<std::string>;
        Texts said;
        const auto sink = [&said](homeworldz::script::FalconHostMessage message) {
            said.push_back(message.text);
        };
        const std::string source =
            "default { touch_start(integer n) { llOwnerSay(\"touched\"); state two; }\n"
            " state_exit() { llOwnerSay(\"exit\"); } }\n"
            "state two { state_entry() { llOwnerSay(\"entry\"); } timer() { } }\n";
        FalconRuntime runtime(sink);
        assert(runtime.rez({"asset", "item", "object", "owner"}, source, true, {}).compiled);
        assert(runtime.object_script_status("object").handles_touch);
        assert(runtime.dispatch_event("object", "touch_start",
                                      {homeworldz::script::Value::make_integer(1)}) == 1);
        assert(runtime.dispatch_event("object", "touch_start",
                                      {homeworldz::script::Value::make_integer(1)}) == 1);
        std::size_t changes = 0;
        for (int tick = 0; tick < 6; ++tick) {
            for (const auto& changed : runtime.run_tick().state_changed) {
                assert(changed == "object");
                ++changes;
            }
        }
        assert((said == Texts{"touched", "exit", "entry"}));
        assert(changes == 1);
        assert(!runtime.object_script_status("object").handles_touch);
        assert(runtime.dispatch_event("object", "touch_start",
                                      {homeworldz::script::Value::make_integer(1)}) == 0);
        const auto state = runtime.capture("object", "item");
        FalconRuntime elsewhere(sink);
        assert(elsewhere.rez({"asset", "item", "object", "owner"}, source, true, state).restored);
        assert(!elsewhere.object_script_status("object").handles_touch);
        for (int tick = 0; tick < 3; ++tick) elsewhere.run_tick();
        assert((said == Texts{"touched", "exit", "entry"}));
    }
    // A script starts by giving its globals their values, a function nothing
    // answers yet is named to the owner once and gives an empty value, and
    // llResetScript starts the script again and stops its timer.
    {
        using Texts = std::vector<std::string>;
        Texts said;
        const auto sink = [&said](homeworldz::script::FalconHostMessage message) {
            said.push_back(message.text);
        };
        double now = 0.0;
        FalconRuntime runtime(sink);
        runtime.set_clock([&now] { return now; });
        const std::string source =
            "integer base = 40;\ninteger answer = base + 2;\n"
            "default { state_entry() { llSetKeyframedMotion([], []); llSetKeyframedMotion([], []);\n"
            "  llOwnerSay((string)answer + (string)llWorldPosToHUD(ZERO_VECTOR)); llSetTimerEvent(1.0); }\n"
            " timer() { llOwnerSay(\"tick\"); }\n"
            " touch_start(integer n) { answer = 0; llResetScript(); } }\n";
        assert(runtime.rez({"asset", "item", "object", "owner"}, source, true, {}).compiled);
        for (int tick = 0; tick < 3; ++tick) runtime.run_tick();
        assert((said == Texts{"llSetKeyframedMotion is not available on this grid yet; the script goes on without it.",
                              "llWorldPosToHUD is not available on this grid yet; the script goes on without it.",
                              "42<0.00000, 0.00000, 0.00000>"}));
        said.clear();
        assert(runtime.dispatch_event("object", "touch_start",
                                      {homeworldz::script::Value::make_integer(1)}) == 1);
        for (int tick = 0; tick < 3; ++tick) runtime.run_tick();
        assert((said == Texts{"42<0.00000, 0.00000, 0.00000>"}));
        // The reset stopped the first timer; the new state_entry set one again.
        now = 1.5;
        for (int tick = 0; tick < 3; ++tick) runtime.run_tick();
        assert((said == Texts{"42<0.00000, 0.00000, 0.00000>", "tick"}));
    }
    // Chat that scripts say and hear, and what a touch detected.
    {
        std::vector<FalconHostMessage> out;
        FalconRuntime chatty([&](FalconHostMessage message) { out.push_back(std::move(message)); });
        const auto drain = [&] {
            for (int i = 0; i < 8; ++i) chatty.run_tick();
        };
        const std::string none = "00000000-0000-0000-0000-000000000000";
        const char* ear = R"LSL(
            integer h;
            default {
                state_entry() { h = llListen(7, "", NULL_KEY, ""); llListen(8, "Bob", NULL_KEY, "ping"); }
                listen(integer c, string n, key id, string m) {
                    llOwnerSay((string)c + " " + n + " " + (string)id + " " + m);
                    if (m == "stop") llListenRemove(h);
                }
                touch_start(integer n) {
                    llWhisper(0, llDetectedName(0) + " " + (string)llDetectedKey(0) + " "
                                 + (string)llDetectedLinkNumber(0) + " " + (string)llDetectedKey(3));
                    llShout(5, "s");
                    llRegionSay(0, "never");
                    llRegionSay(9, "r");
                    llRegionSayTo("AAAA", 0, "t");
                }
            }
        )LSL";
        assert(chatty.rez({"ear-asset", "ear", "ear-object", "owner"}, ear, true).running);
        drain();
        // A listen takes the channel, and the name and message it asked for.
        assert(chatty.hear(7, "Ann", "K1", "hello") == 1);
        assert(chatty.hear(8, "Bob", "k1", "ping") == 1);
        assert(chatty.hear(8, "Bob", "k1", "pong") == 0);
        assert(chatty.hear(8, "Al", "k1", "ping") == 0);
        assert(chatty.hear(6, "Ann", "k1", "hello") == 0);
        // Out of earshot, by whatever the region says earshot is.
        assert(chatty.hear(7, "Ann", "k1", "far", [](const Identity&) { return false; }) == 0);
        // A prim never hears itself.
        assert(chatty.hear(7, "Object", "ear-object", "self") == 0);
        drain();
        assert(out.size() == 2 && out[0].text == "7 Ann k1 hello" && out[1].text == "8 Bob k1 ping");

        // Listens travel with the script's state.
        const auto carried = chatty.capture("ear-object", "ear");
        FalconRuntime elsewhere([&](FalconHostMessage message) { out.push_back(std::move(message)); });
        assert(elsewhere.rez({"ear-asset", "ear", "ear-object", "owner"}, ear, true, carried).restored);
        assert(elsewhere.hear(7, "Ann", "k1", "there") == 1 && elsewhere.hear(8, "Bob", "k1", "ping") == 1);

        // llListenRemove ends one listen and leaves the other.
        out.clear();
        assert(chatty.hear(7, "Ann", "k1", "stop") == 1);
        drain();
        assert(chatty.hear(7, "Ann", "k1", "again") == 0 && chatty.hear(8, "Bob", "k1", "ping") == 1);
        drain();

        // What a touch detected, and how far each kind of chat carries.
        out.clear();
        assert(chatty.dispatch_touch_start("ear-object", 1,
                   {FalconRuntime::detected("k9", "Jim Tarber", "k9", {1, 2, 3}, {0, 0, 0, 1},
                                            {0, 0, 0}, 1, 2)}) == 1);
        drain();
        assert(out.size() == 4);
        assert(out[0].text == "Jim Tarber k9 2 " + none && out[0].range == 10.0 && out[0].channel == 0);
        assert(out[1].text == "s" && out[1].range == 100.0 && out[1].channel == 5);
        assert(out[2].text == "r" && out[2].range <= 0.0 && out[2].channel == 9 && out[2].target.empty());
        assert(out[3].text == "t" && out[3].target == "aaaa" && !out[3].owner_only);

        // A state's listens end with it.
        assert(chatty.rez({"turn-asset", "turn", "turn-object", "owner"}, R"LSL(
            default {
                state_entry() { llListen(3, "", NULL_KEY, ""); }
                listen(integer c, string n, key id, string m) { state other; }
            }
            state other { listen(integer c, string n, key id, string m) { llOwnerSay("deaf"); } }
        )LSL", true).running);
        drain();
        assert(chatty.hear(3, "Ann", "k1", "go") == 1);
        drain();
        assert(chatty.hear(3, "Ann", "k1", "go") == 0);
    }
    // The end of a touch, and where on the prim it landed.
    {
        std::vector<std::string> told;
        FalconRuntime touched([&](FalconHostMessage message) { told.push_back(message.text); });
        assert(touched.rez({"face-asset", "face", "face-object", "owner"}, R"LSL(
            default {
                touch_end(integer n) {
                    llOwnerSay((string)llDetectedTouchFace(0) + " " + (string)llDetectedTouchUV(0)
                               + " " + (string)llDetectedTouchFace(1));
                }
            }
        )LSL", true).running);
        const auto who = FalconRuntime::detected("k9", "Jim Tarber", "k9", {1, 2, 3}, {0, 0, 0, 1},
                                                 {0, 0, 0}, 1, 0);
        using homeworldz::script::Value;
        assert(touched.dispatch_event("face-object", "touch_end", {Value::make_integer(1)},
                   {FalconRuntime::with_touch(who, 4, {0.25, 0.5, 0}, {0, 0, 0}, {0, 0, 0},
                                              {0, 0, 1}, {1, 0, 0})}) == 1);
        // Without the surface details the answers are Second Life's "not known".
        assert(touched.dispatch_event("face-object", "touch_end", {Value::make_integer(1)}, {who}) == 1);
        for (int i = 0; i < 6; ++i) touched.run_tick();
        assert(told.size() == 2 && told[0] == "4 <0.25000, 0.50000, 0.00000> -1" &&
               told[1] == "-1 <-1.00000, -1.00000, 0.00000> -1");
    }
    // An event for one script can carry what was detected, as a sensor's does.
    {
        std::vector<std::string> told;
        FalconRuntime sensing([&](FalconHostMessage message) { told.push_back(message.text); });
        assert(sensing.rez({"sense-asset", "sense", "sense-object", "owner"}, R"LSL(
            default {
                sensor(integer n) { llOwnerSay((string)n + " " + llDetectedName(1) + " " + (string)llDetectedType(0)); }
                no_sensor() { llOwnerSay("nothing"); }
            }
        )LSL", true).running);
        using homeworldz::script::Value;
        const auto one = FalconRuntime::detected("k1", "Near", "o", {1, 0, 0}, {0, 0, 0, 1}, {0, 0, 0}, 1, 0);
        const auto two = FalconRuntime::detected("k2", "Far", "o", {9, 0, 0}, {0, 0, 0, 1}, {0, 0, 0}, 10, 0);
        assert(sensing.dispatch_to_script("sense-object", "sense", "sensor", {Value::make_integer(2)},
                                          {one, two}));
        assert(sensing.dispatch_to_script("sense-object", "sense", "no_sensor", {}));
        for (int i = 0; i < 6; ++i) sensing.run_tick();
        assert((told == std::vector<std::string>{"2 Far 1", "nothing"}));
    }
    // A script reset from outside starts over; one that has stopped on an
    // error is not running until it is.
    {
        std::vector<std::string> told;
        FalconRuntime other([&](FalconHostMessage message) { told.push_back(message.text); });
        assert(other.rez({"reset-asset", "reset", "reset-object", "owner"}, R"LSL(
            integer n;
            default {
                state_entry() { llOwnerSay("entry " + (string)n); llSetTimerEvent(60.0); }
                touch_start(integer t) { ++n; llOwnerSay("touch " + (string)n); if (n == 2) n = 1 / 0; }
            }
        )LSL", true).running);
        using homeworldz::script::Value;
        const auto touch = [&] {
            other.dispatch_event("reset-object", "touch_start", {Value::make_integer(1)});
            for (int i = 0; i < 4; ++i) other.run_tick();
        };
        other.run_tick();
        touch();
        assert(other.running("reset-object", "reset") && !other.running("reset-object", "nobody"));
        assert(other.reset("reset-object", "reset") && !other.reset("reset-object", "nobody"));
        for (int i = 0; i < 4; ++i) other.run_tick();
        touch();
        touch();
        assert(!other.running("reset-object", "reset"));
        assert(other.reset("reset-object", "reset"));
        for (int i = 0; i < 4; ++i) other.run_tick();
        assert(other.running("reset-object", "reset"));
        assert(told.size() == 7 && told[0] == "entry 0" && told[1] == "touch 1" && told[2] == "entry 0" &&
               told[3] == "touch 1" && told[4] == "touch 2" && told[6] == "entry 0");
    }
    // Names and messages between objects (ADR 0041), within a region.
    {
        using homeworldz::script::Value;
        const std::string here = "11111111-1111-1111-1111-111111111111";
        std::vector<std::string> told;
        FalconRuntime region([&](FalconHostMessage message) {
            told.push_back(message.identity.object_id + ": " + message.text);
        });
        region.set_region_id(here);
        const auto settle = [&] { for (int i = 0; i < 8; ++i) region.run_tick(); };
        // Registers what link_message's text says, in the scope its number says.
        const std::string holder = R"LSL(
            default {
                link_message(integer from, integer scope, string name, key action) {
                    if (action == "drop") llOwnerSay("drop " + (string)hwDeregisterName(name, scope));
                    else if (action == "state") state other;
                    else if (action == "reset") llResetScript();
                    else llOwnerSay("register " + (string)hwRegisterName(name, scope));
                }
                object_message(key region, key object, key script, key owner, string message) {
                    llOwnerSay(message + " from " + (string)object + "/" + (string)script + "/" + (string)owner);
                    if (message == "ping") hwMessageRemoteObject(region, object, script, "pong");
                }
            }
            state other {
                object_message(key region, key object, key script, key owner, string message) {
                    llOwnerSay("other " + message);
                }
            }
        )LSL";
        // Sends link_message's text to the owner and name its key says.
        const std::string sender = R"LSL(
            default {
                link_message(integer scope, integer times, string message, key to) {
                    list parts = llParseString2List((string)to, ["/"], []);
                    integer result;
                    while (times-- > 0)
                        result = hwMessageName(llList2Key(parts, 0), llList2String(parts, 1), scope, message);
                    llOwnerSay("sent " + (string)result);
                    llOwnerSay("key " + (string)hwGetRegistrationKey(llList2Key(parts, 0), llList2String(parts, 1), scope));
                }
                object_message(key region, key object, key script, key owner, string message) {
                    llOwnerSay(message + " " + (string)region);
                }
            }
        )LSL";
        const auto registers = [&](const std::string& object, const std::string& name, std::int32_t scope,
                                   const std::string& action = "") {
            told.clear();
            assert(region.dispatch_event(object, "link_message", {Value::make_integer(0), Value::make_integer(scope),
                                         Value::make_string(name), Value::make_key(action)}) == 1);
            settle();
        };
        const auto sends = [&](const std::string& object, const std::string& to, const std::string& message,
                               std::int32_t scope = 2, std::int32_t times = 1) {
            told.clear();
            assert(region.dispatch_event(object, "link_message", {Value::make_integer(scope), Value::make_integer(times),
                                         Value::make_string(message), Value::make_key(to)}) == 1);
            settle();
        };
        const auto heard = [&](const std::string& line) {
            return std::find(told.begin(), told.end(), line) != told.end();
        };
        const std::string nobody = "00000000-0000-0000-0000-000000000000";
        assert(region.rez({"h", "h1", "door", "ann"}, holder, true).running);
        assert(region.rez({"h", "h2", "gate", "ann"}, holder, true).running);
        assert(region.rez({"h", "h3", "theirs", "bob"}, holder, true).running);
        assert(region.rez({"s", "s1", "button", "ann"}, sender, true).running);
        assert(region.rez({"s", "s2", "stranger", "bob"}, sender, true).running);
        settle();

        // Nobody has the name; then one does, and can answer.
        sends("button", "ann/Door", "ping");
        assert(heard("button: sent -1") && heard("button: key " + nobody));
        registers("door", "Door", 2);
        assert(heard("door: register 0"));
        sends("button", "ann/Door", "ping");
        assert(heard("button: sent 0") && heard("button: key door") &&
               heard("door: ping from button/s1/ann") && heard("button: pong " + here));
        // Capitals matter, and so does whose name it is.
        sends("button", "ann/door", "x");
        assert(heard("button: sent -1"));
        sends("button", "bob/Door", "x");
        assert(heard("button: sent -1"));
        registers("theirs", "Door", 2);
        sends("button", "ann/Door", "x");
        assert(heard("door: x from button/s1/ann") && told.size() == 3);

        // The latest to register has it, and only the holder can give it up.
        registers("gate", "Door", 2);
        sends("button", "ann/Door", "x");
        assert(heard("gate: x from button/s1/ann") && told.size() == 3);
        registers("door", "Door", 2, "drop");
        assert(heard("door: drop -1"));
        registers("gate", "Door", 2, "drop");
        assert(heard("gate: drop 0"));
        sends("button", "ann/Door", "x");
        assert(heard("button: sent -1"));

        // What is not allowed, and what is not here yet.
        registers("door", "", 2);
        assert(heard("door: register -3"));
        registers("door", std::string(64, 'n'), 2);
        assert(heard("door: register -3"));
        registers("door", std::string(63, 'n'), 2);
        assert(heard("door: register 0"));
        registers("door", "Door", 3);
        assert(heard("door: register -3"));
        registers("door", "Door", -1);
        assert(heard("door: register -3"));
        registers("door", "Door", 0);
        assert(heard("door: register -6"));
        registers("door", "Door", 1);
        assert(heard("door: register -6"));
        registers("door", "Door", 2);
        sends("button", "ann/Door", "x", 1);
        assert(heard("button: sent -1") && heard("button: key " + nobody));
        sends("button", "ann/Door", std::string(1024, 'm'));
        assert(heard("button: sent 0"));
        sends("button", "ann/Door", std::string(1025, 'm'));
        assert(heard("button: sent -3"));
        for (int i = 2; i < 16; ++i) registers("door", "n" + std::to_string(i), 2);
        assert(heard("door: register 0"));
        registers("door", "one too many", 2);
        assert(heard("door: register -4"));
        registers("door", "Door", 2); // held already, so not another
        assert(heard("door: register 0"));

        // A name marked owner-only is not there for anyone else, by name or by
        // key, until the script gives it up.
        const std::string by_key = R"LSL(
            default { link_message(integer a, integer b, string object, key script) {
                llOwnerSay((string)hwMessageObject((key)object, "hi") + " " +
                           (string)hwMessageRemoteObject(NULL_KEY, (key)object, script, "hey") + " " +
                           (string)hwMessageRemoteObject("22222222-2222-2222-2222-222222222222", (key)object, script, "far"));
            } }
        )LSL";
        assert(region.rez({"k", "k1", "bobs", "bob"}, by_key, true).running);
        const auto by_key_to = [&](const std::string& object, const std::string& script) {
            told.clear();
            region.dispatch_event("bobs", "link_message", {Value::make_integer(0), Value::make_integer(0),
                                  Value::make_string(object), Value::make_key(script)});
            settle();
        };
        by_key_to("door", "h1");
        assert(heard("bobs: 0 0 -1") && heard("door: hi from bobs/k1/bob") && heard("door: hey from bobs/k1/bob"));
        by_key_to("door", "h2");
        assert(heard("bobs: 0 -1 -1"));
        by_key_to("nothing", nobody);
        assert(heard("bobs: -1 -1 -1"));
        registers("door", "Door", 2 | 0x100);
        by_key_to("door", nobody);
        assert(heard("bobs: -1 -1 -1") && told.size() == 1);
        sends("stranger", "ann/Door", "x");
        assert(heard("stranger: sent -1") && heard("stranger: key " + nobody));
        sends("button", "ann/Door", "x");
        assert(heard("button: sent 0") && heard("button: key door"));
        registers("door", "Door", 2);
        sends("stranger", "ann/Door", "x");
        assert(heard("stranger: sent 0") && heard("door: x from stranger/s2/bob"));

        // A full queue is the receiver being busy, and loses nothing it took.
        // The sender runs in one slice, so the receiver has no turn to keep up.
        told.clear();
        assert(region.dispatch_event("button", "link_message", {Value::make_integer(2), Value::make_integer(65),
                                     Value::make_string("x"), Value::make_key("ann/Door")}) == 1);
        region.run_tick(0x100000, 0x100000);
        assert(heard("button: sent -2"));
        for (int i = 0; i < 80; ++i) region.run_tick();
        assert(std::count(told.begin(), told.end(), "door: x from button/s1/ann") == 64);

        // A stopped script takes nothing, and its name waits for it.
        assert(region.set_enabled("door", "h1", false));
        sends("button", "ann/Door", "x");
        assert(heard("button: sent -1"));
        assert(region.set_enabled("door", "h1", true));
        sends("button", "ann/Door", "x");
        assert(heard("button: sent 0"));

        // Kept across a state change; ended by a reset, from inside or out, and
        // by the script going.
        registers("door", "", 2, "state");
        sends("button", "ann/Door", "x");
        assert(heard("door: other x"));
        assert(region.reset("door", "h1"));
        settle();
        sends("button", "ann/Door", "x");
        assert(heard("button: sent -1"));
        registers("door", "Door", 2);
        registers("door", "", 2, "reset");
        sends("button", "ann/Door", "x");
        assert(heard("button: sent -1"));
        registers("door", "Door", 2);
        assert(region.erase_object("door") == 1);
        sends("button", "ann/Door", "x");
        assert(heard("button: sent -1"));

        // The same object after a restart or a crossing has its names; a copy
        // from inventory has not, and leaves the original's alone.
        registers("gate", "Door", 2 | 0x100);
        const auto state = region.capture("gate", "h2");
        assert(region.rez({"h", "h4", "copy", "ann"}, holder, true, state).restored);
        sends("button", "ann/Door", "x");
        assert(heard("button: key gate"));
        assert(region.erase_object("gate") == 1);
        sends("button", "ann/Door", "x");
        assert(heard("button: sent -1"));
        assert(region.rez({"h", "h2", "gate", "ann"}, holder, true, state, true).restored);
        sends("button", "ann/Door", "x");
        assert(heard("button: sent 0") && heard("gate: x from button/s1/ann"));
        sends("stranger", "ann/Door", "x");
        assert(heard("stranger: sent -1"));
        // One arriving where its owner's name is taken leaves it with its holder.
        assert(region.rez({"h", "h5", "arrival", "ann"}, holder, true, state, true).restored);
        assert(region.erase_object("arrival") == 1);
        sends("button", "ann/Door", "x");
        assert(heard("button: key gate"));
        // The same script compiled again starts without its names.
        assert(region.rez({"h", "h2", "gate", "ann"}, holder, true).running);
        settle();
        sends("button", "ann/Door", "x");
        assert(heard("button: sent -1"));

        // State saved before scripts had names is still taken up. It differs
        // from today's in its version and in having no count of names nor what
        // to make of a call in progress, which stand before the VM's own
        // length-prefixed snapshot. The version between had the names alone.
        const auto now = region.capture("gate", "h2");
        const auto u32_at = [&](std::size_t at) {
            std::uint32_t value = 0;
            for (int i = 3; i >= 0; --i) value = (value << 8) | static_cast<unsigned char>(now[at + static_cast<std::size_t>(i)]);
            return value;
        };
        std::size_t vm_length = 0;
        for (std::size_t at = 8; at + 4 <= now.size() && vm_length == 0; ++at)
            if (u32_at(at) == now.size() - at - 4 && u32_at(at) != 0) vm_length = at;
        assert(vm_length != 0 && u32_at(vm_length - 5) == 0 && now[4] == 4);
        auto older = now.substr(0, vm_length - 1) + now.substr(vm_length);
        older[4] = 3;
        assert(region.rez({"h", "h2", "gate", "ann"}, holder, true, older, true).restored);
        older = now.substr(0, vm_length - 5) + now.substr(vm_length);
        older[4] = 2;
        assert(region.rez({"h", "h2", "gate", "ann"}, holder, true, older, true).restored);
    }
    // The same across the grid: what a script asks of it, what it does while
    // it waits, and what comes from other regions (ADR 0041).
    {
        using homeworldz::script::FalconGridCall;
        using homeworldz::script::Value;
        using Kind = FalconGridCall::Kind;
        const std::string nobody = "00000000-0000-0000-0000-000000000000";
        const std::string here = "11111111-1111-1111-1111-111111111111";
        const std::string there = "22222222-2222-2222-2222-222222222222";
        const std::string ann = "aaaaaaaa-aaaa-aaaa-aaaa-aaaaaaaaaaaa";
        const std::string bob = "bbbbbbbb-bbbb-bbbb-bbbb-bbbbbbbbbbbb";
        const std::string far_object = "cccccccc-cccc-cccc-cccc-cccccccccccc";
        // Does what link_message's text says with the name its key gives.
        const std::string source = R"LSL(
            default {
                link_message(integer from, integer scope, string act, key text) {
                    string name = (string)text;
                    if (act == "register") llOwnerSay("register " + (string)hwRegisterName(name, scope));
                    else if (act == "drop") llOwnerSay("drop " + (string)hwDeregisterName(name, scope));
                    else if (act == "reset") llResetScript();
                    else if (act == "far") llOwnerSay("far " + (string)hwMessageRemoteObject(
                        "22222222-2222-2222-2222-222222222222", (key)name, NULL_KEY, "hey"));
                    else {
                        list to = llParseString2List(name, ["/"], []);
                        if (act == "find")
                            llOwnerSay("find " + (string)hwGetRegistrationKey(llList2Key(to, 0), llList2String(to, 1), scope));
                        else llOwnerSay("send " + (string)hwMessageName(llList2Key(to, 0), llList2String(to, 1), scope, act));
                    }
                }
                object_message(key region, key object, key script, key owner, string message) {
                    llOwnerSay(message + " from " + (string)region + "/" + (string)object + "/" + (string)owner);
                }
            }
        )LSL";
        std::vector<std::string> told;
        std::vector<FalconGridCall> asked;
        double time = 100.0;
        const auto make = [&](std::unique_ptr<FalconRuntime>& into, const std::string& id) {
            into = std::make_unique<FalconRuntime>([&](FalconHostMessage message) {
                told.push_back(message.identity.object_id + ": " + message.text);
            });
            into->set_region_id(id);
            into->set_clock([&] { return time; });
        };
        std::unique_ptr<FalconRuntime> one, two;
        make(one, here);
        make(two, there);
        const auto settle = [&](FalconRuntime& region) { for (int i = 0; i < 8; ++i) region.run_tick(); };
        const auto tell = [&](FalconRuntime& region, const std::string& object, const std::string& act,
                              const std::string& name, std::int32_t scope = 0) {
            told.clear();
            asked.clear();
            assert(region.dispatch_event(object, "link_message", {Value::make_integer(0), Value::make_integer(scope),
                                         Value::make_string(act), Value::make_key(name)}) == 1);
            settle(region);
        };
        const auto answers = [&](FalconRuntime& region, std::int32_t result, const std::string& key = {}) {
            assert(asked.size() == 1);
            region.grid_answer(FalconGridCall(asked.front()), result, key);
            settle(region);
        };
        const auto heard = [&](const std::string& line) {
            return std::find(told.begin(), told.end(), line) != told.end();
        };
        assert(one->rez({"a", "s1", "door", ann}, source, true).running);
        assert(one->rez({"a", "s2", "bell", ann}, source, true).running);
        assert(one->rez({"a", "s3", "theirs", bob}, source, true).running);
        settle(*one);

        // With no grid there is nobody to ask.
        tell(*one, "door", "register", "Door");
        assert(heard("door: register -6"));
        for (auto* region : {one.get(), two.get()})
            region->set_grid([&](FalconGridCall call) { asked.push_back(std::move(call)); });

        // The script waits until the grid answers, and holds the name only if
        // it says so.
        tell(*one, "door", "register", "Door", 0x100);
        assert(told.empty() && asked.size() == 1 && asked[0].kind == Kind::Register && asked[0].token != 0 &&
               asked[0].owner == ann && asked[0].name == "Door" && asked[0].owner_only &&
               asked[0].sender.object_id == "door" && one->grid_names().empty());
        answers(*one, -5);
        assert(heard("door: register -5") && one->grid_names().empty());
        tell(*one, "door", "register", "Door");
        answers(*one, 0);
        assert(heard("door: register 0") && one->has_grid_names("door") && one->grid_names().size() == 1 &&
               one->grid_names()[0].script == "s1");
        // Holding it already needs nothing of the grid, except to be told
        // that whom it is for has changed.
        static_cast<void>(one->take_names_changed());
        tell(*one, "door", "register", "Door", 0x100);
        assert(asked.empty() && heard("door: register 0") && one->grid_names()[0].owner_only &&
               one->take_names_changed() && !one->take_names_changed());
        tell(*one, "door", "register", "Door");
        // A name in this region is another thing.
        tell(*one, "bell", "ping", ann + "/Door", 2);
        assert(heard("bell: send -1") && asked.empty());

        // One held here is reached without the grid, always with its owner.
        tell(*one, "theirs", "ping", ann + "/Door");
        assert(asked.empty() && heard("theirs: send 0") && heard("door: ping from " + here + "/theirs/" + bob));
        tell(*one, "theirs", "find", ann + "/Door");
        assert(asked.empty() && heard("theirs: find door"));
        // Any other is asked for, unless no grid could know it.
        tell(*one, "door", "ping", ann + "/Gate");
        assert(asked.size() == 1 && asked[0].kind == Kind::SendName && asked[0].message == "ping");
        answers(*one, 0);
        assert(heard("door: send 0"));
        tell(*one, "door", "find", ann + "/Gate");
        answers(*one, 0, far_object);
        assert(heard("door: find " + far_object));
        tell(*one, "door", "find", ann + "/Gate");
        answers(*one, 0);
        assert(heard("door: find " + nobody));
        tell(*one, "door", "ping", "someone/Gate");
        assert(asked.empty() && heard("door: send -1"));
        tell(*one, "door", "far", far_object);
        assert(asked.size() == 1 && asked[0].kind == Kind::SendObject && asked[0].region == there &&
               asked[0].object == far_object && asked[0].script == nobody);
        answers(*one, -2);
        assert(heard("door: far -2"));
        tell(*one, "door", "far", "not a key");
        assert(asked.empty() && heard("door: far -1"));

        // An answer that never comes, and one that comes too late.
        time += 30;
        tell(*one, "door", "ping", ann + "/Gate");
        const auto late = asked.front();
        time += 4.9;
        settle(*one);
        assert(told.empty());
        time += 0.2;
        settle(*one);
        assert(heard("door: send -7"));
        one->grid_answer(late, 0);
        settle(*one);
        assert(told.size() == 1);
        tell(*one, "door", "register", "Late");
        const auto late_name = asked.front();
        time += 5.1;
        settle(*one);
        assert(heard("door: register -6"));
        asked.clear();
        one->grid_answer(late_name, 0);
        assert(asked.size() == 1 && asked[0].kind == Kind::Release && asked[0].token == 0 && asked[0].name == "Late");

        // Giving one up: told there was no answer, the script asks for it
        // again rather than being told it still has it.
        tell(*one, "bell", "drop", "Door");
        assert(asked.empty() && heard("bell: drop -1"));
        tell(*one, "door", "drop", "Door");
        const auto late_drop = asked.front();
        time += 5.1;
        settle(*one);
        assert(heard("door: drop -6") && one->has_grid_names("door"));
        tell(*one, "door", "register", "Door");
        const auto again = asked;
        assert(again.size() == 1);
        one->grid_answer(late_drop, 0);
        assert(!one->has_grid_names("door"));
        one->grid_answer(again[0], 0);
        settle(*one);
        assert(heard("door: register 0") && one->has_grid_names("door"));
        tell(*one, "door", "drop", "Door");
        answers(*one, -1);
        assert(heard("door: drop 0") && !one->has_grid_names("door"));

        // Another script here takes one over.
        time += 30;
        tell(*one, "door", "register", "Door");
        answers(*one, 0);
        tell(*one, "bell", "register", "Door");
        answers(*one, 0);
        assert(!one->has_grid_names("door") && one->has_grid_names("bell"));

        // From other regions, with an owner or without.
        homeworldz::script::FalconMessage message{there, far_object, nobody, nobody, ann, "Door", "", "", "hello"};
        told.clear();
        auto delivery = one->deliver_message(message);
        settle(*one);
        assert(delivery.result == 0 && delivery.held && heard("bell: hello from " + there + "/" + far_object + "/" + nobody));
        message.to_name = "Gate";
        delivery = one->deliver_message(message);
        assert(delivery.result == -1 && !delivery.held);
        // For its owner alone, it is as if it were not there.
        message.to_name = "Door";
        tell(*one, "bell", "register", "Door", 0x100);
        delivery = one->deliver_message(message);
        assert(delivery.result == -1 && delivery.held);
        message.owner = ann;
        assert(one->deliver_message(message).result == 0);
        message.owner = nobody;
        tell(*one, "bell", "register", "Door");
        message.to_name.clear();
        message.to_object = "BELL";
        message.to_script = nobody;
        assert(one->deliver_message(message).result == 0);
        message.to_script = "s1";
        delivery = one->deliver_message(message);
        assert(delivery.result == -1 && !delivery.held);

        // Going to another region it is not here, unless it comes back; there,
        // it has its name, and the grid is not told that it was given up.
        message.to_script.clear();
        message.to_name = "Door";
        const auto state = one->capture("bell", "s2");
        assert(one->suspend_object("bell").size() == 1);
        assert(!one->deliver_message(message).held);
        assert(one->set_enabled("bell", "s2", true));
        assert(one->deliver_message(message).held);
        asked.clear();
        assert(one->erase_object("bell", true) == 1);
        assert(asked.empty() && one->grid_names().empty());
        assert(two->rez({"a", "s2", "bell", ann}, source, true, state, true).restored);
        assert(two->has_grid_names("bell") && two->take_names_changed());
        settle(*two);
        // The grid may not know yet; a minute on, its word is final.
        two->drop_grid_name(ann, "Door", 0, 60.0);
        assert(two->has_grid_names("bell"));
        time += 61;
        two->drop_grid_name(ann, "Door", 0, 60.0);
        assert(!two->has_grid_names("bell"));

        // Nearby is a scope of its own: a holder here answers for it, and
        // without one the grid is asked about the regions around.
        time += 30;
        tell(*one, "door", "register", "Mile", 1);
        assert(asked.size() == 1 && asked[0].kind == Kind::Register && asked[0].scope == 1);
        answers(*one, 0);
        assert(heard("door: register 0") && one->grid_names().size() == 1 && one->grid_names()[0].scope == 1);
        tell(*one, "theirs", "ping", ann + "/Mile", 1);
        assert(asked.empty() && heard("theirs: send 0"));
        tell(*one, "theirs", "ping", ann + "/Mile", 0);
        assert(asked.size() == 1 && asked[0].scope == 0);
        answers(*one, -1);
        tell(*one, "theirs", "find", ann + "/Post", 1);
        assert(asked.size() == 1 && asked[0].kind == Kind::Find && asked[0].scope == 1);
        answers(*one, 0, far_object);
        assert(heard("theirs: find " + far_object));
        homeworldz::script::FalconMessage near_message{there, far_object, nobody, ann, ann, "Mile", "", "", "hello"};
        assert(!one->deliver_message(near_message).held);
        near_message.to_scope = 1;
        assert(one->deliver_message(near_message).result == 0);
        settle(*one);
        // It goes with its object, unless its owner has one where that goes.
        const auto traveling = one->capture("door", "s1");
        assert(two->rez({"a", "s1", "door", ann}, source, true, traveling, true).restored);
        assert(two->grid_names().size() == 1 && two->grid_names()[0].scope == 1);
        assert(two->rez({"a", "s7", "later", ann}, source, true, traveling, true).restored);
        assert(two->has_grid_names("door") && !two->has_grid_names("later"));
        two->drop_grid_name(ann, "Mile", 0);
        assert(two->has_grid_names("door"));
        two->drop_grid_name(ann, "Mile", 1);
        assert(!two->has_grid_names("door") && two->erase_object("later") == 1);
        tell(*one, "door", "drop", "Mile", 1);
        assert(asked.size() == 1 && asked[0].kind == Kind::Release && asked[0].scope == 1);
        answers(*one, 0);
        assert(heard("door: drop 0") && one->grid_names().empty());
        time += 30;

        // Caught waiting, a script goes on without knowing what was done.
        for (const auto& [act, line] : {std::pair<std::string, std::string>{"ping", "send -7"},
                                        {"register", "register -7"}, {"find", "find " + nobody}}) {
            tell(*one, "door", act, act == "register" ? "Other" : ann + "/Gate");
            assert(asked.size() == 1 && told.empty());
            const auto waiting = one->capture("door", "s1");
            assert(two->rez({"a", "s1", "door", ann}, source, true, waiting, true).restored);
            settle(*two);
            assert(told.size() == 1 && heard("door: " + line));
            answers(*one, 0);
        }

        // Reset or removed, a script lets go of its names.
        for (const bool reset : {true, false}) {
            time += 30;
            tell(*one, "door", "register", "Mine");
            if (!asked.empty()) answers(*one, 0);
            assert(one->has_grid_names("door"));
            asked.clear();
            if (reset) assert(one->reset("door", "s1"));
            else assert(one->erase_object("door") == 1);
            settle(*one);
            assert(std::any_of(asked.begin(), asked.end(), [](const auto& call) {
                return call.kind == Kind::Release && call.token == 0 && call.name == "Mine";
            }));
        }

        // One object may ask so often and no more.
        time += 30;
        assert(one->rez({"a", "s4", "busy", ann}, source, true).running);
        settle(*one);
        for (int i = 0; i < 25; ++i) {
            tell(*one, "busy", "ping", ann + "/Gate");
            answers(*one, 0);
        }
        tell(*one, "busy", "ping", ann + "/Gate");
        assert(asked.empty() && heard("busy: send -4"));
        time += 20;
        tell(*one, "busy", "ping", ann + "/Gate");
        assert(asked.size() == 1);
    }

    // Land that lets no scripts run holds them where they are, and one its
    // owner stopped stays stopped when the land lets them go.
    {
        std::vector<std::string> said;
        homeworldz::script::FalconRuntime runtime(
            [&](const homeworldz::script::FalconHostMessage& message) { said.push_back(message.text); });
        const std::string source = R"(integer n; default { state_entry() { llOwnerSay("up"); }
            touch_start(integer c) { llOwnerSay((string)++n); } })";
        const auto settle = [&] { for (int i = 0; i < 8; ++i) runtime.run_tick(); };
        assert(runtime.rez({"a", "one", "box", "owner"}, source, true).running);
        assert(runtime.rez({"a", "two", "box", "owner"}, source, true).running);
        assert(runtime.set_enabled("box", "two", false));
        assert(runtime.hold_object("box", true) && !runtime.hold_object("box", true));
        settle();
        assert(said.empty() && !runtime.running("box", "one"));
        assert(runtime.dispatch_touch_start("box") == 0 && !runtime.object_script_status("box").handles_touch);
        assert(runtime.hold_object("box", false));
        settle();
        assert(said == std::vector<std::string>{"up"} && !runtime.running("box", "two"));
        assert(runtime.dispatch_touch_start("box") == 1);
        settle();
        assert(said.back() == "1");
        // Saved while held, it is not saved as stopped.
        assert(runtime.hold_object("box", true));
        assert(runtime.rez({"a", "one", "copy", "owner"}, source, true, runtime.capture("box", "one")).running);
    }
    // An event that repeats is not piled up on a script that is behind, and a
    // script that starts over can be told from one that has not.
    {
        std::vector<std::string> said;
        homeworldz::script::FalconRuntime runtime(
            [&](const homeworldz::script::FalconHostMessage& message) { said.push_back(message.text); });
        assert(runtime.rez({"a", "one", "box", "owner"}, R"(default {
            control(key id, integer level, integer edge) { llOwnerSay((string)level + "/" + (string)edge); }
            touch_start(integer c) { llResetScript(); } })", true).running);
        const auto settle = [&] { for (int i = 0; i < 8; ++i) runtime.run_tick(); };
        settle();
        using homeworldz::script::Value;
        const std::vector<Value> held{Value::make_key("k"), Value::make_integer(1), Value::make_integer(0)};
        assert(runtime.dispatch_repeat("box", "one", "control", held));
        assert(!runtime.dispatch_repeat("box", "one", "control", held));
        assert(runtime.dispatch_to_script("box", "one", "control",
            {Value::make_key("k"), Value::make_integer(0), Value::make_integer(1)}));
        settle();
        assert((said == std::vector<std::string>{"1/0", "0/1"}));
        assert(runtime.dispatch_repeat("box", "one", "control", held));
        assert(!runtime.dispatch_repeat("box", "none", "control", held) && !runtime.times_reset("box", "none"));
        const auto before = runtime.times_reset("box", "one");
        assert(before && runtime.dispatch_touch_start("box") == 1);
        settle();
        assert(runtime.times_reset("box", "one") == *before + 1);
    }
    return 0;
}
