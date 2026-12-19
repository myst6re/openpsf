#ifdef _WIN32
# ifndef WIN32_LEAN_AND_MEAN
#  define WIN32_LEAN_AND_MEAN
# endif
# include <winsock2.h>
// MinGW do not have any poll(), fix a warning with vlc_poll()
static inline int poll(struct pollfd *fds, unsigned nfds, int timeout)
{
    return WSAPoll(fds, nfds, timeout);
}
#endif

#include <vlc_common.h>
#include <vlc_plugin.h>
#include <vlc_demux.h>
#include <vlc_es.h>
#include <vlc_block.h>
#include <vlc_url.h>
#include <vlc_meta.h>
#include <vlc_input_item.h>
#include <vlc_arrays.h>
#include <vlc_charset.h>
#include <vlc_dialog.h>

#include <openpsf/openpsf_c.h>

// Not defined by every VLC 3.0 SDK (vlc_mtime.h of recent 3.0.x only)
#ifndef VLC_TICK_FROM_MS
#define VLC_TICK_FROM_MS(ms) ((vlc_tick_t)(ms) * (CLOCK_FREQ / 1000))
#endif

#define SAMPLES_PER_CHUNK 1024
#define MAX_CHANNELS 2

// VLC 4 no longer declares demux_sys_t
typedef struct demux_sys_t demux_sys_t;

struct demux_sys_t {
    PSF *handle;
    es_out_id_t *es;
    date_t pts;
    vlc_tick_t duration;
    uint64_t current_sample;
    int channels;
    int16_t pcm[SAMPLES_PER_CHUNK * MAX_CHANNELS];
};

static int Open(vlc_object_t *obj);
static void Close(vlc_object_t *obj);
static int Demux(demux_t *demux);
static int Control(demux_t *demux, int query, va_list args);
static int WriteMeta(vlc_object_t *obj);

vlc_module_begin()
    set_shortname("OpenPSF")
    set_description("PSF and AKAO decoder VLC plugin using OpenPSF")
    set_capability("demux", 100)
    add_shortcut("psf", "minipsf", "psf2", "minipsf2", "akaom")
#ifdef set_category // removed in VLC 4
    set_category(CAT_INPUT)
#endif
    set_subcategory(SUBCAT_INPUT_DEMUX)
    set_callbacks(Open, Close)
#ifdef set_category // VLC 3: the last argument is "advanced"
    add_loadfile("openpsf-hebios-path", NULL, "hebios.bin path",
                 "Path of the hebios.bin file. If not specified, will use ./hebios.bin relative to your PSF file", true)
#else
    add_loadfile("openpsf-hebios-path", NULL, "hebios.bin path",
                 "Path of the hebios.bin file. If not specified, will use ./hebios.bin relative to your PSF file")
#endif
    // "Save Metadata" of the media information
    add_submodule()
    set_capability("meta writer", 60)
#ifdef set_callback // VLC 4
    set_callback(WriteMeta)
#else
    set_callbacks(WriteMeta, NULL)
#endif
vlc_module_end()

static const struct {
    vlc_meta_type_t type;
    const char *tag;
} meta_tags[] = {
    { vlc_meta_Title,       "title"     },
    { vlc_meta_Artist,      "artist"    },
    { vlc_meta_Album,       "game"      },
    { vlc_meta_Date,        "year"      },
    { vlc_meta_Genre,       "genre"     },
    { vlc_meta_Copyright,   "copyright" },
    { vlc_meta_Description, "comment"   },
    { vlc_meta_TrackNumber, "track"     },
    { vlc_meta_EncodedBy,   "psfby"     },
};

/*
 * The emulator core (BIOS image and static tables) is process-wide and is
 * initialized once: reloading it while another file is playing (VLC
 * preparses files in other threads) would modify it under the running
 * emulator. The first valid hebios.bin found is kept. Without one, the
 * BIOS embedded in openpsf (OpenBIOS, PSF1 only) is used.
 */
static vlc_mutex_t core_lock = VLC_STATIC_MUTEX;
static bool core_initialized = false;
static bool core_embedded = false;
static bool bios_help_shown = false;

static void ShowBiosHelp(demux_t *demux, const char *reason)
{
    vlc_mutex_lock(&core_lock);
    const bool show = !bios_help_shown;
    bios_help_shown = true;
    vlc_mutex_unlock(&core_lock);

    if (show) {
        vlc_dialog_display_error(demux, "OpenPSF: hebios.bin needed",
            "%s\n\n"
            "Put hebios.bin next to your PSF files, or set its path in "
            "Tools > Preferences > Show settings: All > Input / Codecs > "
            "Demuxers > OpenPSF > \"hebios.bin path\".", reason);
    }
}

