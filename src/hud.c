
#include "gles_immediate_stubs.h"
/*
        Copyright (c) 2017-2020 ByteBit

        This file is part of KyroSpades.

        KyroSpades is free software: you can redistribute it and/or modify
        it under the terms of the GNU General Public License as published by
        the Free Software Foundation, either version 3 of the License, or
        (at your option) any later version.

        KyroSpades is distributed in the hope that it will be useful,
        but WITHOUT ANY WARRANTY; without even the implied warranty of
        MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
        GNU General Public License for more details.

        You should have received a copy of the GNU General Public License
        along with KyroSpades.  If not, see <http://www.gnu.org/licenses/>.
*/

#include <stdlib.h>
#include <math.h>
#include <string.h>
#include <stdio.h>
#include <float.h>
#include <limits.h>
#include <ctype.h>

#include "lodepng/lodepng.h"
#include "aimtrainer.h"
#include "main.h"
#include "file.h"
#include "common.h"
#include "glx.h"
#include "lighting.h"
#include "flashlight_ext.h"
#include "shadow.h"
#include "glowing_blocks.h"
#include "list.h"
#include "matrix.h"
#include "texture.h"
#include "player.h"
extern float tactical_sprint_amount;
#include "hud.h"
#include "recorder.h"
#include "http.h"
#include "parson.h"
#include "config.h"
#include "daytime_weather.h"
#include "network.h"
#include "pie_menu.h"
#include "teamplay.h"
#include "teamplay_draw.h"
#include "demo.h"
#include "rpc.h"
#include "map.h"
#include "player.h"
#include "scoreboard.h"
#include "camera.h"
#include "cameracontroller.h"
#include "ping.h"
#include "updater.h"
#include "window.h"
#include "chunk.h"
#include "utils.h"
#include "weapon.h"
#include "tracer.h"
#include "font.h"
#include "sound.h"
#include "chatlog.h"
#include "particle.h"
#include "model.h"
#include "skins.h"
#include "damagenumbers.h"
#include "smoke_ext.h"
#include "smoke_ext_intro.h"
#include "smoke_ext_outfits.h"
#include "smoke_ext_store.h"

struct hud* hud_active;
struct window_instance* hud_window;

int player_stats_blocks_placed = 0;
int player_stats_kills = 0;
int player_stats_headshots = 0;
int player_stats_deaths = 0;
float player_stats_distance = 0.0F;
int player_stats_jumps = 0;

static float player_stats_last_x = 0.0F;
static float player_stats_last_y = 0.0F;
static float player_stats_last_z = 0.0F;
static float particle_stats_last_time = 0.0F;
static int particle_stats_last_total = 0;
static float particle_stats_created_per_second = 0.0F;
static double spec_color_palette_time = 0.0;

void player_stats_reset() {
        player_stats_blocks_placed = 0;
        player_stats_kills = 0;
        player_stats_headshots = 0;
        player_stats_deaths = 0;
        player_stats_distance = 0.0F;
        player_stats_jumps = 0;
}

#define LIGHTEN(c) (255.F * (settings.lighten_colors / 255.F) + c * (1.F - settings.lighten_colors / 255.F))

static int is_inside_centered(double mx, double my, int x, int y, int w, int h) {
        return mx >= x - w / 2 && mx < x + w / 2 && my >= y - h / 2 && my < y + h / 2;
}

static int is_inside(double mx, double my, int x, int y, int w, int h) {
        return mx >= x && mx < x + w && my >= y && my < y + h;
}

/* -- Block-colour palette geometry --------------------------------------
   The 8x8 swatch grid is 75% of its former size and centered along the bottom,
   keeping it clear of the ammo display on the right. These helpers drive the
   renderer, touch hit-test and aim-zone exclusion from the same geometry.
   Coordinates are HUD/GL space: origin bottom-left, y UP. Grid row gy=0 is the
   TOP row, matching texture_block_color(). NOTE: window.c mirrors these
   fractions -- keep both in sync. */
#define PALETTE_CELLS 8
static inline float palette_cell(void)   { return settings.window_height * 0.024F; }
static inline float palette_size(void)   { return palette_cell() * PALETTE_CELLS; }
static inline float palette_left(void)   { return (settings.window_width - palette_size()) * 0.5F; }
static inline float palette_bottom(void) { return settings.window_height * 0.045F; }   /* GL y, clears home indicator */
static inline float palette_top(void)    { return palette_bottom() + palette_size(); } /* GL y of grid top */

/* Map a touch point (screen coords, y DOWN) to a grid cell, clamping to
   [0,7] so a drag that strays slightly off-grid still scrubs the edge row. */
static void palette_cell_clamp(float sx, float sy, int* gx, int* gy) {
        float gl_y = settings.window_height - sy;
        int cx = (int)((sx - palette_left()) / palette_cell());
        int cy = (int)((palette_top() - gl_y) / palette_cell()); /* gy=0 at top */
        if(cx < 0) cx = 0;
        if(cx > 7) cx = 7;
        if(cy < 0) cy = 0;
        if(cy > 7) cy = 7;
        *gx = cx;
        *gy = cy;
}

/* Strict membership test (no clamp): did a touch START inside the palette? */
static int palette_contains(float sx, float sy) {
        float gl_y = settings.window_height - sy;
        return sx >= palette_left() && sx < palette_left() + palette_size()
                && gl_y >= palette_bottom() && gl_y < palette_top();
}

/* Draw only an outline BEHIND the selected swatch. Each palette swatch uses
   6 of its source texture's 8 pixels, so its visible size is 75% of a cell and
   is anchored at the cell's top-left. The border follows that exact geometry;
   the palette texture is drawn afterward and covers the center, leaving a
   correctly centered flashing outline rather than a black/white overlay cube. */
static void palette_draw_selection_border(unsigned int selected_color) {
        float cell = palette_cell();
        float swatch = cell * 0.75F;
        float border = cell * 0.08F;
        for(int y = 0; y < 8; y++) {
                for(int x = 0; x < 8; x++) {
                        if(texture_block_color(x, y) == selected_color) {
                                unsigned char flash = (((int)(window_time() * 4)) & 1) * 0xFF;
                                glColor3ub(flash, flash, flash);
                                texture_draw_empty(palette_left() + x * cell - border,
                                                   palette_top() - y * cell + border,
                                                   swatch + border * 2.0F,
                                                   swatch + border * 2.0F);
                                return;
                        }
                }
        }
}

static void format_comma(char* buffer, int value) {
        char tmp[32];
        sprintf(tmp, "%d", value);
        int len = strlen(tmp);
        int j = 0;
        for(int i = 0; i < len; i++) {
                if(i > 0 && (len - i) % 3 == 0) {
                        buffer[j++] = ',';
                }
                buffer[j++] = tmp[i];
        }
        buffer[j] = '\0';
}

