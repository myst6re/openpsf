#include "openpsf/openpsf_c.h"
#include "openpsf/openpsf.h"

template <typename T, typename F>
static T guarded(T error_value, F&& function) noexcept
{
	try {
		return function();
	}
	catch (...) {
		return error_value;
	}
}

#if defined(__cplusplus)
extern "C" {
#endif

struct PSF : Psf {
	using Psf::Psf;
};

static Psf* instance(PSF* self) noexcept {
	return self;
}

bool openpsf_initialize_psx_core(const char* bios_path)
{
	return Psf::initialize_psx_core(bios_path);
}

bool openpsf_initialize_psx_core_from_memory(const void* bios_data, size_t bios_size)
{
	return Psf::initialize_psx_core_from_memory(bios_data, bios_size);
}

bool openpsf_initialize_psx_core_embedded(void)
{
	return Psf::initialize_psx_core_embedded();
}

bool openpsf_is_our_path(const char* p_full_path, const char* p_extension)
{
	return Psf::is_our_path(p_full_path, p_extension);
}

PSF* openpsf_create_with_flags(int flags, int end_silence_seconds)
{
	return guarded<PSF*>(nullptr, [&] { return new PSF(static_cast<Psf::PsfFlags>(flags), end_silence_seconds); });
}

PSF* openpsf_create()
{
	return guarded<PSF*>(nullptr, [] { return new PSF(); });
}

void openpsf_destroy(PSF* self)
{
	if (self != nullptr) {
		delete instance(self);
	}
}

bool openpsf_open(PSF* self, const char* p_path)
{
	if (self == nullptr) {
		return false;
	}
	return guarded(false, [&] { return instance(self)->open(p_path); });
}

bool openpsf_open_ext(PSF* self, const char* p_path, bool infinite, int default_length, int default_fade)
{
	if (self == nullptr) {
		return false;
	}
	return guarded(false, [&] { return instance(self)->open(p_path, infinite, default_length, default_fade); });
}

bool openpsf_open_metadata(PSF* self, const char* p_path)
{
	if (self == nullptr) {
		return false;
	}
	return guarded(false, [&] { return instance(self)->open_metadata(p_path); });
}

void openpsf_close(PSF* self)
{
	if (self == nullptr) {
		return;
	}
	return instance(self)->close();
}

const char *openpsf_get_tag(PSF* self, const char *tag_name)
{
	if (self == nullptr) {
		return nullptr;
	}
	return guarded<const char*>(nullptr, [&] { return instance(self)->get_tag(tag_name); });
}

int openpsf_get_tag_count(PSF* self)
{
	return self != nullptr ? instance(self)->get_tag_count() : 0;
}

const char *openpsf_get_tag_name(PSF* self, int index)
{
	return self != nullptr ? instance(self)->get_tag_name(index) : nullptr;
}

const char *openpsf_get_tag_value(PSF* self, int index)
{
	return self != nullptr ? instance(self)->get_tag_value(index) : nullptr;
}

bool openpsf_write_tags(PSF* self, const char* p_path, const char* const* tag_names,
	const char* const* tag_values, int count)
{
	return self != nullptr && instance(self)->write_tags(p_path, tag_names, tag_values, count);
}

int openpsf_decode(PSF* self, int16_t* data, int sample_count)
{
	if (self == nullptr) {
		return -1;
	}
	return guarded(-1, [&] { return instance(self)->decode(data, sample_count); });
}

bool openpsf_rewind(PSF* self)
{
	if (self == nullptr) {
		return false;
	}
	return instance(self)->rewind();
}

bool openpsf_set_tempo(PSF* self, int value, int transition_ms)
{
	if (self == nullptr) {
		return false;
	}
	return instance(self)->set_tempo(value, transition_ms);
}

int openpsf_get_tempo(PSF* self)
{
	if (self == nullptr) {
		return 0;
	}
	return instance(self)->get_tempo();
}

bool openpsf_set_pitch(PSF* self, int value, int transition_ms)
{
	if (self == nullptr) {
		return false;
	}
	return instance(self)->set_pitch(value, transition_ms);
}

int openpsf_get_pitch(PSF* self)
{
	if (self == nullptr) {
		return 0;
	}
	return instance(self)->get_pitch();
}

bool openpsf_set_track_mask(PSF* self, uint32_t mask)
{
	if (self == nullptr) {
		return false;
	}
	return instance(self)->set_track_mask(mask);
}

uint32_t openpsf_get_track_mask(PSF* self)
{
	if (self == nullptr) {
		return 0;
	}
	return instance(self)->get_track_mask();
}

bool openpsf_set_skip_measure(PSF* self, unsigned int measure)
{
	if (self == nullptr) {
		return false;
	}
	return instance(self)->set_skip_measure(measure);
}

unsigned int openpsf_get_skip_measure(PSF* self)
{
	if (self == nullptr) {
		return 0;
	}
	return instance(self)->get_skip_measure();
}

bool openpsf_set_muted_tracks(PSF* self, uint32_t mask)
{
	if (self == nullptr) {
		return false;
	}
	return instance(self)->set_muted_tracks(mask);
}

uint32_t openpsf_get_muted_tracks(PSF* self)
{
	if (self == nullptr) {
		return 0;
	}
	return instance(self)->get_muted_tracks();
}

uint32_t openpsf_get_song_tracks(PSF* self)
{
	if (self == nullptr) {
		return 0;
	}
	return instance(self)->get_song_tracks();
}

int openpsf_get_sample_count(PSF* self)
{
	if (self == nullptr) {
		return 0;
	}
	return instance(self)->get_sample_count();
}

int openpsf_get_sample_rate(PSF* self)
{
	if (self == nullptr) {
		return 0;
	}
	return instance(self)->get_sample_rate();
}

int openpsf_get_channel_count(PSF* self)
{
	if (self == nullptr) {
		return 0;
	}
	return instance(self)->get_channel_count();
}

int openpsf_get_bits_per_sample(PSF* self)
{
	if (self == nullptr) {
		return 0;
	}
	return instance(self)->get_bits_per_sample();
}

const char* openpsf_get_last_error(PSF* self)
{
	if (self == nullptr) {
		return nullptr;
	}
	return instance(self)->get_last_error();
}

const char* openpsf_get_last_status(PSF* self)
{
	if (self == nullptr) {
		return nullptr;
	}
	return instance(self)->get_last_status();
}

#if defined(__cplusplus)
}
#endif