static bool InitializeCore(demux_t *demux, const char *filepath)
{
    vlc_mutex_lock(&core_lock);

    if (!core_initialized) { // Search for ./hebios.bin
        char *bios_path = var_InheritString(demux, "openpsf-hebios-path");
        if (bios_path == NULL || *bios_path == '\0') {
            const char *last_separator = strrchr(filepath, '/');
#ifdef _WIN32
            const char *last_backslash = strrchr(filepath, '\\');
            if (last_backslash != NULL && (last_separator == NULL || last_backslash > last_separator)) {
                last_separator = last_backslash;
            }
#endif
            const size_t dir_length = last_separator != NULL ? (size_t)(last_separator - filepath) : 0;

            free(bios_path);
            bios_path = malloc(dir_length + sizeof("/hebios.bin"));
            if (bios_path != NULL) {
                if (last_separator != NULL) {
                    memcpy(bios_path, filepath, dir_length);
                    strcpy(bios_path + dir_length, "/hebios.bin");
                } else {
                    strcpy(bios_path, "hebios.bin");
                }
            }
        }
        if (bios_path != NULL) {
            core_initialized = openpsf_initialize_psx_core(bios_path);
            if (core_initialized) {
                msg_Dbg(demux, "Using BIOS %s", bios_path);
            } else {
                msg_Warn(demux, "No valid BIOS at %s", bios_path);
            }
            free(bios_path);
        }
        if (!core_initialized) {
            core_initialized = core_embedded = openpsf_initialize_psx_core_embedded();
            if (core_initialized) {
                msg_Info(demux, "No valid hebios.bin found: using the embedded OpenBIOS (PSF1 only)");
            }
        }
    }

    const bool initialized = core_initialized;
    vlc_mutex_unlock(&core_lock);
    return initialized;
}

static int Open(vlc_object_t *obj)
{
    demux_t *demux = (demux_t *)obj;

    const uint8_t *peek = NULL;
    if (vlc_stream_Peek(demux->s, &peek, 4) < 4) {
        return VLC_EGENERIC;
    }

    // PSF\01, PSF\02 or AKAO music "AKM\0" (the instruments, "AKI\0", are not playable)
    const bool is_akao = memcmp(peek, "AKM", 4) == 0;
    if (!is_akao && (memcmp(peek, "PSF", 3) != 0 || (peek[3] != 0x01 && peek[3] != 0x02))) {
        return VLC_EGENERIC;
    }
    const bool is_psf2 = !is_akao && peek[3] == 0x02;

    char *filepath = vlc_uri2path(demux->s->psz_url);

    if (filepath == NULL) {
        msg_Err(demux, "PSF needs a local filepath");
        return VLC_EGENERIC;
    }

    const bool metadata_only = demux->b_preparsing;

    // VLC paths are UTF-8. AKAO songs need no BIOS.
    if (!metadata_only && !is_akao && !InitializeCore(demux, filepath)) {
        msg_Err(demux, "Cannot find a valid hebios.bin next to %s", filepath);
        ShowBiosHelp(demux, "No valid hebios.bin was found to play PSF files.");
        free(filepath);
        return VLC_EGENERIC;
    }

    PSF *psf = openpsf_create();
    if (unlikely(psf == NULL)) {
        free(filepath);
        return VLC_ENOMEM;
    }

    if (!(metadata_only ? openpsf_open_metadata(psf, filepath) : openpsf_open(psf, filepath))) {
        msg_Err(demux, "Cannot open %s file %s: %s", is_akao ? "AKAO" : "PSF", filepath, openpsf_get_last_error(psf));
        if (!metadata_only && is_psf2 && core_embedded) {
            ShowBiosHelp(demux, "PSF2 files need hebios.bin: the BIOS built into the plugin only plays PSF1 files.");
        }
        openpsf_destroy(psf);
        free(filepath);
        return VLC_EGENERIC;
    }

    free(filepath);

    demux_sys_t *sys = malloc(sizeof(demux_sys_t));
    if (unlikely(sys == NULL)) {
        openpsf_destroy(psf);
        return VLC_ENOMEM;
    }

    sys->handle = psf;
    sys->current_sample = 0;
    sys->channels = openpsf_get_channel_count(psf);

    if (sys->channels <= 0 || sys->channels > MAX_CHANNELS) {
        msg_Err(demux, "Unsupported channel count %d", sys->channels);
        free(sys);
        openpsf_destroy(psf);
        return VLC_EGENERIC;
    }

    es_format_t fmt;
    es_format_Init(&fmt, AUDIO_ES, VLC_CODEC_FL32);
    fmt.audio.i_rate              = openpsf_get_sample_rate(psf);
    fmt.audio.i_channels          = sys->channels;
    fmt.audio.i_physical_channels = AOUT_CHANS_STEREO;
    fmt.audio.i_bitspersample     = 32;
    fmt.i_bitrate                 = fmt.audio.i_rate * fmt.audio.i_channels * fmt.audio.i_bitspersample;

    sys->duration = CLOCK_FREQ * openpsf_get_sample_count(psf) / fmt.audio.i_rate;

    sys->es = es_out_Add(demux->out, &fmt);
    es_format_Clean(&fmt);

    if (sys->es == NULL) {
        free(sys);
        openpsf_destroy(psf);
        return VLC_ENOMEM;
    }

    date_Init(&sys->pts, openpsf_get_sample_rate(psf), 1);
    date_Set(&sys->pts, VLC_TICK_0);

    demux->p_sys      = sys;
    demux->pf_demux   = Demux;
    demux->pf_control = Control;

    msg_Info(demux, "OpenPSF decoder initialized\n%s", openpsf_get_last_status(psf));

    return VLC_SUCCESS;
}

