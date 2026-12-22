#include "comal_sound.h"
#include "comal_abc.h"

#include <fluidsynth.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <condition_variable>
#include <cstdlib>
#include <deque>
#include <iostream>
#include <mutex>
#include <optional>
#include <thread>
#include <unistd.h>
#include <vector>

namespace comal::sound {

namespace {

constexpr int kChannel = 0;
constexpr int kVelocity = 100;
constexpr float kToneAmplitude = 0.3f;
constexpr double kFadeMs = 5.0;          // TONE fades in and out, or it clicks
constexpr const char* kDefaultDrivers = "pipewire,alsa";   // the ones that take a callback

struct Event {
    enum class Kind { Rest, Note, Tone };
    Kind kind = Kind::Rest;
    int midiNote = 0;
    double frequencyHz = 0.0;
    double durationMs = 0.0;
    Player::Ticket ticket = 0;
};

std::vector<std::string> splitList(const std::string& list)
{
    std::vector<std::string> out;
    std::size_t start = 0;
    while (start <= list.size()) {
        std::size_t end = list.find(',', start);
        if (end == std::string::npos) end = list.size();
        std::string item = list.substr(start, end - start);
        item.erase(0, item.find_first_not_of(" \t"));
        item.erase(item.find_last_not_of(" \t") + 1);
        if (!item.empty()) out.push_back(item);
        start = end + 1;
    }
    return out;
}

std::string findSoundFont()
{
    for (const char* path : {"/usr/share/soundfonts/default.sf2",
                             "/usr/share/soundfonts/FluidR3_GM.sf2",
                             "/usr/share/sounds/sf2/default.sf2",
                             "/usr/share/sounds/sf2/FluidR3_GM.sf2",
                             "/usr/share/sounds/sf2/GeneralUser_GS.sf2",
                             "/usr/share/sounds/sf2/TimGM6mb.sf2",
                             "/usr/share/sf2/FluidR3_GM.sf2",
                             "/usr/local/share/soundfonts/default.sf2",
                             "/usr/local/share/sounds/sf2/FluidR3_GM.sf2"}) {
        if (::access(path, R_OK) == 0) return path;
    }
    return {};
}

std::mutex gInstanceMutex;
std::unique_ptr<Player> gInstance;

} // namespace

PlayerOptions PlayerOptions::fromEnvironment()
{
    PlayerOptions options;
    if (const char* drivers = std::getenv("COMAL_FLUID_AUDIO_DRIVER")) options.drivers = drivers;
    if (const char* soundFont = std::getenv("COMAL_SF2")) options.soundFont = soundFont;
    return options;
}

struct Player::Impl {
    fluid_settings_t* settings = nullptr;
    fluid_synth_t* synth = nullptr;
    fluid_audio_driver_t* driver = nullptr;
    bool soundFont = false;
    std::string output;
    int rate = 44100;

    std::thread clock;                 // keeps time when there is no audio output
    std::atomic<bool> clockRunning{false};

    // Everything below is guarded by mutex; render() holds it while mixing.
    mutable std::mutex mutex;
    mutable std::condition_variable changed;   // finished moved on
    std::deque<Event> queue;
    std::optional<Event> current;
    std::int64_t framesTotal = 0;
    std::int64_t framesLeft = 0;
    double toneHz = 0.0;               // current event as a generated tone
    double phase = 0.0;
    Ticket lastTicket = 0;
    Ticket finished = 0;
    abc::ABCState tune;                // L: and Q: carry over between tunes

    void start(const Event& event)
    {
        current = event;
        framesTotal = framesLeft = std::max<std::int64_t>(0, std::llround(event.durationMs * rate / 1000.0));
        phase = 0.0;
        toneHz = 0.0;
        if (event.kind == Event::Kind::Note && soundFont) {
            fluid_synth_noteon(synth, kChannel, event.midiNote, kVelocity);
        } else if (event.kind != Event::Kind::Rest) {
            toneHz = event.frequencyHz;   // a TONE, or a note without a SoundFont
        }
    }

