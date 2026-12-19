/*
 * DeaDBeeF widget (GTK 3) choosing the tracks of the playing AKAO song: a button per track of the
 * song. Click: plays or mutes the track, right-click: plays it alone. The decoder applies it at
 * once; it lasts while the song plays and is not saved (the field "akao tracks" is kept).
 */

#define DDB_API_LEVEL 16
#include <deadbeef/deadbeef.h>
#include <gtk/gtk.h>
#include <deadbeef/gtkui_api.h>

#include "akao_tracks.h"

#include <stdbool.h>
#include <string.h>

#define WIDGET_TYPE "openpsf_akao_tracks"
#define DECODER_ID "openpsf"

static DB_functions_t *deadbeef;
static ddb_gtkui_t *gtkui_plugin;

typedef struct
{
    ddb_gtkui_widget_t base;
    GtkWidget *label;
    GtkWidget *tracks; // GtkFlowBox of the track buttons
    GtkWidget *all;
    GtkWidget *buttons[32];
    DB_playItem_t *track; // The playing AKAO song, else NULL
    uint32_t song_tracks;
    char shown[512]; // What the widget shows (song, tracks, field, title), to update on changes
    guint timer_id;
    bool updating; // The buttons are set by the widget, not clicked
} w_tracks_t;

// The playing song, when it is an AKAO song (a reference)
static DB_playItem_t *playing_akao_song(void)
{
    DB_playItem_t *it = deadbeef->streamer_get_playing_track_safe();
    if (it == NULL) {
        return NULL;
    }
    deadbeef->pl_lock();
    const char *decoder = deadbeef->pl_find_meta(it, ":DECODER");
    const char *file_type = deadbeef->pl_find_meta(it, ":FILETYPE");
    const bool akao = decoder != NULL && !strcmp(decoder, DECODER_ID) && file_type != NULL
            && !strcmp(file_type, "AKAOM");
    deadbeef->pl_unlock();
    if (!akao) {
        deadbeef->pl_item_unref(it);
        return NULL;
    }
    return it;
}

static void set_buttons(w_tracks_t *w, uint32_t mask)
{
    w->updating = true;
    for (int t = 0; t < 32; t++) {
        if (w->buttons[t] != NULL) {
            gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(w->buttons[t]),
                                         mask == 0 || (mask & (1u << t)));
        }
    }
    w->updating = false;
}

// The tracks of the buttons, 0: all
static uint32_t buttons_mask(w_tracks_t *w)
{
    uint32_t mask = 0;
    for (int t = 0; t < 32; t++) {
        if (w->buttons[t] != NULL
            && gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(w->buttons[t]))) {
            mask |= 1u << t;
        }
    }
    return mask == w->song_tracks ? 0 : mask;
}

// The tracks heard, applied by the decoder
static void set_tracks(w_tracks_t *w, uint32_t mask)
{
    if (w->track == NULL) {
        return;
    }
    char text[128];
    format_tracks(mask, text, sizeof(text));
    deadbeef->pl_replace_meta(w->track, TRACKS_HEARD, text);
}

static void on_track_toggled(GtkToggleButton *button, gpointer user_data)
{
    w_tracks_t *w = user_data;
    if (w->updating) {
        return;
    }
    // At least one track: 0 would be all of them
    bool any = false;
    for (int t = 0; t < 32 && !any; t++) {
        any = w->buttons[t] != NULL
                && gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(w->buttons[t]));
    }
    if (!any) {
        w->updating = true;
        gtk_toggle_button_set_active(button, TRUE);
        w->updating = false;
        return;
    }
    set_tracks(w, buttons_mask(w));
}

// Right-click: the track alone
static gboolean on_track_pressed(GtkWidget *button, GdkEventButton *event, gpointer user_data)
{
    w_tracks_t *w = user_data;
    if (event->type != GDK_BUTTON_PRESS || event->button != 3) {
        return FALSE;
    }
    for (int t = 0; t < 32; t++) {
        if (w->buttons[t] == button) {
            set_buttons(w, 1u << t);
            set_tracks(w, (1u << t) == w->song_tracks ? 0 : 1u << t);
        }
    }
    return TRUE;
}

