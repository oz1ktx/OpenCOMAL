#include "../include/comal_sound.h"

#include <chrono>
#include <future>
#include <iostream>
#include <memory>
#include <thread>
#include <vector>

namespace {

using Clock = std::chrono::steady_clock;

int failed = 0;

void check(bool condition, const char* what)
{
    std::cout << "  " << what << "... " << (condition ? "OK" : "FAIL") << "\n";
    if (!condition) ++failed;
}

long msSince(Clock::time_point start)
{
    return static_cast<long>(std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - start).count());
}

// About 16 seconds at the default tempo.
comal::sound::PlaySpec longMelody()
{
    comal::sound::PlaySpec spec;
    spec.name = "CDEFGABc CDEFGABc CDEFGABc CDEFGABc";
    spec.async = true;
    return spec;
}

} // namespace

int main()
{
    std::cout << "Running sound engine tests\n";

    {
        comal::sound::Engine e;
        e.init();
        comal::sound::PlaySpec spec{"unit", 0.05, {440.0}};
        auto done = e.play(spec);
        check(done && done->wait_for(std::chrono::seconds(5)) == std::future_status::ready, "a short PLAY finishes");
    }

    {
        // PLAY "STOP" ends the melody, not just the note that sounds.
        comal::sound::Engine e;
        e.init();
        auto done = e.play(longMelody());
        std::this_thread::sleep_for(std::chrono::milliseconds(300));
        const auto start = Clock::now();
        e.stopActive();
        check(done->wait_for(std::chrono::seconds(1)) == std::future_status::ready, "PLAY \"STOP\" ends a long melody");
        std::cout << "    (" << msSince(start) << " ms)\n";
    }

    {
        // PLAY ... NOWAIT lines are played in order, one after the other.
        comal::sound::Engine e;
        e.init();
        comal::sound::PlaySpec first{"L:1/16 Q:1/4=480 CDEFGABc", 0, {}, true};
        comal::sound::PlaySpec second{"C", 0, {}, true};
        auto a = e.play(first);
        auto b = e.play(second);
        const bool bDone = b->wait_for(std::chrono::seconds(5)) == std::future_status::ready;
        check(bDone && a->wait_for(std::chrono::seconds(0)) == std::future_status::ready,
              "queued melodies play in order");

        // PLAY "STOP" also drops the melodies still waiting their turn.
        std::vector<std::shared_ptr<std::shared_future<void>>> queued;
        for (int i = 0; i < 3; ++i) queued.push_back(e.play(longMelody()));
        std::this_thread::sleep_for(std::chrono::milliseconds(300));
        e.stopActive();
        bool allDone = true;
        for (auto& q : queued) allDone = allDone && q->wait_for(std::chrono::seconds(1)) == std::future_status::ready;
        check(allDone, "PLAY \"STOP\" ends queued melodies too");
    }

    for (int delayMs : {0, 5, 50, 300}) {
        // The IDE deletes the engine with its interpreter, perhaps while a
        // PLAY ASYNC still runs. Playback threads used the deleted synth.
        auto e = std::make_unique<comal::sound::Engine>();
        e->init();
        e->play(longMelody());
        std::this_thread::sleep_for(std::chrono::milliseconds(delayMs));
        const auto start = Clock::now();
        e.reset();
        const long ms = msSince(start);
        std::cout << "  deleting the engine " << delayMs << " ms into a melody took " << ms << " ms\n";
        check(ms < 2000, "deleting a playing engine is safe and quick");
    }

    std::cout << (failed == 0 ? "All passed\n" : "Some tests FAILED\n");
    return failed == 0 ? 0 : 1;
}
