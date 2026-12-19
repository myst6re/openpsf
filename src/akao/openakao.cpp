#include "openakao.h"
#include "akao_container.h"
#include "akao_driver.h"
#include "spu_bus.h"

#include <cstring>
#include <string>
#include <vector>

#ifdef _MSC_VER
#  define strcasecmp _stricmp
#else
#  include <strings.h>
#endif

constexpr int SAMPLE_RATE = 44100;
constexpr uint64_t CYCLES_PER_SAMPLE = 768; // 33.8688 MHz / 44100 Hz
constexpr int MAX_RENDER = 1024;
constexpr unsigned int WARMUP_SAMPLES = 2 * SAMPLE_RATE;
// End of the song, once its voices are silent: output under the level for 1 s (reverb tail), at
// most 10 s
constexpr int TAIL_QUIET_LEVEL = 8;
constexpr unsigned int TAIL_QUIET_SAMPLES = SAMPLE_RATE;
constexpr unsigned int TAIL_MAX_SAMPLES = 10 * SAMPLE_RATE;
constexpr unsigned long BAD_TIME = 0xC0CAC01AUL;

// "s", "m:s" or "h:m:s", with an optional fraction (as in PSF tags)
static unsigned long parse_time(const char *input) noexcept
{
    uint64_t fields[3] = { 0, 0, 0 };
    int field_count = 1;
    const char *p = input;
    for (; (*p >= '0' && *p <= '9') || *p == ':'; ++p) {
        if (*p == ':') {
            if (field_count == 3) {
                return BAD_TIME;
            }
            ++field_count;
        } else {
            uint64_t &f = fields[field_count - 1];
            f = f * 10 + uint64_t(*p - '0');
            if (f > 0x7FFFFFFF) {
                return BAD_TIME;
            }
        }
    }
    uint64_t fraction_ms = 0;
    if (*p == '.' || *p == ',') {
        uint64_t scale = 100;
        for (++p; *p >= '0' && *p <= '9'; ++p) {
            fraction_ms += uint64_t(*p - '0') * scale;
            scale /= 10;
        }
    }
    if (*p) {
        return BAD_TIME;
    }
    const uint64_t s = fields[field_count - 1];
    const uint64_t m = field_count >= 2 ? fields[field_count - 2] : 0;
    const uint64_t h = field_count == 3 ? fields[0] : 0;
    if (s >= 60 || m >= 60) {
        return BAD_TIME;
    }
    const uint64_t v = ((h * 60 + m) * 60 + s) * 1000 + fraction_ms;
    return v > 0x7FFFFFFF ? BAD_TIME : static_cast<unsigned long>(v);
}

// Tag _track_mask: "0x" and hexadecimal digits, or decimal digits (0 when invalid)
static uint32_t parse_track_mask(const std::string &value) noexcept
{
    const char *p = value.c_str();
    int base = 10;
    if (p[0] == '0' && (p[1] == 'x' || p[1] == 'X')) {
        base = 16;
        p += 2;
    }
    if (*p == '\0') {
        return 0;
    }
    uint64_t mask = 0;
    for (; *p; ++p) {
        int digit;
        if (*p >= '0' && *p <= '9') {
            digit = *p - '0';
        } else if (base == 16 && *p >= 'a' && *p <= 'f') {
            digit = *p - 'a' + 10;
        } else if (base == 16 && *p >= 'A' && *p <= 'F') {
            digit = *p - 'A' + 10;
        } else {
            return 0;
        }
        mask = mask * uint64_t(base) + uint64_t(digit);
        if (mask > 0xFFFFFFFF) {
            return 0;
        }
    }
    return uint32_t(mask);
}

struct OpenAkao::Impl
{
    SpuBus spu;
    AkaoSong song; // Kept to rewind
    std::unique_ptr<AkaoDriverBase> driver;
    std::vector<std::pair<std::string, std::string>> tags;
    bool is_open = false, metadata_only = false, no_loop = true, eof = false;
    unsigned int song_len = 0, fade_len = 0, data_written = 0;
    unsigned int tail_samples = 0, quiet_samples = 0; // Since the voices are silent
    // Time of the next sample and of the next timer interrupt, in CPU cycles
    uint64_t sample_cycles = 0, next_interrupt = 0;
    std::vector<int16_t> scratch;
    int tempo = 0, pitch = 0; // Set by the user, kept after rewind
    uint32_t track_mask = 0; // Idem, 0: all the tracks
    uint32_t muted_tracks = 0; // Idem
    uint16_t skip_measure = 0; // Idem, 0: from the start
    bool reverb = true; // Idem
    const char *last_error = "";
    std::string error_text;

