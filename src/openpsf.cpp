/****************************************************************************/
//    Original author: kode54                                               //
/****************************************************************************/
#include "openpsf/openpsf.h"
#include "circular_buffer.h"
#include "akao/openakao.h"

#include <psflib/psflib.h>
#include <cctype>
#include <climits>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <algorithm>
#include <atomic>
#include <iterator>
#include <map>
#include <memory>
#include <mutex>
#include <new>
#include <string>
#include <utility>
#include <vector>
#include <sys/stat.h>

#ifdef _MSC_VER
#define strcasecmp _stricmp
#define strncasecmp _strnicmp
#else
#include <strings.h>
#endif

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <share.h>
#endif

constexpr unsigned long BORK_TIME = 0xC0CAC01AUL;
constexpr auto PSF_CHANNEL_COUNT = 2;
constexpr auto PSF_MAX_SAMPLE_COUNT = 1024;

#include <highly_experimental/psx.h>
#include <highly_experimental/iop.h>
#include <highly_experimental/r3000.h>
#include <highly_experimental/spu.h>
#include <highly_experimental/bios.h>

#include <psflib/psf2fs.h>

#include <zlib.h>
#ifdef OPENPSF_EMBED_OPENBIOS
// OpenBIOS compressed with zlib
#include "openbios_data.inc"
#endif

constexpr auto HEBIOS_SIZE = 524288;

struct psf_info_meta_state
{
	int tag_song_ms;
	int tag_fade_ms;
	int refresh;
	bool looping;
	std::map<std::string, std::string> tags;
};

struct exec_header_t {
	uint32_t pc0;
	uint32_t gp0;
	uint32_t t_addr;
	uint32_t t_size;
	uint32_t d_addr;
	uint32_t d_size;
	uint32_t b_addr;
	uint32_t b_size;
	uint32_t s_ptr;
	uint32_t s_size;
	uint32_t sp, fp, gp, ret, base;
};

struct psxexe_hdr_t {
	char key[8];
	uint32_t text;
	uint32_t data;
	exec_header_t exec;
	char title[60];
};

struct psf_load_state {
	int version;
	void* emu;
	bool first;
	psf_info_meta_state* meta_state;
	void* psf2fs;
};

static unsigned long parse_time_crap(const char *input) noexcept
{
	uint64_t fields[3] = { 0, 0, 0 }; // seconds only, or m:s, or h:m:s
	int field_count = 1;
	const char* ptr = input;

	for (; (*ptr >= '0' && *ptr <= '9') || *ptr == ':'; ++ptr) {
		if (*ptr == ':') {
			if (field_count == 3) {
				return BORK_TIME;
			}
			++field_count;
		}
		else {
			uint64_t& field = fields[field_count - 1];
			field = field * 10 + static_cast<uint64_t>(*ptr - '0');
			if (field > 0x7FFFFFFF) {
				return BORK_TIME;
			}
		}
	}

	uint64_t fraction_ms = 0;
	if (*ptr == '.' || *ptr == ',') {
		uint64_t scale = 100;
		for (++ptr; *ptr >= '0' && *ptr <= '9'; ++ptr) {
			fraction_ms += static_cast<uint64_t>(*ptr - '0') * scale; // digits after the 3rd are dropped
			scale /= 10;
		}
	}
	if (*ptr) {
		return BORK_TIME;
	}

	const uint64_t seconds = fields[field_count - 1];
	const uint64_t minutes = field_count >= 2 ? fields[field_count - 2] : 0;
	const uint64_t hours = field_count == 3 ? fields[0] : 0;
	if (seconds >= 60 || minutes >= 60) {
		return BORK_TIME;
	}

	const uint64_t value = ((hours * 60 + minutes) * 60 + seconds) * 1000 + fraction_ms;
	return value > 0x7FFFFFFF ? BORK_TIME : static_cast<unsigned long>(value);
}

static std::string lowercase(const char* str)
{
	std::string result(str);
	std::transform(result.begin(), result.end(), result.begin(),
		[](unsigned char c) { return static_cast<char>(std::tolower(c)); });
	return result;
}

static int psf_info_meta(void* context, const char* name, const char* value) noexcept
{
	if (name == nullptr || value == nullptr) {
		return -1;
	}

	psf_info_meta_state* state = static_cast<psf_info_meta_state*>(context);

	if (*name != '\0') {
		try {
			state->tags[lowercase(name)] = std::string(value);
		} catch (...) {}
	}

	// length, fade and looping are used, and also kept as written
	if (strcasecmp(name, "length") == 0)
	{
		const unsigned long temp = parse_time_crap(value);
		if (temp != BORK_TIME && temp <= static_cast<unsigned long>(INT_MAX))
		{
			state->tag_song_ms = static_cast<int>(temp);
		}
	}
	else if (strcasecmp(name, "fade") == 0)
	{
		const unsigned long temp = parse_time_crap(value);
		if (temp != BORK_TIME && temp <= static_cast<unsigned long>(INT_MAX))
		{
			state->tag_fade_ms = static_cast<int>(temp);
		}
	}
	else if (strncasecmp(name, "_lib", 4) == 0)
	{
		// _lib, _lib2, _lib3...: resolved by psflib itself
	}
	else if (strcasecmp(name, "_refresh") == 0)
	{
		state->refresh = atoi(value);
	}
	else if (strcasecmp(name, "looping") == 0)
	{
		state->looping = atoi(value);
	}
	else if (*name == '_')
	{
		return -1;
	}

	return 0;
}

#if defined(__BYTE_ORDER__) && defined(__ORDER_BIG_ENDIAN__) && __BYTE_ORDER__ == __ORDER_BIG_ENDIAN__
constexpr auto byte_order_is_big_endian = true;
#else
constexpr auto byte_order_is_big_endian = false; // MSVC only targets little-endian CPUs
#endif

static uint32_t byteswap_if_be_t(uint32_t p_param) noexcept {
	if (!byte_order_is_big_endian) {
		return p_param;
	}
	return (p_param >> 24) | ((p_param >> 8) & 0xFF00u) | ((p_param << 8) & 0xFF0000u) | (p_param << 24);
}

