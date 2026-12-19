/*
 * DeaDBeeF decoder plugin for the PSF files and the AKAO songs (.akaom, Final Fantasy VII and
 * VIII), using OpenPSF.
 *
 * PSF files need hebios.bin: the one set in the settings, else the one next to the file, else the
 * BIOS embedded in OpenPSF (OpenBIOS, PSF1 only). Their tags are UTF-8 (tag utf8, or every tag in
 * UTF-8), else CP1252. AKAO songs need no BIOS, their tags are always UTF-8.
 *
 * AKAO songs: the tracks to play are chosen per song with the field "akao tracks" (in Track
 * Properties, Metadata): "all", or track numbers and ranges counted from 0 ("0, 3, 5-7"), or a mask
 * ("0x2"). It is saved in the file as the tag _track_mask. The tracks of a song are shown in
 * Properties. At the song start, the field chooses the tracks as the game (FF8: the others not
 * loaded); changed during the playback, it mutes the tracks at once. The widget sets the tracks
 * heard over the field, without saving them.
 */

#define DDB_API_LEVEL 16
#include <deadbeef/deadbeef.h>

#include <openpsf/openpsf_c.h>

#include "akao_tracks.h"

#include <ctype.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#define CHANNELS 2
// Output in float: 32 bits per sample
#define FRAME_BYTES (4 * CHANNELS)
// Changes of "akao tracks" during the playback are checked every 0.1 s (at 44100 Hz)
#define TRACKS_CHECK_SAMPLES 4410

static DB_functions_t *deadbeef;
static DB_decoder_t plugin;
// Incremented at each configuration change (tempo, pitch), read by the playing songs
static atomic_int config_version;

/*
 * The emulator core (BIOS image and static tables) is process-wide and is initialized once: the
 * first valid hebios.bin found is kept, else the embedded BIOS.
 */
static uintptr_t core_mutex;
static bool core_initialized = false;

typedef struct
{
    DB_fileinfo_t info;
    PSF *psf;
    bool akao; // AKAO song, else PSF file
    int rate;
    DB_playItem_t *it;
    int config_version;
    uint32_t song_tracks;
    uint32_t track_mask; // Loaded when the song started (0: all)
    uint32_t play_mask; // Heard, the others muted (0: all)
    int64_t pending_mask; // Track mask to apply at the next seek, -1: none
    int tracks_check;
    int64_t position; // In samples
} psf_info_t;

// Tags of the file that are not fields (durations, internal tags)
static bool is_reserved_tag(const char *name)
{
    return name[0] == '_' || !strcmp(name, "length") || !strcmp(name, "fade")
            || !strcmp(name, "utf8");
}

// File tag of a field (the field "album" is the tag "game")
static const char *tag_of_field(const char *field)
{
    return !strcmp(field, "album") ? "game" : field;
}

static const char *field_of_tag(const char *tag)
{
    return !strcmp(tag, "game") ? "album" : tag;
}

static const char *extension_of(const char *path)
{
    const char *dot = strrchr(path, '.');
    return dot != NULL ? dot + 1 : "";
}

static bool is_akao_path(const char *path)
{
    return !strcasecmp(extension_of(path), "akaom");
}

static bool is_utf8(const char *text)
{
    const unsigned char *c = (const unsigned char *)text;
    while (*c != '\0') {
        int follow = 0;
        uint32_t code = 0, min = 0;
        if (*c < 0x80) {
            c++;
            continue;
        } else if ((*c & 0xE0) == 0xC0) {
            follow = 1;
            code = *c & 0x1F;
            min = 0x80;
        } else if ((*c & 0xF0) == 0xE0) {
            follow = 2;
            code = *c & 0x0F;
            min = 0x800;
        } else if ((*c & 0xF8) == 0xF0) {
            follow = 3;
            code = *c & 0x07;
            min = 0x10000;
        } else {
            return false;
        }
        c++;
        for (int i = 0; i < follow; i++, c++) {
            if ((*c & 0xC0) != 0x80) {
                return false;
            }
            code = (code << 6) | (*c & 0x3F);
        }
        if (code < min || code > 0x10FFFF || (code >= 0xD800 && code <= 0xDFFF)) {
            return false;
        }
    }
    return true;
}

