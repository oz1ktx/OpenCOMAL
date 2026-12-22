/// Sound for COMAL: TONE and PLAY.
///
/// One Player per process plays everything in the order it was asked for:
/// tunes (PLAY, ABC notation, played by FluidSynth) and tones (TONE, samples
/// generated here). Both are mixed into one audio output in render(), which
/// FluidSynth's audio driver calls. There is no other playback thread.
#pragma once

#include <chrono>
#include <cstdint>
#include <memory>
#include <string>

namespace comal::sound {

struct PlayerOptions {
    /// FluidSynth audio drivers to try, comma-separated ("pipewire,alsa").
    /// "none": no output, a clock thread keeps time (tests, headless).
    /// "manual": no output and no clock; call render() yourself (unit tests).
    std::string drivers;
    /// SoundFont for PLAY. Empty: look in the usual places.
    std::string soundFont;

    /// From COMAL_FLUID_AUDIO_DRIVER and COMAL_SF2.
    static PlayerOptions fromEnvironment();
};

class Player {
public:
    /// Identifies one TONE or PLAY; see done().
    using Ticket = std::uint64_t;

    explicit Player(PlayerOptions options = PlayerOptions::fromEnvironment());
    ~Player();
    Player(const Player&) = delete;
    Player& operator=(const Player&) = delete;

    /// The process-wide player, created on first use (this loads the SoundFont).
    static Player& instance();
    /// The process-wide player, or nullptr if nothing has played yet.
    static Player* existing();

    /// PLAY: queue a tune in ABC notation. Tempo and note length (Q:, L:)
    /// carry over to the next tune, until stop().
    Ticket playTune(const std::string& abc);

    /// TONE: queue a sine tone.
    Ticket playTone(double frequencyHz, double durationMs);

    /// Whether everything up to and including @p ticket has been played.
    bool done(Ticket ticket) const;
    /// Wait at most @p timeout; true when done(ticket).
    bool waitFor(Ticket ticket, std::chrono::milliseconds timeout) const;
    /// Whether nothing is playing or queued.
    bool quiet() const;

    /// PLAY "STOP", Stop in the IDE, a new run: silence everything, drop the
    /// queue, and reset tempo and note length.
    void stop();

    /// Mix the next @p frames frames into @p left and @p right, which must be
    /// zeroed. Called by the audio output; tests with "manual" call it directly.
    void render(int frames, float* left, float* right);

    int sampleRate() const;
    /// Whether tunes use the SoundFont; without one they are played as tones.
    bool hasSoundFont() const;
    /// The audio driver in use, or "none"/"manual".
    std::string output() const;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace comal::sound
