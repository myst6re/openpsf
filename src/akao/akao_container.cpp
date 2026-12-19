#include "akao_container.h"

#include <algorithm>
#include <cctype>
#include <sys/stat.h>
#include <zlib.h>

#ifdef _WIN32
#  ifndef WIN32_LEAN_AND_MEAN
#    define WIN32_LEAN_AND_MEAN
#  endif
#  ifndef NOMINMAX
#    define NOMINMAX
#  endif
#  include <windows.h>
#  include <share.h>
#endif

constexpr uint32_t HEADER_SIZE = 0x14;
constexpr uint32_t MAX_UNCOMPRESSED_SIZE = 16 * 1024 * 1024;
constexpr int MAX_LIB_DEPTH = 10;

#ifdef _WIN32
// UTF-8 path to UTF-16, false when not valid UTF-8 (the path is then in the ANSI code page)
static bool to_wide(const char *path, std::vector<wchar_t> &wide)
{
    const int size = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, path, -1, nullptr, 0);
    if (size <= 0) {
        return false;
    }
    wide.resize(static_cast<size_t>(size));
    return MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, path, -1, wide.data(), size) == size;
}
#endif

FILE *akao_open_binary_file(const char *path) noexcept
{
    if (path == nullptr) {
        return nullptr;
    }
#ifdef _WIN32
    try {
        std::vector<wchar_t> wide;
        if (to_wide(path, wide)) {
            return _wfsopen(wide.data(), L"rb", _SH_DENYNO);
        }
    } catch (...) {
        return nullptr;
    }
    return _fsopen(path, "rb", _SH_DENYNO);
#else
    return fopen(path, "rb");
#endif
}

static FILE *create_binary_file(const char *path)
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
static bool replace_file(const char *from, const char *path)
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

static void remove_file(const char *path)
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

static uint32_t read_u32(const uint8_t *p) noexcept
{
    return uint32_t(p[0]) | (uint32_t(p[1]) << 8) | (uint32_t(p[2]) << 16) | (uint32_t(p[3]) << 24);
}

static bool read_file(const char *path, std::vector<uint8_t> &data)
{
    FILE *f = akao_open_binary_file(path);
    if (f == nullptr) {
        return false;
    }
    data.clear();
    uint8_t buffer[65536];
    size_t n;
    while ((n = fread(buffer, 1, sizeof(buffer), f)) > 0) {
        data.insert(data.end(), buffer, buffer + n);
    }
    const bool ok = ferror(f) == 0;
    fclose(f);
    return ok;
}

static std::string trim(const std::string &s)
{
    size_t a = 0, b = s.size();
    while (a < b && (s[a] == ' ' || s[a] == '\t' || s[a] == '\r'))
        ++a;
    while (b > a && (s[b - 1] == ' ' || s[b - 1] == '\t' || s[b - 1] == '\r'))
        --b;
    return s.substr(a, b - a);
}

