#pragma once

// Reads the .akaom / .akaoi container (docs/file-format.md)

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <utility>
#include <vector>

enum class AkaoDriver : uint8_t { None = 0, FF7 = 1, FF8 = 2 };

struct AkaoChunk
{
    char id[5] = {};
    std::vector<uint8_t> data;

    inline bool is(const char *ident) const noexcept { return memcmp(id, ident, 4) == 0; }
};

struct AkaoContainer
{
    bool is_music = false; // .akaom (true) or .akaoi (false)
    uint8_t version = 0;
    AkaoDriver driver = AkaoDriver::None;
    std::vector<AkaoChunk> chunks;
    // Tags in file order, names in lowercase
    std::vector<std::pair<std::string, std::string>> tags;
};

// A song with its libraries: every chunk to load, in loading order
// (libraries first, recursively), and the tags of the song file.
struct AkaoSong
{
    AkaoDriver driver = AkaoDriver::None;
    std::vector<AkaoChunk> chunks;
    std::vector<std::pair<std::string, std::string>> tags;
};

// Paths are UTF-8. Returns false and sets error on failure.
bool akao_read_container(const char *path, AkaoContainer &out, std::string &error,
                         bool tags_only = false);
bool akao_load_song(const char *path, AkaoSong &out, std::string &error);
FILE *akao_open_binary_file(const char *path) noexcept;
/*
 * Changes tags of a file: replaced where they are, else added; an empty value removes the tag.
 * The other tags are kept as written.
 */
bool akao_write_tags(const char *path, const std::vector<std::pair<std::string, std::string>> &tags,
                     std::string &error);