// Text converted by DeaDBeeF (allocated), NULL when it fails
static char *convert(const char *text, const char *from, const char *to)
{
    const size_t length = strlen(text);
    // CP1252 to UTF-8: up to 3 bytes per character
    const size_t capacity = length * 3 + 1;
    char *out = malloc(capacity);
    if (out == NULL) {
        return NULL;
    }
    const int size = deadbeef->junk_iconv(text, (int)length, out, (int)capacity, from, to);
    if (size < 0 || (size_t)size >= capacity) {
        free(out);
        return NULL;
    }
    out[size] = '\0';
    return out;
}

// The tags of the file are UTF-8: AKAO song, tag utf8, or every tag in UTF-8
static bool file_is_utf8(PSF *psf, bool akao)
{
    if (akao || *openpsf_get_tag(psf, "utf8") != '\0') {
        return true;
    }
    const int count = openpsf_get_tag_count(psf);
    for (int i = 0; i < count; i++) {
        if (!is_utf8(openpsf_get_tag_value(psf, i))) {
            return false;
        }
    }
    return true;
}

// hebios.bin of the settings, else next to the song, else the embedded BIOS. False when none.
static bool initialize_core(const char *song_path)
{
    deadbeef->mutex_lock(core_mutex);
    if (!core_initialized) {
        char bios_path[4096];
        deadbeef->conf_get_str("openpsf.hebios", "", bios_path, sizeof(bios_path));
        if (bios_path[0] == '\0') {
            const char *separator = strrchr(song_path, '/');
#ifdef _WIN32
            const char *backslash = strrchr(song_path, '\\');
            if (backslash != NULL && (separator == NULL || backslash > separator)) {
                separator = backslash;
            }
#endif
            const int dir_length = separator != NULL ? (int)(separator - song_path) : 0;
            snprintf(bios_path, sizeof(bios_path), "%.*s%shebios.bin", dir_length, song_path,
                     separator != NULL ? "/" : "");
        }
        core_initialized = openpsf_initialize_psx_core(bios_path);
        if (!core_initialized) {
            core_initialized = openpsf_initialize_psx_core_embedded();
            if (core_initialized) {
                deadbeef->log_detailed(&plugin.plugin, 0,
                                       "openpsf: no valid BIOS at %s: using the embedded OpenBIOS "
                                       "(PSF1 only)\n",
                                       bios_path);
            }
        }
    }
    const bool initialized = core_initialized;
    deadbeef->mutex_unlock(core_mutex);
    return initialized;
}

static int64_t tag_mask(PSF *psf)
{
    const int64_t mask = parse_tracks(openpsf_get_tag(psf, "_track_mask"));
    return mask < 0 ? 0 : mask;
}

// The fields and properties of a song, from its file
static void add_metadata(DB_playItem_t *it, PSF *psf, const char *path)
{
    const bool akao = is_akao_path(path);
    const bool utf8 = akao || *openpsf_get_tag(psf, "utf8") != '\0';
    const int count = openpsf_get_tag_count(psf);
    for (int i = 0; i < count; i++) {
        const char *name = openpsf_get_tag_name(psf, i);
        if (is_reserved_tag(name)) {
            continue;
        }
        const char *value = openpsf_get_tag_value(psf, i);
        char *converted = utf8 || is_utf8(value) ? NULL : convert(value, "cp1252", "utf-8");
        deadbeef->pl_add_meta(it, field_of_tag(name), converted != NULL ? converted : value);
        free(converted);
    }
    char file_type[16];
    snprintf(file_type, sizeof(file_type), "%s", extension_of(path));
    for (char *c = file_type; *c != '\0'; c++) {
        *c = (char)toupper((unsigned char)*c);
    }
    deadbeef->pl_replace_meta(it, ":FILETYPE", file_type);
    if (!akao) {
        return;
    }
    char tracks[128];
    format_tracks((uint32_t)tag_mask(psf), tracks, sizeof(tracks));
    deadbeef->pl_replace_meta(it, TRACKS_FIELD, tracks);
    const uint32_t song_tracks = openpsf_get_song_tracks(psf);
    if (song_tracks != 0) {
        format_tracks(song_tracks, tracks, sizeof(tracks));
        deadbeef->pl_replace_meta(it, TRACKS_PROPERTY, tracks);
    }
}

static DB_fileinfo_t *psf_open(uint32_t hints)
{
    (void)hints;
    psf_info_t *info = calloc(1, sizeof(psf_info_t));
    if (info == NULL) {
        return NULL;
    }
    info->pending_mask = -1;
    return &info->info;
}