static void parse_tags(const uint8_t *p, size_t size,
                       std::vector<std::pair<std::string, std::string>> &tags)
{
    if (size < 5 || memcmp(p, "[TAG]", 5) != 0) {
        return;
    }
    const std::string text(reinterpret_cast<const char *>(p) + 5, size - 5);
    size_t start = 0;
    while (start < text.size()) {
        size_t end = text.find('\n', start);
        if (end == std::string::npos) {
            end = text.size();
        }
        const std::string line = text.substr(start, end - start);
        const size_t eq = line.find('=');
        if (eq != std::string::npos) {
            std::string name = trim(line.substr(0, eq));
            std::transform(name.begin(), name.end(), name.begin(),
                           [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
            const std::string value = trim(line.substr(eq + 1));
            auto it = std::find_if(tags.begin(), tags.end(),
                                   [&name](const std::pair<std::string, std::string> &t) {
                                       return t.first == name;
                                   });
            if (it != tags.end()) {
                it->second += "\n" + value; // repeated name: joined
            } else if (!name.empty()) {
                tags.emplace_back(name, value);
            }
        }
        start = end + 1;
    }
}

bool akao_read_container(const char *path, AkaoContainer &out, std::string &error, bool tags_only)
{
    std::vector<uint8_t> file;
    if (!read_file(path, file)) {
        error = std::string("Cannot read ") + path;
        return false;
    }
    if (file.size() < HEADER_SIZE) {
        error = std::string("Not an OpenAKAO file: ") + path;
        return false;
    }
    if (memcmp(file.data(), "AKM\0", 4) == 0) {
        out.is_music = true;
    } else if (memcmp(file.data(), "AKI\0", 4) == 0) {
        out.is_music = false;
    } else {
        error = std::string("Not an OpenAKAO file: ") + path;
        return false;
    }
    out.version = file[4];
    out.driver = static_cast<AkaoDriver>(file[5]);
    if (out.version != 1) {
        error = std::string("Unsupported OpenAKAO file version: ") + path;
        return false;
    }
    if (out.driver != AkaoDriver::FF7 && out.driver != AkaoDriver::FF8) {
        error = std::string("Unknown driver: ") + path;
        return false;
    }
    const uint32_t usize = read_u32(&file[8]), zsize = read_u32(&file[12]),
                   crc = read_u32(&file[16]);
    if (zsize > file.size() - HEADER_SIZE) {
        error = std::string("Truncated file: ") + path;
        return false;
    }
    out.tags.clear();
    parse_tags(&file[HEADER_SIZE] + zsize, file.size() - HEADER_SIZE - zsize, out.tags);
    out.chunks.clear();
    if (tags_only) {
        return true;
    }

    if (uint32_t(crc32(0L, &file[HEADER_SIZE], zsize)) != crc) {
        error = std::string("CRC error: ") + path;
        return false;
    }
    if (usize > MAX_UNCOMPRESSED_SIZE) {
        error = std::string("File too big: ") + path;
        return false;
    }
    std::vector<uint8_t> raw(usize);
    uLongf dsize = usize;
    if (uncompress(raw.data(), &dsize, &file[HEADER_SIZE], zsize) != Z_OK || dsize != usize) {
        error = std::string("Cannot decompress ") + path;
        return false;
    }
    size_t o = 0;
    while (o + 8 <= raw.size()) {
        const uint32_t size = read_u32(&raw[o + 4]);
        if (size > raw.size() - o - 8) {
            error = std::string("Invalid chunk in ") + path;
            return false;
        }
        AkaoChunk chunk;
        memcpy(chunk.id, &raw[o], 4);
        chunk.data.assign(raw.begin() + o + 8, raw.begin() + o + 8 + size);
        out.chunks.push_back(std::move(chunk));
        o += 8 + size;
    }
    return true;
}

// Name of a tag line (before '='), trimmed and in lowercase; "" when not a tag
static std::string tag_line_name(const std::string &line)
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

bool akao_write_tags(const char *path, const std::vector<std::pair<std::string, std::string>> &tags,
                     std::string &error)
{
    for (const auto &t : tags) {
        if (trim(t.first).empty() || t.first.find_first_of("=\n") != std::string::npos) {
            error = "Invalid tag name: " + t.first;
            return false;
        }
    }
    std::vector<uint8_t> file;
    if (!read_file(path, file)) {
        error = std::string("Cannot read ") + path;
        return false;
    }
    if (file.size() < HEADER_SIZE
        || (memcmp(file.data(), "AKM\0", 4) != 0 && memcmp(file.data(), "AKI\0", 4) != 0)) {
        error = std::string("Not an OpenAKAO file: ") + path;
        return false;
    }
    const uint32_t zsize = read_u32(&file[12]);
    if (zsize > file.size() - HEADER_SIZE) {
        error = std::string("Truncated file: ") + path;
        return false;
    }
    const size_t tags_start = HEADER_SIZE + zsize;

    // The lines of the tags, the ones not changed kept as written
    std::vector<std::string> lines;
    if (file.size() - tags_start >= 5 && memcmp(&file[tags_start], "[TAG]", 5) == 0) {
        const std::string text(file.begin() + long(tags_start) + 5, file.end());
        size_t start = 0;
        while (start < text.size()) {
            size_t end = text.find('\n', start);
            if (end == std::string::npos) {
                end = text.size();
            }
            lines.push_back(text.substr(start, end - start));
            start = end + 1;
        }
    }
    for (const auto &t : tags) {
        std::string name = trim(t.first);
        std::transform(name.begin(), name.end(), name.begin(),
                       [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
        // Replaced where it was, else added at the end; a multi-line value is one line per line
        size_t position = lines.size();
        for (size_t i = lines.size(); i-- > 0;) {
            if (tag_line_name(lines[i]) == name) {
                lines.erase(lines.begin() + long(i));
                position = i;
            }
        }
        position = std::min(position, lines.size());
        size_t start = 0;
        while (start < t.second.size()) {
            size_t end = t.second.find('\n', start);
            if (end == std::string::npos) {
                end = t.second.size();
            }
            lines.insert(lines.begin() + long(position++),
                         name + "=" + t.second.substr(start, end - start));
            start = end + 1;
        }
    }

    std::string text;
    for (const std::string &line : lines) {
        if (!trim(line).empty()) {
            text += line + "\n";
        }
    }
    file.resize(tags_start);
    if (!text.empty()) {
        file.insert(file.end(), { '[', 'T', 'A', 'G', ']' });
        file.insert(file.end(), text.begin(), text.end());
    }

    // Written next to the file, then put in its place
    const std::string temporary = std::string(path) + ".tmp";
    FILE *f = create_binary_file(temporary.c_str());
    if (f == nullptr) {
        error = "Cannot write " + temporary;
        return false;
    }
    const bool written = fwrite(file.data(), 1, file.size(), f) == file.size();
    if (fclose(f) != 0 || !written) {
        remove_file(temporary.c_str());
        error = "Cannot write " + temporary;
        return false;
    }
    if (!replace_file(temporary.c_str(), path)) {
        remove_file(temporary.c_str());
        error = std::string("Cannot replace ") + path;
        return false;
    }
    return true;
}

static std::string directory_of(const std::string &path)
{
    size_t sep = path.find_last_of('/');
#ifdef _WIN32
    const size_t bs = path.find_last_of('\\');
    if (bs != std::string::npos && (sep == std::string::npos || bs > sep)) {
        sep = bs;
    }
#endif
    return sep == std::string::npos ? std::string() : path.substr(0, sep + 1);
}

static bool is_absolute(const std::string &path)
{
    if (!path.empty() && (path[0] == '/' || path[0] == '\\')) {
        return true;
    }
    return path.size() >= 2 && path[1] == ':';
}

// Libraries of a container, in loading order: _lib, _lib2, _lib3...
static std::vector<std::string> lib_names(const AkaoContainer &c)
{
    std::vector<std::string> libs;
    for (int n = 1; n < 100; ++n) {
        const std::string name = n == 1 ? "_lib" : "_lib" + std::to_string(n);
        auto it = std::find_if(
                c.tags.begin(), c.tags.end(),
                [&name](const std::pair<std::string, std::string> &t) { return t.first == name; });
        if (it == c.tags.end()) {
            if (n > 1) {
                break;
            }
            continue;
        }
        libs.push_back(it->second);
    }
    return libs;
}

static bool load_recursive(const std::string &path, AkaoSong &song, std::string &error, int depth,
                           bool top)
{
    if (depth > MAX_LIB_DEPTH) {
        error = "Too many nested libraries";
        return false;
    }
    AkaoContainer c;
    if (!akao_read_container(path.c_str(), c, error)) {
        return false;
    }
    if (top && !c.is_music) {
        error = "Not a music file (.akaom): " + path;
        return false;
    }
    if (!top && c.is_music) {
        error = "A library must be an instrument file (.akaoi): " + path;
        return false;
    }
    if (song.driver == AkaoDriver::None) {
        song.driver = c.driver;
    } else if (song.driver != c.driver) {
        error = "Library made for another game: " + path;
        return false;
    }
    for (const std::string &lib : lib_names(c)) {
        if (is_absolute(lib)) {
            error = "Absolute _lib path: " + path;
            return false;
        }
        const std::string lib_path = directory_of(path) + lib;
        if (!load_recursive(lib_path, song, error, depth + 1, false)) {
            return false;
        }
    }
    for (AkaoChunk &chunk : c.chunks) {
        song.chunks.push_back(std::move(chunk));
    }
    if (top) {
        song.tags = std::move(c.tags);
    }
    return true;
}

bool akao_load_song(const char *path, AkaoSong &out, std::string &error)
{
    out = AkaoSong();
    return load_recursive(path, out, error, 0, true);
}