static int psf1_load_callback(psf_load_state* state, const uint8_t* exe, size_t exe_size,
	const uint8_t* reserved, size_t reserved_size) noexcept
{
	if (exe_size < 0x800) {
		return -1;
	}

	const psxexe_hdr_t* psx = reinterpret_cast<const psxexe_hdr_t*>(exe);
	uint32_t addr = byteswap_if_be_t(psx->exec.t_addr);
	const uint32_t size = exe_size - 0x800;

	addr &= 0x1fffff;
	if (addr < 0x10000 || size > 0x1f0000 || addr + size > 0x200000) {
		return -1;
	}

	void* pIOP = psx_get_iop_state(state->emu);
	iop_upload_to_ram(pIOP, addr, exe + 0x800, size);

	if (!state->meta_state->refresh) {
		if (strncasecmp((const char*)exe + 113, "Europe", 6) == 0) {
			state->meta_state->refresh = 50;
		}
		else {
			state->meta_state->refresh = 60;
		}
	}

	if (state->first) {
		void* pR3000 = iop_get_r3000_state(pIOP);
		r3000_setreg(pR3000, R3000_REG_PC, byteswap_if_be_t(psx->exec.pc0));
		r3000_setreg(pR3000, R3000_REG_GEN + 29, byteswap_if_be_t(psx->exec.s_ptr));
		state->first = false;
	}

	return 0;
}

static int psf_load_cb(void* context, const uint8_t* exe, size_t exe_size,
	const uint8_t* reserved, size_t reserved_size) noexcept
{
	psf_load_state* state = static_cast<psf_load_state*>(context);

	if (state->version == 1) {
		return psf1_load_callback(state, exe, exe_size, reserved, reserved_size);
	}
	return psf2fs_load_callback(state->psf2fs, exe, exe_size, reserved, reserved_size);
}

static int EMU_CALL virtual_readfile(void *context, const char *path, int offset, char *buffer, int length) noexcept
{
	return psf2fs_virtual_readfile(context, path, offset, buffer, length);
}

// Paths are UTF-8. On Windows, a path that is not valid UTF-8 is opened
// in the ANSI code page, for compatibility with older callers.
static FILE* open_binary_file(const char* path) noexcept
{
	if (path == nullptr) {
		return nullptr;
	}
#ifdef _WIN32
	// _SH_DENYNO allows the file to be opened several times
	const int size = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, path, -1, nullptr, 0);
	if (size > 0) {
		std::vector<wchar_t> wide;
		try {
			wide.resize(static_cast<size_t>(size));
		}
		catch (...) {
			return nullptr;
		}
		if (MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, path, -1, wide.data(), size) == size) {
			return _wfsopen(wide.data(), L"rb", _SH_DENYNO);
		}
	}
	return _fsopen(path, "rb", _SH_DENYNO);
#else
	return fopen(path, "rb");
#endif
}

// AKAO song (.akaom): played by OpenAkao, not by the PSX core
static bool is_akao_file(const char* path) noexcept
{
	FILE* handle = open_binary_file(path);
	if (handle == nullptr) {
		return false;
	}
	char magic[4] = {};
	const size_t read = fread(magic, 1, sizeof(magic), handle);
	fclose(handle);
	return read == sizeof(magic) && memcmp(magic, "AKM\0", 4) == 0;
}

#ifdef _WIN32
// UTF-8 path to UTF-16, false when not valid UTF-8 (the path is then in the ANSI code page)
static bool to_wide(const char* path, std::vector<wchar_t>& wide)
{
	const int size = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, path, -1, nullptr, 0);
	if (size <= 0) {
		return false;
	}
	wide.resize(static_cast<size_t>(size));
	return MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, path, -1, wide.data(), size) == size;
}
#endif

static FILE* create_binary_file(const char* path)
{
#ifdef _WIN32
	std::vector<wchar_t> wide;
	if (to_wide(path, wide)) {
		return _wfsopen(wide.data(), L"wb", _SH_DENYWR);
	}
	return _fsopen(path, "wb", _SH_DENYWR);
#else
	return fopen(path, "wb");
#endif
}

// Replaces path by from (same folder), keeping the permissions of path (POSIX)
static bool replace_file(const char* from, const char* path)
{
#ifdef _WIN32
	std::vector<wchar_t> wide_from, wide_path;
	if (to_wide(from, wide_from) && to_wide(path, wide_path)) {
		return MoveFileExW(wide_from.data(), wide_path.data(), MOVEFILE_REPLACE_EXISTING) != 0;
	}
	return MoveFileExA(from, path, MOVEFILE_REPLACE_EXISTING) != 0;
#else
	struct stat st;
	if (stat(path, &st) == 0) {
		chmod(from, st.st_mode & 07777);
	}
	return rename(from, path) == 0;
#endif
}

static void remove_file(const char* path)
{
#ifdef _WIN32
	std::vector<wchar_t> wide;
	if (to_wide(path, wide)) {
		_wremove(wide.data());
		return;
	}
#endif
	remove(path);
}

static std::string trim(const std::string& s)
{
	const char* blanks = " \t";
	const size_t a = s.find_first_not_of(blanks);
	if (a == std::string::npos) {
		return std::string();
	}
	return s.substr(a, s.find_last_not_of(blanks) - a + 1);
}

// Name of a tag line (before '='), trimmed and in lowercase; "" when not a tag
static std::string tag_line_name(const std::string& line)
{
	const size_t eq = line.find('=');
	if (eq == std::string::npos) {
		return std::string();
	}
	std::string name = trim(line.substr(0, eq));
	std::transform(name.begin(), name.end(), name.begin(),
		[](unsigned char c) { return static_cast<char>(std::tolower(c)); });
	return name;
}

/*
 * Changes tags of a PSF file: replaced where they are, else added; an empty value removes the
 * tag. The other tags are kept as written (lines ending with "\n"). nullptr, else the error.
 */