void hud_init() {
        hud_serverlist.ctx = malloc(sizeof(mu_Context));
        hud_settings.ctx = malloc(sizeof(mu_Context));
        hud_controls.ctx = malloc(sizeof(mu_Context));
        hud_chatlog.ctx = malloc(sizeof(mu_Context));
        hud_demolist.ctx = malloc(sizeof(mu_Context));
        hud_skins.ctx = malloc(sizeof(mu_Context));
        hud_macros.ctx = malloc(sizeof(mu_Context));
        hud_recording.ctx = malloc(sizeof(mu_Context));
        hud_replay.ctx = malloc(sizeof(mu_Context));

        if(!hud_serverlist.ctx || !hud_settings.ctx || !hud_controls.ctx ||
           !hud_chatlog.ctx || !hud_demolist.ctx || !hud_skins.ctx ||
           !hud_macros.ctx || !hud_recording.ctx || !hud_replay.ctx) {
                log_error("hud_init: failed to allocate microui contexts");
                free(hud_serverlist.ctx);
                free(hud_settings.ctx);
                free(hud_controls.ctx);
                free(hud_chatlog.ctx);
                free(hud_demolist.ctx);
                free(hud_skins.ctx);
                free(hud_macros.ctx);
                free(hud_recording.ctx);
                free(hud_replay.ctx);
                hud_serverlist.ctx = hud_settings.ctx = hud_controls.ctx = NULL;
                hud_chatlog.ctx = hud_demolist.ctx = hud_skins.ctx = NULL;
                hud_macros.ctx = hud_recording.ctx = hud_replay.ctx = NULL;
                return;
        }

        hud_change(&hud_serverlist);
}

void hud_accent_rgb(int* r, int* g, int* b) {
        if(settings.ui_rgb) {
                /* Three phase-shifted cosine waves produce a continuous rainbow
                   with no hard hue boundaries. Speed is radians per second, so
                   the default 1.0 completes a cycle in about 6.28 seconds. */
                float phase = (float)window_time() * settings.ui_rgb_speed;
                *r = (int)(127.5F * (cosf(phase) + 1.0F));
                *g = (int)(127.5F * (cosf(phase - 2.0943951F) + 1.0F));
                *b = (int)(127.5F * (cosf(phase - 4.1887902F) + 1.0F));
        } else {
                *r = settings.ui_accent_r;
                *g = settings.ui_accent_g;
                *b = settings.ui_accent_b;
        }
}

int hud_accent_red(void) {
        int r, g, b;
        hud_accent_rgb(&r, &g, &b);
        return r;
}

int hud_accent_green(void) {
        int r, g, b;
        hud_accent_rgb(&r, &g, &b);
        return g;
}

int hud_accent_blue(void) {
        int r, g, b;
        hud_accent_rgb(&r, &g, &b);
        return b;
}

inline int hud_accent_color() {
        int r, g, b;
        hud_accent_rgb(&r, &g, &b);
        return rgb(r, g, b);
}

float hud_ui_scale(void) {
#if defined(OS_IOS)
        /* Every iOS device is a high-DPI Retina display, and with HIGHDPI the
           drawable is full native resolution, so the microui menus (serverlist,
           settings, demos) render tiny at 1.0. Double them. */
        return 2.0F;
#elif defined(__ANDROID__)
        /* Enlarge touch targets on physically small, high-resolution screens.
           Android-only for now: the >=1920 heuristic would otherwise also double
           the UI on ordinary 1080p desktop monitors. Proper DPI-based scaling for
           desktop can be added later. Cached; invalidated on window resize via
           hud_ui_scale_invalidate(). */
        static float cached_scale = 0.0F;
        static int cached_w = 0, cached_h = 0;
        if(cached_scale > 0.0F && settings.window_width == cached_w && settings.window_height == cached_h)
                return cached_scale;
        int big = settings.window_width > settings.window_height
                ? settings.window_width : settings.window_height;
        cached_scale = (big >= 1920) ? 2.0F : 1.0F;
        cached_w = settings.window_width;
        cached_h = settings.window_height;
        return cached_scale;
#else
        return 1.0F;
#endif
}

static int mu_text_height(mu_Font font) {
        return (int)(16.F * hud_ui_scale());
}

/* microui asks for text widths one substring at a time; these bound the
   temporary buffers so a caller cannot size them. */
#define MU_TEXT_MEASURE_MAX 512
#define MU_SKINS_PREVIEW_COLS_MAX 16

static int mu_text_width(mu_Font font, const char* text, int len) {
        if(len <= 0) {
                return ceil(font_length(mu_text_height(font), (char*)text));
        } else {
                /* microui measures substrings; a VLA here let the caller's
                   length decide the stack usage. Clamp instead. */
                char tmp[MU_TEXT_MEASURE_MAX];
                int n = len < MU_TEXT_MEASURE_MAX - 1 ? len : MU_TEXT_MEASURE_MAX - 1;
                memcpy(tmp, text, (size_t)n);
                tmp[n] = 0;
                return ceil(font_length(mu_text_height(font), tmp));
        }
}

static void mu_text_color(mu_Context* ctx, int red, int green, int blue) {
        ctx->style->colors[MU_COLOR_TEXT] = mu_color(red, green, blue, 255);
}

static void mu_text_color_default(mu_Context* ctx) {
        ctx->style->colors[MU_COLOR_TEXT] = mu_color(230, 230, 230, 255);
}

static mu_Color mu_accent_color(float m, int a) {
        int r, g, b;
        hud_accent_rgb(&r, &g, &b);
        return mu_color(
                max(0, min(255, r * m)),
                max(0, min(255, g * m)),
                max(0, min(255, b * m)),
                a
        );
}

static void mu_text_accent_color(mu_Context* ctx, float m) {
        mu_Color color = mu_accent_color(m, 255);
        mu_text_color(ctx, color.r, color.g, color.b);
}

/* --- Focus-driven soft-keyboard (IME) management -------------------------
   Calling window_textinput(1) unconditionally on screen init pops the
   Android soft keyboard whenever a menu merely opens, and starting/stopping
   the IME on every hud transition is expensive and crash-prone. Instead,
   textboxes report whether they hold microui focus each frame, and the IME
   is toggled only on actual focus transitions (i.e. when the user taps the
   field). The in-game chat keeps managing window_textinput() itself;
   hud_ime_update() backs off whenever the active hud has no microui
   context. */
static int hud_ime_focus_frame = 0;

static int hud_textbox(mu_Context* ctx, char* buf, int bufsz, int opt) {
        /* mu_textbox_ex derives its id from the buffer pointer value; computing
           it the same way here lets us know if this textbox holds focus */
        mu_Id id = mu_get_id(ctx, &buf, sizeof(buf));
        int res = mu_textbox_ex(ctx, buf, bufsz, opt);
        if(ctx->focus == id)
                hud_ime_focus_frame = 1;
        return res;
}

void hud_ime_update() {
        static int ime_active = -1;
        if(!hud_active->ctx) {
                ime_active = -1; /* ingame: chat code owns window_textinput() */
                return;
        }
        if(hud_ime_focus_frame != ime_active) {
                window_textinput(hud_ime_focus_frame);
                ime_active = hud_ime_focus_frame;
        }
        hud_ime_focus_frame = 0;
}