    void close() noexcept
    {
        is_open = false;
        metadata_only = false;
        driver.reset();
        song = AkaoSong();
        tags.clear();
        song_len = fade_len = data_written = 0;
        eof = false;
        tempo = pitch = 0;
        track_mask = 0;
        muted_tracks = 0;
        skip_measure = 0;
    }

    // Value and transition of set_tempo and set_pitch, false if invalid
    bool check_setting(int value, int transition_ms, uint32_t &steps)
    {
        last_error = "";
        if (!is_open || metadata_only || !driver) {
            last_error = !is_open ? "Not opened" : "Opened for metadata only";
            return false;
        }
        if (value < -128 || value > 127 || transition_ms < 0) {
            last_error = "Invalid value";
            return false;
        }
        steps = 0;
        const uint64_t period = driver->transition_step_period();
        if (transition_ms > 0 && period != 0) {
            // Rounded to the nearest step, at least one
            const uint64_t cycles =
                    uint64_t(transition_ms) * (CYCLES_PER_SAMPLE * SAMPLE_RATE) / 1000;
            steps = uint32_t((cycles + period / 2) / period);
            if (steps == 0) {
                steps = 1;
            }
        }
        return true;
    }

    bool set_pitch(int value, int transition_ms)
    {
        uint32_t steps;
        if (!check_setting(value, transition_ms, steps)) {
            return false;
        }
        if (!driver->set_pitch(int8_t(value), steps)) {
            last_error = "The driver cannot change the pitch";
            return false;
        }
        pitch = value;
        return true;
    }

    bool set_tempo(int value, int transition_ms)
    {
        uint32_t steps;
        if (!check_setting(value, transition_ms, steps)) {
            return false;
        }
        if (!driver->set_tempo(int8_t(value), steps)) {
            last_error = "The driver cannot change the tempo";
            return false;
        }
        tempo = value;
        return true;
    }

    bool set_track_mask(uint32_t mask)
    {
        last_error = "";
        if (!is_open || metadata_only || !driver) {
            last_error = !is_open ? "Not opened" : "Opened for metadata only";
            return false;
        }
        if (!driver->set_track_mask(mask)) {
            last_error = "The driver cannot choose the tracks";
            return false;
        }
        track_mask = mask;
        // The tracks are chosen when the song starts
        std::string error;
        if (!start(error)) {
            set_error(error);
            is_open = false;
            return false;
        }
        return true;
    }

    bool set_skip_measure(unsigned int measure)
    {
        last_error = "";
        if (!is_open || metadata_only || !driver) {
            last_error = !is_open ? "Not opened" : "Opened for metadata only";
            return false;
        }
        if (measure > 0xFFFF) {
            last_error = "Invalid value";
            return false;
        }
        if (!driver->set_skip_measure(uint16_t(measure))) {
            last_error = "The driver cannot skip measures";
            return false;
        }
        skip_measure = uint16_t(measure);
        std::string error;
        if (!start(error)) {
            set_error(error);
            is_open = false;
            return false;
        }
        return true;
    }

    bool set_muted_tracks(uint32_t mask)
    {
        last_error = "";
        if (!is_open || metadata_only || !driver) {
            last_error = !is_open ? "Not opened" : "Opened for metadata only";
            return false;
        }
        if (!driver->set_muted_tracks(mask)) {
            last_error = "The driver cannot mute the tracks";
            return false;
        }
        muted_tracks = mask;
        return true;
    }

    // Loads the song in a new driver and starts it
    bool start(std::string &error)
    {
        spu.reset();
        spu.enable_reverb(reverb);
        driver = akao_create_driver(song.driver);
        if (!driver) {
            error = "Unknown driver";
            return false;
        }
        if (!driver->load(song, spu, error)) {
            driver.reset();
            return false;
        }
        if (driver->timer_period() != 0) {
            // Ignored when the driver cannot use it (tag)
            if (track_mask != 0 && !driver->set_track_mask(track_mask)) {
                track_mask = 0;
            }
            if (skip_measure != 0 && !driver->set_skip_measure(skip_measure)) {
                skip_measure = 0;
            }
            driver->start(spu);
            if (muted_tracks != 0) {
                driver->set_muted_tracks(muted_tracks);
            }
            if (tempo != 0) {
                driver->set_tempo(int8_t(tempo), 0);
            }
            if (pitch != 0) {
                driver->set_pitch(int8_t(pitch), 0);
            }
        }
        sample_cycles = 0;
        next_interrupt = 0;
        data_written = 0;
        eof = false;
        tail_samples = quiet_samples = 0;
        return true;
    }