static void apply_config(psf_info_t *info)
{
    info->config_version = atomic_load(&config_version);
    openpsf_set_tempo(info->psf, deadbeef->conf_get_int("openpsf.tempo", 0), 0);
    openpsf_set_pitch(info->psf, deadbeef->conf_get_int("openpsf.pitch", 0), 0);
}

static int psf_init(DB_fileinfo_t *_info, DB_playItem_t *it)
{
    psf_info_t *info = (psf_info_t *)_info;
    char path[4096];
    char tracks[128];
    deadbeef->pl_lock();
    snprintf(path, sizeof(path), "%s", deadbeef->pl_find_meta(it, ":URI"));
    const char *field = find_tracks(deadbeef, it);
    snprintf(tracks, sizeof(tracks), "%s", field != NULL ? field : "");
    deadbeef->pl_unlock();

    // AKAO songs need no BIOS
    info->akao = is_akao_path(path);
    if (!info->akao && !initialize_core(path)) {
        deadbeef->log_detailed(&plugin.plugin, 0,
                               "openpsf: %s: no valid hebios.bin (set its path in the settings)\n",
                               path);
        return -1;
    }
    info->psf = openpsf_create();
    if (info->psf == NULL) {
        return -1;
    }
    // "Loop single": the looping songs never end
    const bool infinite = deadbeef->streamer_get_repeat() == DDB_REPEAT_SINGLE;
    if (!openpsf_open_ext(info->psf, path, infinite, 170000, 10000)) {
        deadbeef->log_detailed(&plugin.plugin, 0, "openpsf: %s: %s\n", path,
                               openpsf_get_last_error(info->psf));
        return -1;
    }
    info->rate = openpsf_get_sample_rate(info->psf);
    if (info->rate <= 0) {
        return -1;
    }

    if (info->akao) {
        // The field replaces the tag (it can be changed without saving the file)
        const int64_t mask = parse_tracks(tracks);
        if (mask >= 0 && (uint32_t)mask != openpsf_get_track_mask(info->psf)) {
            openpsf_set_track_mask(info->psf, (uint32_t)mask);
        }
        info->track_mask = openpsf_get_track_mask(info->psf);
        info->play_mask = info->track_mask;
        apply_config(info);

        const uint32_t song_tracks = openpsf_get_song_tracks(info->psf);
        info->song_tracks = song_tracks;
        if (song_tracks != 0) {
            format_tracks(song_tracks, tracks, sizeof(tracks));
            deadbeef->pl_replace_meta(it, TRACKS_PROPERTY, tracks);
        }
    }

    deadbeef->pl_item_ref(it);
    info->it = it;
    _info->plugin = &plugin;
    _info->fmt.bps = 32;
    _info->fmt.is_float = 1;
    _info->fmt.channels = CHANNELS;
    _info->fmt.samplerate = info->rate;
    _info->fmt.channelmask = DDB_SPEAKER_FRONT_LEFT | DDB_SPEAKER_FRONT_RIGHT;
    _info->readpos = 0;
    return 0;
}

static void psf_free(DB_fileinfo_t *_info)
{
    psf_info_t *info = (psf_info_t *)_info;
    if (info == NULL) {
        return;
    }
    if (info->psf != NULL) {
        openpsf_destroy(info->psf);
    }
    if (info->it != NULL) {
        deadbeef->pl_item_unref(info->it);
    }
    free(info);
}

/*
 * A change of "akao tracks" during the playback: the tracks loaded when the song started are
 * muted at once, the others need a restart (a seek to the beginning of the song).
 */
static void check_tracks(psf_info_t *info)
{
    char tracks[128];
    deadbeef->pl_lock();
    const char *field = find_tracks(deadbeef, info->it);
    snprintf(tracks, sizeof(tracks), "%s", field != NULL ? field : "");
    deadbeef->pl_unlock();
    const int64_t mask = parse_tracks(tracks);
    if (mask < 0 || (uint32_t)mask == info->play_mask || info->pending_mask >= 0) {
        return;
    }
    const uint32_t all = info->song_tracks != 0 ? info->song_tracks : 0xFFFFFFFF;
    const uint32_t loaded = info->track_mask != 0 ? info->track_mask : all;
    const uint32_t heard = mask != 0 ? (uint32_t)mask : all;
    if ((heard & all & ~loaded) == 0) {
        if (openpsf_set_muted_tracks(info->psf, all & ~heard)) {
            info->play_mask = (uint32_t)mask;
        }
        return;
    }
    DB_playItem_t *playing = deadbeef->streamer_get_playing_track_safe();
    if (playing == info->it) {
        info->pending_mask = mask;
        deadbeef->sendmessage(DB_EV_SEEK, 0, 0, 0);
    }
    if (playing != NULL) {
        deadbeef->pl_item_unref(playing);
    }
}