    void finish()
    {
        if (current->kind == Event::Kind::Note && soundFont) {
            fluid_synth_noteoff(synth, kChannel, current->midiNote);
        }
        // A ticket is done when its last event is.
        if (queue.empty() || queue.front().ticket != current->ticket) {
            finished = current->ticket;
        }
        current.reset();
    }

    void renderSynth(int frames, float* left, float* right)
    {
        if (!synth || frames <= 0) return;
        float* out[2] = {left, right};
        float* fx[4] = {left, right, left, right};   // mix reverb and chorus in
        fluid_synth_process(synth, frames, 4, fx, 2, out);
    }

    void renderTone(int frames, float* left, float* right)
    {
        const double step = 2.0 * M_PI * toneHz / rate;
        const double fade = std::max(1.0, std::min(rate * kFadeMs / 1000.0, framesTotal / 2.0));
        const std::int64_t first = framesTotal - framesLeft;
        for (int i = 0; i < frames; ++i) {
            const std::int64_t k = first + i;
            const double gain = std::min({1.0, (k + 1) / fade, (framesTotal - k) / fade});
            const float sample = static_cast<float>(kToneAmplitude * gain * std::sin(phase));
            left[i] += sample;
            right[i] += sample;
            phase += step;
            if (phase > 2.0 * M_PI) phase -= 2.0 * M_PI;
        }
    }
};

namespace {

int audioCallback(void* data, int len, int /*nfx*/, float* /*fx*/[], int nout, float* out[])
{
    if (nout >= 2) static_cast<Player*>(data)->render(len, out[0], out[1]);
    return FLUID_OK;
}

} // namespace

Player::Player(PlayerOptions options) : impl_(std::make_unique<Impl>())
{
    Impl& m = *impl_;
    m.settings = new_fluid_settings();
    double rate = m.rate;
    if (fluid_settings_getnum(m.settings, "synth.sample-rate", &rate) == FLUID_OK) {
        m.rate = static_cast<int>(rate);
    }
    m.synth = new_fluid_synth(m.settings);

    const std::string soundFont = options.soundFont.empty() ? findSoundFont() : options.soundFont;
    if (!soundFont.empty() && fluid_synth_sfload(m.synth, soundFont.c_str(), 1) != FLUID_FAILED) {
        m.soundFont = true;
    } else {
        std::cerr << "[sound] No SoundFont" << (soundFont.empty() ? "" : " in " + soundFont)
                  << "; PLAY uses plain tones (set COMAL_SF2 to choose one)\n";
    }

    // The output is created last: from then on, render() runs on its thread.
    for (const std::string& name : splitList(options.drivers.empty() ? kDefaultDrivers : options.drivers)) {
        if (name == "none" || name == "manual") {
            m.output = name;
            break;
        }
        fluid_settings_setstr(m.settings, "audio.driver", name.c_str());
        m.driver = new_fluid_audio_driver2(m.settings, audioCallback, this);
        if (m.driver) {
            m.output = name;
            break;
        }
    }
    if (m.output.empty()) {
        std::cerr << "[sound] No audio output; TONE and PLAY are silent\n";
        m.output = "none";
    }
    if (m.output == "none") {
        // Keep time as an output would, so waiting for a tune still works.
        m.clockRunning = true;
        m.clock = std::thread([this] {
            Impl& im = *impl_;
            const int chunk = im.rate / 100;
            std::vector<float> left(chunk), right(chunk);
            auto next = std::chrono::steady_clock::now();
            while (im.clockRunning) {
                std::fill(left.begin(), left.end(), 0.0f);
                std::fill(right.begin(), right.end(), 0.0f);
                render(chunk, left.data(), right.data());
                next += std::chrono::milliseconds(10);
                std::this_thread::sleep_until(next);
            }
        });
    }
}

Player::~Player()
{
    Impl& m = *impl_;
    if (m.driver) delete_fluid_audio_driver(m.driver);   // no render() after this
    m.clockRunning = false;
    if (m.clock.joinable()) m.clock.join();
    if (m.synth) delete_fluid_synth(m.synth);
    if (m.settings) delete_fluid_settings(m.settings);
}

Player& Player::instance()
{
    std::lock_guard<std::mutex> lock(gInstanceMutex);
    if (!gInstance) gInstance = std::make_unique<Player>();
    return *gInstance;
}

Player* Player::existing()
{
    std::lock_guard<std::mutex> lock(gInstanceMutex);
    return gInstance.get();
}

Player::Ticket Player::playTune(const std::string& abc)
{
    Impl& m = *impl_;
    std::lock_guard<std::mutex> lock(m.mutex);
    const Ticket ticket = ++m.lastTicket;
    const auto notes = abc::parseABCToTones(abc, m.tune);
    for (const auto& note : notes) {
        Event event;
        event.kind = note.midiNote >= 0 ? Event::Kind::Note : Event::Kind::Rest;
        event.midiNote = note.midiNote;
        event.frequencyHz = note.frequencyHz;
        event.durationMs = note.durationMs;
        event.ticket = ticket;
        m.queue.push_back(event);
    }
    if (notes.empty()) {
        // Only settings such as "L:1/8": done when what was queued before is.
        Event nothing;
        nothing.ticket = ticket;
        m.queue.push_back(nothing);
    }
    return ticket;
}

Player::Ticket Player::playTone(double frequencyHz, double durationMs)
{
    Impl& m = *impl_;
    std::lock_guard<std::mutex> lock(m.mutex);
    Event event;
    event.kind = Event::Kind::Tone;
    event.frequencyHz = frequencyHz;
    event.durationMs = durationMs;
    event.ticket = ++m.lastTicket;
    m.queue.push_back(event);
    return event.ticket;
}

bool Player::done(Ticket ticket) const
{
    std::lock_guard<std::mutex> lock(impl_->mutex);
    return impl_->finished >= ticket;
}

bool Player::waitFor(Ticket ticket, std::chrono::milliseconds timeout) const
{
    std::unique_lock<std::mutex> lock(impl_->mutex);
    return impl_->changed.wait_for(lock, timeout, [&] { return impl_->finished >= ticket; });
}

bool Player::quiet() const
{
    std::lock_guard<std::mutex> lock(impl_->mutex);
    return impl_->finished == impl_->lastTicket;
}

void Player::stop()
{
    Impl& m = *impl_;
    std::lock_guard<std::mutex> lock(m.mutex);
    m.queue.clear();
    m.current.reset();
    if (m.synth) fluid_synth_all_sounds_off(m.synth, -1);
    m.finished = m.lastTicket;
    m.tune = abc::ABCState{};
    m.changed.notify_all();
}

void Player::render(int frames, float* left, float* right)
{
    Impl& m = *impl_;
    std::lock_guard<std::mutex> lock(m.mutex);
    const Ticket before = m.finished;
    int pos = 0;
    while (pos < frames) {
        if (!m.current) {
            if (m.queue.empty()) {
                m.renderSynth(frames - pos, left + pos, right + pos);   // let notes ring out
                break;
            }
            m.start(m.queue.front());
            m.queue.pop_front();
        }
        const int n = static_cast<int>(std::min<std::int64_t>(frames - pos, m.framesLeft));
        if (n > 0) {
            m.renderSynth(n, left + pos, right + pos);
            if (m.toneHz > 0.0) m.renderTone(n, left + pos, right + pos);
            m.framesLeft -= n;
            pos += n;
        }
        if (m.framesLeft == 0) m.finish();
    }
    if (m.finished != before) m.changed.notify_all();
}

int Player::sampleRate() const { return impl_->rate; }
bool Player::hasSoundFont() const { return impl_->soundFont; }
std::string Player::output() const { return impl_->output; }

} // namespace comal::sound