static void hud_refresh_accent_style(mu_Context* ctx) {
        if(!ctx) return;
        ctx->style->colors[MU_COLOR_BASE] = mu_accent_color(0.3F, 255);
        ctx->style->colors[MU_COLOR_BORDER] = mu_accent_color(0.8F, 255);
        ctx->style->colors[MU_COLOR_BUTTON] = mu_accent_color(0.3F, 255);
        ctx->style->colors[MU_COLOR_BUTTONHOVER] = mu_accent_color(0.55F, 255);
        ctx->style->colors[MU_COLOR_BUTTONFOCUS] = mu_accent_color(0.72F, 255);
        ctx->style->colors[MU_COLOR_BASEFOCUS] = mu_accent_color(0.5F, 255);
        ctx->style->colors[MU_COLOR_BASEHOVER] = mu_accent_color(0.4F, 255);
        ctx->style->colors[MU_COLOR_PANELBG] = mu_accent_color(0.1F, 192);
        ctx->style->colors[MU_COLOR_WINDOWBG] = mu_accent_color(0.1F, 192);
        ctx->style->colors[MU_COLOR_TITLEBG] = mu_accent_color(0.8F, 255);
        ctx->style->colors[MU_COLOR_SCROLLTHUMB] = mu_accent_color(0.5F, 255);
        ctx->style->colors[MU_COLOR_SCROLLBASE] = mu_accent_color(0.05F, 255);
}

static void hud_settings_commit(void);

void hud_change(struct hud* new) {
        int entering = hud_active != new;
        /* A drag can be interrupted by Escape or navigation before mouse-up. */
        if(hud_active == &hud_settings && new != &hud_settings)
                hud_settings_commit();
        config_key_reset_togglestates();
        hud_active = new;

        if(hud_active->ctx) {
                if(new == &hud_settings)
                        mu_init_keep_treenodes(hud_active->ctx);
                else
                        mu_init(hud_active->ctx);
                hud_active->ctx->smooth_scroll = new != &hud_chatlog;
                hud_active->ctx->entrance_active = entering && !settings.ui_reduced_motion;
                hud_active->ctx->entrance_start = window_time();
                hud_active->ctx->text_width = mu_text_width;
                hud_active->ctx->text_height = mu_text_height;
                hud_active->ctx->get_clipboard = window_clipboard;
                hud_active->ctx->set_clipboard = window_setclipboard;
                hud_refresh_accent_style(hud_active->ctx);
        }

        if(hud_active->init)
                hud_active->init();
}

/* Presentation-only motion. Layout and hit testing always use resting bounds. */
static void hud_entrance(mu_Context* ctx, float delay, float duration, float travel, float alpha) {
        if(ctx->entrance_active)
                mu_paint_motion(ctx, ctx->time - ctx->entrance_start, delay, duration,
                                travel * hud_ui_scale(), alpha);
        else
                mu_paint_reset(ctx);
}

static void hud_settings_row_motion(mu_Context* ctx, int row, mu_Id section) {
        if(ctx->local_active && (ctx->local_id == 0 || ctx->local_id == section))
                mu_paint_motion(ctx, ctx->time - ctx->local_start, 0.0F, 0.135F,
                                5.0F * hud_ui_scale(), 0.70F);
        else
                hud_entrance(ctx, 0.036F + 0.012F * min(row / 2, 4), 0.155F, 8.0F, 0.55F);
}

/*          HUD_INGAME START           */

static float hud_ingame_touch_x = 0.0F;
static float hud_ingame_touch_y = 0.0F;
static void* demo_scrub_finger = NULL;
static float demo_scrub_target = 0.0f;

int screen_current = SCREEN_NONE;
int show_exit = 0;
int show_update_popup = 0;
static char latest_ver[32];

/* Multi-line chat input: cursor offset into chat[0][0] in bytes, plus
   wrapping helpers. Buffer remains a single string (newlines never get
   stored), but the field can wrap onto up to CHAT_INPUT_MAX_ROWS rows. */
#define CHAT_INPUT_MAX_ROWS 3
#define CHAT_INPUT_ROW_H 16.0F
int chat_cursor = 0;
int chat_input_rows = 1;
/* Selection: -1 = none. When set and != chat_cursor, range
   [min(anchor, cursor), max(anchor, cursor)) is the active selection. */
int chat_sel_anchor = -1;
static int chat_drag_active = 0;

static void chat_cursor_clamp(void) {
        int len = (int)strlen(chat[0][0]);
        if(chat_cursor < 0) chat_cursor = 0;
        if(chat_cursor > len) chat_cursor = len;
        if(chat_sel_anchor > len) chat_sel_anchor = len;
}

static int chat_sel_active(void) {
        return chat_sel_anchor >= 0 && chat_sel_anchor != chat_cursor;
}

static void chat_sel_clear(void) {
        chat_sel_anchor = -1;
}

static void chat_sel_range(int* lo, int* hi) {
        int a = chat_sel_anchor, b = chat_cursor;
        if(a < 0) { *lo = *hi = b; return; }
        if(a <= b) { *lo = a; *hi = b; } else { *lo = b; *hi = a; }
}

static int chat_sel_delete(void) {
        chat_cursor_clamp();
        if(!chat_sel_active()) return 0;
        int lo, hi;
        chat_sel_range(&lo, &hi);
        int len = (int)strlen(chat[0][0]);
        memmove(chat[0][0] + lo, chat[0][0] + hi, len - hi + 1);
        chat_cursor = lo;
        chat_sel_clear();
        return 1;
}

static void chat_sel_copy_to_clipboard(void) {
        chat_cursor_clamp();
        if(!chat_sel_active()) return;
        int lo, hi;
        chat_sel_range(&lo, &hi);
        char buf[260];
        int n = hi - lo;
        if(n > (int)sizeof(buf) - 1) n = sizeof(buf) - 1;
        memcpy(buf, chat[0][0] + lo, n);
        buf[n] = 0;
        window_setclipboard(buf);
}

/* Move cursor; with shift held, extend selection (seeding anchor at the
   pre-move position if there was none). Without shift, drop selection. */
static void chat_cursor_move_with_shift(int new_cursor, int shift_held) {
        if(shift_held) {
                if(chat_sel_anchor < 0) chat_sel_anchor = chat_cursor;
        } else {
                chat_sel_clear();
        }
        chat_cursor = new_cursor;
}

static int chat_wrap(float available_w, int* row_starts, int* row_lens, int max_rows) {
        char* s = chat[0][0];
        int len = (int)strlen(s);
        if(len == 0) { row_starts[0] = 0; row_lens[0] = 0; return 1; }
        int rows = 0;
        int i = 0;
        char tmp[260];
        while(rows < max_rows) {
                int start = i;
                int last_break = -1;
                int hard_break = -1;
                int end = i;
                while(end < len) {
                        if(s[end] == '\n') { hard_break = end; break; }
                        int take = end - start + 1;
                        if(take >= (int)sizeof(tmp)) break;
                        memcpy(tmp, s + start, take);
                        tmp[take] = 0;
                        if(font_length(CHAT_INPUT_ROW_H, tmp) > available_w) break;
                        if(s[end] == ' ') last_break = end;
                        end++;
                }
                if(hard_break >= 0) {
                        row_starts[rows] = start;
                        row_lens[rows] = hard_break - start;
                        rows++;
                        i = hard_break + 1;
                        if(i > len) break;
                        continue;
                }
                if(end >= len) {
                        row_starts[rows] = start;
                        row_lens[rows] = end - start;
                        rows++;
                        break;
                }
                int cut = (last_break > start) ? last_break + 1 : end;
                if(cut <= start) cut = start + 1;
                row_starts[rows] = start;
                row_lens[rows] = cut - start;
                rows++;
                i = cut;
        }
        return rows;
}

