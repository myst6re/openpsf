#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>

#include "openpsf_c.h"

// On Linux and macOS, give the class itself default visibility so that its
// vtable and typeinfo are exported too (needed to derive from Psf when
// symbols are hidden by default). On Windows, members are exported one by one.
#if defined(OPENPSF_EXPORTS) && defined(__GNUC__) && !defined(_WIN32) && !defined(__CYGWIN__)
#define OPENPSF_CLASS_API __attribute__((visibility("default")))
#else
#define OPENPSF_CLASS_API
#endif

class OPENPSF_CLASS_API Psf
{
public:
	enum PsfFlags {
		PsfDefaults = 0x0,
		NoReverb = 0x1,
		// NoSimulateFrequencyResponse = 0x2, // Removed
		SuppressOpeningSilence = 0x4,
		Debug = 0x8
	};

	OPENPSF_API static bool initialize_psx_core(const char* bios_path) noexcept;
	OPENPSF_API static bool initialize_psx_core_from_memory(const void* bios_data, size_t bios_size) noexcept;
	OPENPSF_API static bool initialize_psx_core_embedded() noexcept;
	OPENPSF_API static bool is_our_path(const char* p_full_path, const char* p_extension) noexcept;

	OPENPSF_API Psf(PsfFlags flags = PsfDefaults, int end_silence_seconds = 5);
	Psf(const Psf&) = delete;
	OPENPSF_API Psf(Psf&& other) noexcept;
	OPENPSF_API virtual ~Psf();
	OPENPSF_API Psf& operator=(Psf&& other) noexcept;
	Psf& operator=(const Psf&) = delete;

	OPENPSF_API void close() noexcept;
	// PSF files, and AKAO songs (.akaom, known by their content): these need no BIOS
	OPENPSF_API bool open(const char* p_path, bool infinite = false, int default_length = 170000, int default_fade = 10000);
	// Metadata only
	OPENPSF_API bool open_metadata(const char* p_path, int default_length = 170000, int default_fade = 10000);
	OPENPSF_API const char *get_tag(const char* tag_name) const;
	OPENPSF_API int get_tag_count() const noexcept;
	OPENPSF_API const char* get_tag_name(int index) const noexcept;
	OPENPSF_API const char* get_tag_value(int index) const noexcept;
	OPENPSF_API int decode(int16_t* data, int sample_count);
	/*
	 * Changes tags of a PSF file (count names and values), without opening it: replaced where they are,
	 * else added; an empty value removes the tag. The other tags are kept as written. The values are
	 * written as given (add the tag utf8=1 for UTF-8, AKAO songs are always UTF-8). The file is replaced at once (a temporary file
	 * next to it).
	 */
	OPENPSF_API bool write_tags(const char* p_path, const char* const* tag_names, const char* const* tag_values, int count) noexcept;
	OPENPSF_API bool rewind() noexcept;

	/*
	 * AKAO songs (.akaom) only: false or 0 for a PSF file (get_last_error()).
	 *
	 * Tempo, as the game changes it: 0 normal, 1 to 127 faster (x (1 + value / 128)),
	 * -1 to -128 slower (x (256 + value) / 256). Reached over transition_ms (0: at once),
	 * kept after rewind(). False when the song is not playable.
	 */
	OPENPSF_API bool set_tempo(int value, int transition_ms = 0) noexcept;
	// Current value (moving during a transition)
	OPENPSF_API int get_tempo() const noexcept;
	/*
	 * Pitch, the same way: 0 normal, 1 to 127 higher (up to almost an octave), -1 to -128 lower
	 * (down to an octave). At once, it applies to the next notes only, as in the game.
	 */
	OPENPSF_API bool set_pitch(int value, int transition_ms = 0) noexcept;
	OPENPSF_API int get_pitch() const noexcept;
	/*
	 * Tracks to play (bit N: track N, 0: all). FF8: plus track 0, as in its concert. FF7: the
	 * other tracks at volume 0. Restarts the song, kept after rewind(). Default: tag _track_mask,
	 * else 0. False when the song is not playable or the driver cannot do it.
	 */
	OPENPSF_API bool set_track_mask(uint32_t mask) noexcept;
	OPENPSF_API uint32_t get_track_mask() const noexcept;
	/*
	 * Starts the song at a measure, as FF8's musicskip: the measures before are played at once,
	 * without voices (the notes keyed at the end play). 0 or 1: from the start. Restarts the
	 * song, kept after rewind(). Default: tag _skip_measure, else 0. False when the song is not
	 * playable or the driver cannot do it (FF8 only).
	 */
	OPENPSF_API bool set_skip_measure(unsigned int measure) noexcept;
	OPENPSF_API unsigned int get_skip_measure() const noexcept;
	/*
	 * Tracks at volume 0 (bit N: track N), at once, without restarting the song: they still play
	 * (their commands, their voices). Kept after rewind() and set_track_mask(), 0 at open().
	 */
	OPENPSF_API bool set_muted_tracks(uint32_t mask) noexcept;
	OPENPSF_API uint32_t get_muted_tracks() const noexcept;
	// Tracks of the song (bit N: track N), 0 when not opened with open()
	OPENPSF_API uint32_t get_song_tracks() const noexcept;
	OPENPSF_API int get_sample_count() const noexcept;
	OPENPSF_API int get_sample_rate() const noexcept;
	OPENPSF_API int get_channel_count() const noexcept;
	OPENPSF_API int get_bits_per_sample() const noexcept;
	OPENPSF_API const char* get_last_error() const noexcept;
	OPENPSF_API const char* get_last_status() const noexcept;
private:
	struct Impl;
	std::unique_ptr<Impl> impl;
};

static inline Psf::PsfFlags operator|(Psf::PsfFlags flags, Psf::PsfFlags other) noexcept {
	return static_cast<Psf::PsfFlags>(static_cast<int>(flags) | static_cast<int>(other));
}