static int psf_read(DB_fileinfo_t *_info, char *bytes, int size)
{
    psf_info_t *info = (psf_info_t *)_info;
    if (info->akao) {
        if (info->config_version != atomic_load(&config_version)) {
            apply_config(info);
        }
        info->tracks_check -= size / FRAME_BYTES;
        if (info->tracks_check <= 0) {
            info->tracks_check = TRACKS_CHECK_SAMPLES;
            check_tracks(info);
        }
    }
    /*
     * Highly Experimental mixes the voices at half scale: x2 (+6 dB) gives the console's output
     * level, as in the VLC plugin (exact in float).
     */
    float *out = (float *)bytes;
    const int frames = size / FRAME_BYTES;
    int samples = 0;
    while (samples < frames) {
        int16_t pcm[1024 * CHANNELS];
        const int wanted = frames - samples < 1024 ? frames - samples : 1024;
        const int decoded = openpsf_decode(info->psf, pcm, wanted);
        if (decoded <= 0) {
            break;
        }
        for (int i = 0; i < decoded * CHANNELS; i++) {
            out[samples * CHANNELS + i] = (float)pcm[i] * (2.0f / 32768.0f);
        }
        samples += decoded;
        if (decoded < wanted) {
            break;
        }
    }
    if (samples == 0) {
        return 0;
    }
    info->position += samples;
    _info->readpos = (float)((double)info->position / info->rate);
    return samples * FRAME_BYTES;
}

static int psf_seek_sample(DB_fileinfo_t *_info, int sample)
{
    psf_info_t *info = (psf_info_t *)_info;
    if (sample < 0) {
        sample = 0;
    }
    if (info->pending_mask >= 0) {
        // Restarts the song
        if (openpsf_set_track_mask(info->psf, (uint32_t)info->pending_mask)) {
            openpsf_set_muted_tracks(info->psf, 0);
            info->track_mask = (uint32_t)info->pending_mask;
            info->play_mask = info->track_mask;
        }
        info->pending_mask = -1;
        info->position = 0;
    }
    if (sample < info->position) {
        if (!openpsf_rewind(info->psf)) {
            return -1;
        }
        info->position = 0;
    }
    while (info->position < sample) {
        const int64_t left = sample - info->position;
        const int r = openpsf_decode(info->psf, NULL,
                                     left > info->rate * 60 ? info->rate * 60 : (int)left);
        if (r <= 0) {
            break;
        }
        info->position += r;
    }
    _info->readpos = (float)((double)info->position / info->rate);
    return 0;
}

static int psf_seek(DB_fileinfo_t *_info, float seconds)
{
    psf_info_t *info = (psf_info_t *)_info;
    return psf_seek_sample(_info, (int)(seconds * info->rate));
}

static DB_playItem_t *psf_insert(ddb_playlist_t *plt, DB_playItem_t *after, const char *fname)
{
    PSF *psf = openpsf_create();
    if (psf == NULL) {
        return NULL;
    }
    /*
     * AKAO songs: opened to know their tracks, else for their tags only (instruments not found).
     * PSF files: tags only (no BIOS needed).
     */
    const bool akao = is_akao_path(fname);
    if (!(akao && openpsf_open(psf, fname)) && !openpsf_open_metadata(psf, fname)) {
        deadbeef->log_detailed(&plugin.plugin, 0, "openpsf: %s: %s\n", fname,
                               openpsf_get_last_error(psf));
        openpsf_destroy(psf);
        return NULL;
    }
    DB_playItem_t *it = deadbeef->pl_item_alloc_init(fname, plugin.plugin.id);
    add_metadata(it, psf, fname);
    const int rate = openpsf_get_sample_rate(psf);
    deadbeef->plt_set_item_duration(
            plt, it, rate > 0 ? (float)((double)openpsf_get_sample_count(psf) / rate) : 0.0f);
    openpsf_destroy(psf);
    after = deadbeef->plt_insert_item(plt, after, it);
    deadbeef->pl_item_unref(it);
    return after;
}