static const char* write_psf_tags(const char* path, const std::vector<std::pair<std::string, std::string>>& tags)
{
	for (const auto& t : tags) {
		if (trim(t.first).empty() || t.first.find_first_of("=\r\n") != std::string::npos) {
			return "Invalid tag name";
		}
	}

	std::vector<uint8_t> file;
	FILE* f = open_binary_file(path);
	if (f == nullptr) {
		return "Failed to open file";
	}
	uint8_t buffer[65536];
	size_t n;
	while ((n = fread(buffer, 1, sizeof(buffer), f)) > 0) {
		file.insert(file.end(), buffer, buffer + n);
	}
	const bool read_error = ferror(f) != 0;
	fclose(f);
	if (read_error) {
		return "Failed to read file";
	}
	if (file.size() < 16 || memcmp(file.data(), "PSF", 3) != 0) {
		return "Not a PSF file";
	}
	auto u32 = [&file](size_t o) {
		return static_cast<uint64_t>(file[o]) | (static_cast<uint64_t>(file[o + 1]) << 8)
			| (static_cast<uint64_t>(file[o + 2]) << 16) | (static_cast<uint64_t>(file[o + 3]) << 24);
	};
	const uint64_t tags_start = 16 + u32(4) + u32(8);
	if (tags_start > file.size()) {
		return "Truncated PSF file";
	}
	const size_t start_of_tags = static_cast<size_t>(tags_start);
	const bool has_tags = file.size() - start_of_tags >= 5 && memcmp(&file[start_of_tags], "[TAG]", 5) == 0;
	if (!has_tags && file.size() != start_of_tags) {
		return "Unknown data after the program";
	}

	// The lines of the tags ("\n" or "\r" ends a line, as psflib reads them)
	std::vector<std::string> lines;
	if (has_tags) {
		const std::string text(file.begin() + static_cast<long>(start_of_tags) + 5, file.end());
		size_t start = 0;
		while (start < text.size()) {
			size_t end = text.find_first_of("\r\n", start);
			if (end == std::string::npos) {
				end = text.size();
			}
			if (end > start) {
				lines.push_back(text.substr(start, end - start));
			}
			start = end + 1;
		}
	}
	for (const auto& t : tags) {
		std::string name = trim(t.first);
		std::transform(name.begin(), name.end(), name.begin(),
			[](unsigned char c) { return static_cast<char>(std::tolower(c)); });
		// Replaced where it was, else added at the end; a multi-line value is one line per line
		size_t position = lines.size();
		for (size_t i = lines.size(); i-- > 0;) {
			if (tag_line_name(lines[i]) == name) {
				lines.erase(lines.begin() + static_cast<long>(i));
				position = i;
			}
		}
		position = std::min(position, lines.size());
		size_t start = 0;
		while (start < t.second.size()) {
			size_t end = t.second.find_first_of("\r\n", start);
			if (end == std::string::npos) {
				end = t.second.size();
			}
			if (end > start) {
				lines.insert(lines.begin() + static_cast<long>(position++), name + "=" + t.second.substr(start, end - start));
			}
			start = end + 1;
		}
	}

	std::string text;
	for (const std::string& line : lines) {
		if (!trim(line).empty()) {
			text += line + "\n";
		}
	}
	file.resize(start_of_tags);
	if (!text.empty()) {
		const char tag_marker[] = "[TAG]";
		file.insert(file.end(), tag_marker, tag_marker + 5);
		file.insert(file.end(), text.begin(), text.end());
	}

	// Written next to the file, then put in its place
	const std::string temporary = std::string(path) + ".tmp";
	f = create_binary_file(temporary.c_str());
	if (f == nullptr) {
		return "Failed to create the temporary file";
	}
	const bool written = fwrite(file.data(), 1, file.size(), f) == file.size();
	if (fclose(f) != 0 || !written) {
		remove_file(temporary.c_str());
		return "Failed to write the temporary file";
	}
	if (!replace_file(temporary.c_str(), path)) {
		remove_file(temporary.c_str());
		return "Failed to replace the file";
	}
	return nullptr;
}

static void * psf_file_fopen(void * context, const char* uri) noexcept
{
	(void)context;
	return open_binary_file(uri);
}

static size_t psf_file_fread(void* buffer, size_t size, size_t count, void* handle) noexcept
{
	return fread(buffer, size, count, static_cast<FILE*>(handle));
}

static int psf_file_fseek(void* handle, int64_t offset, int whence) noexcept
{
	return fseek(static_cast<FILE*>(handle), static_cast<long>(offset), whence);
}

static int psf_file_fclose(void* handle) noexcept
{
	return fclose(static_cast<FILE*>(handle));
}

static long psf_file_ftell(void* handle) noexcept
{
	return ftell(static_cast<FILE*>(handle));
}

static void print_message(void* context, const char* message) noexcept
{
	if (context == nullptr || message == nullptr) {
		return;
	}

	// Called from psflib (C code): no exception may propagate. The status
	// is informative only, so a message that cannot be stored is dropped.
	try {
		static_cast<std::string*>(context)->append(message);
	}
	catch (...) {
	}
}

// Process-wide emulator core state, shared by all Psf instances
static std::atomic<bool> psx_core_was_initialized(false);
static bool psx_core_plays_psf2 = false;
static uint8_t bios[HEBIOS_SIZE] = {};

static bool bios_env_is_valid(const char* name) noexcept
{
	char value[100] = {};
	if (bios_getenv(name, value, sizeof(value)) != 0) {
		return false;
	}
	for (const char* c = value; *c != '\0'; ++c) {
		if (!std::isxdigit(static_cast<unsigned char>(*c))) {
			return false;
		}
	}
	return true;
}