    // The song is finished and all the voices are silent
    bool voices_finished() noexcept
    {
        if (driver->is_playing()) {
            return false;
        }
        for (uint32_t voice = 0; voice < 24; ++voice) {
            if (spu.read(voice * 0x10 + 0xC) != 0) { // ENVX
                return false;
            }
        }
        return true;
    }

    /*
     * Renders the samples, then checks the end: the voices silent, then the reverb tail. Skipped
     * samples (no reverb) count as quiet.
     */
    void render_checked(int16_t *data, unsigned int count)
    {
        render(data, count);
        if (!voices_finished()) {
            tail_samples = quiet_samples = 0;
            return;
        }
        tail_samples += count;
        if (data == nullptr) {
            quiet_samples += count;
        } else {
            for (unsigned int i = 0; i < count; ++i, data += 2) {
                const bool quiet = data[0] <= TAIL_QUIET_LEVEL && data[0] >= -TAIL_QUIET_LEVEL
                        && data[1] <= TAIL_QUIET_LEVEL && data[1] >= -TAIL_QUIET_LEVEL;
                quiet_samples = quiet ? quiet_samples + 1 : 0;
            }
        }
        eof = quiet_samples >= TAIL_QUIET_SAMPLES || tail_samples >= TAIL_MAX_SAMPLES;
    }

    // Renders the samples, with the timer interrupts of the driver between them
    void render(int16_t *data, unsigned int count)
    {
        const uint64_t period = driver->timer_period();
        while (count > 0) {
            while (next_interrupt <= sample_cycles) {
                driver->timer_interrupt();
                next_interrupt += period;
            }
            uint64_t n =
                    (next_interrupt - sample_cycles + CYCLES_PER_SAMPLE - 1) / CYCLES_PER_SAMPLE;
            if (n > count) {
                n = count;
            }
            spu.render(data, uint32_t(n));
            if (data != nullptr) {
                data += n * 2;
            }
            count -= unsigned(n);
            sample_cycles += n * CYCLES_PER_SAMPLE;
        }
    }

    void set_error(const std::string &e)
    {
        error_text = e;
        last_error = error_text.c_str();
    }

    void set_durations(int default_length, int default_fade) noexcept
    {
        unsigned long length = BAD_TIME, fade = BAD_TIME;
        for (const auto &t : tags) {
            if (t.first == "length") {
                length = parse_time(t.second.c_str());
            } else if (t.first == "fade") {
                fade = parse_time(t.second.c_str());
            }
        }
        if (length == BAD_TIME || length == 0) {
            length = static_cast<unsigned long>(default_length);
            fade = static_cast<unsigned long>(default_fade);
        } else if (fade == BAD_TIME) {
            fade = 0;
        }
        song_len = static_cast<unsigned int>(uint64_t(length) * SAMPLE_RATE / 1000);
        fade_len = static_cast<unsigned int>(uint64_t(fade) * SAMPLE_RATE / 1000);
    }

    bool open(const char *path, bool infinite, int default_length, int default_fade)
    {
        close();
        last_error = "";
        std::string error;
        if (!akao_load_song(path, song, error)) {
            set_error(error);
            return false;
        }
        for (const auto &t : song.tags) {
            if (t.first == "_track_mask") {
                track_mask = parse_track_mask(t.second);
            } else if (t.first == "_skip_measure") {
                const uint32_t measure = parse_track_mask(t.second);
                skip_measure = measure <= 0xFFFF ? uint16_t(measure) : 0;
            }
        }
        if (!start(error)) {
            set_error(error);
            song = AkaoSong();
            track_mask = 0;
            skip_measure = 0;
            return false;
        }
        tags = std::move(song.tags);
        set_durations(default_length, default_fade);
        no_loop = !infinite;
        is_open = true;
        return true;
    }