static void on_all_clicked(GtkButton *button, gpointer user_data)
{
    (void)button;
    w_tracks_t *w = user_data;
    set_buttons(w, 0);
    set_tracks(w, 0);
}

static void clear_buttons(w_tracks_t *w)
{
    for (int t = 0; t < 32; t++) {
        if (w->buttons[t] != NULL) {
            gtk_widget_destroy(gtk_widget_get_parent(w->buttons[t])); // Its GtkFlowBoxChild
            w->buttons[t] = NULL;
        }
    }
    w->song_tracks = 0;
}

// Shows the tracks of the playing song, when it or its fields changed
static gboolean refresh(gpointer user_data)
{
    w_tracks_t *w = user_data;
    DB_playItem_t *it = playing_akao_song();
    char property[128] = "", field[128] = "", title[256] = "";
    if (it != NULL) {
        deadbeef->pl_lock();
        const char *value = deadbeef->pl_find_meta(it, TRACKS_PROPERTY);
        snprintf(property, sizeof(property), "%s", value != NULL ? value : "");
        value = find_tracks(deadbeef, it);
        snprintf(field, sizeof(field), "%s", value != NULL ? value : "");
        value = deadbeef->pl_find_meta(it, "title");
        snprintf(title, sizeof(title), "%s", value != NULL ? value : "");
        deadbeef->pl_unlock();
    }
    char shown[sizeof(w->shown)];
    snprintf(shown, sizeof(shown), "%p\n%s\n%s\n%s", (void *)it, property, field, title);
    if (!strcmp(shown, w->shown)) {
        if (it != NULL) {
            deadbeef->pl_item_unref(it);
        }
        return G_SOURCE_CONTINUE;
    }
    snprintf(w->shown, sizeof(w->shown), "%s", shown);

    if (w->track != NULL) {
        // Another song or none: the tracks heard of the previous one are forgotten
        if (w->track != it) {
            deadbeef->pl_delete_meta(w->track, TRACKS_HEARD);
        }
        deadbeef->pl_item_unref(w->track);
    }
    w->track = it;
    const int64_t tracks = parse_tracks(property);
    const uint32_t song_tracks = it != NULL && tracks > 0 ? (uint32_t)tracks : 0;
    if (song_tracks != w->song_tracks) {
        clear_buttons(w);
        w->song_tracks = song_tracks;
        for (int t = 0; t < 32; t++) {
            if (!(song_tracks & (1u << t))) {
                continue;
            }
            char number[4];
            snprintf(number, sizeof(number), "%d", t);
            GtkWidget *button = gtk_check_button_new_with_label(number);
            gtk_widget_set_tooltip_text(
                    button, "Click: play or mute the track, right-click: play it alone");
            g_signal_connect(button, "toggled", G_CALLBACK(on_track_toggled), w);
            g_signal_connect(button, "button-press-event", G_CALLBACK(on_track_pressed), w);
            gtk_widget_show(button);
            gtk_container_add(GTK_CONTAINER(w->tracks), button);
            w->buttons[t] = button;
        }
    }
    // Invalid: shown as all
    const int64_t mask = parse_tracks(field);
    set_buttons(w, mask > 0 ? (uint32_t)mask & song_tracks : 0);
    gtk_label_set_text(GTK_LABEL(w->label), it == NULL ? "No AKAO song playing" : title);
    gtk_widget_set_sensitive(w->all, song_tracks != 0);
    return G_SOURCE_CONTINUE;
}

static void w_tracks_destroy(ddb_gtkui_widget_t *base)
{
    w_tracks_t *w = (w_tracks_t *)base;
    if (w->timer_id != 0) {
        g_source_remove(w->timer_id);
        w->timer_id = 0;
    }
    if (w->track != NULL) {
        deadbeef->pl_item_unref(w->track);
        w->track = NULL;
    }
}

