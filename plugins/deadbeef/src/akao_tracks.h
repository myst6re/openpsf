#pragma once

// The tracks to play, shared by the decoder and the widget

#include <deadbeef/deadbeef.h>

#include <ctype.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <strings.h>

// Field of a song: the tracks to play
#define TRACKS_FIELD "akao tracks"
// Set by the widget for the playing song, over the field: the tracks heard (not saved)
#define TRACKS_HEARD "_AKAO TRACKS HEARD"
// Property of a song: its tracks
#define TRACKS_PROPERTY ":AKAO SONG TRACKS"

/*
 * Mask of "all", of track numbers and ranges ("0, 3, 5-7"), or of "0x..." or decimal digits
 * alone (the tag _track_mask). -1 when invalid.
 */
static inline int64_t parse_tracks(const char *text)
{
    while (isspace((unsigned char)*text)) {
        text++;
    }
    if (*text == '\0' || !strncasecmp(text, "all", 3)) {
        const char *end = *text == '\0' ? text : text + 3;
        while (isspace((unsigned char)*end)) {
            end++;
        }
        return *end == '\0' ? 0 : -1;
    }
    if (text[0] == '0' && (text[1] == 'x' || text[1] == 'X')) {
        char *end;
        const unsigned long long mask = strtoull(text + 2, &end, 16);
        while (isspace((unsigned char)*end)) {
            end++;
        }
        return end != text + 2 && *end == '\0' && mask <= 0xFFFFFFFFull ? (int64_t)mask : -1;
    }
    uint32_t mask = 0;
    const char *p = text;
    while (*p != '\0') {
        char *end;
        const long first = strtol(p, &end, 10);
        if (end == p || first < 0 || first > 31) {
            return -1;
        }
        long last = first;
        p = end;
        while (isspace((unsigned char)*p)) {
            p++;
        }
        if (*p == '-') {
            p++;
            last = strtol(p, &end, 10);
            if (end == p || last < first || last > 31) {
                return -1;
            }
            p = end;
        }
        for (long t = first; t <= last; t++) {
            mask |= 1u << t;
        }
        while (isspace((unsigned char)*p)) {
            p++;
        }
        if (*p == ',') {
            p++;
        } else if (*p != '\0' && !isdigit((unsigned char)*p)) {
            return -1;
        }
        while (isspace((unsigned char)*p)) {
            p++;
        }
    }
    return mask;
}

// "all", else the tracks and ranges ("0-3, 5")
static inline void format_tracks(uint32_t mask, char *text, size_t size)
{
    if (mask == 0) {
        snprintf(text, size, "all");
        return;
    }
    size_t len = 0;
    text[0] = '\0';
    for (int t = 0; t < 32; t++) {
        if (!(mask & (1u << t))) {
            continue;
        }
        int last = t;
        while (last < 31 && (mask & (1u << (last + 1)))) {
            last++;
        }
        int n = last == t ? snprintf(text + len, size - len, "%s%d", len ? ", " : "", t)
                          : snprintf(text + len, size - len, "%s%d-%d", len ? ", " : "", t, last);
        if (n < 0 || (size_t)n >= size - len) {
            return;
        }
        len += (size_t)n;
        t = last;
    }
}

// The tracks to play: those of the widget, else the field (pl_lock held)
static inline const char *find_tracks(DB_functions_t *api, DB_playItem_t *it)
{
    const char *tracks = api->pl_find_meta(it, TRACKS_HEARD);
    return tracks != NULL ? tracks : api->pl_find_meta(it, TRACKS_FIELD);
}