static bool set_psx_core_bios(std::vector<uint8_t>& temp_bios) noexcept
{
	bios_set_image(temp_bios.data(), HEBIOS_SIZE);

	char ps2preboot[2] = {};
	const bool has_ps2preboot = bios_getenv("ps2preboot", ps2preboot, sizeof(ps2preboot)) == 0;
	if (!bios_env_is_valid("ps1preboot") || (has_ps2preboot && !bios_env_is_valid("ps2preboot"))) {
		if (psx_core_was_initialized) {
			bios_set_image(&bios[0], HEBIOS_SIZE);
		}
		else {
			bios_set_image(nullptr, 0);
		}
		return false;
	}

	memcpy(&bios[0], temp_bios.data(), HEBIOS_SIZE);
	bios_set_image(&bios[0], HEBIOS_SIZE);

	psx_core_was_initialized = psx_init() == 0;
	psx_core_plays_psf2 = has_ps2preboot;

	return psx_core_was_initialized;
}

bool Psf::initialize_psx_core(const char* bios_path) noexcept
{
	if (bios_path == nullptr) {
		return false;
	}

	std::vector<uint8_t> temp_bios;
	try {
		temp_bios.resize(HEBIOS_SIZE);
	}
	catch (...) {
		return false;
	}

	FILE* handle = open_binary_file(bios_path);
	if (handle == nullptr) {
		return false;
	}

	const size_t bytes_read = fread(temp_bios.data(), sizeof(uint8_t), HEBIOS_SIZE, handle);
	fclose(handle);

	if (bytes_read != sizeof(uint8_t) * HEBIOS_SIZE) {
		return false;
	}

	return set_psx_core_bios(temp_bios);
}

bool Psf::initialize_psx_core_from_memory(const void* bios_data, size_t bios_size) noexcept
{
	if (bios_data == nullptr || bios_size == 0) {
		return false;
	}

	std::vector<uint8_t> temp_bios;
	try {
		temp_bios.resize(HEBIOS_SIZE);
	}
	catch (...) {
		return false;
	}

	if (bios_size == HEBIOS_SIZE) { // Uncompressed image
		memcpy(temp_bios.data(), bios_data, HEBIOS_SIZE);
	} else { // zlib compressed
		uLongf size = HEBIOS_SIZE;
		if (static_cast<uLong>(bios_size) != bios_size
			|| uncompress(temp_bios.data(), &size, static_cast<const Bytef*>(bios_data), static_cast<uLong>(bios_size)) != Z_OK
			|| size != HEBIOS_SIZE) {
			return false;
		}
	}

	return set_psx_core_bios(temp_bios);
}

bool Psf::initialize_psx_core_embedded() noexcept
{
#ifdef OPENPSF_EMBED_OPENBIOS
	return initialize_psx_core_from_memory(openbios_zlib, sizeof(openbios_zlib));
#else
	return false;
#endif
}

// Embedded BIOS when no BIOS was given before the first PSF file, once for all threads
static bool initialize_psx_core_on_demand() noexcept
{
	static std::mutex mutex;
	try {
		std::lock_guard<std::mutex> lock(mutex);
		if (!psx_core_was_initialized) {
			Psf::initialize_psx_core_embedded();
		}
	}
	catch (...) {
	}
	return psx_core_was_initialized;
}

struct Psf::Impl
{
	uint8_t compat;
	bool reverb;
	const bool suppress_opening_silence;
	const int end_silence_seconds;
	bool no_loop, eof;
	bool opening_silence_suppressed;
	size_t psx_state_size;
	char* psx_state, *psx_initial_state;
	int16_t* sample_buffer;
	CircularBuffer silence_test_buffer;
	void* psf2fs;
	int err;
	uint8_t psf_version;
	unsigned int data_written;
	unsigned int lookahead_frames;
	bool sound_heard;
	unsigned int song_len, fade_len;
	uint16_t samplerate;
	const char* last_error;
	std::string last_status;
	psf_info_meta_state info_state;
	bool is_open;
	bool metadata_only;
	psf_file_callbacks psf_file_system;
	// AKAO song: everything goes to akao
	bool akao_song;
	std::unique_ptr<OpenAkao> akao;
	char akao_error[256]; // Copy of an error of an AKAO player, for last_error

	Impl(PsfFlags flags, int end_silence_seconds);
	~Impl();
	Impl(const Impl&) = delete;
	Impl& operator=(const Impl&) = delete;

	void close() noexcept;
	bool open(const char* p_path, bool infinite, int default_length, int default_fade);
	bool open_metadata(const char* p_path, int default_length, int default_fade);
	void set_file_system() noexcept;
	const char* get_tag(const char* tag_name) const;
	int get_tag_count() const noexcept;
	const char* get_tag_name(int index) const noexcept;
	const char* get_tag_value(int index) const noexcept;
	int decode(int16_t* data, int sample_count);
	bool rewind() noexcept;
	int get_sample_count() const noexcept;
	int get_sample_rate() const noexcept;
	int get_channel_count() const noexcept;
	int get_bits_per_sample() const noexcept;
	const char* get_last_error() const noexcept;
	const char* get_last_status() const noexcept;

	uint8_t open_version(const char* path) noexcept;
	bool open_akao(const char* p_path, bool tags_only, bool infinite, int default_length, int default_fade);
	bool check_akao() noexcept;
	bool akao_result(bool ok, const OpenAkao& player) noexcept;
	unsigned int ms_to_samples(unsigned int ms) const noexcept;
	bool render_discarded(unsigned int count, unsigned int& done, int16_t* scratch = nullptr) noexcept;
	bool skip_frames(unsigned int count, unsigned int& done) noexcept;
};

Psf::Impl::Impl(PsfFlags flags, int end_silence_seconds) :
	compat(flags & Debug ? IOP_COMPAT_HARSH : IOP_COMPAT_FRIENDLY), reverb(!(flags & NoReverb)),
	suppress_opening_silence(flags & SuppressOpeningSilence),
	end_silence_seconds(end_silence_seconds), no_loop(true),
	eof(false), opening_silence_suppressed(false),
	psx_state_size(0), psx_state(nullptr), psx_initial_state(nullptr),
	silence_test_buffer(0), psf2fs(nullptr), err(0),
	psf_version(0), data_written(0), lookahead_frames(0), sound_heard(false),
	song_len(0), fade_len(0),
	samplerate(0), last_error(""),
	info_state(psf_info_meta_state()),
	is_open(false), metadata_only(false), akao_song(false), akao_error()
{
	sample_buffer = new int16_t[PSF_MAX_SAMPLE_COUNT * PSF_CHANNEL_COUNT];
}

