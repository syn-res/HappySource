#include "action.h"
#include "respawn.h"

#include <cstdio>
#include <stdexcept>

using namespace hw;

static void check(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}

int main() {
    using Op = ActionCommand::Op;
    Action action{"attack", {{Op::Anm, "Anm", "swing"}, {Op::AttackWait, "AttackWait", "", 38},
                             {Op::Event, "after"}, {Op::FrameEnd, "FrameEnd"}}};
    ActionRunner runner;
    ActionSet set;
    Clip clip{"swing", 80};
    auto lookup = [&](const std::string&) { return &clip; };
    int after = 0;
    auto event = [&](const ActionCommand& c) { if (c.cls == "after") ++after; };
    for (float fps : {30.f, 60.f}) {
        ActionRunner::FramesPerSecond = fps;
        for (unsigned length : {39u, 40u, 80u}) {
            clip.frames = length;
            after = 0;
            runner.Start(set, &action, lookup, event);
            for (int i = 0; i < 37; ++i) runner.Update(1.f / fps, set, lookup, event);
            check(!runner.ChainReady() && after == 0, "early AttackWait or leaked later event");
            runner.Update(.25f / fps, set, lookup, event);
            check(!runner.ChainReady() && after == (length == 39), "fractional clip-end precedence");
            runner.Update(.75f / fps, set, lookup, event);
            check(runner.ChainReady() == (length != 39) && after == 1, "frame 38 unlock or event count");
            runner.Update(1.f / fps, set, lookup, event);
            check(after == 1, "event repeated");
        }
    }
    // A second command sees that the first already cleared the state bit. It holds until clip end.
    action.commands.insert(action.commands.end() - 1, {Op::AttackWait, "AttackWait", "", 39});
    action.commands.insert(action.commands.end() - 1, {Op::Event, "after"});
    clip.frames = 80;
    after = 0;
    runner.Start(set, &action, lookup, event);
    runner.Update(39.f / ActionRunner::FramesPerSecond, set, lookup, event);
    check(after == 1 && runner.ChainReady(), "second wait opened an already unlocked chain");
    runner.Update(41.f / ActionRunner::FramesPerSecond, set, lookup, event);
    check(after == 2 && runner.Finished(), "second wait failed to finish on clip end");
    AttackBuffer buffer;
    for (int i = 0; i < 4; ++i) buffer.Update(true, .125f);
    check(buffer.count == 4 && buffer.seconds == .375f, "queue capacity and accepted-press refresh");
    buffer.Update(true, .25f);
    check(buffer.count == 4 && buffer.seconds == .125f, "a full queue refreshed");
    buffer.Update(false, .125f);
    check(buffer.count == 0 && buffer.seconds == .5f, "shared expiry");
    buffer.Update(false, .5f);
    check(buffer.seconds == 0, "empty timer expiry");

    RebirthSettings settings;
    settings.overrides[0][0] = 3;
    settings.overrides[2] = {8, 17, 26, -1};
    check(settings.Duration(0, RebirthKind::Special, false) == 3, "player override");
    check(settings.Duration(1, RebirthKind::Special, false) == 7, "team rows independent");
    check(settings.Duration(2, RebirthKind::Special, true) == 26, "special wins");
    settings.overrides[2][2] = -1;
    check(settings.Duration(2, RebirthKind::Special, true) == 17, "special penalty fallback");
    check(settings.Duration(2, RebirthKind::Special, false) == 8, "special normal fallback");
    check(settings.Duration(2, RebirthKind::Menu, true) == 15, "menu seed");
    settings.overrides[2][2] = 0;
    check(settings.Duration(2, RebirthKind::Special, true) == 0, "explicit zero");
    for (int hz : {30, 60}) {
        RebirthClock clock;
        clock.Start(7);
        for (int tick = 0; tick < 7 * hz; ++tick) {
            check(clock.Seconds() == 7 - tick / hz, "display changed on the wrong tick");
            clock.Update(1.f / hz);
        }
        check(clock.Seconds() == 0, "ready on the wrong tick");
        clock.Update(1.f);
        check(clock.Seconds() == 0, "expired clock changed");
    }
    std::puts("PASS production ActionRunner, AttackBuffer, RebirthSettings and RebirthClock");
}