static int psf_read_metadata(DB_playItem_t *it)
{
    char path[4096];
    deadbeef->pl_lock();
    snprintf(path, sizeof(path), "%s", deadbeef->pl_find_meta(it, ":URI"));
    deadbeef->pl_unlock();
    PSF *psf = openpsf_create();
    if (psf == NULL) {
        return -1;
    }
    if (!openpsf_open_metadata(psf, path)) {
        openpsf_destroy(psf);
        return -1;
    }
    // The fields of the file are read again, the others removed
    deadbeef->pl_lock();
    for (DB_metaInfo_t *m = deadbeef->pl_get_metadata_head(it); m != NULL;) {
        DB_metaInfo_t *next = m->next;
        if (m->key[0] != ':' && m->key[0] != '_' && m->key[0] != '!') {
            deadbeef->pl_delete_metadata(it, m);
        }
        m = next;
    }
    deadbeef->pl_unlock();
    add_metadata(it, psf, path);
    openpsf_destroy(psf);
    return 0;
}

// Saves the fields that changed, added or removed (the other tags are kept as written)
static int psf_write_metadata(DB_playItem_t *it)
{
    char path[4096];
    deadbeef->pl_lock();
    snprintf(path, sizeof(path), "%s", deadbeef->pl_find_meta(it, ":URI"));
    deadbeef->pl_unlock();
    PSF *psf = openpsf_create();
    if (psf == NULL) {
        return -1;
    }
    if (!openpsf_open_metadata(psf, path)) {
        deadbeef->log_detailed(&plugin.plugin, 0, "openpsf: %s: %s\n", path,
                               openpsf_get_last_error(psf));
        openpsf_destroy(psf);
        return -1;
    }

    const bool akao = is_akao_path(path);
    const bool utf8 = file_is_utf8(psf, akao);

    // The fields, as tags
    int capacity = 16, count = 0;
    char **names = malloc(sizeof(char *) * (size_t)capacity);
    char **values = malloc(sizeof(char *) * (size_t)capacity);
    bool ok = names != NULL && values != NULL;
    int64_t mask = -1;
    deadbeef->pl_lock();
    for (DB_metaInfo_t *m = deadbeef->pl_get_metadata_head(it); ok && m != NULL; m = m->next) {
        if (m->key[0] == ':' || m->key[0] == '_' || m->key[0] == '!') {
            continue;
        }
        if (!strcmp(m->key, TRACKS_FIELD)) {
            mask = akao ? parse_tracks(m->value) : -1;
            if (akao && mask < 0) {
                deadbeef->log_detailed(&plugin.plugin, 0,
                                       "openpsf: %s: invalid \"" TRACKS_FIELD "\": %s, not saved\n",
                                       path, m->value);
            }
            continue;
        }
        if (is_reserved_tag(tag_of_field(m->key))) {
            continue;
        }
        if (count == capacity) {
            capacity *= 2;
            char **n = realloc(names, sizeof(char *) * (size_t)capacity);
            if (n != NULL) {
                names = n;
            }
            char **v = n != NULL ? realloc(values, sizeof(char *) * (size_t)capacity) : NULL;
            if (v == NULL) {
                ok = false;
                break;
            }
            values = v;
        }
        char *name = strdup(tag_of_field(m->key));
        // In the encoding of the file
        char *value = utf8 ? strdup(m->value) : convert(m->value, "utf-8", "cp1252");
        if (name == NULL || value == NULL) {
            if (name != NULL && !utf8) {
                deadbeef->log_detailed(&plugin.plugin, 0,
                                       "openpsf: %s: cannot write \"%s\" in the encoding of the "
                                       "file (CP1252)\n",
                                       path, m->value);
            }
            free(name);
            free(value);
            ok = false;
            break;
        }
        names[count] = name;
        values[count++] = value;
    }
    deadbeef->pl_unlock();

    // Changed and added tags, then the removed ones (value ""), then the track mask
    const char **tag_names = NULL, **tag_values = NULL;
    int changes = 0;
    const int tag_count = openpsf_get_tag_count(psf);
    if (ok) {
        // Plus the track mask and the tag utf8
        const size_t max = (size_t)count + (size_t)tag_count + 2;
        tag_names = malloc(sizeof(char *) * max);
        tag_values = malloc(sizeof(char *) * max);
        ok = tag_names != NULL && tag_values != NULL;
    }
    for (int i = 0; ok && i < count; i++) {
        if (strcmp(openpsf_get_tag(psf, names[i]), values[i]) != 0) {
            tag_names[changes] = names[i];
            tag_values[changes++] = values[i];
        }
    }
    for (int i = 0; ok && i < tag_count; i++) {
        const char *name = openpsf_get_tag_name(psf, i);
        bool kept = is_reserved_tag(name);
        for (int j = 0; !kept && j < count; j++) {
            kept = !strcasecmp(names[j], name);
        }
        if (!kept) {
            tag_names[changes] = name;
            tag_values[changes++] = "";
        }
    }
    // Non-ASCII UTF-8 in a PSF file: the tag utf8 marks it
    bool non_ascii = false;
    for (int i = 0; ok && utf8 && !akao && i < changes; i++) {
        for (const char *c = tag_values[i]; *c != '\0'; c++) {
            non_ascii = non_ascii || (unsigned char)*c >= 0x80;
        }
    }
    if (non_ascii && *openpsf_get_tag(psf, "utf8") == '\0') {
        tag_names[changes] = "utf8";
        tag_values[changes++] = "1";
    }
    char mask_text[16] = "";
    if (ok && mask >= 0 && mask != tag_mask(psf)) {
        if (mask != 0) {
            snprintf(mask_text, sizeof(mask_text), "0x%X", (unsigned)mask);
        }
        tag_names[changes] = "_track_mask";
        tag_values[changes++] = mask_text;
    }

    if (ok && changes > 0 && !openpsf_write_tags(psf, path, tag_names, tag_values, changes)) {
        deadbeef->log_detailed(&plugin.plugin, 0, "openpsf: %s: %s\n", path,
                               openpsf_get_last_error(psf));
        ok = false;
    }

    free(tag_names);
    free(tag_values);
    for (int i = 0; i < count; i++) {
        free(names[i]);
        free(values[i]);
    }
    free(names);
    free(values);
    openpsf_destroy(psf);
    return ok ? 0 : -1;
}