Psf::Impl::~Impl()
{
	close();
	if (psf2fs != nullptr) {
		psf2fs_delete(psf2fs);
	}
	if (psx_state != nullptr) {
		delete[] psx_state;
	}
	if (psx_initial_state != nullptr) {
		delete[] psx_initial_state;
	}
	delete[] sample_buffer;
}

void Psf::Impl::close() noexcept
{
	if (akao_song) {
		akao->close();
		akao_song = false;
	}
	is_open = false;
	metadata_only = false;
	info_state.tags.clear();
	song_len = 0;
	fade_len = 0;
}

void Psf::Impl::set_file_system() noexcept
{
	psf_file_system = {
		"\\/|:",
		nullptr,
		psf_file_fopen,
		psf_file_fread,
		psf_file_fseek,
		psf_file_fclose,
		psf_file_ftell
	};
}

bool Psf::Impl::open_akao(const char* p_path, bool tags_only, bool infinite, int default_length, int default_fade)
{
	close();
	if (akao == nullptr) {
		akao.reset(new (std::nothrow) OpenAkao());
		if (akao == nullptr) {
			last_error = "Out of memory";
			return false;
		}
	}
	akao->set_reverb(reverb);
	last_status.clear();
	const bool opened = tags_only ? akao->open_tags(p_path, default_length, default_fade)
		: akao->open(p_path, infinite, default_length, default_fade);
	if (!opened) {
		return akao_result(false, *akao);
	}
	akao_song = true;
	metadata_only = tags_only;
	is_open = true;
	return true;
}

// Keeps the error of player when ok is false
bool Psf::Impl::akao_result(bool ok, const OpenAkao& player) noexcept
{
	if (!ok) {
		snprintf(akao_error, sizeof(akao_error), "%s", player.get_last_error());
		last_error = akao_error;
	}
	return ok;
}

// For the calls that only AKAO songs have
bool Psf::Impl::check_akao() noexcept
{
	last_error = "";
	if (!akao_song) {
		last_error = !is_open ? "Not opened" : "Not an AKAO song";
		return false;
	}
	return true;
}

bool Psf::Impl::open_metadata(const char* p_path, int default_length, int default_fade)
{
	last_error = "";
	if (is_akao_file(p_path)) {
		return open_akao(p_path, true, false, default_length, default_fade);
	}

	close();

	set_file_system();

	const uint8_t version = open_version(p_path);

	if (version == 0) {
		last_error = "Failed to open PSF file";
		return false;
	}

	if (version > 2) {
		last_error = "Not a PSF1 or PSF2 file";
		return false;
	}

	// psx_state, when allocated, is for psf_version: open() reallocates it
	// only when the version changes, so it must not change under it
	if (psx_state != nullptr && version != psf_version) {
		delete[] psx_state;
		delete[] psx_initial_state;
		psx_state = nullptr;
		psx_initial_state = nullptr;
	}
	psf_version = version;
	samplerate = psf_version == 2 ? 48000 : 44100;

	last_status.clear();
	info_state = psf_info_meta_state();

	const int ret = psf_load(p_path, &psf_file_system, 0, nullptr, nullptr, psf_info_meta, &info_state, 0, print_message, &last_status);

	if (ret < 0) {
		last_error = "Invalid PSF file";
		return false;
	}

	if (!info_state.tag_song_ms) {
		info_state.tag_song_ms = default_length;
		info_state.tag_fade_ms = default_fade;
	}
	song_len = ms_to_samples(info_state.tag_song_ms);
	fade_len = ms_to_samples(info_state.tag_fade_ms);

	metadata_only = true;
	is_open = true;

	return true;
}

uint8_t Psf::Impl::open_version(const char* path) noexcept
{
	void* handle = psf_file_system.fopen(psf_file_system.context, path);
	if (handle == nullptr) {
		last_error = "Failed to open file";
		return 0;
	}

	psf_file_system.fseek(handle, 3, SEEK_SET);
	uint8_t version = 0;
	psf_file_system.fread(&version, 1, 1, handle);
	psf_file_system.fclose(handle);
	return version;
}

bool Psf::Impl::open(const char* p_path, bool infinite, int default_length, int default_fade)
{
	last_error = "";
	if (is_akao_file(p_path)) {
		return open_akao(p_path, false, infinite, default_length, default_fade);
	}
	if (!psx_core_was_initialized && !initialize_psx_core_on_demand()) {
		last_error = "Please initialize PSX Core first";
		return false;
	}

	close();

	set_file_system();

	const uint8_t previous_version = psf_version;
	psf_version = open_version(p_path);

	if (psf_version == 0) {
		last_error = "Failed to open PSF file";
		return false;
	}

	if (psf_version > 2) {
		last_error = "Not a PSF1 or PSF2 file";
		return false;
	}

	if (psf_version == 2 && !psx_core_plays_psf2) {
		last_error = "The BIOS cannot play PSF2 files (they need hebios.bin, see initialize_psx_core())";
		return false;
	}

	samplerate = psf_version == 2 ? 48000 : 44100;
	no_loop = !infinite;
	psx_state_size = psx_get_state_size(psf_version);

	if (psx_state != nullptr && psf_version != previous_version) {
		delete[] psx_state;
		if (psx_initial_state != nullptr) {
			delete[] psx_initial_state;
		}
		psx_state = nullptr;
	}
	if (psx_state == nullptr) {
		psx_state = new char[psx_state_size];
		psx_initial_state = new char[psx_state_size];
	}

	psx_clear_state(psx_state, psf_version);

	last_status.clear();

	info_state = psf_info_meta_state();

	psf_load_state state;

	state.version = psf_version;
	state.meta_state = &info_state;

	if (psf_version == 1) {
		state.emu = psx_state;
		state.first = true;
	}
	else {
		if (psf2fs != nullptr) {
			psf2fs_delete(psf2fs);
		}

		psf2fs = psf2fs_create();
		if (psf2fs == nullptr) {
			last_error = "Cannot create psf2fs";
			return false;
		}

		state.psf2fs = psf2fs;
	}

	const int ret = psf_load(p_path, &psf_file_system, 0, psf_load_cb, &state, psf_info_meta, &info_state, 0, print_message, &last_status);

	if (ret < 0) {
		last_error = "Invalid PSF file";
		return false;
	}

	last_status.append("\nPSF Version: ");
	last_status.append(psf_version == 1 ? "1" : "2");
	last_status.append(", refresh: ");
	last_status.append(info_state.refresh == 50 ? "50" : (info_state.refresh == 60 ? "60" : "0"));

	if (!info_state.tag_song_ms) {
		info_state.tag_song_ms = default_length;
		info_state.tag_fade_ms = default_fade;
	}

	if (info_state.tag_song_ms) {
		song_len = ms_to_samples(info_state.tag_song_ms);
		fade_len = ms_to_samples(info_state.tag_fade_ms);
	}
	else if (no_loop) {
		last_error = "No song duration found";
		return false;
	}

	if (info_state.refresh) {
		psx_set_refresh(psx_state, info_state.refresh);
	}

	if (psf_version == 2) {
		psx_set_readfile(psx_state, virtual_readfile, psf2fs);
	}

	{
		void* pIOP = psx_get_iop_state(psx_state);
		iop_set_compat(pIOP, compat);
		spu_enable_reverb(iop_get_spu_state(pIOP), reverb);
	}

	eof = false;
	err = 0;
	data_written = 0;
	lookahead_frames = 0;
	sound_heard = false;
	opening_silence_suppressed = false;

	if (end_silence_seconds > 0) {
		const unsigned end_skip_max = end_silence_seconds * samplerate;
		silence_test_buffer.resize(end_skip_max * 2);
	}

	memcpy(psx_initial_state, psx_state, psx_state_size);

	is_open = true;

	return true;
}