static ddb_gtkui_widget_t *w_tracks_create(void)
{
    w_tracks_t *w = calloc(1, sizeof(w_tracks_t));
    if (w == NULL) {
        return NULL;
    }
    w->base.widget = gtk_event_box_new();
    w->base.destroy = w_tracks_destroy;

    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 4);
    gtk_container_set_border_width(GTK_CONTAINER(box), 4);
    gtk_container_add(GTK_CONTAINER(w->base.widget), box);

    w->label = gtk_label_new("No AKAO song playing");
    gtk_label_set_ellipsize(GTK_LABEL(w->label), PANGO_ELLIPSIZE_END);
    gtk_widget_set_halign(w->label, GTK_ALIGN_START);
    gtk_box_pack_start(GTK_BOX(box), w->label, FALSE, FALSE, 0);

    // The track check boxes, "All" on their right
    GtkWidget *row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 4);
    gtk_box_pack_start(GTK_BOX(box), row, TRUE, TRUE, 0);
    w->tracks = gtk_flow_box_new();
    gtk_flow_box_set_selection_mode(GTK_FLOW_BOX(w->tracks), GTK_SELECTION_NONE);
    gtk_flow_box_set_homogeneous(GTK_FLOW_BOX(w->tracks), TRUE);
    gtk_flow_box_set_max_children_per_line(GTK_FLOW_BOX(w->tracks), 32);
    gtk_flow_box_set_column_spacing(GTK_FLOW_BOX(w->tracks), 2);
    gtk_widget_set_valign(w->tracks, GTK_ALIGN_START);
    gtk_box_pack_start(GTK_BOX(row), w->tracks, TRUE, TRUE, 0);
    w->all = gtk_button_new_with_label("All");
    gtk_widget_set_tooltip_text(w->all, "Play all the tracks");
    gtk_widget_set_valign(w->all, GTK_ALIGN_START);
    g_signal_connect(w->all, "clicked", G_CALLBACK(on_all_clicked), w);
    gtk_box_pack_start(GTK_BOX(row), w->all, FALSE, FALSE, 0);

    gtk_widget_show_all(w->base.widget);
    gtk_widget_set_sensitive(w->all, FALSE);

    gtkui_plugin->w_override_signals(w->base.widget, w);
    // The playing song and its fields, read 4 times per second
    w->timer_id = g_timeout_add(250, refresh, w);
    return (ddb_gtkui_widget_t *)w;
}

static int tracks_connect(void)
{
    gtkui_plugin = (ddb_gtkui_t *)deadbeef->plug_get_for_id(DDB_GTKUI_PLUGIN_ID);
    if (gtkui_plugin == NULL) {
        return -1;
    }
    gtkui_plugin->w_reg_widget("OpenPSF AKAO tracks", 0, w_tracks_create, WIDGET_TYPE, NULL);
    return 0;
}

static int tracks_disconnect(void)
{
    if (gtkui_plugin != NULL) {
        gtkui_plugin->w_unreg_widget(WIDGET_TYPE);
    }
    return 0;
}

static DB_misc_t plugin = {
    .plugin.api_vmajor = 1,
    .plugin.api_vminor = DDB_API_LEVEL,
    .plugin.version_major = 1,
    .plugin.version_minor = 0,
    .plugin.type = DB_PLUGIN_MISC,
    .plugin.id = "openpsf_gtk3",
    .plugin.name = "OpenPSF AKAO tracks widget",
    .plugin.descr = "Chooses the tracks of the playing AKAO song (OpenPSF player).\n"
                    "Add it to the window with View > Design Mode, right-click > Insert.",
    .plugin.copyright = "OpenPSF DeaDBeeF plugin\n"
                        "Licensed under the GNU General Public License v3\n",
    .plugin.connect = tracks_connect,
    .plugin.disconnect = tracks_disconnect,
};

#ifndef DDB_EXPORT
#  define DDB_EXPORT
#endif

DDB_EXPORT DB_plugin_t *ddb_openpsf_gtk3_load(DB_functions_t *api)
{
    deadbeef = api;
    return DB_PLUGIN(&plugin);
}