static int psf_message(uint32_t id, uintptr_t ctx, uint32_t p1, uint32_t p2)
{
    (void)ctx;
    (void)p1;
    (void)p2;
    if (id == DB_EV_CONFIGCHANGED) {
        atomic_fetch_add(&config_version, 1);
    }
    return 0;
}

static int psf_start(void)
{
    core_mutex = deadbeef->mutex_create();
    return core_mutex != 0 ? 0 : -1;
}

static int psf_stop(void)
{
    if (core_mutex != 0) {
        deadbeef->mutex_free(core_mutex);
        core_mutex = 0;
    }
    return 0;
}

static const char settings_dlg[] =
        "property \"hebios.bin path (PSF files; empty: next to the file, else the embedded "
        "OpenBIOS, PSF1 only)\" file openpsf.hebios \"\";\n"
        "property \"AKAO tempo (-128: half, 0: normal, 127: almost twice)\" spinbtn[-128,127,1] "
        "openpsf.tempo 0;\n"
        "property \"AKAO pitch (-128: an octave lower, 0: normal, 127: almost an octave higher)\" "
        "spinbtn[-128,127,1] openpsf.pitch 0;\n";

static const char *exts[] = { "psf", "minipsf", "psf2", "minipsf2", "akaom", NULL };

static DB_decoder_t plugin = {
    .plugin.api_vmajor = 1,
    .plugin.api_vminor = DDB_API_LEVEL,
    .plugin.version_major = 1,
    .plugin.version_minor = 0,
    .plugin.type = DB_PLUGIN_DECODER,
    .plugin.id = "openpsf",
    .plugin.name = "OpenPSF player",
    .plugin.descr = "PSF files (PlayStation music) and AKAO music (Final Fantasy VII and VIII, "
                    ".akaom files), using OpenPSF.\n"
                    "AKAO songs: the tracks to play are chosen per song with the field \"akao "
                    "tracks\" (Track Properties): all, or track numbers and ranges from 0 (0, 3, "
                    "5-7).",
    .plugin.copyright = "OpenPSF DeaDBeeF plugin\n"
                        "Licensed under the GNU General Public License v3\n",
    .plugin.configdialog = settings_dlg,
    .plugin.message = psf_message,
    .plugin.start = psf_start,
    .plugin.stop = psf_stop,
    .open = psf_open,
    .init = psf_init,
    .free = psf_free,
    .read = psf_read,
    .seek = psf_seek,
    .seek_sample = psf_seek_sample,
    .insert = psf_insert,
    .read_metadata = psf_read_metadata,
    .write_metadata = psf_write_metadata,
    .exts = exts,
};

#ifndef DDB_EXPORT
#  define DDB_EXPORT
#endif

DDB_EXPORT DB_plugin_t *ddb_openpsf_load(DB_functions_t *api)
{
    deadbeef = api;
    return DB_PLUGIN(&plugin);
}