    bool open_tags(const char *path, int default_length, int default_fade)
    {
        close();
        last_error = "";
        AkaoContainer c;
        std::string error;
        if (!akao_read_container(path, c, error, true)) {
            set_error(error);
            return false;
        }
        if (!c.is_music) {
            set_error("Not a music file (.akaom)");
            return false;
        }
        tags = std::move(c.tags);
        set_durations(default_length, default_fade);
        metadata_only = true;
        is_open = true;
        return true;
    }

    int decode(int16_t *data, int sample_count)
    {
        last_error = "";
        if (!is_open || sample_count < 0) {
            last_error = !is_open ? "Not opened" : "Negative sample_count";
            return -1;
        }
        if (metadata_only) {
            last_error = "Opened for metadata only";
            return -1;
        }
        if (driver->timer_period() == 0) {
            last_error = "The driver cannot play yet";
            return -1;
        }
        if (sample_count == 0 || eof) {
            return 0;
        }
        unsigned int samples = static_cast<unsigned int>(sample_count);
        if (no_loop) {
            if (song_len + fade_len <= data_written) {
                return 0;
            }
            if (samples > song_len + fade_len - data_written) {
                samples = song_len + fade_len - data_written;
            }
        }

        if (data == nullptr) {
            // Skipped: without mixing nor reverb, but the last 2 seconds (reverb buffer)
            scratch.resize(MAX_RENDER * 2);
            const unsigned int fast = samples > WARMUP_SAMPLES ? samples - WARMUP_SAMPLES : 0;
            unsigned int done = 0;
            while (done < samples && !eof) {
                const unsigned int end = done < fast ? fast : samples;
                const unsigned int n =
                        end - done < unsigned(MAX_RENDER) ? end - done : unsigned(MAX_RENDER);
                render_checked(done < fast ? nullptr : scratch.data(), n);
                done += n;
            }
            data_written += done;
            return int(done);
        }

        render_checked(data, samples);
        const unsigned int start = data_written;
        data_written += samples;
        if (no_loop && data_written > song_len) {
            int16_t *p = data;
            for (unsigned int n = start; n < data_written; ++n, p += 2) {
                if (n <= song_len) {
                    continue;
                }
                if (n >= song_len + fade_len) {
                    p[0] = p[1] = 0;
                } else {
                    const int64_t remaining = int64_t(song_len + fade_len - n);
                    p[0] = int16_t(int64_t(p[0]) * remaining / int64_t(fade_len));
                    p[1] = int16_t(int64_t(p[1]) * remaining / int64_t(fade_len));
                }
            }
        }
        return int(samples);
    }

    bool rewind()
    {
        last_error = "";
        if (!is_open || metadata_only) {
            last_error = !is_open ? "Not opened" : "Opened for metadata only";
            return false;
        }
        std::string error;
        if (!start(error)) {
            set_error(error);
            is_open = false;
            return false;
        }
        return true;
    }

    const std::string *find_tag(const char *name) const
    {
        for (const auto &t : tags) {
            if (strcasecmp(t.first.c_str(), name) == 0) {
                return &t.second;
            }
        }
        return nullptr;
    }
};

static const char *const moved_from_error = "OpenAkao object was moved from";

bool OpenAkao::is_our_path(const char *p_full_path, const char *p_extension) noexcept
{
    (void)p_full_path;
    return p_extension != nullptr && strcasecmp(p_extension, "akaom") == 0;
}

OpenAkao::OpenAkao() : impl(new Impl()) { }
OpenAkao::~OpenAkao() = default;
OpenAkao::OpenAkao(OpenAkao &&other) noexcept = default;
OpenAkao &OpenAkao::operator=(OpenAkao &&other) noexcept = default;

void OpenAkao::set_reverb(bool enable) noexcept
{
    if (impl) {
        impl->reverb = enable;
    }
}

void OpenAkao::close() noexcept
{
    if (impl) {
        impl->close();
    }
}

bool OpenAkao::open(const char *p_path, bool infinite, int default_length, int default_fade)
{
    return impl && p_path != nullptr ? impl->open(p_path, infinite, default_length, default_fade)
                                     : false;
}

bool OpenAkao::open_tags(const char *p_path, int default_length, int default_fade)
{
    return impl && p_path != nullptr ? impl->open_tags(p_path, default_length, default_fade)
                                     : false;
}