static int Demux(demux_t *demux)
{
    demux_sys_t *sys = demux->p_sys;

    const size_t bytes_per_sample = sizeof(float) * sys->channels;
    const size_t buffer_size = SAMPLES_PER_CHUNK * bytes_per_sample;

    block_t *block = block_Alloc(buffer_size);
    if (unlikely(block == NULL)) {
        return VLC_DEMUXER_EGENERIC;
    }

    int read_samples = openpsf_decode(sys->handle, sys->pcm, SAMPLES_PER_CHUNK);

    if (read_samples == 0) {
        block_Release(block);
        return VLC_DEMUXER_EOF;
    }

    if (read_samples < 0) {
        block_Release(block);
        return VLC_DEMUXER_EGENERIC;
    }

    sys->current_sample += (uint64_t)read_samples;

    // Highly Experimental mixes the voices at half scale: x2 (+6 dB) gives
    // the console's output level. x2 is exact in float (a shift).
    float *out = (float *)block->p_buffer;
    const unsigned count = (unsigned)read_samples * sys->channels;
    for (unsigned i = 0; i < count; i++) {
        out[i] = (float)sys->pcm[i] * (2.0f / 32768.0f);
    }

    if (date_Get(&sys->pts) >= VLC_TICK_0 + sys->duration) {
        block_Release(block);
        return VLC_DEMUXER_EOF;
    }

    block->i_buffer = (unsigned)read_samples * bytes_per_sample;

    block->i_pts = block->i_dts = date_Get(&sys->pts);
    block->i_length = date_Increment(&sys->pts, (unsigned)read_samples) - block->i_pts;

    es_out_SetPCR(demux->out, block->i_pts);
    es_out_Send(demux->out, sys->es, block);

    return VLC_DEMUXER_SUCCESS;
}

static char *TagToUTF8(PSF *psf, const char *value)
{
    if (value == NULL || *value == '\0') {
        return NULL;
    }

    const char *utf8_tag = openpsf_get_tag(psf, "utf8");
    const bool is_utf8 = (utf8_tag != NULL && *utf8_tag != '\0') || IsUTF8(value) != NULL;
    char *converted = NULL;

    if (!is_utf8) {
        converted = FromCharset("", value, strlen(value));
        if (converted == NULL) {
            converted = FromCharset("CP1252", value, strlen(value));
        }
    }

    if (converted == NULL) {
        converted = strdup(value);
        if (converted != NULL) {
            EnsureUTF8(converted); /* replaces invalid sequences */
        }
    }
    return converted;
}

static void SetMeta(demux_t *demux, vlc_meta_t *meta, vlc_meta_type_t type, const char *tag)
{
    demux_sys_t *sys = demux->p_sys;
    char *value = TagToUTF8(sys->handle, openpsf_get_tag(sys->handle, tag));
    if (value != NULL) {
        vlc_meta_Set(meta, type, value);
        free(value);
    }
}

static bool HasVlcField(const char *tag)
{
    for (size_t i = 0; i < ARRAY_SIZE(meta_tags); i++) {
        if (strcmp(tag, meta_tags[i].tag) == 0) {
            return true;
        }
    }
    return false;
}