static void chat_cursor_to_rowcol(const int* row_starts, const int* row_lens, int rows,
                                                                  int* out_row, int* out_col) {
        for(int r = 0; r < rows; r++) {
                int s = row_starts[r];
                int e = s + row_lens[r];
                if((chat_cursor >= s && chat_cursor < e) || (r == rows - 1 && chat_cursor >= s)) {
                        *out_row = r; *out_col = chat_cursor - s; return;
                }
        }
        *out_row = rows - 1; *out_col = row_lens[rows - 1];
}

/* Map a screen-pixel mouse position (top-left origin) to a byte offset
   in chat[0][0]. Returns -1 if outside the chat input area. */
static int chat_input_offset_at(double sx_pixel, double sy_pixel) {
        float sx = (float)sx_pixel;
        float sy = (float)settings.window_height - (float)sy_pixel;
        float avail_w = (float)settings.window_width - 11.0F - 16.0F;
        int row_starts[CHAT_INPUT_MAX_ROWS], row_lens[CHAT_INPUT_MAX_ROWS];
        int rows = chat_wrap(avail_w, row_starts, row_lens, CHAT_INPUT_MAX_ROWS);

        float top_baseline = 69.0F + (rows - 1) * CHAT_INPUT_ROW_H;
        if(sy < 69.0F - CHAT_INPUT_ROW_H - 4.0F || sy > top_baseline + 4.0F) return -1;
        if(sx < 3.0F || sx > 11.0F + avail_w + 5.0F) return -1;

        int picked = 0;
        for(int r = 0; r < rows; r++) {
                float baseline = 69.0F + (rows - 1 - r) * CHAT_INPUT_ROW_H;
                if(sy <= baseline + 4.0F) picked = r;
        }

        int n = row_lens[picked];
        char tmp[260];
        if(n >= (int)sizeof(tmp)) n = (int)sizeof(tmp) - 1;
        memcpy(tmp, chat[0][0] + row_starts[picked], n);
        tmp[n] = 0;

        float rel_x = sx - 11.0F;
        if(rel_x <= 0.0F) return row_starts[picked];

        int best = 0;
        float best_diff = 1e9F;
        char acc[260];
        for(int i = 0; i <= n; i++) {
                memcpy(acc, tmp, i);
                acc[i] = 0;
                float w = font_length(CHAT_INPUT_ROW_H, acc);
                float d = fabsf(w - rel_x);
                if(d < best_diff) { best_diff = d; best = i; }
        }
        int off = row_starts[picked] + best;
        int len = (int)strlen(chat[0][0]);
        if(off > len) off = len;
        while(off > 0 && ((unsigned char)chat[0][0][off] & 0xC0) == 0x80) off--;
        return off;
}

static int mouse_seed_pending = 1;
static void hud_colorpicker_close(int restore_cursor);

static int pie_attack_suppressed[2];
static int pie_key_down;
static float teamplay_last_tick;
static float join_displayed_progress;
static double join_progress_time = -1.0;

static void hud_ingame_init() {
        join_displayed_progress = 0.0F;
        join_progress_time = -1.0;
        pie_menu_close(false);
        pie_attack_suppressed[0] = pie_attack_suppressed[1] = 0;
        pie_key_down = 0;
        teamplay_last_tick = game_time();
        teamplay_overlay_hold(false);
        hud_colorpicker_close(0); /* never come back to a half-open picker */
        window_textinput(0);
        chat_input_mode = CHAT_NO_INPUT;
        window_mousemode(WINDOW_CURSOR_DISABLED);
        mouse_seed_pending = 1;
}

struct player_table {
        unsigned char id;
        unsigned int score;
};

static int playertable_sort(const void* a, const void* b) {
        struct player_table* aa = (struct player_table*)a;
        struct player_table* bb = (struct player_table*)b;
        return bb->score - aa->score;
}

static int scoreboard_scroll_offset = 0;
static int scoreboard_scroll_max = 0;
static float scoreboard_scroll_accum = 0.0F;

static int scoreboard_is_open(void) {
        return (chat_input_mode == CHAT_NO_INPUT && window_key_down(WINDOW_KEY_TAB))
               || camera_mode == CAMERAMODE_SELECTION;
}

/* Draw a genuinely solid HUD rectangle. Fixed-function rendering can inherit
   a bound font/UI texture from an earlier draw; texture_draw_empty() is also
   used by texture_draw() and therefore deliberately does not change that
   state itself. Keep the untextured state change local to scoreboard framing. */
static void scoreboard_draw_solid_rect(float x, float top, float width, float height) {
        if(width <= 0.0F || height <= 0.0F)
                return;
#ifndef OPENGL_CORE
#ifdef OPENGL_ES
        if(gles_version < 2)
#endif
                glDisable(GL_TEXTURE_2D);
#endif
        texture_draw_empty(x, top, width, height);
}

/* Draw only the requested frame: no per-row rectangles or horizontal row
   separators. The border stays inside the supplied rectangle so the calculated
   scoreboard bounds and scroll clipping remain unchanged. */
static void scoreboard_draw_box_outline(float x, float top, float width, float height) {
        if(width <= 0.0F || height <= 0.0F)
                return;
        glColor4f(0.0F, 0.0F, 0.0F, 1.0F);
        scoreboard_draw_solid_rect(x, top, width, SCOREBOARD_BORDER_WIDTH);
        scoreboard_draw_solid_rect(x, top - height + SCOREBOARD_BORDER_WIDTH,
                                   width, SCOREBOARD_BORDER_WIDTH);
        scoreboard_draw_solid_rect(x, top, SCOREBOARD_BORDER_WIDTH, height);
        scoreboard_draw_solid_rect(x + width - SCOREBOARD_BORDER_WIDTH, top,
                                   SCOREBOARD_BORDER_WIDTH, height);
}

