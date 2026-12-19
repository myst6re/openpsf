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
	 * written as given (add the tag utf8=1 for UTF-8). The file is replaced at once (a temporary file
	 * next to it).
	 */
	OPENPSF_API bool write_tags(const char* p_path, const char* const* tag_names, const char* const* tag_values, int count) noexcept;
	OPENPSF_API bool rewind() noexcept;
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