static void SetExtraMeta(demux_t *demux, vlc_meta_t *meta)
{
    demux_sys_t *sys = demux->p_sys;
    const int count = openpsf_get_tag_count(sys->handle);

    for (int i = 0; i < count; i++) {
        const char *tag = openpsf_get_tag_name(sys->handle, i);
        if (tag == NULL || *tag == '\0' || HasVlcField(tag)) {
            continue;
        }
        char *name = TagToUTF8(sys->handle, tag);
        char *value = TagToUTF8(sys->handle, openpsf_get_tag_value(sys->handle, i));
        if (name != NULL && value != NULL) {
#ifdef vlc_meta_SetExtra // VLC 4 name
            vlc_meta_SetExtra(meta, name, value);
#else
            vlc_meta_AddExtra(meta, name, value);
#endif
        }
        free(name);
        free(value);
    }
}

static int SeekToTime(demux_t *demux, vlc_tick_t target_time)
{
    demux_sys_t *sys = demux->p_sys;

    if (target_time < 0) {
        target_time = 0;
    }
    if (sys->duration > 0 && target_time > sys->duration) {
        target_time = sys->duration;
    }

    uint64_t sample_rate   = openpsf_get_sample_rate(sys->handle);
    uint64_t target_sample = (uint64_t)target_time * sample_rate / CLOCK_FREQ;
    uint64_t samples_to_skip = 0;

    if (target_sample >= sys->current_sample) {
        samples_to_skip = target_sample - sys->current_sample;
    } else {
        if (!openpsf_rewind(sys->handle)) {
            return VLC_EGENERIC;
        }
        sys->current_sample = 0;
        samples_to_skip = target_sample;
    }

    // openpsf_decode(NULL) may skip less than asked: loop until done or until the end of the song (0)
    while (samples_to_skip > 0) {
        const unsigned int chunk = samples_to_skip > (1u << 30) ? (1u << 30) : (unsigned int)samples_to_skip;
        int skipped = openpsf_decode(sys->handle, NULL, chunk);
        if (skipped < 0) {
            return VLC_EGENERIC;
        }
        if (skipped == 0) {
            break;
        }
        sys->current_sample += (uint64_t)skipped;
        samples_to_skip -= (uint64_t)skipped;
    }

    // Position actually reached (earlier than the target if the song ended)
    if (sys->current_sample < target_sample) {
        target_time = (vlc_tick_t)(sys->current_sample * CLOCK_FREQ / sample_rate);
    }
    date_Set(&sys->pts, VLC_TICK_0 + target_time);
    es_out_SetPCR(demux->out, date_Get(&sys->pts));

    return VLC_SUCCESS;
}

static int Control(demux_t *demux, int query, va_list args)
{
    demux_sys_t *sys = demux->p_sys;

    switch (query) {
        case DEMUX_CAN_SEEK:
            *va_arg(args, bool *) = true;
            return VLC_SUCCESS;

        case DEMUX_GET_LENGTH:
            *va_arg(args, vlc_tick_t *) = sys->duration;
            return VLC_SUCCESS;

        case DEMUX_GET_TIME:
            *va_arg(args, vlc_tick_t *) = date_Get(&sys->pts) - VLC_TICK_0;
            return VLC_SUCCESS;

        case DEMUX_SET_TIME: {
            vlc_tick_t target_time = va_arg(args, vlc_tick_t);
            return SeekToTime(demux, target_time);
        }

        case DEMUX_GET_POSITION: {
            double *pos = va_arg(args, double *);
            if (sys->duration > 0) {
                *pos = (double)(date_Get(&sys->pts) - VLC_TICK_0) / (double)sys->duration;
            } else {
                *pos = 0.0;
            }
            return VLC_SUCCESS;
        }

        case DEMUX_SET_POSITION: {
            double pos = va_arg(args, double);
            if (sys->duration <= 0) {
                return VLC_EGENERIC;
            }
            vlc_tick_t target_time = (vlc_tick_t)(pos * (double)sys->duration);
            return SeekToTime(demux, target_time);
        }

        case DEMUX_CAN_PAUSE:
        case DEMUX_CAN_CONTROL_PACE:
            *va_arg(args, bool *) = true;
            return VLC_SUCCESS;

        case DEMUX_SET_PAUSE_STATE:
            return VLC_SUCCESS;

        case DEMUX_GET_PTS_DELAY:
            *va_arg(args, vlc_tick_t *) = VLC_TICK_FROM_MS(var_InheritInteger(demux, "file-caching"));
            return VLC_SUCCESS;

        case DEMUX_GET_META: {
            vlc_meta_t *meta = va_arg(args, vlc_meta_t *);

            for (size_t i = 0; i < ARRAY_SIZE(meta_tags); i++) {
                SetMeta(demux, meta, meta_tags[i].type, meta_tags[i].tag);
            }
            SetExtraMeta(demux, meta);

            return VLC_SUCCESS;
        }
        default:
            return VLC_EGENERIC;
    }
}