static void hud_ingame_render3D() {
        glDepthRange(0.0F, 0.05F);

        matrix_identity(matrix_projection);
        matrix_perspective(matrix_projection, CAMERA_DEFAULT_FOV,
                                           ((float)settings.window_width) / ((float)settings.window_height), 0.1F, 128.0F);
        matrix_identity(matrix_view);
        matrix_upload_p();

        if(!network_map_transfer) {
                if(camera_mode == CAMERAMODE_FPS && players[local_player_id].items_show) {
                        players[local_player_id].input.buttons.rmb = 0;

                        /* Compact tool-switch overlay: keep the same four-item
                           presentation and selected-item emphasis, but render the
                           entire row at half scale and half spacing. Its baseline
                           is placed close to the lower edge of the view instead of
                           floating below screen centre. */
                        const float tool_overlay_scale = 0.5F;
                        const float tool_overlay_x = -1.125F;
                        const float tool_overlay_y = -3.15F;
                        const float tool_overlay_spacing = 0.75F;

                        matrix_identity(matrix_model);
                        matrix_translate(matrix_model, tool_overlay_x, tool_overlay_y, -6.0F);
                        matrix_rotate(matrix_model, window_time() * 57.4F, 0.0F, 1.0F, 0.0F);
                        matrix_translate(matrix_model, (model_spade.xpiv - model_spade.xsiz / 2) * 0.05F,
                                                         (model_spade.zpiv - model_spade.zsiz / 2) * 0.05F,
                                                         (model_spade.ypiv - model_spade.ysiz / 2) * 0.05F);
                        matrix_scale3(matrix_model, tool_overlay_scale);
                        if(players[local_player_id].held_item == TOOL_SPADE) {
                                matrix_scale(matrix_model, 1.5F, 1.5F, 1.5F);
                        }
                        matrix_upload();
                        kv6_render(&model_spade, players[local_player_id].team);

                        if(local_player_blocks > 0) {
                                matrix_identity(matrix_model);
                                matrix_translate(matrix_model, tool_overlay_x, tool_overlay_y, -6.0F);
                                matrix_translate(matrix_model, tool_overlay_spacing, 0.0F, 0.0F);
                                matrix_rotate(matrix_model, window_time() * 57.4F, 0.0F, 1.0F, 0.0F);
                                matrix_translate(matrix_model, (model_block.xpiv - model_block.xsiz / 2) * 0.05F,
                                                                 (model_block.zpiv - model_block.zsiz / 2) * 0.05F,
                                                                 (model_block.ypiv - model_block.ysiz / 2) * 0.05F);
                                matrix_scale3(matrix_model, tool_overlay_scale);
                                if(players[local_player_id].held_item == TOOL_BLOCK) {
                                        matrix_scale(matrix_model, 1.5F, 1.5F, 1.5F);
                                }
                                model_block.red = players[local_player_id].block.red / 255.0F;
                                model_block.green = players[local_player_id].block.green / 255.0F;
                                model_block.blue = players[local_player_id].block.blue / 255.0F;
                                matrix_upload();
                                kv6_render(&model_block, players[local_player_id].team);
                        }

                        if(local_player_ammo + local_player_ammo_reserved > 0) {
                                struct kv6_t* gun;
                                switch(players[local_player_id].weapon) {
                                        default:
                                        case WEAPON_RIFLE: gun = &model_semi; break;
                                        case WEAPON_SMG: gun = &model_smg; break;
                                        case WEAPON_SHOTGUN: gun = &model_shotgun; break;
                                }
                                matrix_identity(matrix_model);
                                matrix_translate(matrix_model, tool_overlay_x, tool_overlay_y, -6.0F);
                                matrix_translate(matrix_model, tool_overlay_spacing * 2.0F, 0.0F, 0.0F);
                                matrix_rotate(matrix_model, window_time() * 57.4F, 0.0F, 1.0F, 0.0F);
                                matrix_translate(matrix_model, (gun->xpiv - gun->xsiz / 2) * gun->scale, (gun->zpiv - gun->zsiz / 2) * gun->scale,
                                                                 (gun->ypiv - gun->ysiz / 2) * gun->scale);
                                matrix_scale3(matrix_model, tool_overlay_scale);
                                if(players[local_player_id].held_item == TOOL_GUN) {
                                        matrix_scale(matrix_model, 1.5F, 1.5F, 1.5F);
                                }
                                matrix_upload();
                                kv6_render(gun, players[local_player_id].team);
                        }

                        if(local_player_grenades > 0) {
                                matrix_identity(matrix_model);
                                matrix_translate(matrix_model, tool_overlay_x, tool_overlay_y, -6.0F);
                                matrix_translate(matrix_model, tool_overlay_spacing * 3.0F, 0.0F, 0.0F);
                                matrix_rotate(matrix_model, window_time() * 57.4F, 0.0F, 1.0F, 0.0F);
                                matrix_translate(matrix_model, (model_grenade.xpiv - model_grenade.xsiz / 2) * model_grenade.scale,
                                                                 (model_grenade.zpiv - model_grenade.zsiz / 2) * model_grenade.scale,
                                                                 (model_grenade.ypiv - model_grenade.ysiz / 2) * model_grenade.scale);
                                matrix_scale3(matrix_model, tool_overlay_scale);
                                if(players[local_player_id].held_item == TOOL_GRENADE) {
                                        matrix_scale(matrix_model, 1.5F, 1.5F, 1.5F);
                                }
                                matrix_upload();
                                kv6_render(&model_grenade, players[local_player_id].team);
                        }
                }

                if(screen_current == SCREEN_TEAM_SELECT) {
                        matrix_identity(matrix_model);
                        matrix_translate(matrix_model, -1.4F, -2.0F, -3.0F);
                        matrix_rotate(matrix_model, -90.0F + 22.5F, 0.0F, 1.0F, 0.0F);
                        matrix_upload();
                        struct Player p_hud;
                        memset(&p_hud, 0, sizeof(struct Player));
                        p_hud.spade_use_timer = FLT_MAX;
                        p_hud.input.keys.packed = 0;
                        p_hud.held_item = TOOL_SPADE;
                        p_hud.input.buttons.packed = 0;
                        p_hud.physics.eye.x = p_hud.pos.x = 0;
                        p_hud.physics.eye.y = p_hud.pos.y = 0;
                        p_hud.physics.eye.z = p_hud.pos.z = 0;
                        p_hud.physics.velocity.x = 0.0F;
                        p_hud.physics.velocity.y = 0.0F;
                        p_hud.physics.velocity.z = 0.0F;
                        p_hud.orientation.x = p_hud.orientation_smooth.x = 1.0F;
                        p_hud.orientation.y = p_hud.orientation_smooth.y = 0.0F;
                        p_hud.orientation.z = p_hud.orientation_smooth.z = 0.0F;
                        p_hud.alive = 1;

                        p_hud.team = TEAM_1;
                        player_render(&p_hud, PLAYERS_MAX);
                        matrix_identity(matrix_model);
                        matrix_translate(matrix_model, 1.4F, -2.0F, -3.0F);
                        matrix_rotate(matrix_model, -90.0F - 22.5F, 0.0F, 1.0F, 0.0F);
                        matrix_upload();
                        p_hud.team = TEAM_2;
                        player_render(&p_hud, PLAYERS_MAX);
                }

                if(screen_current == SCREEN_GUN_SELECT) {
                        int team = network_logged_in ? players[local_player_id].team : local_player_newteam;

                        matrix_identity(matrix_model);
                        matrix_translate(matrix_model, -1.5F, -1.25F, -3.25F);
                        matrix_rotate(matrix_model, window_time() * 90.0F, 0.0F, 1.0F, 0.0F);
                        matrix_translate(matrix_model, (model_semi.xpiv - model_semi.xsiz / 2.0F) * model_semi.scale,
                                                         (model_semi.zpiv - model_semi.zsiz / 2.0F) * model_semi.scale,
                                                         (model_semi.ypiv - model_semi.ysiz / 2.0F) * model_semi.scale);
                        matrix_upload();
                        kv6_render(&model_semi, team);

                        matrix_identity(matrix_model);
                        matrix_translate(matrix_model, 0.0F, -1.25F, -3.25F);
                        matrix_rotate(matrix_model, window_time() * 90.0F, 0.0F, 1.0F, 0.0F);
                        matrix_translate(matrix_model, (model_smg.xpiv - model_smg.xsiz / 2.0F) * model_smg.scale,
                                                         (model_smg.zpiv - model_smg.zsiz / 2.0F) * model_smg.scale,
                                                         (model_smg.ypiv - model_smg.ysiz / 2.0F) * model_smg.scale);
                        matrix_upload();
                        kv6_render(&model_smg, team);

                        matrix_identity(matrix_model);
                        matrix_translate(matrix_model, 1.5F, -1.25F, -3.25F);
                        matrix_rotate(matrix_model, window_time() * 90.0F, 0.0F, 1.0F, 0.0F);
                        matrix_translate(matrix_model, (model_shotgun.xpiv - model_shotgun.xsiz / 2.0F) * model_shotgun.scale,
                                                         (model_shotgun.zpiv - model_shotgun.zsiz / 2.0F) * model_shotgun.scale,
                                                         (model_shotgun.ypiv - model_shotgun.ysiz / 2.0F) * model_shotgun.scale);
                        matrix_upload();
                        kv6_render(&model_shotgun, team);
                }

                struct kv6_t* rotating_model = NULL;
                int rotating_model_team = TEAM_SPECTATOR;
                if(gamestate.gamemode_type == GAMEMODE_CTF) {
                        switch(players[local_player_id].team) {
                                case TEAM_1:
                                        if(TEAM_2_INTEL_HELD(gamestate.gamemode.ctf)
                                           && gamestate.gamemode.ctf.team_2_intel_location.held.player_id == local_player_id) {
                                                rotating_model = &model_intel;
                                                rotating_model_team = TEAM_2;
                                        }
                                        break;
                                case TEAM_2:
                                        if(TEAM_1_INTEL_HELD(gamestate.gamemode.ctf)
                                           && gamestate.gamemode.ctf.team_1_intel_location.held.player_id == local_player_id) {
                                                rotating_model = &model_intel;
                                                rotating_model_team = TEAM_1;
                                        }
                                        break;
                        }
                }
                if(gamestate.gamemode_type == GAMEMODE_TC) {
                        for(int k = 0; k < gamestate.gamemode.tc.territory_count; k++) {
                                float dtx = gamestate.gamemode.tc.territory[k].x - players[local_player_id].pos.x;
                                float dty = (63.0F - gamestate.gamemode.tc.territory[k].z) - players[local_player_id].pos.y;
                                float dtz = gamestate.gamemode.tc.territory[k].y - players[local_player_id].pos.z;
                                float l = dtx * dtx + dty * dty + dtz * dtz;
                                if(l <= 20.0F * 20.0F) {
                                        rotating_model = &model_tent;
                                        rotating_model_team = gamestate.gamemode.tc.territory[k].team;
                                        break;
                                }
                        }
                }
                if(rotating_model) {
                        matrix_identity(matrix_model);
                        matrix_translate(matrix_model, 0.0F,
                                                         -(rotating_model->zsiz * 0.5F + rotating_model->zpiv) * rotating_model->scale, -10.0F);
                        matrix_rotate(matrix_model, window_time() * 90.0F, 0.0F, 1.0F, 0.0F);
                        /* Put the model's bounding-box centre on the rotation
                           axis so the spinning intel doesn't wobble around a
                           point that is off the pole.  The offset is applied
                           in the model's scaled space (after kv6_render's
                           pivot translate), so it is in world units. */
                        matrix_translate(matrix_model,
                                         -((rotating_model->xsiz * 0.5F - rotating_model->xpiv) * rotating_model->scale),
                                         0.0F,
                                         -((rotating_model->zsiz * 0.5F - rotating_model->zpiv) * rotating_model->scale));
                        matrix_upload();
                        glViewport(-settings.window_width * 0.4F, settings.window_height * 0.2F, settings.window_width,
                                           settings.window_height);
                        kv6_render(rotating_model, rotating_model_team);
                        glViewport(0.0F, 0.0F, settings.window_width, settings.window_height);
                }
        }
}

