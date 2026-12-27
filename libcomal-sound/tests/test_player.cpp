// Tests for comal::sound::Player. Most use the "manual" output: time moves
// only when the test calls render(), so timing and samples are exact.

#include "comal_sound.h"

#include <chrono>
#include <cmath>
#include <iostream>
#include <memory>
#include <thread>
#include <vector>

using comal::sound::Player;
using comal::sound::PlayerOptions;

namespace {

int failed = 0;

void check(bool condition, const char* what)
{
    std::cout << "  " << what << "... " << (condition ? "OK" : "FAIL") << "\n";
    if (!condition) ++failed;
}

PlayerOptions manual()
{
    PlayerOptions options = PlayerOptions::fromEnvironment();
    options.drivers = "manual";
    return options;
}

/// Render @p ms milliseconds; returns the left channel.
std::vector<float> render(Player& player, double ms)
{
    const int frames = static_cast<int>(std::lround(ms * player.sampleRate() / 1000.0));
    std::vector<float> left(frames), right(frames);
    player.render(frames, left.data(), right.data());
    return left;
}

float peak(const std::vector<float>& samples, std::size_t from = 0)
{
    float p = 0.0f;
    for (std::size_t i = from; i < samples.size(); ++i) p = std::max(p, std::abs(samples[i]));
    return p;
}

int signChanges(const std::vector<float>& samples)
{
    int changes = 0;
    for (std::size_t i = 1; i < samples.size(); ++i) {
        if ((samples[i - 1] < 0.0f) != (samples[i] < 0.0f)) ++changes;
    }
    return changes;
}

} // namespace

int main()
{
    std::cout << "Running sound player tests\n";

    {
        Player player(manual());
        const auto tone = player.playTone(441.0, 100.0);
        const auto samples = render(player, 100.0);
        check(player.done(tone), "TONE takes exactly its duration");
        const int changes = signChanges(samples);
        check(std::abs(changes - 88) <= 2, "TONE has its frequency (441 Hz: 88 sign changes in 100 ms)");
        check(peak(samples) > 0.25f && peak(samples) < 0.35f, "TONE has its amplitude");
        check(std::abs(samples.front()) < 0.01f && std::abs(samples.back()) < 0.01f, "TONE fades in and out");
        // Some FluidSynth builds leave tiny values in their effects output when
        // nothing plays; anything below -80 dB counts as silence.
        const float after = peak(render(player, 50.0));
        if (after != 0.0f) std::cout << "    peak after TONE: " << after << "\n";
        check(after < 1e-4f, "silence after TONE");
    }

    {
        Player player(manual());
        const auto first = player.playTone(1000.0, 50.0);
        const auto second = player.playTone(500.0, 50.0);
        render(player, 50.0);
        check(player.done(first) && !player.done(second) && !player.quiet(), "sounds play one after the other");
        render(player, 50.0);
        check(player.done(second) && player.quiet(), "the queue empties");
    }

    {
        Player player(manual());
        // Q:1/4=120 is 500 ms per quarter note, L:1/4 makes notes quarters.
        const auto tune = player.playTune("L:1/4 Q:1/4=120 C D");
        const auto samples = render(player, 999.0);
        check(!player.done(tune) && peak(samples) > 0.0f, "PLAY sounds for the length of its notes");
        render(player, 1.0);
        check(player.done(tune), "PLAY is done after its notes");

        const auto settings = player.playTune("L:1/8");
        render(player, 0.1);
        check(player.done(settings), "a tune of settings only is done at once");
        const auto eighth = player.playTune("C");
        render(player, 249.0);
        check(!player.done(eighth), "settings carry over to the next tune (1)");
        render(player, 1.0);
        check(player.done(eighth), "settings carry over to the next tune (2)");
    }

    {
        Player player(manual());
        const auto tune = player.playTune("L:1 C D E F G A B c");
        const auto tone = player.playTone(440.0, 1000.0);
        render(player, 300.0);
        player.stop();
        check(player.done(tune) && player.done(tone) && player.quiet(), "STOP ends the tune and what is queued");
        render(player, 100.0);   // the reverb rings on, about -43 dB after 100 ms
        check(peak(render(player, 100.0)) < 0.01f, "STOP silences the sound");
        const auto reset = player.playTune("C");   // default length again: a whole note, 2 s at 120 bpm
        render(player, 1999.0);
        check(!player.done(reset), "STOP resets the tune settings (1)");
        render(player, 1.0);
        check(player.done(reset), "STOP resets the tune settings (2)");
    }

    {
        // Without an audio output, a clock keeps time in real time.
        PlayerOptions options = PlayerOptions::fromEnvironment();
        options.drivers = "none";
        Player player(options);
        const auto start = std::chrono::steady_clock::now();
        const auto tone = player.playTone(440.0, 200.0);
        const bool done = player.waitFor(tone, std::chrono::seconds(2));
        const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - start).count();
        std::cout << "    (200 ms TONE took " << ms << " ms)\n";
        check(done && ms >= 150 && ms < 400, "the clock plays in real time");

        // Deleting a player while it plays.
        auto other = std::make_unique<Player>(options);
        other->playTune("L:4 C D E F G A B c");   // 64 seconds
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
        const auto before = std::chrono::steady_clock::now();
        other.reset();
        const auto deleteMs = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - before).count();
        check(deleteMs < 1000, "a playing player can be deleted at once");
    }

    std::cout << (failed == 0 ? "All passed\n" : "Some tests FAILED\n");
    return failed == 0 ? 0 : 1;
}