const char *Psf::Impl::get_tag(const char* tag_name) const
{
	if (akao_song) {
		return akao->get_tag(tag_name);
	}
	if (tag_name == nullptr) {
		return "";
	}
	const auto it = info_state.tags.find(lowercase(tag_name));
	return it != info_state.tags.end() ? it->second.c_str() : "";
}

int Psf::Impl::get_tag_count() const noexcept
{
	if (akao_song) {
		return akao->get_tag_count();
	}
	return static_cast<int>(info_state.tags.size());
}

const char* Psf::Impl::get_tag_name(int index) const noexcept
{
	if (akao_song) {
		return akao->get_tag_name(index);
	}
	if (index < 0 || index >= get_tag_count()) {
		return "";
	}
	return std::next(info_state.tags.begin(), index)->first.c_str();
}

const char* Psf::Impl::get_tag_value(int index) const noexcept
{
	if (akao_song) {
		return akao->get_tag_value(index);
	}
	if (index < 0 || index >= get_tag_count()) {
		return "";
	}
	return std::next(info_state.tags.begin(), index)->second.c_str();
}

int Psf::Impl::get_sample_count() const noexcept
{
	if (akao_song) {
		return akao->get_sample_count();
	}
	return song_len + fade_len;
}

int Psf::Impl::get_sample_rate() const noexcept
{
	if (akao_song) {
		return akao->get_sample_rate();
	}
	return samplerate;
}

int Psf::Impl::get_channel_count() const noexcept
{
	if (akao_song) {
		return akao->get_channel_count();
	}
	return PSF_CHANNEL_COUNT;
}

int Psf::Impl::get_bits_per_sample() const noexcept
{
	if (akao_song) {
		return akao->get_bits_per_sample();
	}
	return 16;
}

const char* Psf::Impl::get_last_error() const noexcept
{
	return last_error;
}

const char* Psf::Impl::get_last_status() const noexcept
{
	return last_status.c_str();
}