static void hud_ingame_keyboard(int key, int action, int mods, int internal);

static int hud_ingame_onscreencontrol(int index, char* str, int activate) {
        if(chat_input_mode == CHAT_NO_INPUT) {
                if(show_exit) {
                        switch(index) {
                                case 0:
                                        if(str)
                                                strcpy(str, "Yes");
                                        if(activate == 0)
                                                hud_ingame_keyboard(WINDOW_KEY_YES, WINDOW_RELEASE, 0, 0);
                                        if(activate == 1)
                                                hud_ingame_keyboard(WINDOW_KEY_YES, WINDOW_PRESS, 0, 0);
                                        return 1;
                                case 1:
                                        if(str)
                                                strcpy(str, "No");
                                        if(activate == 0)
                                                hud_ingame_keyboard(WINDOW_KEY_NO, WINDOW_RELEASE, 0, 0);
                                        if(activate == 1)
                                                hud_ingame_keyboard(WINDOW_KEY_NO, WINDOW_PRESS, 0, 0);
                                        return 1;
                        }
                } else {
                        if(!network_connected || network_logged_in || demo_is_playing()) {
                                /* Demo playback only needs the spectator controls
                                   (LMB/RMB/Cam + Jump/Crouch). The top row would
                                   just overlap the seek bar and do nothing. */
                                if(demo_is_playing() && index <= 6)
                                        return 0;
                                switch(index) {
                                        case 0:
                                                if(str)
                                                        strcpy(str, "G-Chat");
                                                if(activate == 0)
                                                        hud_ingame_keyboard(WINDOW_KEY_CHAT, WINDOW_RELEASE, 0, 0);
                                                if(activate == 1)
                                                        hud_ingame_keyboard(WINDOW_KEY_CHAT, WINDOW_PRESS, 0, 0);
                                                return 1;
                                        case 1:
                                                if(str)
                                                        strcpy(str, "T-Chat");
                                                if(activate == 0)
                                                        hud_ingame_keyboard(WINDOW_KEY_YES, WINDOW_RELEASE, 0, 0);
                                                if(activate == 1)
                                                        hud_ingame_keyboard(WINDOW_KEY_YES, WINDOW_PRESS, 0, 0);
                                                return 1;
                                        case 2:
                                                if(str)
                                                        strcpy(str, "Score");
                                                /* A touch tap is press+release in quick succession, so the
                                                   hold-to-view scoreboard would only flash for a frame.
                                                   Toggle it instead: each tap flips TAB held/released. */
                                                if(activate == 1) {
                                                        static int score_held = 0;
                                                        score_held = !score_held;
                                                        keys(hud_window, WINDOW_KEY_TAB, 0,
                                                                 score_held ? WINDOW_PRESS : WINDOW_RELEASE, 0);
                                                }
                                                return 1;
                                        case 3:
                                                if(str)
                                                        strcpy(str, "Team");
                                                if(activate == 0)
                                                        hud_ingame_keyboard(WINDOW_KEY_CHANGETEAM, WINDOW_RELEASE, 0, 0);
                                                if(activate == 1)
                                                        hud_ingame_keyboard(WINDOW_KEY_CHANGETEAM, WINDOW_PRESS, 0, 0);
                                                return 1;
                                        case 4:
                                                if(str)
                                                        strcpy(str, "Weapon");
                                                if(activate == 0)
                                                        hud_ingame_keyboard(WINDOW_KEY_CHANGEWEAPON, WINDOW_RELEASE, 0, 0);
                                                if(activate == 1)
                                                        hud_ingame_keyboard(WINDOW_KEY_CHANGEWEAPON, WINDOW_PRESS, 0, 0);
                                                return 1;
                                        case 5:
                                                if(str)
                                                        strcpy(str, "Network");
                                                if(activate == 0)
                                                        keys(hud_window, WINDOW_KEY_NETWORKSTATS, 0, WINDOW_RELEASE, 0);
                                                if(activate == 1)
                                                        keys(hud_window, WINDOW_KEY_NETWORKSTATS, 0, WINDOW_PRESS, 0);
                                                return 1;
                                        case 6:
                                                if(str)
                                                        strcpy(str, "Tool");
                                                if(activate == 1)
                                                        mouse_scroll(hud_window, 0, -1);
                                                return 1;
                                        case 7:
#if defined(OS_IOS)
                                                /* iOS has no hardware back button the way Android does, so
                                                   surface Escape as an on-screen "Menu" button: it opens/closes
                                                   the in-game exit menu, exactly like pressing Esc on desktop.
                                                   Rightmost slot keeps indices 0-6 (and their touch zones)
                                                   untouched.
                                                   Route through hud_ingame_keyboard, NOT keys(): the exit menu
                                                   toggle (`show_exit ^= 1`) lives in the hud's keyboard
                                                   callback (~hud.c:3097). keys() only sets
                                                   window_pressed_keys[ESCAPE], which nothing polls — so the
                                                   v12 version of this case appeared to do nothing. The other
                                                   menu-opening buttons (Team case 3, Weapon case 4) use the
                                                   same hud_ingame_keyboard path for the same reason. */
                                                if(str)
                                                        strcpy(str, "Menu");
                                                if(activate == 0)
                                                        hud_ingame_keyboard(WINDOW_KEY_ESCAPE, WINDOW_RELEASE, 0, 0);
                                                if(activate == 1)
                                                        hud_ingame_keyboard(WINDOW_KEY_ESCAPE, WINDOW_PRESS, 0, 0);
                                                return 1;
#else
                                                return 0;
#endif
                                        case 64:
                                                if(str)
                                                        strcpy(str, "LMB");
                                                if(activate == 0)
                                                        mouse_click(hud_window, WINDOW_MOUSE_LMB, WINDOW_RELEASE, 0);
                                                if(activate == 1)
                                                        mouse_click(hud_window, WINDOW_MOUSE_LMB, WINDOW_PRESS, 0);
                                                return 1;
                                        case 65:
                                                if(str)
                                                        strcpy(str, "RMB");
                                                if(activate == 0)
                                                        mouse_click(hud_window, WINDOW_MOUSE_RMB, WINDOW_RELEASE, 0);
                                                if(activate == 1)
                                                        mouse_click(hud_window, WINDOW_MOUSE_RMB, WINDOW_PRESS, 0);
                                                return 1;
                                        /* Jump/Crouch buttons below the left joystick. These poke
                                           window_pressed_keys directly (like the joystick does for
                                           movement) instead of synthesizing key events: the camera
                                           controller polls the pressed state every frame, which
                                           gives correct hold semantics for swimming up and for
                                           staying crouched. */
                                        case 66:
                                                if(str)
                                                        strcpy(str, "Jump");
                                                if(activate == 0)
                                                        window_pressed_keys[WINDOW_KEY_SPACE] = 0;
                                                if(activate == 1)
                                                        window_pressed_keys[WINDOW_KEY_SPACE] = 1;
                                                return 1;
                                        case 67:
                                                if(str)
                                                        strcpy(str, "Crouch");
                                                if(activate == 0)
                                                        window_pressed_keys[WINDOW_KEY_CROUCH] = 0;
                                                if(activate == 1)
                                                        window_pressed_keys[WINDOW_KEY_CROUCH] = 1;
                                                return 1;
                                        /* Spectator free-camera toggle (touch has no keyboard key
                                           for WINDOW_KEY_SWITCH_CAMERA). PRESS only; the handler
                                           toggles on PRESS. */
                                        case 68:
                                                if(camera_mode != CAMERAMODE_SPECTATOR)
                                                        return 0;
                                                if(str)
                                                        strcpy(str, "Cam");
                                                if(activate == 1)
                                                        cameracontroller_bodyview_mode = !cameracontroller_bodyview_mode;
                                                return 1;
                                }
                        }
                }
        } else {
                switch(index) {
                        case 0:
                                if(str)
                                        strcpy(str, "Send");
                                if(activate == 0)
                                        hud_ingame_keyboard(WINDOW_KEY_ENTER, WINDOW_RELEASE, 0, 0);
                                if(activate == 1)
                                        hud_ingame_keyboard(WINDOW_KEY_ENTER, WINDOW_PRESS, 0, 0);
                                return 1;
                        case 1:
                                if(str)
                                        strcpy(str, "Close");
                                if(activate == 0)
                                        hud_ingame_keyboard(WINDOW_KEY_ESCAPE, WINDOW_RELEASE, 0, 0);
                                if(activate == 1)
                                        hud_ingame_keyboard(WINDOW_KEY_ESCAPE, WINDOW_PRESS, 0, 0);
                                return 1;
                        case 2:
#if defined(OS_IOS)
                                /* iOS's software keyboard overlays the bottom of the screen and
                                   hides the chat history, with no built-in dismiss button (unlike
                                   Android's keyboard down-arrow). This toggle hides the keyboard
                                   WITHOUT leaving chat mode, so the player can read back the last
                                   messages, then tap again to bring the keyboard back and type.
                                   Label tracks the current state. Fires on TOUCH_DOWN only. */
                                if(str)
                                        strcpy(str, window_textinput_active() ? "Hide KB" : "Show KB");
                                if(activate == 1)
                                        window_textinput(window_textinput_active() ? 0 : 1);
                                return 1;
#else
                                return 0;
#endif
                }
        }
        return 0;
}

