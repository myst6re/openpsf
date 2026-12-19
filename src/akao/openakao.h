#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>

// Player of AKAO songs (.akaom), used by Psf for these files: not exported
class OpenAkao
{
public:
    OpenAkao();
    OpenAkao(const OpenAkao &) = delete;
    OpenAkao(OpenAkao &&other) noexcept;
    virtual ~OpenAkao();
    OpenAkao &operator=(OpenAkao &&other) noexcept;
    OpenAkao &operator=(const OpenAkao &) = delete;

    // Reverb of the SPU (default on), from the next open(), set_track_mask() or set_skip_measure()
    void set_reverb(bool enable) noexcept;

    // True for the extension "akaom" (without the dot, case-insensitive)
    static bool is_our_path(const char *p_full_path, const char *p_extension) noexcept;

    void close() noexcept;
    /*
     * Opens an .akaom file (UTF-8 path) and its _lib files. Duration: tags length and fade, else
     * default_length and default_fade (ms). infinite: the duration is ignored (no fade, a looping
     * song never ends). False on error (get_last_error()).
     */
    bool open(const char *p_path, bool infinite = false, int default_length = 170000,
              int default_fade = 10000);
    bool open_tags(const char *p_path, int default_length = 170000, int default_fade = 10000);
    // Value of a tag (name case-insensitive), "" when absent
    const char *get_tag(const char *tag_name) const;
    int get_tag_count() const noexcept;
    const char *get_tag_name(int index) const noexcept;
    const char *get_tag_value(int index) const noexcept;
    /*
     * Renders sample_count samples (stereo, interleaved int16_t, 44100 Hz) to data. data null:
     * skips them, faster. Returns the samples rendered or skipped, fewer at the end of the song,
     * 0 once it is finished, -1 on error. The song ends after length + fade, or once it is
     * finished and silent (reverb tail included).
     */
    int decode(int16_t *data, int sample_count);
    /*
     * Changes tags of an .akaom file (count names and UTF-8 values), without opening it: replaced
     * where they are, else added; an empty value removes the tag. The other tags are kept as
     * written. The file is replaced at once (a temporary file next to it).
     */
    bool write_tags(const char *p_path, const char *const *tag_names, const char *const *tag_values,
                    int count) noexcept;
    // Back to the beginning of the song
    bool rewind() noexcept;
    /*
     * Tempo, as the game changes it: 0 normal, 1 to 127 faster (x (1 + value / 128)),
     * -1 to -128 slower (x (256 + value) / 256). Reached over transition_ms (0: at once),
     * kept after rewind(). False when the song is not playable.
     */
    bool set_tempo(int value, int transition_ms = 0) noexcept;
    // Current value (moving during a transition)
    int get_tempo() const noexcept;
    /*
     * Pitch, the same way: 0 normal, 1 to 127 higher (up to almost an octave), -1 to -128 lower
     * (down to an octave). At once, it applies to the next notes only, as in the game.
     */
    bool set_pitch(int value, int transition_ms = 0) noexcept;
    int get_pitch() const noexcept;
    /*
     * Tracks to play (bit N: track N, 0: all). FF8: plus track 0, as in its concert. FF7: the
     * other tracks at volume 0. Restarts the song, kept after rewind(). Default: tag _track_mask,
     * else 0. False when the song is not playable or the driver cannot do it.
     */
    bool set_track_mask(uint32_t mask) noexcept;
    uint32_t get_track_mask() const noexcept;
    /*
     * Starts the song at a measure, as FF8's musicskip: the measures before are played at once,
     * without voices (the notes keyed at the end play). 0 or 1: from the start. Restarts the
     * song, kept after rewind(). Default: tag _skip_measure, else 0. False when the song is not
     * playable or the driver cannot do it (FF8 only).
     */
    bool set_skip_measure(unsigned int measure) noexcept;
    unsigned int get_skip_measure() const noexcept;
    /*
     * Tracks at volume 0 (bit N: track N), at once, without restarting the song: they still play
     * (their commands, their voices). Kept after rewind() and set_track_mask(), 0 at open().
     */
    bool set_muted_tracks(uint32_t mask) noexcept;
    uint32_t get_muted_tracks() const noexcept;
    // Tracks of the song (bit N: track N), 0 when not opened with open()
    uint32_t get_song_tracks() const noexcept;
    // Duration (length + fade), in samples
    int get_sample_count() const noexcept;
    int get_sample_rate() const noexcept;
    int get_channel_count() const noexcept;
    int get_bits_per_sample() const noexcept;
    // Error of the last call that failed, "" after a call that succeeded
    const char *get_last_error() const noexcept;

private:
    struct Impl;
    std::unique_ptr<Impl> impl;
};