int Psf::Impl::decode(int16_t* data, int sample_count)
{
	last_error = "";
	if (akao_song) {
		const int written = akao->decode(data, sample_count);
		akao_result(written >= 0, *akao);
		return written;
	}
	if (!is_open || sample_count < 0) {
		last_error = !is_open ? "Not opened" : "Negative sample_count";
		return -1;
	}

	if (metadata_only) {
		last_error = "Opened for metadata only";
		return -1;
	}

	if (err <= -2) {
		last_error = "PSX unrecoverable error";
		return -1;
	}

	if (sample_count == 0 || ((err == -1 || eof) && !silence_test_buffer.data_available())) {
		return 0;
	}

	if (data != nullptr && sample_count > PSF_MAX_SAMPLE_COUNT) {
		sample_count = PSF_MAX_SAMPLE_COUNT;
	}

	unsigned int remainder = 0, written = 0, samples = static_cast<unsigned int>(sample_count);
	int16_t* safe_buffer = data == nullptr ? sample_buffer : data;
	int16_t* source_buffer = safe_buffer;

	if (suppress_opening_silence && !opening_silence_suppressed) { // ohcrap
		unsigned int silence = 0;
		const unsigned start_skip_max = 30 * samplerate;

		while (silence < start_skip_max) {
			unsigned int samples_to_render = samples > PSF_MAX_SAMPLE_COUNT ? PSF_MAX_SAMPLE_COUNT : samples;
			err = psx_execute(psx_state, 0x7FFFFFFF, safe_buffer, &samples_to_render, 0);
			if (err <= -2) {
				last_error = "PSX unrecoverable error (opening silence)";
				return -1;
			}

			// Test silence
			unsigned int i = 0;

			for (; i < samples_to_render; ++i) {
				if (safe_buffer[i * PSF_CHANNEL_COUNT] || safe_buffer[i * PSF_CHANNEL_COUNT + 1]) {
					break;
				}
			}

			if (i < samples_to_render) {
				remainder = samples_to_render - i;
				// Move the first non-silent samples to the start of the buffer:
				// everything below renders up to `samples` frames from
				// source_buffer, which must therefore stay at safe_buffer
				// (an offset would write past the end of the caller's buffer).
				if (i > 0) {
					memmove(safe_buffer, &safe_buffer[i * PSF_CHANNEL_COUNT],
						remainder * PSF_CHANNEL_COUNT * sizeof(int16_t));
				}
				break;
			}

			if (err == -1 || samples_to_render == 0) {
				// Nothing more to render: avoid looping forever
				eof = true;
				break;
			}

			silence += i;
		}

		// Timeout
		if (silence >= start_skip_max) {
			eof = true;
			last_error = "Cannot skip opening silence";
			return -2;
		}

		opening_silence_suppressed = true;

		if (err == -1) {
			eof = true;
		}
	}

	if (no_loop) {
		// No more data
		if (song_len + fade_len <= data_written) {
			return 0;
		}

		const unsigned int remaining_to_write = song_len + fade_len - data_written;

		if (remaining_to_write < samples) {
			samples = remaining_to_write;
		}
		if (remainder > samples) {
			remainder = samples;
		}
	}

	if (data != nullptr && end_silence_seconds > 0) {
		if (!eof) {
			unsigned int free_space = silence_test_buffer.free_space() / PSF_CHANNEL_COUNT;
			const unsigned int wanted = lookahead_frames + samples;

			while (free_space > 0) {
				if (remainder == 0
					&& silence_test_buffer.data_available() / PSF_CHANNEL_COUNT >= wanted
					&& (!sound_heard || !silence_test_buffer.test_silence())) {
					break;
				}
				unsigned int samples_to_render;
				if (remainder > 0) {
					samples_to_render = remainder;
					remainder = 0;
				}
				else {
					samples_to_render = free_space;
					if (samples_to_render > samples) {
						samples_to_render = samples;
					}
					err = psx_execute(psx_state, 0x7FFFFFFF, source_buffer, &samples_to_render, 0);
					if (err <= -2) {
						last_error = "PSX unrecoverable error (end silence)";
						return -1;
					}
					if (samples_to_render == 0) {
						eof = true;
						break;
					}
				}
				silence_test_buffer.write(source_buffer, samples_to_render * PSF_CHANNEL_COUNT);
				free_space -= samples_to_render;
				if (!sound_heard && !silence_test_buffer.test_silence()) {
					sound_heard = true;
				}
				if (err == -1) {
					eof = true;
					break;
				}
			}
			if (lookahead_frames < static_cast<unsigned int>(end_silence_seconds) * samplerate) {
				lookahead_frames += samples;
			}
		}

		if (silence_test_buffer.test_silence()
			&& (eof || silence_test_buffer.free_space() == 0)) {
			eof = true;
			return 0;
		}

		written = silence_test_buffer.data_available() / PSF_CHANNEL_COUNT;
		if (written > samples) {
			written = samples;
		}
		silence_test_buffer.read(source_buffer, written * PSF_CHANNEL_COUNT);
	}
	else if (data == nullptr) {
		written = remainder;
		if (written < samples) {
			written += silence_test_buffer.skip((samples - written) * PSF_CHANNEL_COUNT) / PSF_CHANNEL_COUNT;
		}
		if (written < samples && !eof) {
			unsigned int done = 0;
			if (!skip_frames(samples - written, done)) {
				return -1;
			}
			written += done;
		}
	}
	else {
		if (remainder > 0) {
			written = remainder;
		}
		else {
			written = samples;
			source_buffer = data;
			err = psx_execute(psx_state, 0x7FFFFFFF, data, &written, 0);
			if (err <= -2) {
				last_error = "PSX unrecoverable error";
				return -1;
			}
			if (written == 0 || err == -1) {
				eof = true;
			}
		}
	}

	const unsigned int d_start = data_written;
	data_written += written;

	if (data == nullptr || written == 0) {
		return written;
	}

	if (no_loop && data_written > song_len) {
		int16_t* samples_a = source_buffer;
		unsigned int n;
		for (n = d_start; n < data_written; ++n) {
			if (n > song_len) {
				if (n >= song_len + fade_len) {
					samples_a[0] = 0;
					samples_a[1] = 0;
				}
				else {
					const int64_t cur = static_cast<int64_t>(song_len + fade_len - n);
					const int64_t total_fade = static_cast<int64_t>(fade_len);
					samples_a[0] = static_cast<int16_t>((static_cast<int64_t>(samples_a[0]) * cur) / total_fade);
					samples_a[1] = static_cast<int16_t>((static_cast<int64_t>(samples_a[1]) * cur) / total_fade);
				}
			}
			samples_a += 2;
		}
	}

	if (source_buffer != data) {
		memmove(data, source_buffer, written * sizeof(int16_t) * PSF_CHANNEL_COUNT);
	}

	return written;
}

bool Psf::Impl::rewind() noexcept
{
	last_error = "";
	if (akao_song) {
		return akao_result(akao->rewind(), *akao);
	}
	if (!is_open) {
		last_error = "Not opened";
		return false;
	}
	if (metadata_only) {
		last_error = "Opened for metadata only";
		return false;
	}
	// Reinitialize decode // FIXME: verify
	memcpy(psx_state, psx_initial_state, psx_state_size);

	eof = false;
	err = 0;
	data_written = 0;
	lookahead_frames = 0;
	sound_heard = false;
	opening_silence_suppressed = false;
	silence_test_buffer.reset();

	return true;
}

bool Psf::is_our_path(const char* p_full_path, const char* p_extension) noexcept
{
	if (p_extension == nullptr) {
		return false;
	}
	return !strcasecmp(p_extension, "psf") || !strcasecmp(p_extension, "minipsf") ||
		!strcasecmp(p_extension, "psf2") || !strcasecmp(p_extension, "minipsf2") ||
		!strcasecmp(p_extension, "akaom");
}