static void Close(vlc_object_t *obj)
{
    demux_t *demux = (demux_t *)obj;
    demux_sys_t *sys = demux->p_sys;

    if (sys != NULL) {
        if (sys->handle != NULL) {
            openpsf_close(sys->handle);
            openpsf_destroy(sys->handle);
        }

        if (sys->es != NULL) {
            es_out_Del(demux->out, sys->es);
        }
        free(sys);
    }
}

// "akaom", in any case
static bool IsAkaoExtension(const char *extension)
{
    static const char akaom[] = "akaom";
    for (size_t i = 0; i < sizeof(akaom); i++) {
        const char c = extension[i] >= 'A' && extension[i] <= 'Z' ? (char)(extension[i] - 'A' + 'a') : extension[i];
        if (c != akaom[i]) {
            return false;
        }
    }
    return true;
}

/*
 * Writes the standard fields that changed (the others are kept as written), in the encoding of the
 * file: UTF-8 (tag utf8, or every tag in UTF-8), else CP1252. AKAO songs are always UTF-8.
 */
static int WriteMeta(vlc_object_t *obj)
{
    meta_export_t *export = (meta_export_t *)obj;
    const char *path = export->psz_file;
    const char *extension = path != NULL ? strrchr(path, '.') : NULL;

    if (extension == NULL || !openpsf_is_our_path(path, extension + 1)) {
        return VLC_EGENERIC;
    }

    PSF *psf = openpsf_create();
    if (unlikely(psf == NULL)) {
        return VLC_ENOMEM;
    }
    if (!openpsf_open_metadata(psf, path)) {
        msg_Err(obj, "Cannot open PSF file %s: %s", path, openpsf_get_last_error(psf));
        openpsf_destroy(psf);
        return VLC_EGENERIC;
    }

    const bool is_akao = IsAkaoExtension(extension + 1);
    const bool has_utf8_tag = is_akao || *openpsf_get_tag(psf, "utf8") != '\0';
    bool utf8 = true;
    for (int i = 0; !has_utf8_tag && i < openpsf_get_tag_count(psf); i++) {
        if (IsUTF8(openpsf_get_tag_value(psf, i)) == NULL) {
            utf8 = false;
            break;
        }
    }

    const char *names[ARRAY_SIZE(meta_tags) + 1];
    const char *values[ARRAY_SIZE(meta_tags) + 1];
    char *strings[ARRAY_SIZE(meta_tags)];
    int count = 0;
    bool non_ascii = false;
    int ret = VLC_SUCCESS;

    for (size_t i = 0; i < ARRAY_SIZE(meta_tags); i++) {
        char *value = input_item_GetMeta(export->p_item, meta_tags[i].type);
        char *current = TagToUTF8(psf, openpsf_get_tag(psf, meta_tags[i].tag));
        const bool same = strcmp(value != NULL ? value : "", current != NULL ? current : "") == 0;
        free(current);
        if (same) {
            free(value);
            continue;
        }
        if (value != NULL && !utf8) {
            size_t size;
            char *converted = ToCharset("CP1252", value, &size);
            if (converted == NULL) {
                msg_Err(obj, "Cannot write \"%s\" in the encoding of %s (CP1252)", value, path);
                free(value);
                ret = VLC_EGENERIC;
                break;
            }
            free(value);
            value = converted;
        }
        for (const char *c = value; utf8 && c != NULL && *c != '\0'; c++) {
            non_ascii = non_ascii || (unsigned char)*c >= 0x80;
        }
        names[count] = meta_tags[i].tag;
        values[count] = value != NULL ? value : "";
        strings[count] = value;
        count++;
    }

    if (ret == VLC_SUCCESS && count > 0) {
        if (non_ascii && !has_utf8_tag) {
            names[count] = "utf8";
            values[count] = "1";
            if (!openpsf_write_tags(psf, path, names, values, count + 1)) {
                ret = VLC_EGENERIC;
            }
        } else if (!openpsf_write_tags(psf, path, names, values, count)) {
            ret = VLC_EGENERIC;
        }
        if (ret != VLC_SUCCESS) {
            msg_Err(obj, "Cannot write the tags of %s: %s", path, openpsf_get_last_error(psf));
        }
    }

    for (int i = 0; i < count; i++) {
        free(strings[i]);
    }
    openpsf_destroy(psf);
    return ret;
}