static inline void hud_common_render(mu_Context* ctx) {
        /* RGB accents animate continuously, so refresh retained microui colors
           every frame rather than only when switching menus. */
        hud_refresh_accent_style(ctx);

        // Ingame menu
        if(network_connected && !network_map_transfer) {
                mu_Color color = mu_accent_color(0.15F, 1.F);
                glColor3ub(color.r, color.g, color.b);
                texture_draw_empty(0, settings.window_height, settings.window_width, settings.window_height);
                return;
        }

        glColor3f(0.5F, 0.5F, 0.5F);
        texture_draw(&texture_ui_bg,
                0.0F,
                settings.window_height,
                settings.window_width,
                settings.window_height
        );

#ifdef JENKINS_BUILD
        if(show_update_popup && mu_begin_window_ex(ctx, "New KyroSpades version available", mu_rect(0, 0, 350, 155),
                                                         MU_OPT_HOLDFOCUS | MU_OPT_NORESIZE | MU_OPT_NOCLOSE)) {
                mu_Container* cnt = mu_get_current_container(ctx);
                mu_bring_to_front(ctx, cnt);
                cnt->rect = mu_rect((settings.window_width - 350) / 2, 200, 350, 155);
                mu_layout_row(ctx, 1, (int[]) {-1}, -ctx->text_height(ctx->style->font) * 1.75F);

                char msg[1024];
                int diff = atoi(latest_ver) - atoi(JENKINS_BUILD);
                snprintf(msg, 1023, "Your client version (%s) is %i version%s behind.\n"
                                                        "Visit butter.penguins.win/download to update to the latest version (%s).",
                                 JENKINS_BUILD, diff, diff != 1 ? "s": "", latest_ver);
                mu_text(ctx, msg);
                int A = ctx->text_width(ctx->style->font, "Later", 0) * 1.6F;
                mu_layout_row(ctx, 2, (int[]) {-A, -1}, 0);
                if(mu_button(ctx, "Go to website"))
                        file_url("https://butter.penguins.win/download");
                if(mu_button(ctx, "Later")) {
                        show_update_popup = 0;
                }

                mu_end_window(ctx);
        }
#endif
}