const char *OpenAkao::get_tag(const char *tag_name) const
{
    if (!impl || tag_name == nullptr) {
        return "";
    }
    const std::string *v = impl->find_tag(tag_name);
    return v != nullptr ? v->c_str() : "";
}

int OpenAkao::get_tag_count() const noexcept
{
    return impl ? static_cast<int>(impl->tags.size()) : 0;
}

const char *OpenAkao::get_tag_name(int index) const noexcept
{
    return impl && index >= 0 && index < get_tag_count() ? impl->tags[size_t(index)].first.c_str()
                                                         : "";
}

const char *OpenAkao::get_tag_value(int index) const noexcept
{
    return impl && index >= 0 && index < get_tag_count() ? impl->tags[size_t(index)].second.c_str()
                                                         : "";
}

int OpenAkao::decode(int16_t *data, int sample_count)
{
    return impl ? impl->decode(data, sample_count) : -1;
}

bool OpenAkao::write_tags(const char *p_path, const char *const *tag_names,
                          const char *const *tag_values, int count) noexcept
{
    if (!impl) {
        return false;
    }
    try {
        impl->last_error = "";
        if (p_path == nullptr || count < 0
            || (count > 0 && (tag_names == nullptr || tag_values == nullptr))) {
            impl->last_error = "Invalid argument";
            return false;
        }
        std::vector<std::pair<std::string, std::string>> tags;
        for (int i = 0; i < count; ++i) {
            if (tag_names[i] == nullptr) {
                impl->last_error = "Invalid argument";
                return false;
            }
            tags.emplace_back(tag_names[i], tag_values[i] != nullptr ? tag_values[i] : "");
        }
        std::string error;
        if (!akao_write_tags(p_path, tags, error)) {
            impl->set_error(error);
            return false;
        }
        return true;
    } catch (...) {
        impl->last_error = "Out of memory";
        return false;
    }
}

bool OpenAkao::rewind() noexcept
{
    try {
        return impl ? impl->rewind() : false;
    } catch (...) {
        return false;
    }
}

bool OpenAkao::set_tempo(int value, int transition_ms) noexcept
{
    try {
        return impl ? impl->set_tempo(value, transition_ms) : false;
    } catch (...) {
        return false;
    }
}

int OpenAkao::get_tempo() const noexcept
{
    return impl && impl->driver ? impl->driver->tempo() : 0;
}

bool OpenAkao::set_pitch(int value, int transition_ms) noexcept
{
    try {
        return impl ? impl->set_pitch(value, transition_ms) : false;
    } catch (...) {
        return false;
    }
}

int OpenAkao::get_pitch() const noexcept
{
    return impl && impl->driver ? impl->driver->pitch() : 0;
}

bool OpenAkao::set_track_mask(uint32_t mask) noexcept
{
    try {
        return impl ? impl->set_track_mask(mask) : false;
    } catch (...) {
        return false;
    }
}

uint32_t OpenAkao::get_track_mask() const noexcept
{
    return impl ? impl->track_mask : 0;
}

bool OpenAkao::set_skip_measure(unsigned int measure) noexcept
{
    try {
        return impl ? impl->set_skip_measure(measure) : false;
    } catch (...) {
        return false;
    }
}

unsigned int OpenAkao::get_skip_measure() const noexcept
{
    return impl ? impl->skip_measure : 0;
}

bool OpenAkao::set_muted_tracks(uint32_t mask) noexcept
{
    try {
        return impl ? impl->set_muted_tracks(mask) : false;
    } catch (...) {
        return false;
    }
}

uint32_t OpenAkao::get_muted_tracks() const noexcept
{
    return impl ? impl->muted_tracks : 0;
}

uint32_t OpenAkao::get_song_tracks() const noexcept
{
    return impl && impl->driver && !impl->metadata_only ? impl->driver->song_tracks() : 0;
}

int OpenAkao::get_sample_count() const noexcept
{
    return impl ? static_cast<int>(impl->song_len + impl->fade_len) : 0;
}

int OpenAkao::get_sample_rate() const noexcept
{
    return SAMPLE_RATE;
}

int OpenAkao::get_channel_count() const noexcept
{
    return 2;
}

int OpenAkao::get_bits_per_sample() const noexcept
{
    return 16;
}

const char *OpenAkao::get_last_error() const noexcept
{
    return impl ? impl->last_error : moved_from_error;
}
