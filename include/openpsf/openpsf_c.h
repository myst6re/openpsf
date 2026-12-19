#pragma once

#include <stdint.h>
#include <stddef.h>
#if !defined(__cplusplus)
#include <stdbool.h>
#endif

#if defined(__cplusplus)
extern "C" {
#endif

#if defined(_WIN32) || defined(__CYGWIN__)
#ifdef OPENPSF_EXPORTS
#define OPENPSF_API __declspec(dllexport)
#elif defined(OPENPSF_IMPORTS)
#define OPENPSF_API __declspec(dllimport)
#else
#define OPENPSF_API
#endif
#elif defined(OPENPSF_EXPORTS) && defined(__GNUC__)
#define OPENPSF_API __attribute__((visibility("default")))
#else
#define OPENPSF_API
#endif

typedef struct PSF PSF;

#define OPENPSF_NO_REVERB                  0x01
// 0x02 removed (frequency response simulation)
#define OPENPSF_SUPPRESS_OPENING_SILENCE   0x04
#define OPENPSF_DEBUG                      0x08

	// Paths are UTF-8 (on Windows, a path that is not valid UTF-8 is read in the ANSI code page, for compatibility).
	OPENPSF_API bool openpsf_initialize_psx_core(const char* bios_path);
	OPENPSF_API bool openpsf_initialize_psx_core_from_memory(const void* bios_data, size_t bios_size);
	OPENPSF_API bool openpsf_initialize_psx_core_embedded(void);
	OPENPSF_API bool openpsf_is_our_path(const char* p_full_path, const char* p_extension);
	OPENPSF_API PSF* openpsf_create();
	OPENPSF_API PSF* openpsf_create_with_flags(int flags, int end_silence_seconds);
	OPENPSF_API void openpsf_destroy(PSF* self);
	OPENPSF_API bool openpsf_open(PSF* self, const char* p_path);
	OPENPSF_API bool openpsf_open_ext(PSF* self, const char* p_path, bool infinite,
		int default_length, int default_fade);
	// Tags and duration only (see Psf::open_metadata): no BIOS needed
	OPENPSF_API bool openpsf_open_metadata(PSF* self, const char* p_path);
	OPENPSF_API void openpsf_close(PSF* self);
	OPENPSF_API const char *openpsf_get_tag(PSF* self, const char *tag_name);
	// All the tags (see Psf::get_tag_count): name and value of tag index
	OPENPSF_API int openpsf_get_tag_count(PSF* self);
	OPENPSF_API const char *openpsf_get_tag_name(PSF* self, int index);
	OPENPSF_API const char *openpsf_get_tag_value(PSF* self, int index);
	OPENPSF_API int openpsf_decode(PSF* self, int16_t* data, int sample_count);
	// See Psf::write_tags
	OPENPSF_API bool openpsf_write_tags(PSF* self, const char* p_path, const char* const* tag_names,
		const char* const* tag_values, int count);
	OPENPSF_API bool openpsf_rewind(PSF* self);
	// AKAO songs (.akaom) only, as Psf::set_tempo() and the others: false or 0 for a PSF file
	OPENPSF_API bool openpsf_set_tempo(PSF* self, int value, int transition_ms);
	OPENPSF_API int openpsf_get_tempo(PSF* self);
	OPENPSF_API bool openpsf_set_pitch(PSF* self, int value, int transition_ms);
	OPENPSF_API int openpsf_get_pitch(PSF* self);
	OPENPSF_API bool openpsf_set_track_mask(PSF* self, uint32_t mask);
	OPENPSF_API uint32_t openpsf_get_track_mask(PSF* self);
	OPENPSF_API bool openpsf_set_skip_measure(PSF* self, unsigned int measure);
	OPENPSF_API unsigned int openpsf_get_skip_measure(PSF* self);
	OPENPSF_API bool openpsf_set_muted_tracks(PSF* self, uint32_t mask);
	OPENPSF_API uint32_t openpsf_get_muted_tracks(PSF* self);
	OPENPSF_API uint32_t openpsf_get_song_tracks(PSF* self);
	OPENPSF_API int openpsf_get_sample_count(PSF* self);
	OPENPSF_API int openpsf_get_sample_rate(PSF* self);
	OPENPSF_API int openpsf_get_channel_count(PSF* self);
	OPENPSF_API int openpsf_get_bits_per_sample(PSF* self);
	OPENPSF_API const char* openpsf_get_last_error(PSF* self);
	OPENPSF_API const char* openpsf_get_last_status(PSF* self);
#if defined(__cplusplus)
}
#endif