bool Psf::Impl::skip_frames(unsigned int count, unsigned int& done) noexcept
{
	const unsigned int warmup = 2 * samplerate;
	const unsigned int fast_count = (count > warmup ? count - warmup : 0) & ~1u;
	unsigned int done_fast = 0, done_warm = 0;

	done = 0;
	if (fast_count > 0) {
		void* spu = iop_get_spu_state(psx_get_iop_state(psx_state));
		spu_enable_main(spu, 0);
		spu_enable_reverb(spu, 0);
		const bool ok = render_discarded(fast_count, done_fast);
		spu_enable_main(spu, 1);
		spu_enable_reverb(spu, reverb);
		if (!ok) {
			return false;
		}
	}
	if (!eof && !render_discarded(count - done_fast, done_warm, sample_buffer)) {
		return false;
	}
	done = done_fast + done_warm;
	return true;
}

bool Psf::Impl::render_discarded(unsigned int count, unsigned int& done, int16_t* scratch) noexcept
{
	done = 0;
	while (done < count) {
		unsigned int step = count - done;
		if (scratch != nullptr && step > PSF_MAX_SAMPLE_COUNT) {
			step = PSF_MAX_SAMPLE_COUNT;
		}
		err = psx_execute(psx_state, 0x7FFFFFFF, scratch, &step, 0);
		if (err <= -2) {
			last_error = "PSX unrecoverable error";
			return false;
		}
		done += step;
		if (step == 0 || err == -1) {
			eof = true;
			break;
		}
	}
	return true;
}

unsigned int Psf::Impl::ms_to_samples(unsigned int ms) const noexcept
{
	return static_cast<long long>(ms) * static_cast<long long>(samplerate) / 1000;
}

static const char* const moved_from_error = "Psf object was moved from";

Psf::Psf(PsfFlags flags, int end_silence_seconds) :
	impl(std::make_unique<Impl>(flags, end_silence_seconds))
{
}

Psf::~Psf() = default;
Psf::Psf(Psf&& other) noexcept = default;
Psf& Psf::operator=(Psf&& other) noexcept = default;

void Psf::close() noexcept
{
	if (impl) {
		impl->close();
	}
}

bool Psf::open(const char* p_path, bool infinite, int default_length, int default_fade)
{
	return impl ? impl->open(p_path, infinite, default_length, default_fade) : false;
}

bool Psf::open_metadata(const char* p_path, int default_length, int default_fade)
{
	return impl ? impl->open_metadata(p_path, default_length, default_fade) : false;
}

const char* Psf::get_tag(const char* tag_name) const
{
	return impl ? impl->get_tag(tag_name) : "";
}

int Psf::get_tag_count() const noexcept
{
	return impl ? impl->get_tag_count() : 0;
}

const char* Psf::get_tag_name(int index) const noexcept
{
	return impl ? impl->get_tag_name(index) : "";
}

const char* Psf::get_tag_value(int index) const noexcept
{
	return impl ? impl->get_tag_value(index) : "";
}

int Psf::decode(int16_t* data, int sample_count)
{
	return impl ? impl->decode(data, sample_count) : -1;
}

bool Psf::write_tags(const char* p_path, const char* const* tag_names, const char* const* tag_values, int count) noexcept
{
	if (!impl) {
		return false;
	}
	try {
		impl->last_error = "";
		if (p_path == nullptr || count < 0 || (count > 0 && (tag_names == nullptr || tag_values == nullptr))) {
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
		if (is_akao_file(p_path)) {
			OpenAkao writer;
			return impl->akao_result(writer.write_tags(p_path, tag_names, tag_values, count), writer);
		}
		const char* error = write_psf_tags(p_path, tags);
		if (error != nullptr) {
			impl->last_error = error;
			return false;
		}
		return true;
	}
	catch (...) {
		impl->last_error = "Out of memory";
		return false;
	}
}

bool Psf::rewind() noexcept
{
	return impl ? impl->rewind() : false;
}

bool Psf::set_tempo(int value, int transition_ms) noexcept
{
	return impl && impl->check_akao() && impl->akao_result(impl->akao->set_tempo(value, transition_ms), *impl->akao);
}

int Psf::get_tempo() const noexcept
{
	return impl && impl->akao_song ? impl->akao->get_tempo() : 0;
}

bool Psf::set_pitch(int value, int transition_ms) noexcept
{
	return impl && impl->check_akao() && impl->akao_result(impl->akao->set_pitch(value, transition_ms), *impl->akao);
}

int Psf::get_pitch() const noexcept
{
	return impl && impl->akao_song ? impl->akao->get_pitch() : 0;
}

bool Psf::set_track_mask(uint32_t mask) noexcept
{
	return impl && impl->check_akao() && impl->akao_result(impl->akao->set_track_mask(mask), *impl->akao);
}

uint32_t Psf::get_track_mask() const noexcept
{
	return impl && impl->akao_song ? impl->akao->get_track_mask() : 0;
}

bool Psf::set_skip_measure(unsigned int measure) noexcept
{
	return impl && impl->check_akao() && impl->akao_result(impl->akao->set_skip_measure(measure), *impl->akao);
}

unsigned int Psf::get_skip_measure() const noexcept
{
	return impl && impl->akao_song ? impl->akao->get_skip_measure() : 0;
}

bool Psf::set_muted_tracks(uint32_t mask) noexcept
{
	return impl && impl->check_akao() && impl->akao_result(impl->akao->set_muted_tracks(mask), *impl->akao);
}

uint32_t Psf::get_muted_tracks() const noexcept
{
	return impl && impl->akao_song ? impl->akao->get_muted_tracks() : 0;
}

uint32_t Psf::get_song_tracks() const noexcept
{
	return impl && impl->akao_song ? impl->akao->get_song_tracks() : 0;
}

int Psf::get_sample_count() const noexcept
{
	return impl ? impl->get_sample_count() : 0;
}

int Psf::get_sample_rate() const noexcept
{
	return impl ? impl->get_sample_rate() : 0;
}

int Psf::get_channel_count() const noexcept
{
	return impl ? impl->get_channel_count() : 0;
}

int Psf::get_bits_per_sample() const noexcept
{
	return impl ? impl->get_bits_per_sample() : 0;
}

const char* Psf::get_last_error() const noexcept
{
	return impl ? impl->get_last_error() : moved_from_error;
}

const char* Psf::get_last_status() const noexcept
{
	return impl ? impl->get_last_status() : "";
}