static inline void hud_texture_draw(struct texture* t, float x, float y, float w, float h) {
        if(settings.hud_shadows) {
                texture_draw_shadow(t, x, y, w, h);
        } else {
                texture_draw(t, x, y, w, h);
        }
}

static inline void hud_font_render(float x, float y, float h, char* text, float a) {
        if(settings.hud_shadows) {
                font_render_shadow(x, y, h, text, a);
        } else {
                font_render(x, y, h, text);
        }
}

static inline void hud_font_render_outlined(float x, float y, float h, char* text, float a) {
        float color[4];
        glx_get_current_color(color);
        glColor4f(0.F, 0.F, 0.F, a);
        font_render(x - 1.F, y, h, text);
        font_render(x + 1.F, y, h, text);
        font_render(x, y - 1.F, h, text);
        font_render(x, y + 1.F, h, text);
        glColor4f(color[0], color[1], color[2], color[3]);
        font_render(x, y, h, text);
}

static inline void hud_font_render_centered(float x, float y, float h, char* text, float a) {
        if(settings.hud_shadows) {
                font_centered_shadow(x, y, h, text, a);
        } else {
                font_centered(x, y, h, text);
        }
}

static void hud_healthbar_color(float health, float* r, float* g, float* b) {
        /* Full -> green; 85..75 -> yellow; 75..50 -> orange;
           50..30 -> red. Interpolate inside each band so color changes are
           smooth rather than jumping at the thresholds. */
        const float green[3]  = {0.20F, 0.86F, 0.29F};
        const float yellow[3] = {0.95F, 0.86F, 0.12F};
        const float orange[3] = {1.00F, 0.48F, 0.06F};
        const float redc[3]   = {0.95F, 0.08F, 0.06F};
        const float* from;
        const float* to;
        float t;

        if(health >= 85.0F) {
                from = to = green;
                t = 0.0F;
        } else if(health >= 75.0F) {
                from = green; to = yellow;
                t = (85.0F - health) / 10.0F;
        } else if(health >= 50.0F) {
                from = yellow; to = orange;
                t = (75.0F - health) / 25.0F;
        } else if(health >= 30.0F) {
                from = orange; to = redc;
                t = (50.0F - health) / 20.0F;
        } else {
                /* Below 30 HP, pulse from dark red to bright red. */
                float pulse = 0.55F + 0.45F * (sinf((float)window_time() * 12.0F) * 0.5F + 0.5F);
                *r = redc[0] * pulse;
                *g = redc[1] * pulse;
                *b = redc[2] * pulse;
                return;
        }

        *r = from[0] + (to[0] - from[0]) * t;
        *g = from[1] + (to[1] - from[1]) * t;
        *b = from[2] + (to[2] - from[2]) * t;
}

static void hud_healthbar_render(int health) {
        static float displayed_health = 100.0F;
        static double last_update = 0.0;
        static int initialized = 0;
        double now = window_time();
        float dt = last_update > 0.0 ? (float)(now - last_update) : 0.016F;
        last_update = now;
        if(dt < 0.0F) dt = 0.0F;
        if(dt > 0.1F) dt = 0.1F;

        float target = max(0, min(100, health));
        if(!initialized) {
                displayed_health = target;
                initialized = 1;
        } else {
                /* Exponential response is frame-rate independent. Damage drains
                   smoothly while healing fills a little faster. */
                float rate = target < displayed_health ? 9.0F : 12.0F;
                float blend = 1.0F - expf(-rate * dt);
                displayed_health += (target - displayed_health) * blend;
                if(fabsf(target - displayed_health) < 0.05F)
                        displayed_health = target;
        }

        const float bar_x = 8.0F;
        const float bar_top = 22.0F;
        const float bar_w = 160.0F;
        const float bar_h = 12.0F;
        float fill_w = bar_w * displayed_health / 100.0F;
        float r, g, b;
        hud_healthbar_color(displayed_health, &r, &g, &b);

        /* Border flashes too at critical health, making the warning visible
           even when only a very small portion of the bar remains. */
        if(displayed_health < 30.0F)
                glColor3f(r, 0.02F, 0.02F);
        else
                glColor3ub(12, 12, 12);
        texture_draw_empty(bar_x - 2.0F, bar_top + 2.0F, bar_w + 4.0F, bar_h + 4.0F);

        glColor3ub(35, 35, 40);
        texture_draw_empty(bar_x, bar_top, bar_w, bar_h);

        if(fill_w > 0.0F) {
                glColor3f(r, g, b);
                texture_draw_empty(bar_x, bar_top, fill_w, bar_h);
                /* A slim highlight gives the otherwise flat bar some depth. */
                glColor3f(min(1.0F, r + 0.20F), min(1.0F, g + 0.20F), min(1.0F, b + 0.20F));
                texture_draw_empty(bar_x, bar_top, fill_w, 2.0F);
        }

        /* Twenty 5-HP partitions retain a detailed segmented look while the
           fill edge itself remains continuous and smoothly animated. */
        glColor3ub(10, 10, 12);
        for(int i = 1; i < 20; i++) {
                float x = bar_x + bar_w * i / 20.0F;
                texture_draw_empty(x, bar_top, 1.0F, bar_h);
        }
        glColor3f(1.0F, 1.0F, 1.0F);
}

static void hud_ammo_crosshair_render(float scalef) {
        if(tactical_sprint_amount > 0.4f && players[local_player_id].input.keys.sprint) return;
        if(!settings.ammo_crosshair || camera_mode != CAMERAMODE_FPS
           || local_player_id < 0 || local_player_id >= PLAYERS_MAX
           || !players[local_player_id].alive
           || players[local_player_id].held_item != TOOL_GUN
           || players[local_player_id].items_show)
                return;

        int gun = players[local_player_id].weapon;
        int magazine = weapon_ammo(gun);
        if(magazine <= 0)
                return;

        float visible_ammo = (float)local_player_ammo;
        if(weapon_reloading()) {
                float duration = (gun == WEAPON_SHOTGUN) ? 0.5F : 2.5F;
                float progress = ((float)window_time() - weapon_reload_start) / duration;
                progress = max(0.0F, min(1.0F, progress));
                int loadable = weapon_can_reload();
                if(gun == WEAPON_SHOTGUN)
                        loadable = min(loadable, 1);
                visible_ammo += loadable * progress;
        }
        visible_ammo = max(0.0F, min((float)magazine, visible_ammo));

