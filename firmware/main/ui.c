// Satoshi Deck – Oberfläche für 480x320 (LVGL 8.4) im Strike-Stil
// Karten (nach links/rechts wischen):
//  0 Preis · 1 USD & EUR · 2 Chart · 3 Block · 4 Neuer Block · 5 Halving · 6 Gebühren · 7 Difficulty · 8 Uhr
//  9 Wetter · 10 Bitaxe · 11 Kosten · 12 Share-Lotterie · 13 News · 14 Verlauf · 15 Chronik (Reihenfolge einstellbar)
// Gestaltung: tiefschwarzer Grund, gedämpftes Weiß, Geist für große Zahlen, Geist Mono für
// Beschriftungen, 1-px-Rahmen, Punktmatrix-Chart, Pixel-Mosaik; eine Akzentfarbe (Standard Rosa #FFD4D4,
// auf der Browser-Seite wählbar).

#include "ui.h"

#include <ctype.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "board.h"
#include "data.h"
#include "hashboard.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "lvgl.h"
#include "net.h"
#include "regie.h"
#include "settings.h"
#include "shares.h"
#ifdef CONFIG_DECK_SNAPSHOT
#include "mbedtls/base64.h"
#endif
#include "ota.h"

LV_FONT_DECLARE(font_g20);
LV_FONT_DECLARE(font_g26);
LV_FONT_DECLARE(font_g36);
LV_FONT_DECLARE(font_g50);
LV_FONT_DECLARE(font_g72);  // nur Ziffern . , : + - % °
LV_FONT_DECLARE(font_g96);  // nur Ziffern . , : + - % °
LV_FONT_DECLARE(font_g120); // nur Ziffern . , : + - %
LV_FONT_DECLARE(font_m12);
LV_FONT_DECLARE(font_m14);
LV_FONT_DECLARE(font_m16);
LV_FONT_DECLARE(font_m20);

// ------------------------------------------------------------------ Farben
#define C_BG lv_color_hex(0x000000)
#define C_PANEL lv_color_hex(0x0A0A0A)
#define C_LINE lv_color_hex(0x1F1F1F)
#define C_LINE2 lv_color_hex(0x333333)
#define C_TEXT lv_color_hex(0xECECEC)
#define C_TEXT2 lv_color_hex(0x9A9A9A)
#define C_TEXT3 lv_color_hex(0x5E5E5E)
static lv_color_t s_acc, s_acc_dim;      // Akzentfarbe (Standard Rosa #FFD4D4) und ihre gedämpfte Stufe
static char s_acc_hex[8];                // als „RRGGBB“ für gefärbte Textstellen
#define C_PINK s_acc
#define C_PINK_DIM s_acc_dim
// „gefallen“ bleibt Rosa, unabhängig vom Akzent – eine Farbstufe neben dem Standard-Akzent, damit ein
// Akzentwechsel im Betrieb diese Stellen nicht mit umfärbt
#define C_FALL lv_color_hex(0xFFD0D4)
#define C_UP lv_color_hex(0x9BE3B0)
#define C_DOWN lv_color_hex(0xFF9C9C)

#define W LCD_H_RES
#define H LCD_V_RES
#define N_TILES DECK_CARDS
#define CARD_NEWBLOCK 4 // Karte „Neuer Block“
#define CARD_WEATHER 9  // Karte „Wetter“
#define CARD_NEWS 13    // Karte „News“
#define CARD_HISTORY 14   // Karte „Verlauf“ (HashBoard)
#define CARD_CHRONICLE 15 // Karte „Chronik“ (HashBoard)
#define NIGHT_BRIGHT 12 // Beleuchtung im Nachtmodus (%), schwach, aber nicht aus
#define MX 20 // Seitenrand

// ------------------------------------------------------------------ Formatierung (deutsch)

static void fmt_de(char *out, size_t len, double v, int dec)
{
    char tmp[48];
    bool neg = v < 0;
    if (neg) v = -v;
    snprintf(tmp, sizeof(tmp), "%.*f", dec, v);
    char *dot = strchr(tmp, '.');
    int ilen = dot ? (int)(dot - tmp) : (int)strlen(tmp);
    char res[64];
    int o = 0;
    if (neg) res[o++] = '-';
    for (int i = 0; i < ilen; i++) {
        res[o++] = tmp[i];
        int rem = ilen - i - 1;
        if (rem > 0 && rem % 3 == 0) res[o++] = '.';
    }
    if (dot) {
        res[o++] = ',';
        strcpy(res + o, dot + 1);
    } else res[o] = 0;
    strlcpy(out, res, len);
}

static void fmt_plain(char *out, size_t len, double v) { snprintf(out, len, "%.0f", v); }

static const char *fmt_diff(char *out, size_t len, double v)
{
    static const char *const U[] = {"", "K", "M", "G", "T", "P", "E"};
    int i = 0;
    while (fabs(v) >= 1000 && i < 6) { v /= 1000; i++; }
    char num[32];
    fmt_de(num, sizeof(num), v, v >= 100 ? 0 : 1);
    snprintf(out, len, "%s%s%s", num, U[i][0] ? " " : "", U[i]);
    return out;
}

static void fmt_change(char *out, size_t len, double pct)
{
    char n[24];
    fmt_de(n, sizeof(n), fabs(pct), 2);
    snprintf(out, len, "%s%s %%", pct >= 0 ? "+" : "–", n);
}

static const char *cur_sym(void) { return g_settings.currency ? "€" : "$"; }

// ------------------------------------------------------------------ Grundbausteine


static void no_scroll(lv_obj_t *o)
{
    lv_obj_clear_flag(o, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(o, LV_OBJ_FLAG_EVENT_BUBBLE);
    lv_obj_add_flag(o, LV_OBJ_FLAG_GESTURE_BUBBLE);
}

static lv_obj_t *rect(lv_obj_t *parent, int x, int y, int w, int h, lv_color_t c)
{
    lv_obj_t *o = lv_obj_create(parent);
    lv_obj_remove_style_all(o);
    lv_obj_set_pos(o, x, y);
    lv_obj_set_size(o, w, h);
    lv_obj_set_style_bg_opa(o, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(o, c, 0);
    no_scroll(o);
    return o;
}

// Fläche mit 1-px-Rahmen und runden Ecken
static lv_obj_t *panel(lv_obj_t *parent, int x, int y, int w, int h)
{
    lv_obj_t *p = rect(parent, x, y, w, h, C_BG);
    lv_obj_set_style_radius(p, 10, 0);
    lv_obj_set_style_border_width(p, 1, 0);
    lv_obj_set_style_border_color(p, C_LINE, 0);
    return p;
}

// Text an Grundlinie setzen: anchor 'l' links ab x, 'r' rechtsbündig bis x, 'c' mittig auf x.
static lv_obj_t *txt(lv_obj_t *parent, int pw, const lv_font_t *f, lv_color_t c, const char *s, char anchor, int x, int baseline)
{
    lv_obj_t *l = lv_label_create(parent);
    lv_obj_set_style_text_font(l, f, 0);
    lv_obj_set_style_text_color(l, c, 0);
    lv_label_set_text(l, s);
    int y = baseline - (f->line_height - f->base_line);
    if (anchor == 'r') lv_obj_align(l, LV_ALIGN_TOP_RIGHT, x - pw, y);
    else if (anchor == 'c') lv_obj_align(l, LV_ALIGN_TOP_MID, x - pw / 2, y);
    else lv_obj_align(l, LV_ALIGN_TOP_LEFT, x, y);
    return l;
}

// Kleine Mono-Beschriftung in Großbuchstaben, leicht gesperrt
static lv_obj_t *cap(lv_obj_t *parent, int pw, const char *s, char anchor, int x, int baseline)
{
    lv_obj_t *l = txt(parent, pw, &font_m12, C_TEXT2, s, anchor, x, baseline);
    lv_obj_set_style_text_letter_space(l, 1, 0);
    return l;
}

static int ascent(const lv_font_t *f) { return f->line_height - f->base_line; }

// Große Zahlen enger setzen (wie bei Strike: negative Laufweite)
static lv_obj_t *tight(lv_obj_t *l, int px)
{
    lv_obj_set_style_text_letter_space(l, -px, 0);
    return l;
}

// sanft „atmender“ Punkt (Live-Anzeige)
static void breathe_exec(void *var, int32_t v) { lv_obj_set_style_bg_opa(var, (lv_opa_t)(90 + v * 165 / 1000), 0); }
static void breathe(lv_obj_t *o)
{
    lv_anim_t a;
    lv_anim_init(&a);
    lv_anim_set_var(&a, o);
    lv_anim_set_exec_cb(&a, breathe_exec);
    lv_anim_set_values(&a, 0, 1000);
    lv_anim_set_time(&a, 1400);
    lv_anim_set_playback_time(&a, 1400);
    lv_anim_set_repeat_count(&a, LV_ANIM_REPEAT_INFINITE);
    lv_anim_set_path_cb(&a, lv_anim_path_ease_in_out);
    lv_anim_start(&a);
}

// Weiches Hochzählen großer Zahlen
typedef void (*fmt_fn)(char *, size_t, double);
typedef struct { lv_obj_t *lbl; fmt_fn fn; double from, to, cur; bool init; } tween_t;

static void tween_exec(void *var, int32_t v)
{
    tween_t *t = var;
    t->cur = t->from + (t->to - t->from) * v / 1000.0;
    char buf[48];
    t->fn(buf, sizeof(buf), t->cur);
    lv_label_set_text(t->lbl, buf);
}

static void tween_to(tween_t *t, double to)
{
    char buf[48];
    if (!t->init || to == t->to) {
        t->init = true;
        t->cur = t->to = to;
        t->fn(buf, sizeof(buf), to);
        lv_label_set_text(t->lbl, buf);
        return;
    }
    t->from = t->cur;
    t->to = to;
    lv_anim_del(t, tween_exec);
    lv_anim_t a;
    lv_anim_init(&a);
    lv_anim_set_var(&a, t);
    lv_anim_set_exec_cb(&a, tween_exec);
    lv_anim_set_values(&a, 0, 1000);
    lv_anim_set_time(&a, 700);
    lv_anim_set_path_cb(&a, lv_anim_path_ease_out);
    lv_anim_start(&a);
}

static void f_int(char *o, size_t l, double v) { fmt_de(o, l, v, 0); }

// Großen Preis auf 96 px setzen, bei sechsstelligen Kursen auf 72 px verkleinern (Hochformat: 280 px breit)
static void fit_big(lv_obj_t *l, double v, int x, int baseline)
{
    const lv_font_t *f = v >= 100000 ? &font_g72 : &font_g96;
    if (lv_obj_get_style_text_font(l, 0) == f) return;
    lv_obj_set_style_text_font(l, f, 0);
    lv_obj_align(l, LV_ALIGN_TOP_LEFT, x, baseline - ascent(f));
}

// Pixel-Puffer (Canvas) – wird nur bei neuen Daten gezeichnet
typedef struct {
    lv_obj_t *cv;
    lv_color_t *buf;
    int w, h;
} canvas_t;

static lv_obj_t *canvas_create(canvas_t *c, lv_obj_t *parent, int x, int y, int w, int h)
{
    c->w = w;
    c->h = h;
    c->buf = heap_caps_malloc(LV_CANVAS_BUF_SIZE_TRUE_COLOR(w, h), MALLOC_CAP_SPIRAM);
    c->cv = lv_canvas_create(parent);
    lv_canvas_set_buffer(c->cv, c->buf, w, h, LV_IMG_CF_TRUE_COLOR);
    lv_obj_set_pos(c->cv, x, y);
    lv_canvas_fill_bg(c->cv, C_BG, LV_OPA_COVER);
    no_scroll(c->cv);
    return c->cv;
}

static void fill_box(canvas_t *c, int x, int y, int w, int h, lv_color_t col)
{
    for (int yy = y; yy < y + h; yy++) {
        if (yy < 0 || yy >= c->h) continue;
        for (int xx = x; xx < x + w; xx++)
            if (xx >= 0 && xx < c->w) c->buf[yy * c->w + xx] = col;
    }
}

// 8-Bit-Leinwand mit Grau-Palette für bildschirmfüllende Mosaike (halber Speicher):
// Index = Grauwert 0 … 239, darüber 16 Stufen Pink (PX_PINK0 = schwach … PX_PINK = voll)
#define PX_PINK0 240
#define PX_PINK 255
#define PX_PINK_DIM (PX_PINK0 + 7)
typedef struct {
    lv_obj_t *cv;
    void *buf;
    uint8_t *px;
    int w, h;
} canvas8_t;

static canvas8_t *s_c8[24]; // alle 8-Bit-Leinwände (für den Akzentwechsel)
static int s_c8_n;

static void canvas8_accent(canvas8_t *c)
{
    for (int i = 0; i < 16; i++) lv_canvas_set_palette(c->cv, PX_PINK0 + i, lv_color_mix(C_PINK, C_BG, (uint8_t)(32 + i * 223 / 15)));
}

static void canvas8_create(canvas8_t *c, lv_obj_t *parent, int x, int y, int w, int h)
{
    if (s_c8_n < (int)(sizeof(s_c8) / sizeof(s_c8[0]))) s_c8[s_c8_n++] = c;
    c->w = w;
    c->h = h;
    c->buf = heap_caps_malloc(LV_CANVAS_BUF_SIZE_INDEXED_8BIT(w, h), MALLOC_CAP_SPIRAM);
    c->cv = lv_canvas_create(parent);
    lv_canvas_set_buffer(c->cv, c->buf, w, h, LV_IMG_CF_INDEXED_8BIT);
    for (int i = 0; i < PX_PINK0; i++) lv_canvas_set_palette(c->cv, i, lv_color_make(i, i, i));
    canvas8_accent(c);
    c->px = (uint8_t *)c->buf + 4 * 256;
    memset(c->px, 0, w * h);
    lv_obj_set_pos(c->cv, x, y);
    lv_obj_clear_flag(c->cv, LV_OBJ_FLAG_CLICKABLE);
    no_scroll(c->cv);
}

static void fill8(canvas8_t *c, int x, int y, int w, int h, uint8_t v)
{
    if (x < 0) { w += x; x = 0; }
    if (y < 0) { h += y; y = 0; }
    if (x + w > c->w) w = c->w - x;
    if (y + h > c->h) h = c->h - y;
    if (w <= 0 || h <= 0) return;
    for (int yy = y; yy < y + h; yy++) memset(c->px + yy * c->w + x, v, w);
}

static uint8_t g8(int v) { return v < 0 ? 0 : v >= PX_PINK0 ? PX_PINK0 - 1 : v; } // Grauwert als Index

static uint32_t hash2(int a, int b)
{
    uint32_t h = (uint32_t)a * 374761393u + (uint32_t)b * 668265263u;
    h = (h ^ (h >> 13)) * 1274126177u;
    return h ^ (h >> 16);
}

static lv_color_t gray(int v) { return lv_color_make(v, v, v); }

// Wert der Datenreihe an Position t (0..1), linear interpoliert
static float sample(const float *v, int n, float t)
{
    float p = t * (n - 1);
    int i = (int)p;
    if (i >= n - 1) return v[n - 1];
    float f = p - i;
    return v[i] + (v[i + 1] - v[i]) * f;
}

// ------------------------------------------------------------------ Karten

static struct { tween_t px; lv_obj_t *cur, *chg, *alt, *time, *hilo, *live; canvas_t mos; } A;      // Preis
static struct { tween_t usd, eur; lv_obj_t *chg_usd, *chg_eur, *time, *sats[2]; } B;                    // USD/EUR
static struct { lv_obj_t *cur, *chg, *range_lbl, *range, *xlab[5], *msg; tween_t px; } C;      // Chart
static struct { lv_obj_t *height, *age, *pool, *halving, *reward; } D;                                      // Block
static struct { lv_obj_t *fee[3], *unit[3], *fiat[3], *height, *sats, *sats_t; } E;                    // Gebühren
static struct { lv_obj_t *chg, *cells[55], *blocks, *pct; } F;                               // Difficulty
static struct { lv_obj_t *time, *date, *trend, *day, *tile; } G;                                         // Uhr
static struct { lv_obj_t *title, *status, *dot, *hash, *unit, *legend, *cells[55], *val[3]; } HB; // Bitaxe

// ---- 0 Preis: großer Kurs, darunter der Kursverlauf als Pixel-Mosaik
#define MOS_CELL 8

// Höhe einer Mosaik-Säule in Zellen (mindestens 1)
static int mos_cells(double val, double mn, double mx, int rows)
{
    double range = mx - mn > 1e-9 ? mx - mn : 1;
    int hc = 1 + (int)((val - mn) / range * (rows - 1) + 0.5);
    return hc < 1 ? 1 : hc > rows ? rows : hc;
}

// Kursverlauf als Säulen aus Pixel-Zellen; y0 = Abstand oben, damit die Säulen unten bündig stehen
static void mosaic_fill(canvas_t *c, int y0, int rows, const float *v, int n, double mn, double mx, int seed)
{
    lv_canvas_fill_bg(c->cv, C_BG, LV_OPA_COVER);
    int cols = c->w / MOS_CELL;
    for (int col = 0; col < cols; col++) {
        float val = sample(v, n, (float)col / (cols - 1));
        int hcells = mos_cells(val, mn, mx, rows);
        for (int r = 0; r < rows; r++) {
            int from_bottom = rows - 1 - r;
            int x = col * MOS_CELL, y = y0 + r * MOS_CELL;
            uint32_t h = hash2(col, r + seed);
            lv_color_t cl;
            if (from_bottom < hcells - 1) {
                int g = 0x1C + (int)(0x2A * (float)from_bottom / rows) + (int)(h % 0x14); // Säule
                cl = gray(g);
            } else if (from_bottom == hcells - 1) {
                cl = col == cols - 1 ? C_PINK : gray(0x8A + (int)(h % 0x20)); // Spitze, letzte in Pink
            } else {
                cl = (h % 7) == 0 ? gray(0x10) : gray(0x08); // leere Zellen, ganz schwach
            }
            fill_box(c, x, y, MOS_CELL - 1, MOS_CELL - 1, cl);
        }
    }
    lv_obj_invalidate(c->cv);
}

static void mosaic_draw(const float *v, int n, double mn, double mx)
{
    mosaic_fill(&A.mos, 0, A.mos.h / MOS_CELL, v, n, mn, mx, 0);
}

// ------------------------------------------------------------------ Auftritt einer Karte
// Kästchenraster füllen sich Zelle für Zelle, sobald ihre Karte erscheint. Die Karten melden ihr Raster hier an.
static lv_obj_t **s_rv_cells[N_TILES];  // 55er-Kästchenraster

// Kästchen nacheinander einfärben (zwei je Schritt, gut eine halbe Sekunde)
static struct { lv_obj_t **c; lv_color_t col[55]; int i; lv_timer_t *tm; } CR;
static void cells_reveal_end(void)
{
    if (!CR.tm) return;
    for (; CR.i < 55; CR.i++) lv_obj_set_style_bg_color(CR.c[CR.i], CR.col[CR.i], 0);
    lv_timer_del(CR.tm);
    CR.tm = NULL;
    CR.c = NULL;
}
static void cells_reveal_tick(lv_timer_t *t)
{
    for (int k = 0; k < 2 && CR.i < 55; k++, CR.i++) lv_obj_set_style_bg_color(CR.c[CR.i], CR.col[CR.i], 0);
    if (CR.i >= 55) cells_reveal_end();
}
static void cells_reveal(lv_obj_t **c)
{
    cells_reveal_end();
    for (int i = 0; i < 55; i++) {
        CR.col[i] = lv_obj_get_style_bg_color(c[i], 0);
        lv_obj_set_style_bg_color(c[i], C_LINE, 0);
    }
    CR.c = c;
    CR.i = 0;
    CR.tm = lv_timer_create(cells_reveal_tick, 22, NULL);
}

static void card_enter(int idx)
{
    if (idx < 0 || idx >= N_TILES) return;
    if (s_rv_cells[idx]) cells_reveal(s_rv_cells[idx]);
}

// Kurs leuchtet beim Ändern kurz grün oder rot auf und kühlt dann auf Weiß ab
static void flash_up_exec(void *o, int32_t v) { lv_obj_set_style_text_color(o, lv_color_mix(C_TEXT, C_UP, v), 0); }
static void flash_dn_exec(void *o, int32_t v) { lv_obj_set_style_text_color(o, lv_color_mix(C_TEXT, C_DOWN, v), 0); }
static void tween_flash(tween_t *t, double to)
{
    if (t->init && (long long)to != (long long)t->to) {
        lv_anim_del(t->lbl, flash_up_exec);
        lv_anim_del(t->lbl, flash_dn_exec);
        lv_anim_t a;
        lv_anim_init(&a);
        lv_anim_set_var(&a, t->lbl);
        lv_anim_set_exec_cb(&a, to > t->to ? flash_up_exec : flash_dn_exec);
        lv_anim_set_values(&a, 0, 255);
        lv_anim_set_time(&a, 1600);
        lv_anim_set_path_cb(&a, lv_anim_path_ease_in);
        lv_anim_start(&a);
    }
    tween_to(t, to);
}

static void build_price(lv_obj_t *t)
{
    A.cur = cap(t, W, "BTC / USD", 'l', MX, 30);
    A.time = txt(t, W, &font_m14, C_TEXT2, "", 'r', W - MX, 30);
    A.live = rect(t, 0, 22, 6, 6, C_PINK); // atmender Punkt vor der Uhrzeit: Kurs kommt live
    lv_obj_set_style_radius(A.live, LV_RADIUS_CIRCLE, 0);
    lv_obj_clear_flag(A.live, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_flag(A.live, LV_OBJ_FLAG_HIDDEN);
    breathe(A.live);
    A.px.lbl = tight(txt(t, W, &font_g96, C_TEXT, "–", 'l', MX - 5, 146), 4);
    A.px.fn = f_int;
    A.chg = txt(t, W, &font_m16, C_UP, "", 'l', MX, 182);
    A.alt = txt(t, W, &font_m16, C_TEXT2, "", 'r', W - MX, 182);
    canvas_create(&A.mos, t, MX, 204, W - 2 * MX, 240); // 35 × 30 Zellen
    A.hilo = cap(t, W, "", 'l', MX, 466);
}

// ---- 1 USD & EUR
static void build_dual(lv_obj_t *t)
{
    cap(t, W, "BTC / USD", 'l', MX, 30);
    B.time = txt(t, W, &font_m14, C_TEXT2, "", 'r', W - MX, 30);
    B.usd.lbl = tight(txt(t, W, &font_g96, C_TEXT, "–", 'l', MX - 5, 138), 4);
    B.usd.fn = f_int;
    B.chg_usd = txt(t, W, &font_m16, C_UP, "", 'l', MX, 176);
    rect(t, MX, 202, W - 2 * MX, 1, C_LINE);
    // EUR-Block mit denselben Abständen wie oben (Überschrift → Preis 108 px, Preis → Änderung 38 px)
    cap(t, W, "BTC / EUR", 'l', MX, 230);
    B.eur.lbl = tight(txt(t, W, &font_g96, C_TEXT, "–", 'l', MX - 5, 338), 4);
    B.eur.fn = f_int;
    B.chg_eur = txt(t, W, &font_m16, C_UP, "", 'l', MX, 376);
    // unten: was ein Dollar bzw. Euro in Sats ist
    static const char *sn[2] = {"SATS / 1 USD", "SATS / 1 EUR"};
    int tw = (W - 2 * MX - 6) / 2;
    for (int i = 0; i < 2; i++) {
        lv_obj_t *p = panel(t, MX + i * (tw + 6), 396, tw, 70);
        cap(p, tw, sn[i], 'l', 12, 22);
        B.sats[i] = tight(txt(p, tw, &font_g26, C_TEXT, "–", 'l', 11, 54), 1);
    }
}

// ---- 2 Chart: Punktmatrix, letzter Wert mit pinkem Plus
#define CH_X MX
#define CH_Y 112
#define CH_W 280
#define CH_H 320
#define DOT 4
static canvas_t CC;
static struct {
    float v[CHART_PTS];
    int n;
    double mn, mx;
    int64_t t0, t1;
    lv_obj_t *hi, *lo, *xline, *xdot, *tip, *tip_p, *tip_t, *hit;
    bool scrub;
} K;

// ------------------------------------------------------------------ Karten-Wechsler
// Eigener Wechsler statt lv_tileview: wischen oder links/rechts tippen, endlos im Kreis in der
// eingestellten Reihenfolge (g_settings.card_order), ausgeschaltete Karten werden übersprungen. Nur die aktuelle (und beim Wechsel die nächste)
// Karte ist sichtbar.
static lv_obj_t *s_card[N_TILES];
static int s_cur = 0;       // aktuelle Karte
static int s_nb = -1;       // Nachbarkarte während Wischen/Animation
static int s_dir = 1;       // +1 = nächste kommt von rechts, -1 = vorige von links
static bool s_animating;
static bool s_booting = true; // Boot-Screen sichtbar: kein automatischer Seitenwechsel
static struct { bool down, drag, long_pr; lv_point_t p0; int64_t t0; int dx; } SW;
static void open_cfg(void);

static bool card_on(int i) { return (g_settings.card_mask >> i) & 1; }

// Seitenanzeige: schmale Segmente ganz oben, eins je eingeschaltete Karte, die aktuelle in der Akzentfarbe.
// Erscheint beim Blättern und blendet nach kurzer Zeit wieder aus.
static lv_obj_t *s_seg_box, *s_seg[N_TILES];
static void seg_build(void)
{
    s_seg_box = rect(lv_scr_act(), 0, 0, W, 8, C_BG);
    lv_obj_set_style_bg_opa(s_seg_box, LV_OPA_TRANSP, 0);
    lv_obj_clear_flag(s_seg_box, LV_OBJ_FLAG_CLICKABLE);
    for (int i = 0; i < N_TILES; i++) {
        s_seg[i] = rect(s_seg_box, 0, 4, 10, 2, C_LINE2);
        lv_obj_clear_flag(s_seg[i], LV_OBJ_FLAG_CLICKABLE);
        lv_obj_set_style_radius(s_seg[i], 1, 0);
    }
    lv_obj_add_flag(s_seg_box, LV_OBJ_FLAG_HIDDEN);
}
static void seg_show(int idx)
{
    if (!s_seg_box || s_booting) return;
    int n = 0;
    for (int p = 0; p < N_TILES; p++) n += card_on(g_settings.card_order[p]);
    if (n < 2) return;
    int gap = 4, w = (W - 2 * MX - (n - 1) * gap) / n, k = 0;
    for (int p = 0; p < N_TILES; p++) {
        int id = g_settings.card_order[p];
        if (!card_on(id)) { lv_obj_add_flag(s_seg[id], LV_OBJ_FLAG_HIDDEN); continue; }
        lv_obj_clear_flag(s_seg[id], LV_OBJ_FLAG_HIDDEN);
        lv_obj_set_pos(s_seg[id], MX + k * (w + gap), 4);
        lv_obj_set_size(s_seg[id], w, id == idx ? 3 : 2);
        lv_obj_set_style_bg_color(s_seg[id], id == idx ? C_PINK : C_LINE2, 0);
        k++;
    }
    lv_anim_del(s_seg_box, NULL);
    lv_obj_set_style_opa(s_seg_box, LV_OPA_COVER, 0);
    lv_obj_clear_flag(s_seg_box, LV_OBJ_FLAG_HIDDEN);
    lv_obj_fade_out(s_seg_box, 500, 1600);
}

// Feuerwerk aus Pixeln: drei Bündel steigen auf, fallen mit Schwerkraft und verglimmen
#define FW_N 54
static lv_obj_t *s_fw[FW_N];
static struct { int16_t x0, y0, vx, vy; } s_fwp[FW_N];
static void fw_exec(void *o, int32_t v) // v: 0 … 1000 über 1,7 s
{
    int i = (int)(intptr_t)lv_obj_get_user_data(o);
    float t = v / 1000.0f * 1.7f;
    lv_obj_set_pos(o, s_fwp[i].x0 + (int)(s_fwp[i].vx * t), s_fwp[i].y0 + (int)(s_fwp[i].vy * t + 260 * t * t));
    lv_obj_set_style_opa(o, v < 650 ? LV_OPA_COVER : (lv_opa_t)(255 * (1000 - v) / 350), 0);
}
static void fw_start(lv_anim_t *a) { lv_obj_clear_flag(a->var, LV_OBJ_FLAG_HIDDEN); }
static void fw_ready(lv_anim_t *a) { lv_obj_add_flag(a->var, LV_OBJ_FLAG_HIDDEN); }
static void fw_build(void)
{
    for (int i = 0; i < FW_N; i++) {
        s_fw[i] = rect(lv_scr_act(), 0, 0, 5, 5, C_PINK);
        lv_obj_clear_flag(s_fw[i], LV_OBJ_FLAG_CLICKABLE);
        lv_obj_set_user_data(s_fw[i], (void *)(intptr_t)i);
        lv_obj_add_flag(s_fw[i], LV_OBJ_FLAG_HIDDEN);
    }
}
static void fireworks(void)
{
    static const int16_t cx[3] = {W / 2, 84, W - 80}, cy[3] = {230, 190, 270};
    for (int i = 0; i < FW_N; i++) {
        int b = i % 3;
        float ang = (float)(rand() % 628) / 100.0f, sp = 60 + rand() % 110;
        s_fwp[i].x0 = cx[b];
        s_fwp[i].y0 = cy[b];
        s_fwp[i].vx = (int16_t)(cosf(ang) * sp);
        s_fwp[i].vy = (int16_t)(sinf(ang) * sp - 150);
        int sz = 4 + rand() % 4;
        lv_obj_set_size(s_fw[i], sz, sz);
        lv_obj_set_style_bg_color(s_fw[i], rand() % 4 ? C_PINK : C_TEXT, 0);
        lv_obj_move_foreground(s_fw[i]);
        lv_anim_del(s_fw[i], fw_exec);
        lv_obj_add_flag(s_fw[i], LV_OBJ_FLAG_HIDDEN);
        lv_anim_t a;
        lv_anim_init(&a);
        lv_anim_set_var(&a, s_fw[i]);
        lv_anim_set_exec_cb(&a, fw_exec);
        lv_anim_set_values(&a, 0, 1000);
        lv_anim_set_time(&a, 1700);
        lv_anim_set_delay(&a, b * 380);
        lv_anim_set_start_cb(&a, fw_start);
        lv_anim_set_ready_cb(&a, fw_ready);
        lv_anim_start(&a);
    }
}

// Blockpuls: bei jedem neuen Block zieht ein Lichtstreif mit Schweif oben über das Display, auf jeder Karte
static lv_obj_t *s_bp;
static void bp_x(void *o, int32_t v) { lv_obj_set_x(o, v); }
static void bp_build(void)
{
    s_bp = rect(lv_scr_act(), -90, 0, 90, 2, C_PINK);
    lv_obj_clear_flag(s_bp, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_style_bg_grad_color(s_bp, C_BG, 0);
    lv_obj_set_style_bg_grad_dir(s_bp, LV_GRAD_DIR_HOR, 0);
    lv_obj_set_style_bg_main_stop(s_bp, 255, 0); // Schweif links dunkel, Kopf rechts hell
    lv_obj_set_style_bg_grad_stop(s_bp, 0, 0);
    lv_obj_add_flag(s_bp, LV_OBJ_FLAG_HIDDEN);
}
static void block_pulse(void)
{
    if (!s_bp) return;
    lv_obj_move_foreground(s_bp);
    lv_obj_clear_flag(s_bp, LV_OBJ_FLAG_HIDDEN);
    lv_anim_t a;
    lv_anim_init(&a);
    lv_anim_set_var(&a, s_bp);
    lv_anim_set_exec_cb(&a, bp_x);
    lv_anim_set_values(&a, -90, W);
    lv_anim_set_time(&a, 1100);
    lv_anim_set_repeat_count(&a, 2);
    lv_anim_set_repeat_delay(&a, 250);
    lv_anim_set_path_cb(&a, lv_anim_path_ease_in_out);
    lv_anim_set_ready_cb(&a, fw_ready);
    lv_anim_start(&a);
}

static int card_pos(int id)
{
    for (int p = 0; p < N_TILES; p++)
        if (g_settings.card_order[p] == id) return p;
    return 0;
}

// nächste eingeschaltete Karte in der Reihenfolge (dir = +1 / -1)
static int card_step(int from, int dir)
{
    int p0 = card_pos(from);
    for (int k = 1; k <= N_TILES; k++) {
        int i = g_settings.card_order[((p0 + dir * k) % N_TILES + N_TILES) % N_TILES];
        if (card_on(i)) return i;
    }
    return from;
}

static void car_place(int dx)
{
    lv_obj_set_x(s_card[s_cur], dx);
    if (s_nb >= 0 && s_nb != s_cur) lv_obj_set_x(s_card[s_nb], (s_dir > 0 ? W : -W) + dx);
}

static void car_set_nb(int dir)
{
    int nb = card_step(s_cur, dir);
    if (s_nb >= 0 && s_nb != nb && s_nb != s_cur) lv_obj_add_flag(s_card[s_nb], LV_OBJ_FLAG_HIDDEN);
    s_dir = dir;
    int was = s_nb;
    s_nb = nb == s_cur ? -1 : nb;
    if (s_nb >= 0) lv_obj_clear_flag(s_card[s_nb], LV_OBJ_FLAG_HIDDEN);
    if (s_nb >= 0 && s_nb != was) card_enter(s_nb);
    seg_show(s_cur);
}

static void car_anim_exec(void *var, int32_t v) { car_place(v); }

static void car_anim_ready(lv_anim_t *a)
{
    bool switched = a->end_value != 0;
    if (switched && s_nb >= 0) {
        lv_obj_add_flag(s_card[s_cur], LV_OBJ_FLAG_HIDDEN);
        lv_obj_set_x(s_card[s_cur], 0);
        s_cur = s_nb;
    } else if (s_nb >= 0) {
        lv_obj_add_flag(s_card[s_nb], LV_OBJ_FLAG_HIDDEN);
    }
    s_nb = -1;
    lv_obj_set_x(s_card[s_cur], 0);
    s_animating = false;
    if (switched) seg_show(s_cur);
}

static void car_animate(int from, int to, int ms)
{
    s_animating = true;
    lv_anim_t a;
    lv_anim_init(&a);
    lv_anim_set_var(&a, s_card[s_cur]);
    lv_anim_set_exec_cb(&a, car_anim_exec);
    lv_anim_set_values(&a, from, to);
    lv_anim_set_time(&a, ms);
    lv_anim_set_path_cb(&a, lv_anim_path_ease_out);
    lv_anim_set_ready_cb(&a, car_anim_ready);
    lv_anim_start(&a);
}

// eine Karte weiter (+1) oder zurück (-1), mit Animation
static void car_go(int dir)
{
    if (s_animating || SW.drag) return;
    car_set_nb(dir);
    if (s_nb < 0) return;
    car_place(0);
    car_animate(0, dir > 0 ? -W : W, 280);
}

// direkt zu einer Karte springen (Menü, Preisalarm)
static void car_jump(int idx, bool anim)
{
    if (idx < 0 || idx >= N_TILES) return;
    if (idx == s_cur && !s_animating && s_nb < 0) return;
    if (anim && !s_animating && idx != s_cur) {
        if (s_nb >= 0) lv_obj_add_flag(s_card[s_nb], LV_OBJ_FLAG_HIDDEN);
        s_dir = 1;
        s_nb = idx;
        lv_obj_clear_flag(s_card[s_nb], LV_OBJ_FLAG_HIDDEN);
        card_enter(idx);
        car_place(0);
        car_animate(0, -W, 280);
        return;
    }
    lv_anim_del(s_card[s_cur], car_anim_exec);
    for (int i = 0; i < N_TILES; i++) {
        lv_obj_set_x(s_card[i], 0);
        if (i != idx) lv_obj_add_flag(s_card[i], LV_OBJ_FLAG_HIDDEN);
    }
    lv_obj_clear_flag(s_card[idx], LV_OBJ_FLAG_HIDDEN);
    s_cur = idx;
    s_nb = -1;
    s_animating = false;
    card_enter(idx);
    seg_show(idx);
}

static int car_current(void) { return s_cur; }

// Hinweise (Preisalarm, neuer Block) springen zu ihrer Karte, wecken das Display und kehren nach NOTE_MS zur
// vorherigen Karte zurück – außer, jemand hat das Display in der Zeit berührt
#define NOTE_MS 15000
static int s_note_ret = -1;    // Karte vor dem Hinweis
static int64_t s_note_t0;      // ms, 0 = kein Rücksprung offen
static int64_t s_note_end;     // Ende des letzten Hinweises (ms)

static void note_jump(int card)
{
    if (!s_note_t0) s_note_ret = s_cur; // bei mehreren Hinweisen hintereinander zur ursprünglichen Karte
    car_jump(card, true);
    s_note_t0 = esp_timer_get_time() / 1000;
    lv_disp_trig_activity(NULL); // weckt aus dem Nachtmodus
}

static void note_tick(bool overlay)
{
    if (!s_note_t0) return;
    int64_t since = esp_timer_get_time() / 1000 - s_note_t0;
    if (lv_disp_get_inactive_time(NULL) + 500 < since || since >= NOTE_MS) s_note_end = esp_timer_get_time() / 1000;
    if (lv_disp_get_inactive_time(NULL) + 500 < since) s_note_t0 = 0; // berührt: bleibt, wo man ist
    else if (since >= NOTE_MS) {
        s_note_t0 = 0;
        if (!overlay && !SW.down && s_note_ret >= 0 && s_note_ret != s_cur && card_on(s_note_ret)) car_jump(s_note_ret, true);
    }
}

static void card_event_cb(lv_event_t *e)
{
    lv_event_code_t code = lv_event_get_code(e);
    lv_point_t p;
    lv_indev_t *in = lv_indev_get_act();
    if (!in) return;
    lv_indev_get_point(in, &p);
    if (code == LV_EVENT_PRESSED) {
        SW.down = true;
        SW.drag = false;
        SW.long_pr = false;
        SW.p0 = p;
        SW.t0 = esp_timer_get_time() / 1000;
        SW.dx = 0;
    } else if (code == LV_EVENT_PRESSING && SW.down) {
        if (K.scrub || s_animating) return;
        int dx = p.x - SW.p0.x, dy = p.y - SW.p0.y;
        if (!SW.drag && abs(dx) > 10 && abs(dx) > abs(dy)) {
            SW.drag = true;
            car_set_nb(dx < 0 ? 1 : -1);
        }
        if (SW.drag) {
            int dir = dx < 0 ? 1 : -1;
            if (dir != s_dir) car_set_nb(dir); // Richtung gewechselt
            SW.dx = dx;
            car_place(dx);
        }
    } else if (code == LV_EVENT_LONG_PRESSED) {
        SW.long_pr = true;
        if (!SW.drag && lv_event_get_target(e) != K.hit) open_cfg();
    } else if ((code == LV_EVENT_RELEASED || code == LV_EVENT_PRESS_LOST) && SW.down) {
        SW.down = false;
        if (SW.drag) {
            SW.drag = false;
            int64_t dt = esp_timer_get_time() / 1000 - SW.t0;
            bool fling = dt < 300 && abs(SW.dx) > 40;
            if (s_nb >= 0 && (abs(SW.dx) > W / 4 || fling)) car_animate(SW.dx, s_dir > 0 ? -W : W, 220);
            else car_animate(SW.dx, 0, 200);
        } else if (!SW.long_pr && !K.scrub && code == LV_EVENT_RELEASED) {
            if (p.x < W / 4) car_go(-1);
            else if (p.x > W * 3 / 4) car_go(1);
        }
    }
}

// Chart-Stil „Pixel“: dasselbe Mosaik wie auf der Preiskarte, 55 × 23 Zellen
#define PIX_ROWS (CH_H / MOS_CELL)
#define PIX_Y0 (CH_H - PIX_ROWS * MOS_CELL)
static bool chart_pixel(void) { return g_settings.chart_style == 2; }

// y im Chart zu einem Kurs; im Pixel-Stil die Mitte der obersten Zelle der Säule
static int val_y(double v)
{
    if (chart_pixel()) return PIX_Y0 + (PIX_ROWS - mos_cells(v, K.mn, K.mx, PIX_ROWS)) * MOS_CELL + (MOS_CELL - 1) / 2;
    return (int)((1.0 - (v - K.mn) / (K.mx - K.mn)) * (CH_H - 1) + 0.5);
}

static void chart_draw(void)
{
    canvas_t *c = &CC;
    if (chart_pixel()) {
        mosaic_fill(c, PIX_Y0, PIX_ROWS, K.v, K.n, K.mn, K.mx, 97);
        return;
    }
    lv_canvas_fill_bg(c->cv, C_BG, LV_OPA_COVER);
    int cols = c->w / DOT, rows = c->h / DOT;
    int prev_r = -1;
    for (int col = 0; col < cols; col++) {
        float val = sample(K.v, K.n, (float)col / (cols - 1));
        int r = val_y(val) / DOT;
        if (r >= rows) r = rows - 1;
        // Linie als Treppe aus Punkten: Lücken zur Nachbarspalte schließen
        int r0 = r, r1 = r;
        if (prev_r >= 0) {
            if (prev_r < r) r0 = prev_r + 1;
            else if (prev_r > r) r1 = prev_r - 1;
        }
        for (int rr = 0; rr < rows; rr++) {
            int x = col * DOT + 1, y = rr * DOT + 1;
            if (rr >= r0 && rr <= r1) fill_box(c, x, y, 2, 2, C_TEXT);
            else if (rr > r1 && g_settings.chart_style == 0) {
                int depth = rr - r;
                int g = 0x34 - depth * 0x26 / rows; // Fläche: schwache Punkte, nach unten dunkler
                if (g < 0x12) g = 0x12;
                fill_box(c, x, y, 2, 2, gray(g));
            } else if ((rr % 6) == 5 && (col % 2) == 0) {
                fill_box(c, x, y, 1, 1, gray(0x1A)); // feines Raster
            }
        }
        prev_r = r;
    }
    // letzter Wert: gepunktete pinke Senkrechte und Plus
    int lx = (cols - 1) * DOT + 1, ly = val_y(K.v[K.n - 1]);
    for (int y = ly + 8; y < c->h; y += DOT) fill_box(c, lx, y, 2, 2, C_PINK_DIM);
    fill_box(c, lx - 4, ly - 1, 10, 3, C_PINK);
    fill_box(c, lx, ly - 5, 3, 11, C_PINK);
    lv_obj_invalidate(c->cv);
}

static void scrub_update(void)
{
    lv_point_t p;
    lv_indev_get_point(lv_indev_get_act(), &p);
    int x = p.x - CH_X;
    if (x < 0) x = 0;
    if (x > CH_W - 1) x = CH_W - 1;
    int idx, px, py, ds;
    if (chart_pixel()) { // auf die Säule einrasten, oberste Zelle leuchtet pink
        int cols = CH_W / MOS_CELL, col = x / MOS_CELL;
        if (col > cols - 1) col = cols - 1;
        float t = (float)col / (cols - 1);
        idx = (int)(t * (K.n - 1) + 0.5f);
        px = col * MOS_CELL + (MOS_CELL - 1) / 2;
        py = val_y(sample(K.v, K.n, t));
        ds = MOS_CELL - 1;
    } else {
        idx = (x * (K.n - 1) + (CH_W - 1) / 2) / (CH_W - 1);
        px = idx * (CH_W - 1) / (K.n - 1);
        py = val_y(K.v[idx]);
        ds = 10;
    }
    lv_obj_set_size(K.xdot, ds, ds);
    lv_obj_set_style_radius(K.xdot, chart_pixel() ? 0 : LV_RADIUS_CIRCLE, 0);
    lv_obj_set_pos(K.xline, CH_X + px, CH_Y);
    lv_obj_set_pos(K.xdot, CH_X + px - ds / 2, CH_Y + py - ds / 2);
    char b[40], n[24];
    fmt_de(n, sizeof(n), K.v[idx], 0);
    snprintf(b, sizeof(b), "%s %s", n, cur_sym());
    lv_label_set_text(K.tip_p, b);
    time_t ts = (time_t)((K.t0 + (K.t1 - K.t0) * idx / (K.n - 1)) / 1000);
    struct tm tm;
    localtime_r(&ts, &tm);
    strftime(b, sizeof(b), "%d.%m.%Y %H:%M", &tm);
    lv_label_set_text(K.tip_t, b);
    int tx = px + 14;
    if (tx + 150 > CH_W) tx = px - 14 - 150;
    lv_obj_set_pos(K.tip, CH_X + tx, CH_Y + (py > CH_H / 2 ? 6 : CH_H - 60));
}

static void scrub_cb(lv_event_t *e)
{
    lv_event_code_t code = lv_event_get_code(e);
    if (K.n < 2) return;
    if (code == LV_EVENT_LONG_PRESSED) {
        if (SW.drag) return; // gerade am Wischen
        K.scrub = true;
        lv_obj_clear_flag(K.xline, LV_OBJ_FLAG_HIDDEN);
        lv_obj_clear_flag(K.xdot, LV_OBJ_FLAG_HIDDEN);
        lv_obj_clear_flag(K.tip, LV_OBJ_FLAG_HIDDEN);
        scrub_update();
    } else if (code == LV_EVENT_PRESSING && K.scrub) {
        scrub_update();
    } else if ((code == LV_EVENT_RELEASED || code == LV_EVENT_PRESS_LOST) && K.scrub) {
        K.scrub = false;
        lv_obj_add_flag(K.xline, LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(K.xdot, LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(K.tip, LV_OBJ_FLAG_HIDDEN);
    }
}

static const char *RANGE_NAMES[4] = {"24H", "7T", "30T", "1J"};

static void chart_loading(void)
{
    lv_label_set_text(C.msg, "LÄDT …");
    lv_obj_clear_flag(C.msg, LV_OBJ_FLAG_HIDDEN);
}

static void range_cb(lv_event_t *e)
{
    g_settings.chart_range = (g_settings.chart_range + 1) % 4;
    settings_save();
    lv_label_set_text(C.range_lbl, RANGE_NAMES[g_settings.chart_range]);
    chart_loading();
    data_request_chart((chart_range_t)g_settings.chart_range);
}

// Pillen-Knopf mit Rahmen
static lv_obj_t *pill(lv_obj_t *parent, int x, int y, int w, int h, const char *s, lv_obj_t **lbl)
{
    lv_obj_t *p = rect(parent, x, y, w, h, C_BG);
    lv_obj_set_style_radius(p, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_border_width(p, 1, 0);
    lv_obj_set_style_border_color(p, C_LINE2, 0);
    lv_obj_set_style_bg_color(p, lv_color_hex(0x161616), LV_STATE_PRESSED);
    lv_obj_add_flag(p, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_clear_flag(p, LV_OBJ_FLAG_EVENT_BUBBLE);
    lv_obj_set_ext_click_area(p, 10);
    lv_obj_t *l = txt(p, w, &font_m14, C_TEXT, s, 'c', w / 2, h / 2 + 5);
    if (lbl) *lbl = l;
    return p;
}

static void build_chart(lv_obj_t *t)
{
    C.cur = cap(t, W, "BTC / USD", 'l', MX, 30);
    C.range = pill(t, W - MX - 64, 12, 64, 28, RANGE_NAMES[g_settings.chart_range], &C.range_lbl);
    lv_obj_add_event_cb(C.range, range_cb, LV_EVENT_CLICKED, NULL);
    C.px.lbl = tight(txt(t, W, &font_g50, C_TEXT, "–", 'l', MX - 3, 90), 2);
    C.px.fn = f_int;
    C.chg = txt(t, W, &font_m16, C_UP, "", 'r', W - MX, 90);
    canvas_create(&CC, t, CH_X, CH_Y, CH_W, CH_H);
    for (int i = 0; i < 5; i++) C.xlab[i] = txt(t, W, &font_m12, C_TEXT3, "", i == 0 ? 'l' : i == 4 ? 'r' : 'c', CH_X + i * CH_W / 4, 458);
    C.msg = txt(t, W, &font_m14, C_TEXT2, "LÄDT …", 'c', W / 2, CH_Y + CH_H / 2);
    K.hi = cap(t, W, "", 'l', 0, 0);
    K.lo = cap(t, W, "", 'l', 0, 0);
    // Fadenkreuz: Finger kurz halten, dann ziehen
    K.hit = rect(t, CH_X, CH_Y, CH_W, CH_H, C_BG);
    lv_obj_set_style_bg_opa(K.hit, LV_OPA_TRANSP, 0);
    lv_obj_add_flag(K.hit, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(K.hit, scrub_cb, LV_EVENT_ALL, NULL);
    K.xline = rect(t, 0, CH_Y, 1, CH_H, C_TEXT);
    lv_obj_set_style_bg_opa(K.xline, LV_OPA_40, 0);
    K.xdot = rect(t, 0, 0, 10, 10, C_PINK);
    lv_obj_set_style_radius(K.xdot, LV_RADIUS_CIRCLE, 0);
    K.tip = panel(t, 0, 0, 150, 52);
    lv_obj_set_style_bg_color(K.tip, C_PANEL, 0);
    lv_obj_set_style_border_color(K.tip, C_LINE2, 0);
    K.tip_p = txt(K.tip, 150, &font_g20, C_TEXT, "", 'l', 12, 24);
    K.tip_t = txt(K.tip, 150, &font_m12, C_TEXT2, "", 'l', 12, 42);
    lv_obj_add_flag(K.xline, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(K.xdot, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(K.tip, LV_OBJ_FLAG_HIDDEN);
}

// ---- 3 Block
static void build_block(lv_obj_t *t)
{
    cap(t, W, "BLOCKHÖHE", 'l', MX, 30);
    D.height = tight(txt(t, W, &font_g72, C_TEXT, "–", 'l', MX - 4, 122), 3);
    // vier Werte als Zeilen: Bezeichnung links, Wert groß rechts
    static const char *rn[4] = {"LETZTER BLOCK", "POOL", "BIS ZUM HALVING", "BELOHNUNG DANACH"};
    lv_obj_t **vals[4] = {&D.age, &D.pool, &D.halving, &D.reward};
    for (int i = 0; i < 4; i++) {
        int y = 158 + i * 80;
        rect(t, MX, y, W - 2 * MX, 1, C_LINE);
        cap(t, W, rn[i], 'l', MX, y + 28);
        *vals[i] = tight(txt(t, W, &font_g36, C_TEXT, "–", 'r', W - MX, y + 66), 1);
    }
}

// ---- 4 Gebühren
static void build_fees(lv_obj_t *t)
{
    cap(t, W, "TRANSAKTIONSGEBÜHR", 'l', MX, 30);
    static const char *pn[3] = {"NIEDRIG · ~1 STD.", "MITTEL · ~30 MIN.", "HOCH · NÄCHSTER BLOCK"};
    // untereinander wie bei „Block“: Linie, Bezeichnung, Gebühr groß mit Einheit, rechts der Betrag
    for (int i = 0; i < 3; i++) {
        int y = 46 + i * 100;
        rect(t, MX, y, W - 2 * MX, 1, C_LINE);
        cap(t, W, pn[i], 'l', MX, y + 28);
        E.fee[i] = tight(txt(t, W, &font_g72, i == 2 ? C_PINK : C_TEXT, "–", 'l', MX - 4, y + 90), 3);
        E.unit[i] = txt(t, W, &font_m14, C_TEXT2, "sat/vB", 'l', 0, y + 90);
        E.fiat[i] = txt(t, W, &font_m16, C_TEXT, "", 'r', W - MX, y + 90);
    }
    // unten zwei Werte nebeneinander wie bei „Difficulty“
    rect(t, MX, 356, W - 2 * MX, 1, C_LINE);
    cap(t, W, "BLOCKHÖHE", 'l', MX, 392);
    E.height = tight(txt(t, W, &font_g36, C_TEXT, "–", 'l', MX - 1, 438), 1);
    E.sats_t = cap(t, W, "SATS / 1 USD", 'r', W - MX, 392);
    E.sats = tight(txt(t, W, &font_g36, C_TEXT, "–", 'r', W - MX, 438), 1);
}

// 55 Kästchen als Fortschrittsanzeige: 11 je Reihe, Kantenlänge size, Abstand pitch, von links oben
static void cell_row(lv_obj_t *t, lv_obj_t **cells, int y, int size, int pitch)
{
    int x0 = (W - (11 * pitch - (pitch - size))) / 2;
    for (int i = 0; i < 55; i++) {
        cells[i] = rect(t, x0 + (i % 11) * pitch, y + (i / 11) * pitch, size, size, C_LINE);
        lv_obj_set_style_radius(cells[i], 1, 0);
    }
}

static void cell_fill(lv_obj_t **cells, int n1, lv_color_t c1, int n2, lv_color_t c2)
{
    if (CR.c == cells) cells_reveal_end();
    for (int i = 0; i < 55; i++) lv_obj_set_style_bg_color(cells[i], i < n1 ? c1 : i < n2 ? c2 : C_LINE, 0);
}

// ---- 5 Difficulty
static void build_difficulty(lv_obj_t *t)
{
    cap(t, W, "DIFFICULTY-ANPASSUNG", 'l', MX, 30);
    cap(t, W, "ERWARTETE ÄNDERUNG", 'l', MX, 72);
    F.chg = tight(txt(t, W, &font_g72, C_UP, "–", 'l', MX - 4, 150), 3);
    cell_row(t, F.cells, 178, 22, 25); // Fortschritt der Epoche als Pixelblock 11 × 5
    s_rv_cells[7] = F.cells;
    rect(t, MX, 320, W - 2 * MX, 1, C_LINE);
    cap(t, W, "RETARGET IN", 'l', MX, 356);
    F.blocks = tight(txt(t, W, &font_g36, C_TEXT, "–", 'l', MX - 1, 402), 1);
    txt(t, W, &font_m14, C_TEXT2, "Blöcken", 'l', MX, 428);
    cap(t, W, "FORTSCHRITT", 'r', W - MX, 356);
    F.pct = tight(txt(t, W, &font_g36, C_TEXT, "–", 'r', W - MX, 402), 1);
    txt(t, W, &font_m14, C_TEXT2, "der Epoche", 'r', W - MX, 428);
}

// ---- 6 Uhr: als LED-Punktanzeige (Standard) oder klassisch. Beide zeigen, ob der Kurs in 24 h gestiegen
// (hellgrün) oder gefallen (pink) ist.
#define DECK_SNAP_CLOCK 3                 // Screenshot-Modus: Uhr-Stil für die Aufnahmen
static void build_led(lv_obj_t *t);
static void clock_style_apply(void);
static int32_t s_trend_key = INT32_MIN;   // zuletzt gezeigte 24h-Änderung (INT32_MIN = neu setzen)
static int s_trend;                       // 24h-Kurs: +1 gestiegen, -1 gefallen, 0 unbekannt
static lv_color_t trend_col(void) { return s_trend > 0 ? C_UP : s_trend < 0 ? C_FALL : C_TEXT3; }

// Bitcoin-Gedenktage: an diesen Tagen steht auf der Uhr in der Akzentfarbe, was vor wie vielen Jahren war
static const struct { uint8_t d, m; uint16_t y; const char *what; } BTC_DAYS[] = {
    {31, 10, 2008, "DAS WHITEPAPER"},    {3, 1, 2009, "DER GENESIS-BLOCK"},  {9, 1, 2009, "BITCOIN V0.1"},
    {12, 1, 2009, "DIE ERSTE TRANSAKTION"}, {22, 5, 2010, "BITCOIN PIZZA DAY"}, {28, 11, 2012, "DAS 1. HALVING"},
    {9, 7, 2016, "DAS 2. HALVING"},     {11, 5, 2020, "DAS 3. HALVING"},    {20, 4, 2024, "DAS 4. HALVING"},
};
static void btc_day(const struct tm *tm, char *out, size_t len)
{
    out[0] = 0;
    for (size_t i = 0; i < sizeof(BTC_DAYS) / sizeof(BTC_DAYS[0]); i++) {
        int yrs = tm->tm_year + 1900 - BTC_DAYS[i].y;
        if (BTC_DAYS[i].d != tm->tm_mday || BTC_DAYS[i].m != tm->tm_mon + 1 || yrs <= 0) continue;
        snprintf(out, len, "VOR %d JAHR%s: %s", yrs, yrs == 1 ? "" : "EN", BTC_DAYS[i].what);
        return;
    }
}

static void build_clock(lv_obj_t *t)
{
    G.time = tight(txt(t, W, &font_g96, C_TEXT, "--:--", 'c', W / 2, 260), 4);
    G.date = txt(t, W, &font_m16, C_TEXT2, "", 'c', W / 2, 306);
    lv_obj_set_style_text_letter_space(G.date, 2, 0);
    G.trend = txt(t, W, &font_m14, C_TEXT3, "", 'c', W / 2, 342);
    lv_obj_set_style_text_letter_space(G.trend, 1, 0);
    G.day = cap(t, W, "", 'c', W / 2, 380);
    lv_obj_set_style_text_color(G.day, C_PINK, 0);
    G.tile = t;
    clock_style_apply();
}

// ---- Uhr als LED-Punktanzeige: Siebensegment-Ziffern aus LED-Punkten (7 × 13 je Ziffer), passend
// zur Punktmatrix des Charts – quadratische Punkte wie überall im Deck, leuchtende glimmen leicht.
// Unbeleuchtete Segmente schimmern schwach, dahinter ein feines Punktraster. Beim Minutenwechsel verlöschen
// die alten Punkte, die neuen fallen von oben auf ihren Platz (die unteren Reihen zuerst).
// Die LEDs leuchten in der Trendfarbe (gestiegen hellgrün, gefallen pink), darunter eine Sekundenreihe.
#define LD_P 11                           // Abstand der LED-Punkte
#define LD_DOT 9                          // Kantenlänge eines LED-Punkts
#define LD_CW 7                           // Ziffer: 7 × 13 Punkte
#define LD_CH 13
#define LD_COLS 16                        // Hochformat: Ziffer, 2 frei, Ziffer – Stunden über Minuten
#define LD_Y 16                           // Lage der Leinwand
#define LD_H 368
#define LD_ROW0 1                         // erste Punktreihe der Stunden
#define LD_ROW_MM 17                      // erste Punktreihe der Minuten (dazwischen der Doppelpunkt, Reihe 15)
#define LD_SEC_Y 352                      // Mitte der oberen Sekundenreihe (in der Leinwand)
#define LD_OUT 160                        // alte Punkte verlöschen (ms)
#define LD_FALL 420                       // Fallzeit eines neuen Punkts (ms)
#define LD_STAGGER 40                     // Versatz je Reihe, von unten nach oben (ms)
#define LD_ANIM (LD_STAGGER * (LD_CH - 1) + 3 * 25 + LD_FALL) // bis alle gelandet sind
#define LD_GRID 16                        // Helligkeit: Raster, unbeleuchtetes Segment, Glimmen, Sekunden
#define LD_GHOST 34
#define LD_PAST 92
#define LD_GLOW 46                        // Glimmen um leuchtende Punkte
static canvas8_t LDC;
static struct {
    lv_obj_t *tile, *date, *trend, *day;
    uint8_t seg_old[4], seg_new[4];       // beleuchtete Segmente je Ziffer (Bits a … g)
    int64_t t0;                           // Start des Wechsels, 0 = ruhig
    int shown, sec, x0;
    bool on, built;                       // sichtbar / schon aufgebaut
} LD;

// Segmente: a oben, b rechts oben, c rechts unten, d unten, e links unten, f links oben, g Mitte
static uint8_t ld_segs(char ch)
{
    static const uint8_t m[10] = {0x3F, 0x06, 0x5B, 0x4F, 0x66, 0x6D, 0x7D, 0x07, 0x7F, 0x6F};
    return ch >= '0' && ch <= '9' ? m[ch - '0'] : 0x40; // sonst „-“
}

// gehört der Punkt (x, y) einer Ziffer zu einem Segment? Liefert dessen Bit, sonst 0
static uint8_t ld_seg_at(int x, int y)
{
    if (y == 0 && x >= 1 && x <= 5) return 0x01;
    if (x == 6 && y >= 1 && y <= 5) return 0x02;
    if (x == 6 && y >= 7 && y <= 11) return 0x04;
    if (y == 12 && x >= 1 && x <= 5) return 0x08;
    if (x == 0 && y >= 7 && y <= 11) return 0x10;
    if (x == 0 && y >= 1 && y <= 5) return 0x20;
    if (y == 6 && x >= 1 && x <= 5) return 0x40;
    return 0;
}

// quadratischer Punkt (wie die Zellen und Punkte überall im Deck); Werte sind Helligkeiten
// (Palette = Trendfarbe), es gewinnt der hellere
static void ld_dot(int cx, int cy, int size, uint8_t v)
{
    canvas8_t *c = &LDC;
    int x0 = cx - size / 2, y0 = cy - size / 2;
    for (int y = y0; y < y0 + size; y++) {
        if (y < 0 || y >= c->h) continue;
        for (int x = x0; x < x0 + size; x++) {
            if (x < 0 || x >= c->w) continue;
            uint8_t *p = &c->px[y * c->w + x];
            if (v > *p) *p = v;
        }
    }
}

static void ld_palette(void)
{
    lv_color_t col = s_trend ? trend_col() : C_TEXT;
    for (int i = 0; i < 256; i++) lv_canvas_set_palette(LDC.cv, i, lv_color_mix(col, C_BG, (uint8_t)i));
}

static void ld_draw(int64_t now)
{
    canvas8_t *c = &LDC;
    memset(c->px, 0, c->w * c->h);
    int t = LD.t0 ? (int)(now - LD.t0) : LD_ANIM;
    if (t >= LD_ANIM) { t = LD_ANIM; LD.t0 = 0; }
    int rows = LD_SEC_Y / LD_P - 1;
    // feines Raster wie ein LED-Panel (an den Ziffern ausgerichtet)
    for (int gy = 0; gy < rows; gy++)
        for (int gx = -(LD.x0 / LD_P); gx * LD_P + LD.x0 < c->w; gx++)
            ld_dot(LD.x0 + gx * LD_P + LD_P / 2, gy * LD_P + LD_P / 2, 2, LD_GRID);
    static const int dcol[4] = {0, 9, 0, 9}, drow[4] = {LD_ROW0, LD_ROW0, LD_ROW_MM, LD_ROW_MM};
    for (int k = 0; k < 4; k++)
        for (int y = 0; y < LD_CH; y++)
            for (int x = 0; x < LD_CW; x++) {
                uint8_t bit = ld_seg_at(x, y);
                if (!bit) continue;
                bool o = LD.seg_old[k] & bit, n = LD.seg_new[k] & bit;
                int cx = LD.x0 + (dcol[k] + x) * LD_P + LD_P / 2, cy = (drow[k] + y) * LD_P + LD_P / 2;
                float on = o && n ? 1 : o ? 1 - t / (float)LD_OUT : 0; // bleibt bzw. verlischt
                if (on < 0) on = 0;
                if (on > 0.02f) ld_dot(cx, cy, LD_DOT + 4, (uint8_t)(LD_GLOW * on)); // Glimmen
                ld_dot(cx, cy, LD_DOT, (uint8_t)(LD_GHOST + (255 - LD_GHOST) * on));
                if (n && !o) { // neuer Punkt fällt von oben, schneller werdend; Spalten leicht versetzt
                    int d = (LD_CH - 1 - y) * LD_STAGGER + (int)(hash2(k * 8 + x, 77) % 4) * 25;
                    float p = (t - d) / (float)LD_FALL;
                    if (p <= 0) continue;
                    if (p > 1) p = 1;
                    int fy = -LD_P + (int)((cy + LD_P) * p * p);
                    ld_dot(cx, fy, LD_DOT + 4, LD_GLOW);
                    ld_dot(cx, fy, LD_DOT, 255);
                }
            }
    // Doppelpunkt, liegend zwischen Stunden und Minuten
    bool colon = LD.sec < 0 || LD.sec % 2 == 0;
    for (int i = 0; i < 2; i++) {
        int cx = LD.x0 + (i ? 9 : 6) * LD_P + LD_P / 2, cy = (LD_ROW_MM - 2) * LD_P + LD_P / 2;
        if (colon) ld_dot(cx, cy, LD_DOT + 4, LD_GLOW);
        ld_dot(cx, cy, LD_DOT, colon ? 255 : 70);
    }
    // Sekunden: 60 kleine LEDs in zwei Reihen à 30
    int sp = 8, sx0 = (c->w - 29 * sp) / 2;
    for (int q = 0; q < 60; q++) {
        uint8_t v = LD.sec < 0 || q > LD.sec ? LD_GHOST : q == LD.sec ? 255 : LD_PAST;
        ld_dot(sx0 + (q % 30) * sp, LD_SEC_Y + (q / 30) * 10, 4, v);
    }
    lv_obj_invalidate(c->cv);
}

static void ld_tick(lv_timer_t *tm)
{
    if (!LD.on) return;
    int64_t now = esp_timer_get_time() / 1000;
    bool vis = s_card[s_cur] == LD.tile || (s_nb >= 0 && s_card[s_nb] == LD.tile);
    char d[4] = {'-', '-', '-', '-'};
    int minute = -1, sec = -1;
    if (net_time_valid()) {
        time_t tt = time(NULL);
        struct tm tmv;
        localtime_r(&tt, &tmv);
        d[0] = '0' + tmv.tm_hour / 10;
        d[1] = '0' + tmv.tm_hour % 10;
        d[2] = '0' + tmv.tm_min / 10;
        d[3] = '0' + tmv.tm_min % 10;
        minute = tmv.tm_hour * 60 + tmv.tm_min;
        sec = tmv.tm_sec;
    }
    bool redraw = false;
    if (minute != LD.shown) { // neue Minute: alte Punkte verlöschen, neue fallen
        for (int k = 0; k < 4; k++) {
            LD.seg_old[k] = LD.seg_new[k];
            LD.seg_new[k] = ld_segs(d[k]);
        }
        LD.t0 = vis && LD.shown != -2 ? now : 0;
        LD.shown = minute;
        redraw = true;
    }
    if (sec != LD.sec) {
        LD.sec = sec;
        redraw = true;
    }
    if (LD.t0) redraw = true;
    if (redraw && (vis || !LD.t0)) ld_draw(now);
}

static void build_led(lv_obj_t *t)
{
    LD.built = true;
    LD.tile = t;
    canvas8_create(&LDC, t, 0, LD_Y, W, LD_H);
    LD.x0 = (W - LD_COLS * LD_P) / 2;
    for (int k = 0; k < 4; k++) LD.seg_old[k] = LD.seg_new[k] = 0x40;
    LD.date = txt(t, W, &font_m16, C_TEXT2, "", 'c', W / 2, LD_Y + LD_H + 34);
    lv_obj_set_style_text_letter_space(LD.date, 2, 0);
    LD.trend = txt(t, W, &font_m14, C_TEXT3, "", 'c', W / 2, LD_Y + LD_H + 62);
    lv_obj_set_style_text_letter_space(LD.trend, 1, 0);
    LD.day = cap(t, W, lv_label_get_text(G.day), 'c', W / 2, LD_Y + LD_H + 86);
    lv_obj_set_style_text_color(LD.day, C_PINK, 0);
    ld_palette();
    LD.shown = -2;
    LD.sec = -1;
    ld_draw(0);
    lv_timer_create(ld_tick, 30, NULL);
}

// Uhr-Stil anwenden, auch im Betrieb: die LED-Anzeige bei Bedarf einmal aufbauen, die andere ausblenden.
// Die klassischen Beschriftungen bleiben bestehen (die Preiskarten zeigen ihre Uhrzeit).
static void clock_style_apply(void)
{
    int style = g_settings.clock_style;
#ifdef CONFIG_DECK_SNAPSHOT
    style = DECK_SNAP_CLOCK; // Aufnahmen mit festem Uhr-Stil (ändert die gespeicherte Einstellung nicht)
#endif
    bool led = style == 3;
    if (led && !LD.built) build_led(G.tile);
    lv_obj_t *classic[4] = {G.time, G.date, G.trend, G.day};
    for (int i = 0; i < 4; i++) {
        if (led) lv_obj_add_flag(classic[i], LV_OBJ_FLAG_HIDDEN);
        else lv_obj_clear_flag(classic[i], LV_OBJ_FLAG_HIDDEN);
    }
    if (LD.built) {
        lv_obj_t *l[4] = {LDC.cv, LD.date, LD.trend, LD.day};
        for (int i = 0; i < 4; i++) {
            if (led) lv_obj_clear_flag(l[i], LV_OBJ_FLAG_HIDDEN);
            else lv_obj_add_flag(l[i], LV_OBJ_FLAG_HIDDEN);
        }
    }
    if (led && !LD.on) { // Ziffern, Datum und Trend frisch setzen
        LD.shown = -2;
        lv_label_set_text(G.date, "");
        s_trend_key = INT32_MIN;
    }
    LD.on = led;
}

// 24h-Änderung auf der Uhr zeigen: LED-Farbe und Zeile unter dem Datum in Grün oder Pink
static void clock_trend_apply(double chg)
{
    int tr = chg > 0.004 ? 1 : chg < -0.004 ? -1 : 0;
    char n[24], b[48];
    fmt_change(n, sizeof(n), chg);
    snprintf(b, sizeof(b), "BTC · 24H  %s", n);
    bool changed = tr != s_trend;
    s_trend = tr;
    lv_label_set_text(G.trend, b);
    lv_obj_set_style_text_color(G.trend, trend_col(), 0);
    if (LD.on) {
        lv_label_set_text(LD.trend, b);
        lv_obj_set_style_text_color(LD.trend, trend_col(), 0);
        if (changed) ld_palette();
    }
}

static void clock_trend(deck_data_t *d)
{
    if (!d->price_ok) return;
    double chg = g_settings.currency ? d->chg24_eur : d->chg24;
    int32_t key = (int32_t)lround(chg * 100) * 2 + g_settings.currency;
    if (key == s_trend_key) return;
    s_trend_key = key;
    clock_trend_apply(chg);
}

#ifdef CONFIG_DECK_SNAPSHOT
// Testhilfe (Screenshot-Modus): Wechsel von hh:mm nach hh:mm+1 starten
static void ld_test(int hh, int mm)
{
    int m2 = (mm + 1) % 60, h2 = m2 ? hh : (hh + 1) % 24;
    char a[4] = {'0' + hh / 10, '0' + hh % 10, '0' + mm / 10, '0' + mm % 10};
    char b[4] = {'0' + h2 / 10, '0' + h2 % 10, '0' + m2 / 10, '0' + m2 % 10};
    for (int k = 0; k < 4; k++) {
        LD.seg_old[k] = ld_segs(a[k]);
        LD.seg_new[k] = ld_segs(b[k]);
    }
    LD.t0 = esp_timer_get_time() / 1000;
    time_t tt = time(NULL);
    struct tm tmv;
    localtime_r(&tt, &tmv);
    LD.shown = net_time_valid() ? tmv.tm_hour * 60 + tmv.tm_min : -1;
}
#endif

// ---- Wetter: aktuelles Wetter und die nächsten 5 Tage (Open-Meteo). Die Symbole sind Pixel-Mosaike
// aus 13 × 13 Zellen wie der Kursverlauf; Sonne und Blitz in Pink, sonst Graustufen. Groß bewegt sich
// das Symbol leicht: Regen und Schnee fallen, die Strahlen der Sonne glimmen, Nebel zieht, es blitzt.
#define WX_N 13     // Zellen je Seite
#define WX_BIG 8    // Zelle groß: 7 px und Fuge, wie das Mosaik
#define WX_SMALL 3  // Zelle klein (Vorhersage)
#define WX_FALL0 8  // ab dieser Reihe fallen Regen und Schnee
enum { WI_SUN, WI_MOON, WI_SUN_CLOUD, WI_MOON_CLOUD, WI_CLOUD, WI_FOG, WI_DRIZZLE, WI_RAIN, WI_SNOW, WI_THUNDER, WI_COUNT };
// S Sonne · r/R Strahl · M Mond · C/c Wolke (unten dunkler) · G/g Regenwolke · d Tropfen · * Flocke · B Blitz · F/f Nebel
static const char *const WX_ICON[WI_COUNT][WX_N] = {
    [WI_SUN] = {"......r......", "......r......", "..R.......R..", "...R.....R...", ".....SSS.....", "....SSSSS....", "rr..SSSSS..rr",
                "....SSSSS....", ".....SSS.....", "...R.....R...", "..R.......R..", "......r......", "......r......"},
    [WI_MOON] = {".............", ".....M.......", "...MMM.......", "..MMM........", "..MMM........", ".MMMM........", ".MMMM........",
                 ".MMMMM.......", "..MMMMM......", "..MMMMMMMMM..", "...MMMMMMM...", ".....MMM.....", "............."},
    [WI_SUN_CLOUD] = {"....r........", ".r.....r.....", "...SSS.......", "..SSSSS......", "r.SSSSS......", "..SSSCCCCC...", "...SCCCCCC...",
                      "...CCCCCCCCC.", "..CCCCCCCCCCC", "..CCCCCCCCCCC", ".CCCCCCCCCCC.", ".ccccccccccc.", "............."},
    [WI_MOON_CLOUD] = {"..........M..", ".........MM..", "........MM...", "........MM...", "........MMM.M", ".........MMMM", "....GGGGG....",
                       "...GGGGGG....", "..GGGGGGGGG..", ".GGGGGGGGGGG.", ".GGGGGGGGGGG.", "GGGGGGGGGGG..", "ggggggggggg.."},
    [WI_CLOUD] = {".............", ".............", ".............", ".............", ".....CCCCC...", "....CCCCCC...", "...CCCCCCCCC.",
                  "..CCCCCCCCCCC", "..CCCCCCCCCCC", ".CCCCCCCCCCC.", ".ccccccccccc.", ".............", "............."},
    [WI_FOG] = {".............", ".............", "..FFFFFFFFF..", ".............", "fffffffff....", ".............", "...FFFFFFFFFF",
                ".............", ".fffffffff...", ".............", "....FFFFFFFF.", ".............", "............."},
    [WI_DRIZZLE] = {".............", ".....GGGGG...", "....GGGGGG...", "...GGGGGGGGG.", "..GGGGGGGGGGG", "..GGGGGGGGGGG", ".GGGGGGGGGGG.",
                    ".ggggggggggg.", ".............", "...d.....d...", ".............", "......d......", ".d.........d."},
    [WI_RAIN] = {".............", ".....GGGGG...", "....GGGGGG...", "...GGGGGGGGG.", "..GGGGGGGGGGG", "..GGGGGGGGGGG", ".GGGGGGGGGGG.",
                 ".ggggggggggg.", ".............", "...d.....d...", "...d.....d...", "d.....d.....d", "d.....d.....d"},
    [WI_SNOW] = {".............", ".....CCCCC...", "....CCCCCC...", "...CCCCCCCCC.", "..CCCCCCCCCCC", "..CCCCCCCCCCC", ".CCCCCCCCCCC.",
                 ".ccccccccccc.", ".............", "...*........*", "..***....*...", "...*....***..", "*.....*..*..."},
    [WI_THUNDER] = {".............", ".....GGGGG...", "....GGGGGG...", "...GGGGGGGGG.", "..GGGGGGGGGGG", "..GGGGGGGGGGG", ".GGGGGGGGGGG.",
                    ".ggggggBBggg.", "......BB.....", "..d..BBBB....", "..d...BB...d.", ".....BB....d.", ".....B......."},
};
#define WX_DAYS_SHOWN 4 // Vorschau: die nächsten 4 Tage als Zeilen
#define WX_ROW_Y 292    // erste Zeile der Vorschau
#define WX_ROW_H 45
#define WX_BAR_X (MX + 156) // Temperaturspanne als Punktreihe
#define WX_BAR_N 18
static canvas8_t WXC, WXD[WX_DAYS_SHOWN], WXB[WX_DAYS_SHOWN];
static struct {
    lv_obj_t *tile, *status, *dot, *temp, *cond, *val[4], *day[WX_DAYS_SHOWN], *drain[WX_DAYS_SHOWN], *dlo[WX_DAYS_SHOWN],
        *dhi[WX_DAYS_SHOWN];
    int icon; // großes Symbol, -1 = keine Daten
} WX = {.icon = -1};

static int wx_icon(int code, bool day)
{
    if (code <= 1) return day ? WI_SUN : WI_MOON;
    if (code == 2) return day ? WI_SUN_CLOUD : WI_MOON_CLOUD;
    if (code == 45 || code == 48) return WI_FOG;
    if (code >= 51 && code <= 57) return WI_DRIZZLE;
    if ((code >= 61 && code <= 67) || (code >= 80 && code <= 82)) return WI_RAIN;
    if ((code >= 71 && code <= 77) || code == 85 || code == 86) return WI_SNOW;
    if (code >= 95) return WI_THUNDER;
    return WI_CLOUD;
}

static const char *wx_text(int code, bool day)
{
    switch (code) {
    case 0: return day ? "Sonnig" : "Klar";
    case 1: return day ? "Heiter" : "Überwiegend klar";
    case 2: return "Wolkig";
    case 3: return "Bedeckt";
    case 45: return "Nebel";
    case 48: return "Reifnebel";
    case 51: return "Leichter Niesel";
    case 53: return "Nieselregen";
    case 55: return "Starker Niesel";
    case 56: case 57: return "Gefrierender Niesel";
    case 61: return "Leichter Regen";
    case 63: return "Regen";
    case 65: return "Starker Regen";
    case 66: case 67: return "Gefrierender Regen";
    case 71: return "Leichter Schnee";
    case 73: return "Schneefall";
    case 75: return "Starker Schnee";
    case 77: return "Schneegriesel";
    case 80: return "Leichte Schauer";
    case 81: return "Regenschauer";
    case 82: return "Heftige Schauer";
    case 85: return "Schneeschauer";
    case 86: return "Starke Schneeschauer";
    case 95: return "Gewitter";
    case 96: case 99: return "Gewitter mit Hagel";
    }
    return "";
}

static void fmt_temp(char *o, size_t l, float v)
{
    int t = (int)lroundf(v);
    snprintf(o, l, "%s%d°", t < 0 ? "–" : "", abs(t));
}

// Symbol zeichnen; t = Zeit in ms für die Bewegung, -1 = ruhend
static void wx_draw(canvas8_t *c, int icon, int cell, int64_t t)
{
    memset(c->px, 0, c->w * c->h);
    for (int y = 0; y < WX_N; y++) // leere Zellen ganz schwach, wie im Mosaik
        for (int x = 0; x < WX_N; x++) fill8(c, x * cell, y * cell, cell - 1, cell - 1, (hash2(x + 500, y) % 7) == 0 ? 0x10 : 0x08);
    if (icon < 0) {
        lv_obj_invalidate(c->cv);
        return;
    }
    bool anim = t >= 0;
    int fall = anim ? (int)(t / (icon == WI_SNOW ? 420 : 140)) : 0;           // Regen schnell, Schnee langsam
    float tw = anim ? 0.5f + 0.5f * sinf((float)(t % 2400) / 2400 * 6.2832f) : 0.5f; // Strahlen glimmen im Wechsel
    int fog = anim ? (int)((t / 900) % 4) : 0;
    fog = fog == 1 ? 1 : fog == 3 ? -1 : 0;
    bool flash = anim && (t % 3200 < 90 || (t % 3200 > 220 && t % 3200 < 300)); // Doppelblitz
    for (int y = 0; y < WX_N; y++)
        for (int x = 0; x < WX_N; x++) {
            char ch = WX_ICON[icon][y][x];
            int xx = x, yy = y;
            uint8_t v;
            switch (ch) {
            case 'S': v = PX_PINK; break;
            case 'r': v = PX_PINK0 + 7 + (int)(6 * tw); break;
            case 'R': v = PX_PINK0 + 4 + (int)(6 * (1 - tw)); break;
            case 'B': v = flash ? PX_PINK : PX_PINK0 + 10; break;
            case 'M': v = 0xE0; break;
            case 'C': v = 0xC8; break;
            case 'c': v = 0x86; break;
            case 'G': v = 0x9A; break;
            case 'g': v = 0x5E; break;
            case 'd': case '*':
                v = ch == 'd' ? 0xB4 : 0xEC;
                yy = WX_FALL0 + (y - WX_FALL0 + fall) % (WX_N - WX_FALL0);
                break;
            case 'F': case 'f':
                v = ch == 'F' ? 0x8A : 0x50;
                xx = x + ((y / 2) & 1 ? -fog : fog);
                if (xx < 0 || xx >= WX_N) continue;
                break;
            default: continue;
            }
            fill8(c, xx * cell, yy * cell, cell - 1, cell - 1, v);
        }
    lv_obj_invalidate(c->cv);
}

static void wx_tick(lv_timer_t *tm)
{
    if (WX.icon < 0 || WX.icon == WI_CLOUD || WX.icon == WI_MOON || WX.icon == WI_MOON_CLOUD) return;
    bool vis = s_card[s_cur] == WX.tile || (s_nb >= 0 && s_card[s_nb] == WX.tile);
    if (vis && !s_booting) wx_draw(&WXC, WX.icon, WX_BIG, esp_timer_get_time() / 1000);
}

static void build_weather(lv_obj_t *t)
{
    WX.tile = t;
    cap(t, W, "WETTER", 'l', MX, 30);
    WX.status = txt(t, W, &font_m14, C_TEXT2, "", 'r', W - MX, 30);
    WX.dot = rect(t, 0, 20, 7, 7, C_TEXT3);
    lv_obj_set_style_radius(WX.dot, LV_RADIUS_CIRCLE, 0);
    breathe(WX.dot);
    // jetzt: Symbol links, Temperatur und Wetterlage rechts
    canvas8_create(&WXC, t, MX, 46, WX_N * WX_BIG, WX_N * WX_BIG);
    wx_draw(&WXC, -1, WX_BIG, -1);
    WX.temp = tight(txt(t, W, &font_g96, C_TEXT, "–", 'r', W - MX, 124), 4);
    WX.cond = txt(t, W, &font_m14, C_TEXT2, "", 'r', W - MX, 152);
    // heute: vier Werte als Kacheln 2 × 2
    static const char *sn[4] = {"HEUTE", "GEFÜHLT", "WIND", "REGEN"};
    int tw = (W - 2 * MX - 6) / 2;
    for (int i = 0; i < 4; i++) {
        lv_obj_t *p = panel(t, MX + (i % 2) * (tw + 6), 166 + (i / 2) * 58, tw, 52);
        cap(p, tw, sn[i], 'l', 12, 20);
        WX.val[i] = txt(p, tw, &font_g20, C_TEXT, "–", 'l', 12, 42);
        lv_label_set_recolor(WX.val[i], true);
    }
    // die nächsten 4 Tage als Zeilen: Tag und Regen, Symbol, Tief, Spanne, Hoch
    for (int i = 0; i < WX_DAYS_SHOWN; i++) {
        int y = WX_ROW_Y + i * WX_ROW_H;
        rect(t, MX, y, W - 2 * MX, 1, C_LINE);
        WX.day[i] = cap(t, W, "", 'l', MX, y + 20);
        lv_obj_set_style_text_color(WX.day[i], C_TEXT, 0);
        WX.drain[i] = txt(t, W, &font_m12, C_TEXT3, "", 'l', MX, y + 39);
        canvas8_create(&WXD[i], t, MX + 60, y + 4, WX_N * WX_SMALL, WX_N * WX_SMALL);
        wx_draw(&WXD[i], -1, WX_SMALL, -1);
        WX.dlo[i] = txt(t, W, &font_m16, C_TEXT3, "", 'r', WX_BAR_X - 8, y + 29);
        canvas8_create(&WXB[i], t, WX_BAR_X, y + 21, WX_BAR_N * 4, 3);
        WX.dhi[i] = txt(t, W, &font_g20, C_TEXT, "", 'r', W - MX, y + 30);
    }
    lv_timer_create(wx_tick, 100, NULL);
}

// Ort, Punkt (pink = aktuell, grau = keine oder alte Daten) und Fehler
static void wx_status(const weather_t *w)
{
    bool fresh = w->ok && time(NULL) - w->updated < 3600;
    lv_label_set_text(WX.status, w->place[0] ? w->place : g_settings.wx_place[0] ? "" : "KEIN ORT");
    lv_obj_set_style_bg_color(WX.dot, fresh ? C_PINK : w->ok ? C_TEXT3 : C_DOWN, 0);
    lv_obj_update_layout(WX.status);
    lv_obj_set_x(WX.dot, lv_obj_get_x(WX.status) - 14);
}

static uint32_t v_wx;
static void update_weather(deck_data_t *d)
{
    static int n = 0;
    const weather_t *w = &d->wx;
    if (++n % 20 == 0) wx_status(w); // alle 10 s: Daten zu alt?
    if (w->ver == v_wx) return;
    v_wx = w->ver;
    wx_status(w);
    if (!w->ok) {
        lv_label_set_text(WX.cond, w->err);
        lv_obj_set_style_text_color(WX.cond, C_PINK, 0);
        return;
    }
    char b[48], a1[16], a2[16];
    fmt_temp(b, sizeof(b), w->temp);
    const lv_font_t *f = lroundf(w->temp) <= -10 ? &font_g72 : &font_g96; // „–12°“ passt nur kleiner neben das Symbol
    if (lv_obj_get_style_text_font(WX.temp, 0) != f) {
        lv_obj_set_style_text_font(WX.temp, f, 0);
        lv_obj_set_y(WX.temp, 124 - ascent(f));
    }
    lv_label_set_text(WX.temp, b);
    lv_label_set_text(WX.cond, w->err[0] ? w->err : wx_text(w->code, w->is_day));
    lv_obj_set_style_text_color(WX.cond, w->err[0] ? C_PINK : C_TEXT2, 0);
    fmt_temp(a1, sizeof(a1), w->d_max[0]);
    fmt_temp(a2, sizeof(a2), w->d_min[0]);
    snprintf(b, sizeof(b), "%s #9A9A9A / %s#", a1, a2);
    lv_label_set_text(WX.val[0], b);
    fmt_temp(b, sizeof(b), w->feels);
    lv_label_set_text(WX.val[1], b);
    snprintf(b, sizeof(b), "%d #9A9A9A km/h#", (int)lroundf(w->wind));
    lv_label_set_text(WX.val[2], b);
    if (w->d_rain[0] >= 0) snprintf(b, sizeof(b), "%d #9A9A9A %%#", w->d_rain[0]);
    else strlcpy(b, "–", sizeof(b));
    lv_label_set_text(WX.val[3], b);
    int icon = wx_icon(w->code, w->is_day);
    if (icon != WX.icon) {
        WX.icon = icon;
        wx_draw(&WXC, icon, WX_BIG, -1);
    }
    // Spanne über alle 4 Tage: jede Zeile zeigt Tief bis Hoch als helle Punkte auf derselben Skala
    float tmin = 1e9f, tmax = -1e9f;
    for (int k = 1; k <= WX_DAYS_SHOWN && k < w->days; k++) {
        if (w->d_min[k] < tmin) tmin = w->d_min[k];
        if (w->d_max[k] > tmax) tmax = w->d_max[k];
    }
    static const char *const wd2[7] = {"SO", "MO", "DI", "MI", "DO", "FR", "SA"};
    for (int i = 0; i < WX_DAYS_SHOWN; i++) {
        int k = i + 1;
        bool ok = k < w->days;
        lv_label_set_text(WX.day[i], !ok ? "" : k == 1 ? "MORGEN" : w->d_wday[k] >= 0 ? wd2[w->d_wday[k]] : "");
        wx_draw(&WXD[i], ok ? wx_icon(w->d_code[k], true) : -1, WX_SMALL, -1);
        memset(WXB[i].px, 0, WXB[i].w * WXB[i].h);
        if (!ok) {
            lv_label_set_text(WX.drain[i], "");
            lv_label_set_text(WX.dlo[i], "");
            lv_label_set_text(WX.dhi[i], "");
            lv_obj_invalidate(WXB[i].cv);
            continue;
        }
        fmt_temp(a1, sizeof(a1), w->d_max[k]);
        fmt_temp(a2, sizeof(a2), w->d_min[k]);
        lv_label_set_text(WX.dhi[i], a1);
        lv_label_set_text(WX.dlo[i], a2);
        float rg = tmax - tmin > 0.5f ? tmax - tmin : 0.5f;
        int c0 = (int)lroundf((w->d_min[k] - tmin) / rg * (WX_BAR_N - 1)), c1 = (int)lroundf((w->d_max[k] - tmin) / rg * (WX_BAR_N - 1));
        for (int c = 0; c < WX_BAR_N; c++) fill8(&WXB[i], c * 4, 0, 3, 3, c >= c0 && c <= c1 ? g8(0xC8) : 0x22);
        lv_obj_invalidate(WXB[i].cv);
        if (w->d_rain[k] >= 0) snprintf(b, sizeof(b), "\xEF\x81\x83 %d %%", w->d_rain[k]); // Tropfen, Regenwahrscheinlichkeit
        else b[0] = 0;
        lv_label_set_text(WX.drain[i], b);
        lv_obj_set_style_text_color(WX.drain[i], w->d_rain[k] >= 50 ? C_TEXT2 : C_TEXT3, 0);
    }
}

// ---- News: die vier neuesten Bitcoin-Schlagzeilen (Crypto Vision oder RSS-Feed). Zu jeder Meldung steht rechts,
// wie sich der Kurs seitdem bewegt hat – Prozent und Mini-Kurve aus Punkten, hellgrün gestiegen, pink gefallen –
// und darüber ihr Alter in Blöcken statt Minuten.
#define NW_ROWS NEWS_N
#define NW_Y0 44        // erste Zeile
#define NW_RH 106       // Zeilenhöhe: Alter, Schlagzeile (2 Zeilen), darunter Kurs seit Meldung
#define NW_TW (W - 2 * MX) // Breite der Schlagzeile
#define NW_COLS 28      // Spalten der Mini-Kurve (3 px Abstand)
#define NW_CX (W - MX - NW_COLS * 3) // Mini-Kurven: x, rechts neben der Prozentzahl
#define NW_LEVELS 6     // Punkte übereinander
#define NW_PINK0 240    // Palette der Mini-Kurven: 8 Stufen Pink, danach 8 Stufen Grün
#define NW_GREEN0 248
static canvas8_t NWC;
static struct {
    lv_obj_t *tile, *meta[NW_ROWS], *title[NW_ROWS], *chg[NW_ROWS], *msg;
} NW;

// Kurs (USD) zum Zeitpunkt ts aus der Kursreihe (7,5 Tage); nach deren letztem Punkt bis zum aktuellen Kurs
// interpoliert. -1 = zu alt oder keine Daten
static double px_at(const deck_data_t *d, int64_t ts, int64_t now, double live)
{
    const px_series_t *s = d->px;
    if (!s || s->n < 2 || ts < s->t[0]) return -1;
    int n = s->n;
    if (ts >= s->t[n - 1]) {
        if (now <= s->t[n - 1]) return s->v[n - 1];
        double f = (double)(ts - s->t[n - 1]) / (now - s->t[n - 1]);
        return s->v[n - 1] + (live - s->v[n - 1]) * (f > 1 ? 1 : f);
    }
    int lo = 0, hi = n - 1; // t[lo] <= ts < t[hi]
    while (hi - lo > 1) {
        int m = (lo + hi) / 2;
        if (s->t[m] <= ts) lo = m;
        else hi = m;
    }
    return s->v[lo] + (s->v[hi] - s->v[lo]) * (double)(ts - s->t[lo]) / (s->t[hi] - s->t[lo]);
}

// Blöcke seit ts: gezählt an den bekannten Blöcken, davor mit 10 Minuten je Block geschätzt
static int blocks_since(const deck_data_t *d, int64_t ts)
{
    if (!d->blocks_n || !ts) return -1;
    int n = 0;
    int64_t oldest = INT64_MAX;
    for (int i = 0; i < d->blocks_n; i++) {
        if (d->blocks[i].timestamp > ts) n++;
        if (d->blocks[i].timestamp < oldest) oldest = d->blocks[i].timestamp;
    }
    if (n == d->blocks_n && oldest > ts) n += (int)((oldest - ts) / 600);
    return n;
}

// Mini-Kurve von der Meldung bis jetzt: Säulen aus Punkten, oben hell, die letzte am hellsten
static void nw_spark(int r, const deck_data_t *d, int64_t ts, int64_t now, double live, int dir)
{
    double v[NW_COLS], mn = 1e18, mx = -1e18;
    for (int k = 0; k < NW_COLS; k++) {
        v[k] = px_at(d, ts + (now - ts) * k / (NW_COLS - 1), now, live);
        if (v[k] < 0) return;
        if (v[k] < mn) mn = v[k];
        if (v[k] > mx) mx = v[k];
    }
    int base = dir > 0 ? NW_GREEN0 : NW_PINK0, y0 = r * NW_RH + 72;
    for (int k = 0; k < NW_COLS; k++) {
        int lv = mx - mn > 1e-6 ? (int)((v[k] - mn) / (mx - mn) * (NW_LEVELS - 1) + 0.5) : NW_LEVELS / 2;
        for (int q = 0; q <= lv; q++)
            fill8(&NWC, k * 3, y0 + (NW_LEVELS - 1 - q) * 3, 2, 2, q < lv ? base + 2 : k == NW_COLS - 1 ? base + 7 : base + 6);
    }
}

static void news_render(const deck_data_t *d)
{
    const news_t *nw = &d->news;
    memset(NWC.px, 0, NWC.w * NWC.h);
    lv_label_set_text(NW.msg, nw->n ? "" : nw->err[0] ? nw->err : "Lade Schlagzeilen …");
    int64_t now = time(NULL);
    double live = d->price_ok ? d->usd : -1;
    time_t tt = now;
    struct tm today, tm;
    localtime_r(&tt, &today);
    for (int r = 0; r < NW_ROWS; r++) {
        if (r >= nw->n) {
            lv_label_set_text(NW.meta[r], "");
            lv_label_set_text(NW.title[r], "");
            lv_label_set_text(NW.chg[r], "");
            continue;
        }
        const news_item_t *it = &nw->item[r];
        // Alter in Blöcken · Uhrzeit (heute) bzw. Datum · Quelle
        char age[40] = "", when[16] = "", src[32], b[160];
        int bl = net_time_valid() ? blocks_since(d, it->ts) : -1;
        if (bl == 0) snprintf(age, sizeof(age), "#%s NEU#", s_acc_hex);
        else if (bl == 1) strlcpy(age, "VOR 1 BLOCK", sizeof(age));
        else if (bl > 1) {
            char n[16];
            fmt_de(n, sizeof(n), bl, 0);
            snprintf(age, sizeof(age), "VOR %s BLÖCKEN", n);
        }
        if (it->ts) {
            tt = it->ts;
            localtime_r(&tt, &tm);
            strftime(when, sizeof(when), tm.tm_yday == today.tm_yday && tm.tm_year == today.tm_year ? "%H:%M" : "%d.%m.", &tm);
        }
        int i = 0;
        for (; it->source[i] && i < (int)sizeof(src) - 1; i++) src[i] = toupper((unsigned char)it->source[i]);
        src[i] = 0;
        snprintf(b, sizeof(b), "%s%s%s%s%s", age, age[0] && when[0] ? " · " : "", when, src[0] && (age[0] || when[0]) ? " · " : "", src);
        lv_label_set_text(NW.meta[r], b);
        lv_label_set_text(NW.title[r], it->title);
        // Kurs seit der Meldung
        double p0 = it->ts && live > 0 ? px_at(d, it->ts, now, live) : -1;
        if (p0 > 0) {
            double pct = (live / p0 - 1) * 100;
            if (fabs(pct) < 0.005) strlcpy(b, "0,00 %", sizeof(b)); // kein „–0,00 %“
            else fmt_change(b, sizeof(b), pct);
            lv_label_set_text(NW.chg[r], b);
            lv_obj_set_style_text_color(NW.chg[r], pct >= 0.005 ? C_UP : pct <= -0.005 ? C_FALL : C_TEXT2, 0);
            nw_spark(r, d, it->ts, now, live, pct >= 0 ? 1 : -1);
        } else {
            lv_label_set_text(NW.chg[r], "–");
            lv_obj_set_style_text_color(NW.chg[r], C_TEXT3, 0);
        }
    }
    lv_obj_invalidate(NWC.cv);
}

// Palette der Mini-Kurven: Rosa für gefallen, Grün für gestiegen (nicht die Akzentfarbe)
static void nw_palette(void)
{
    for (int i = 0; i < 8; i++) {
        uint8_t a = 40 + i * 215 / 7;
        lv_canvas_set_palette(NWC.cv, NW_PINK0 + i, lv_color_mix(C_FALL, C_BG, a));
        lv_canvas_set_palette(NWC.cv, NW_GREEN0 + i, lv_color_mix(C_UP, C_BG, a));
    }
}

static void build_news(lv_obj_t *t)
{
    NW.tile = t;
    cap(t, W, "BITCOIN NEWS", 'l', MX, 30);
    lv_obj_set_style_text_color(cap(t, W, "KURS SEIT MELDUNG", 'r', W - MX, 30), C_TEXT3, 0);
    canvas8_create(&NWC, t, NW_CX, NW_Y0, W - MX - NW_CX, NW_ROWS * NW_RH);
    nw_palette();
    for (int r = 0; r < NW_ROWS; r++) {
        int top = NW_Y0 + r * NW_RH;
        NW.meta[r] = cap(t, W, "", 'l', MX, top + 15);
        lv_obj_set_style_text_color(NW.meta[r], C_TEXT3, 0);
        lv_label_set_recolor(NW.meta[r], true);
        lv_label_set_long_mode(NW.meta[r], LV_LABEL_LONG_CLIP);
        lv_obj_set_width(NW.meta[r], W - 2 * MX);
        NW.title[r] = txt(t, W, &font_g20, C_TEXT, "", 'l', MX, top + 39);
        lv_obj_set_style_text_line_space(NW.title[r], -3, 0);
        lv_label_set_long_mode(NW.title[r], LV_LABEL_LONG_DOT);
        lv_obj_set_size(NW.title[r], NW_TW, 2 * font_g20.line_height - 3);
        NW.chg[r] = txt(t, W, &font_g20, C_TEXT3, "", 'l', MX, top + 92);
    }
    NW.msg = txt(t, W, &font_m14, C_TEXT2, "Lade Schlagzeilen …", 'c', W / 2, 240);
}

static uint32_t v_news, v_news_px;
static void update_news(deck_data_t *d)
{
    static int64_t t_render;
    int64_t ms = esp_timer_get_time() / 1000;
    bool vis = s_card[s_cur] == NW.tile || (s_nb >= 0 && s_card[s_nb] == NW.tile);
    if (d->news.ver != v_news || d->px_ver != v_news_px || (vis && ms - t_render > 30000)) {
        news_render(d); // neue Daten oder alle 30 s: Alter und Kurs nachziehen
        t_render = ms;
    }
    v_news = d->news.ver;
    v_news_px = d->px_ver;
}

// ---- 7 Bitaxe
static void build_miner(lv_obj_t *t)
{
    HB.title = cap(t, W, "BITAXE", 'l', MX, 30);
    HB.status = txt(t, W, &font_m14, C_TEXT2, "", 'l', MX + 14, 54); // zweite Zeile: Punkt und Adresse
    HB.dot = rect(t, MX, 44, 7, 7, C_PINK);
    lv_obj_set_style_radius(HB.dot, LV_RADIUS_CIRCLE, 0);
    breathe(HB.dot);
    HB.hash = tight(txt(t, W, &font_g96, C_TEXT, "–", 'l', MX - 5, 142), 4);
    HB.unit = txt(t, W, &font_m20, C_TEXT2, "TH/s", 'l', 0, 142);
    cell_row(t, HB.cells, 162, 22, 25);
    s_rv_cells[10] = HB.cells;
    HB.legend = txt(t, W, &font_m12, C_TEXT2, "", 'l', MX, 306);
    lv_label_set_recolor(HB.legend, true);
    lv_label_set_long_mode(HB.legend, LV_LABEL_LONG_WRAP);
    lv_obj_set_width(HB.legend, W - 2 * MX);
    lv_obj_set_style_text_line_space(HB.legend, 4, 0);
    static const char *tn[3] = {"ASIC", "VR-TEMP.", "LÜFTER"};
    for (int i = 0; i < 3; i++) {
        int w = (W - 2 * MX - 10) / 3;
        lv_obj_t *p = panel(t, MX + i * (w + 5), 352, w, 96);
        cap(p, w, tn[i], 'l', 12, 26);
        HB.val[i] = tight(txt(p, w, &font_g36, C_TEXT, "–", 'l', 10, 66), 1);
        txt(p, w, &font_m14, C_TEXT2, i == 2 ? "%" : "°C", 'l', 12, 86);
    }
}

// ---- 10 Mining-Kosten: aktueller Verbrauch, hochgerechnete Kosten, gezählte kWh
static struct {
    lv_obj_t *status, *dot, *watt, *unit, *price, *ticket, *cost[3], *kwh[3], *e_title[2], *e_val[2], *e_cost[2];
    double power, btc;       // Leistung (W), Kurs in Euro (Strom wird in Euro bezahlt)
    double e_wh, e_day_wh;   // gezählter Verbrauch gesamt / heute
    int64_t since;
    bool have;
} KS;

static void cost_render(void)
{
    char b[64], n[24];
    double ct = g_settings.kwh_price * 100.0;
    fmt_de(n, sizeof(n), ct, fabs(ct - round(ct)) < 0.05 ? 0 : 1);
    snprintf(b, sizeof(b), "%s ct/kWh", n);
    lv_label_set_text(KS.price, b);
    if (!KS.have) return;
    double p = KS.power > 0 ? KS.power : 0;
    fmt_de(n, sizeof(n), p, 1);
    lv_label_set_text(KS.watt, n);
    lv_obj_update_layout(KS.watt);
    lv_obj_set_x(KS.unit, lv_obj_get_x(KS.watt) + lv_obj_get_width(KS.watt) + 10);
    // Hochrechnung aus der aktuellen Leistung
    static const double days[3] = {1, 365.0 / 12, 365};
    double kwh_day = p * 24 / 1000;
    for (int i = 0; i < 3; i++) {
        double kwh = kwh_day * days[i], cost = kwh * g_settings.kwh_price;
        fmt_de(n, sizeof(n), cost, cost >= 100 ? 0 : 2);
        lv_label_set_text(KS.cost[i], n);
        fmt_de(n, sizeof(n), kwh, kwh >= 100 ? 0 : kwh >= 10 ? 1 : 2);
        snprintf(b, sizeof(b), "%s kWh", n);
        lv_label_set_text(KS.kwh[i], b);
    }
    // Kosten eines Tages in sats: der Preis des Lotterieloses
    if (KS.btc > 0) {
        fmt_de(n, sizeof(n), kwh_day * g_settings.kwh_price / KS.btc * 1e8, 0);
        snprintf(b, sizeof(b), "ca. #%s %s sat# pro Tag", s_acc_hex, n);
    } else snprintf(b, sizeof(b), "ca. – sat pro Tag");
    lv_label_set_text(KS.ticket, b);
    // gezählter Verbrauch
    double wh[2] = {KS.e_day_wh, KS.e_wh};
    for (int i = 0; i < 2; i++) {
        double kwh = wh[i] / 1000;
        fmt_de(n, sizeof(n), kwh, kwh >= 100 ? 0 : kwh >= 10 ? 1 : 2);
        snprintf(b, sizeof(b), "%s kWh", n);
        lv_label_set_text(KS.e_val[i], b);
        fmt_de(n, sizeof(n), kwh * g_settings.kwh_price, 2);
        snprintf(b, sizeof(b), "%s €", n);
        lv_label_set_text(KS.e_cost[i], b);
    }
    if (KS.since > 0) {
        time_t ts = (time_t)KS.since;
        struct tm tm;
        localtime_r(&ts, &tm);
        strftime(n, sizeof(n), "%d.%m.%y", &tm);
        snprintf(b, sizeof(b), "GESAMT SEIT %s", n);
    } else snprintf(b, sizeof(b), "GESAMT");
    lv_label_set_text(KS.e_title[1], b);
}

static void build_cost(lv_obj_t *t)
{
    cap(t, W, "MINING-KOSTEN", 'l', MX, 30);
    KS.status = txt(t, W, &font_m14, C_TEXT2, "", 'l', MX + 14, 54); // zweite Zeile: Punkt und Adresse
    KS.dot = rect(t, MX, 44, 7, 7, C_PINK);
    lv_obj_set_style_radius(KS.dot, LV_RADIUS_CIRCLE, 0);
    breathe(KS.dot);
    KS.watt = tight(txt(t, W, &font_g96, C_TEXT, "–", 'l', MX - 5, 138), 4);
    KS.unit = txt(t, W, &font_m20, C_TEXT2, "W", 'l', 0, 138);
    // Strompreis (einstellbar auf der Browser-Seite) und das Lotterielos
    cap(t, W, "STROMPREIS", 'l', MX, 180);
    KS.price = tight(txt(t, W, &font_g26, C_TEXT, "", 'r', W - MX, 182), 1);
    KS.ticket = txt(t, W, &font_m14, C_TEXT2, "", 'l', MX, 204);
    lv_label_set_recolor(KS.ticket, true);
    static const char *tn[3] = {"PRO TAG", "PRO MONAT", "PRO JAHR"};
    int w = W - 2 * MX;
    for (int i = 0; i < 3; i++) { // je Zeile: Zeitraum und kWh links, Kosten rechts
        lv_obj_t *p = panel(t, MX, 216 + i * 52, w, 48);
        cap(p, w, tn[i], 'l', 14, 20);
        KS.kwh[i] = txt(p, w, &font_m12, C_TEXT3, "", 'l', 14, 38);
        KS.cost[i] = tight(txt(p, w, &font_g36, C_TEXT, "–", 'r', w - 30, 38), 1);
        txt(p, w, &font_m14, C_TEXT2, "€", 'r', w - 12, 38);
    }
    for (int i = 0; i < 2; i++) { // gezählter Verbrauch: Bezeichnung und kWh links, Kosten rechts
        lv_obj_t *p = panel(t, MX, 374 + i * 52, w, 48);
        KS.e_title[i] = cap(p, w, i ? "GESAMT" : "VERBRAUCHT HEUTE", 'l', 14, 20);
        KS.e_val[i] = txt(p, w, &font_m12, C_TEXT3, "", 'l', 14, 38);
        KS.e_cost[i] = tight(txt(p, w, &font_g26, C_TEXT, "–", 'r', w - 12, 36), 1);
    }
    cost_render();
}

// ---- 5 Halving: Sand über den ganzen Bildschirm. Jede Zelle steht für rund 88 Blöcke der Epoche
// (210.000 Blöcke); unten liegen die schon geschürften, der freie Raum darüber sind die restlichen.
// Körner rieseln herab, bei jedem neuen Block fällt ein pinkes.
#define HG_CELL 8
#define HG_COLS (W / HG_CELL)
#define HG_ROWS (H / HG_CELL)
#define HG_GRAINS 4
#define HG_FREE 28                       // obere Reihen bleiben frei (Überschrift, Zahl, Datum)
#define HG_TOP (HG_FREE * HG_CELL)       // dort beginnt der Raum für den Sand; Körner fallen erst ab hier
static canvas8_t HGC;
static struct {
    lv_obj_t *head, *num, *sub, *reward, *pct, *grain[HG_GRAINS], *drop;
    uint8_t colh[HG_COLS];               // Sandhöhe je Spalte (Zellen)
    int pink_col, drop_col;              // neuestes Korn / Ziel des fallenden pinken Korns
    uint32_t h;
} HG;

static void hg_y(void *o, int32_t v) { lv_obj_set_y(o, v); }
static int hg_surface(int col) { return H - (HG.colh[col] + 1) * HG_CELL; } // y der Zelle über dem Sand

// Zellen hinter einer Beschriftung bleiben leer – ausgespart im Raster statt schwarzer Kästen
static bool hg_masked(int q, int r)
{
    lv_obj_t *ls[5] = {HG.head, HG.reward, HG.num, HG.sub, HG.pct};
    int x = q * HG_CELL, y = r * HG_CELL;
    for (int i = 0; i < 5; i++) {
        if (!lv_label_get_text(ls[i])[0]) continue;
        int lx = lv_obj_get_x(ls[i]) - 5, ly = lv_obj_get_y(ls[i]) - 3;
        int lw = lv_obj_get_width(ls[i]) + 10, lh = lv_obj_get_height(ls[i]) + 4;
        if (x + HG_CELL > lx && x < lx + lw && y + HG_CELL > ly && y < ly + lh) return true;
    }
    return false;
}

static void hg_draw(void)
{
    canvas8_t *c = &HGC;
    memset(c->px, 0, c->w * c->h);
    lv_obj_update_layout(lv_obj_get_parent(HG.num));
    for (int q = 0; q < HG_COLS; q++)
        for (int r = 0; r < HG_ROWS; r++) {
            int fb = HG_ROWS - 1 - r; // von unten gezählt
            uint32_t hh = hash2(q + 300, r);
            uint8_t cl;
            if (hg_masked(q, r)) cl = (hh % 7) == 0 ? 0x0C : 0x05;
            else if (fb == HG.colh[q] - 1 && q == HG.pink_col) cl = PX_PINK; // neuestes Korn
            else if (fb < HG.colh[q]) cl = g8(0x1C + (int)(0x2A * (float)fb / HG_ROWS) + (int)(hh % 0x14)); // Sand
            else cl = (hh % 7) == 0 ? 0x10 : 0x08; // freier Raum
            fill8(c, q * HG_CELL, r * HG_CELL, HG_CELL - 1, HG_CELL - 1, cl);
        }
    lv_obj_invalidate(c->cv);
}

// Sandhöhen aus dem Fortschritt der Epoche: volle Reihen, die oberste von links nach rechts gefüllt –
// eine gerade Kante mit einer Stufe; das neueste Korn liegt an der Stufe
static void hg_heights(uint32_t height)
{
    int total = HG_COLS * (HG_ROWS - HG_FREE), fill = (int)((double)total * (height % 210000) / 210000 + 0.5);
    int full = fill / HG_COLS, rem = fill % HG_COLS;
    for (int q = 0; q < HG_COLS; q++) HG.colh[q] = full + (q < rem ? 1 : 0);
    HG.pink_col = rem > 0 ? rem - 1 : HG_COLS - 1;
    HG.drop_col = rem < HG_COLS ? rem : 0; // hier landet das nächste Korn
}

static void hg_grain_go(lv_obj_t *g, int delay);
static void hg_grain_ready(lv_anim_t *a) { hg_grain_go(a->var, rand() % 700); }

// ein Korn fällt in einer zufälligen Spalte bis auf den Sand, danach das nächste
static void hg_grain_go(lv_obj_t *g, int delay)
{
    int q = rand() % HG_COLS, y1 = hg_surface(q);
    if (y1 < 0) y1 = 0;
    if (y1 < HG_TOP) y1 = HG_TOP;
    lv_obj_set_pos(g, q * HG_CELL, HG_TOP - HG_CELL);
    lv_anim_t a;
    lv_anim_init(&a);
    lv_anim_set_var(&a, g);
    lv_anim_set_exec_cb(&a, hg_y);
    lv_anim_set_values(&a, HG_TOP - HG_CELL, y1);
    lv_anim_set_time(&a, 400 + (y1 - HG_TOP) * 4);
    lv_anim_set_delay(&a, delay);
    lv_anim_set_path_cb(&a, lv_anim_path_ease_in); // schneller werdend
    lv_anim_set_ready_cb(&a, hg_grain_ready);
    lv_anim_start(&a);
}

static void hg_drop_ready(lv_anim_t *a)
{
    lv_obj_add_flag(HG.drop, LV_OBJ_FLAG_HIDDEN);
    hg_draw();
}

// neuer Block: ein pinkes Korn fällt und bleibt als neuestes oben auf dem Sand liegen
static void hg_drop(void)
{
    int q = HG.drop_col;
    lv_obj_set_pos(HG.drop, q * HG_CELL, HG_TOP - HG_CELL);
    lv_obj_clear_flag(HG.drop, LV_OBJ_FLAG_HIDDEN);
    lv_anim_t a;
    lv_anim_init(&a);
    lv_anim_set_var(&a, HG.drop);
    lv_anim_set_exec_cb(&a, hg_y);
    lv_anim_set_values(&a, HG_TOP - HG_CELL, hg_surface(q) > HG_TOP ? hg_surface(q) : HG_TOP);
    lv_anim_set_time(&a, 1300);
    lv_anim_set_path_cb(&a, lv_anim_path_ease_in);
    lv_anim_set_ready_cb(&a, hg_drop_ready);
    lv_anim_start(&a);
}

static void build_halving(lv_obj_t *t)
{
    canvas8_create(&HGC, t, 0, 0, W, H);
    for (int i = 0; i < HG_GRAINS; i++) {
        HG.grain[i] = rect(t, 0, -HG_CELL, HG_CELL - 1, HG_CELL - 1, gray(0xA8));
        lv_obj_clear_flag(HG.grain[i], LV_OBJ_FLAG_CLICKABLE); // Tippen geht an die Karte
    }
    HG.drop = rect(t, 0, -HG_CELL, HG_CELL - 1, HG_CELL - 1, C_PINK);
    lv_obj_clear_flag(HG.drop, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_flag(HG.drop, LV_OBJ_FLAG_HIDDEN);
    HG.head = cap(t, W, "BLÖCKE BIS ZUM HALVING", 'l', MX, 30);
    HG.num = tight(txt(t, W, &font_g72, C_TEXT, "–", 'l', MX - 4, 112), 3);
    HG.sub = txt(t, W, &font_m14, C_TEXT2, "", 'l', MX, 142);
    lv_label_set_long_mode(HG.sub, LV_LABEL_LONG_WRAP); // zwei Zeilen: Zielblock, Datum und Tage
    lv_obj_set_width(HG.sub, W - 2 * MX);
    lv_obj_set_style_text_line_space(HG.sub, 4, 0);
    HG.reward = txt(t, W, &font_m14, C_TEXT2, "", 'l', MX, 194);
    HG.pct = txt(t, W, &font_m14, C_PINK, "", 'r', W - MX, 466);
    for (int i = 0; i < HG_GRAINS; i++) hg_grain_go(HG.grain[i], i * 450);
}

static void update_halving(deck_data_t *d)
{
    if (!d->net_ok || !d->height || d->height == HG.h) return;
    HG.h = d->height;
    uint32_t h = d->height, next = (h / 210000 + 1) * 210000, left = next - h;
    char b[96], n[24], n2[24], when[32] = "";
    snprintf(b, sizeof(b), "BLÖCKE BIS ZUM HALVING #%u", (unsigned)(next / 210000));
    lv_label_set_text(HG.head, b);
    fmt_de(n, sizeof(n), left, 0);
    lv_label_set_text(HG.num, n);
    double bt = d->block_time_ms > 60000 ? d->block_time_ms / 1000.0 : 600; // Sekunden je Block
    double secs = left * bt;
    if (net_time_valid()) {
        static const char *mon[12] = {"Januar", "Februar", "März", "April", "Mai", "Juni", "Juli", "August", "September", "Oktober", "November", "Dezember"};
        time_t t = time(NULL) + (time_t)secs;
        struct tm tm;
        localtime_r(&t, &tm);
        snprintf(when, sizeof(when), "ca. %s %d · ", mon[tm.tm_mon], tm.tm_year + 1900);
    }
    fmt_de(n, sizeof(n), next, 0);
    fmt_de(n2, sizeof(n2), secs / 86400, 0);
    snprintf(b, sizeof(b), "bis Block %s\n%sin %s Tagen", n, when, n2);
    lv_label_set_text(HG.sub, b);
    double sub = 50.0 / pow(2, h / 210000);
    fmt_de(n, sizeof(n), sub, 4);
    fmt_de(n2, sizeof(n2), sub / 2, 4);
    snprintf(b, sizeof(b), "%s → %s BTC", n, n2);
    lv_label_set_text(HG.reward, b);
    fmt_de(n, sizeof(n), 100.0 * (h % 210000) / 210000, 1);
    snprintf(b, sizeof(b), "%s %% der Epoche geschürft", n);
    lv_label_set_text(HG.pct, b);
    hg_heights(h);
    // Beschriftungen so legen, dass die Kante des Sands frei bleibt
    int asc14 = font_m14.line_height - font_m14.base_line;
    int full = HG.colh[HG_COLS - 1], top_full = H - full * HG_CELL;   // Oberkante der vollen Reihen
    int top_part = H - HG.colh[0] * HG_CELL;                          // Oberkante der angefangenen Reihe
    lv_obj_align(HG.sub, LV_ALIGN_TOP_LEFT, MX, 146 - asc14);         // zwei Zeilen unter der großen Zahl
    int pct_base = top_part - 12;                                     // knapp über der Kante des Sands …
    if (pct_base < HG_TOP + 20) pct_base = top_full + 26;            // … fast voll: in den Sand
    lv_obj_align(HG.pct, LV_ALIGN_TOP_RIGHT, -MX, pct_base - asc14);
    hg_draw();
}

// ---- 11 Share-Lotterie: jeder gefundene Hash fällt als Punkt in ein Histogramm (log. Skala).
// Links häufige kleine Shares, rechts seltene große, ganz rechts in Pink: der Block.
#define LT_X MX
#define LT_Y 196
#define LT_W 280
#define LT_H 196
#define LT_LMIN 2.0 // 10^2
static canvas_t LC;
static struct {
    lv_obj_t *tile, *status, *dot, *last, *best, *rate, *net, *foot, *axis[5], *drop;
    uint32_t ver;
    double lmax;
} L;

static int lot_col(double lg)
{
    int cols = LT_W / DOT;
    int c = (int)((lg - LT_LMIN) / (L.lmax - LT_LMIN) * (cols - 1) + 0.5);
    return c < 0 ? 0 : c >= cols ? cols - 1 : c;
}

static void lottery_draw(const share_stats_t *st)
{
    canvas_t *c = &LC;
    int cols = LT_W / DOT, rows = LT_H / DOT;
    static uint32_t colcnt[LT_W / DOT];
    memset(colcnt, 0, sizeof(colcnt));
    uint32_t mx = 1;
    for (int b = 0; b < SH_BUCKETS; b++) {
        if (!st->hist[b]) continue;
        int col = lot_col(shares_bucket_log(b));
        colcnt[col] += st->hist[b];
        if (colcnt[col] > mx) mx = colcnt[col];
    }
    int best_col = st->best > 0 ? lot_col(log10(st->best)) : -1;
    int last_col = st->last > 0 ? lot_col(log10(st->last)) : -1;
    float lmx = log10f(mx + 1.0f);
    lv_canvas_fill_bg(c->cv, C_BG, LV_OPA_COVER);
    for (int col = 0; col < cols; col++) {
        int h = colcnt[col] ? 1 + (int)(log10f(colcnt[col] + 1.0f) / lmx * (rows - 2) + 0.5f) : 0;
        for (int r = 0; r < rows; r++) {
            int fb = rows - 1 - r, x = col * DOT + 1, y = r * DOT + 1;
            if (fb < h) {
                lv_color_t cl = fb == h - 1 ? (col == best_col ? C_PINK : col == last_col ? C_TEXT : gray(0x9A)) : gray(0x3A - fb * 0x18 / rows);
                fill_box(c, x, y, 2, 2, cl);
            } else if (fb == 0) {
                fill_box(c, x, y, 2, 2, gray(0x1C)); // Grundlinie
            }
        }
    }
    // Abstand vom besten Share bis zum Block: gepunktete pinke Linie; Block-Marke ganz rechts
    if (best_col >= 0)
        for (int col = best_col + 2; col < cols - 1; col += 2) fill_box(c, col * DOT + 1, (rows - 1) * DOT + 1, 2, 2, C_PINK_DIM);
    for (int r = 0; r < rows; r += 2) fill_box(c, (cols - 1) * DOT + 1, r * DOT + 1, 2, 2, C_PINK);
    lv_obj_invalidate(c->cv);
}

static void drop_exec(void *var, int32_t v) { lv_obj_set_y(var, v); }
static void drop_ready(lv_anim_t *a)
{
    lv_obj_add_flag(L.drop, LV_OBJ_FLAG_HIDDEN);
    shares_lock();
    lottery_draw(shares_get());
    shares_unlock();
}

static void build_lottery(lv_obj_t *t)
{
    L.tile = t;
    L.lmax = 14;
    cap(t, W, "SHARE-LOTTERIE", 'l', MX, 30);
    L.status = txt(t, W, &font_m14, C_TEXT2, "", 'r', W - MX, 30);
    L.dot = rect(t, 0, 20, 7, 7, C_PINK);
    lv_obj_set_style_radius(L.dot, LV_RADIUS_CIRCLE, 0);
    breathe(L.dot);
    static const char *cn[3] = {"LETZTER HASH", "BESTER SEIT START", "PRO MINUTE"};
    lv_obj_t **vals[3] = {&L.last, &L.best, &L.rate};
    for (int i = 0; i < 3; i++) { // je Zeile: Bezeichnung links, Wert rechts
        cap(t, W, cn[i], 'l', MX, 78 + i * 46);
        *vals[i] = tight(txt(t, W, &font_g36, i == 1 ? C_PINK : C_TEXT, "–", 'r', W - MX, 82 + i * 46), 1);
    }
    canvas_create(&LC, t, LT_X, LT_Y, LT_W, LT_H);
    static const char *ax[5] = {"1K", "1M", "1G", "1T", "1P"};
    for (int i = 0; i < 5; i++) L.axis[i] = txt(t, W, &font_m12, C_TEXT3, ax[i], 'c', 0, LT_Y + LT_H + 16);
    L.net = txt(t, W, &font_m12, C_PINK, "", 'r', W - MX, LT_Y + LT_H + 16);
    L.foot = txt(t, W, &font_m12, C_TEXT2, "", 'l', MX, 438);
    lv_label_set_recolor(L.foot, true);
    lv_label_set_long_mode(L.foot, LV_LABEL_LONG_WRAP);
    lv_obj_set_width(L.foot, W - 2 * MX);
    lv_obj_set_style_text_line_space(L.foot, 4, 0);
    L.drop = rect(t, 0, 0, 4, 4, C_PINK);
    lv_obj_add_flag(L.drop, LV_OBJ_FLAG_HIDDEN);
}

static void lottery_axis(void)
{
    static const int ex[5] = {3, 6, 9, 12, 15};
    for (int i = 0; i < 5; i++) {
        if (LT_X + lot_col(ex[i]) * DOT > W - MX - 100) { lv_obj_add_flag(L.axis[i], LV_OBJ_FLAG_HIDDEN); continue; }
        lv_obj_clear_flag(L.axis[i], LV_OBJ_FLAG_HIDDEN);
        lv_obj_align(L.axis[i], LV_ALIGN_TOP_MID, LT_X + lot_col(ex[i]) * DOT + 1 - W / 2, LT_Y + LT_H + 16 - ascent(&font_m12));
    }
}

static void lottery_tick(lv_timer_t *t)
{
    double D = 0;
    data_lock();
    D = data_get()->difficulty;
    data_unlock();
    double lmax = D > 1e6 ? log10(D) : 14;
    if (fabs(lmax - L.lmax) > 0.01) { L.lmax = lmax; lottery_axis(); L.ver = 0; }

    shares_lock();
    share_stats_t *st = shares_get();
    if (st->ver == L.ver) { shares_unlock(); return; }
    bool newer = L.ver != 0;
    L.ver = st->ver;
    char b[96], n1[24], n2[24];
    lv_label_set_text(L.last, fmt_diff(n1, sizeof(n1), st->last));
    lv_label_set_text(L.best, fmt_diff(n1, sizeof(n1), st->best));
    fmt_de(n1, sizeof(n1), shares_per_min(st), 0);
    lv_label_set_text(L.rate, n1);
    lv_label_set_text(L.status, st->live ? "LIVE" : "SIMULIERT");
    lv_obj_set_style_bg_color(L.dot, st->live ? C_PINK : C_TEXT3, 0);
    lv_obj_update_layout(L.status);
    lv_obj_set_x(L.dot, lv_obj_get_x(L.status) - 14);
    fmt_diff(n1, sizeof(n1), D);
    snprintf(b, sizeof(b), "BLOCK %s", n1);
    lv_label_set_text(L.net, b);
    fmt_de(n1, sizeof(n1), st->total, 0);
    double ratio = st->best > 0 && D > 0 ? D / st->best : 0;
    if (ratio >= 1e9) { fmt_de(n2, sizeof(n2), ratio / 1e9, 1); strlcat(n2, " Mrd.", sizeof(n2)); }
    else if (ratio >= 1e6) { fmt_de(n2, sizeof(n2), ratio / 1e6, 1); strlcat(n2, " Mio.", sizeof(n2)); }
    else if (ratio > 0) fmt_de(n2, sizeof(n2), ratio, 0);
    else strcpy(n2, "–");
    snprintf(b, sizeof(b), "%s Hashes  ·  bis zum Block fehlt noch Faktor #%s %s#", n1, s_acc_hex, n2);
    lv_label_set_text(L.foot, b);
    bool visible = s_card[car_current()] == L.tile && s_nb < 0;
    double last = st->last;
    if (!visible || !newer || !lv_obj_has_flag(L.drop, LV_OBJ_FLAG_HIDDEN)) {
        lottery_draw(st);
        shares_unlock();
        return;
    }
    shares_unlock();
    // neuer Hash fällt als pinker Punkt in seine Säule
    int col = lot_col(log10(last > 1 ? last : 1));
    lv_obj_set_pos(L.drop, LT_X + col * DOT, LT_Y - 10);
    lv_obj_clear_flag(L.drop, LV_OBJ_FLAG_HIDDEN);
    lv_anim_t a;
    lv_anim_init(&a);
    lv_anim_set_var(&a, L.drop);
    lv_anim_set_exec_cb(&a, drop_exec);
    lv_anim_set_values(&a, LT_Y - 10, LT_Y + LT_H - 24);
    lv_anim_set_time(&a, 420);
    lv_anim_set_path_cb(&a, lv_anim_path_ease_in);
    lv_anim_set_ready_cb(&a, drop_ready);
    lv_anim_start(&a);
}

// ---- HashBoard: Karten „Verlauf“ (7 Tage Hashrate als Pixel-Mosaik) und „Chronik“ (beste Shares und letzte
// Ereignisse). Die Daten kommen aus der eigenen Datenbank (hashboard.c).
#define HV_ROWS 17
static struct {
    lv_obj_t *tile, *status, *dot, *avg, *unit, *sub, *day[7], *val[3], *msg;
    canvas_t mos;
} HV;
static struct {
    lv_obj_t *tile, *pct, *sub, *share[HB_TOP], *when[HB_TOP], *time[HB_EVENTS], *dot[HB_EVENTS], *ev[HB_EVENTS], *msg;
    canvas_t bar[HB_TOP];
} HC;
static uint32_t v_hb = UINT32_MAX;

static void build_history(lv_obj_t *t)
{
    HV.tile = t;
    cap(t, W, "HASHRATE · 7 TAGE", 'l', MX, 30);
    HV.status = txt(t, W, &font_m12, C_TEXT2, "", 'r', W - MX, 30);
    HV.dot = rect(t, 0, 21, 7, 7, C_TEXT3);
    lv_obj_set_style_radius(HV.dot, LV_RADIUS_CIRCLE, 0);
    breathe(HV.dot);
    HV.avg = tight(txt(t, W, &font_g96, C_TEXT, "–", 'l', MX - 5, 128), 4);
    HV.unit = txt(t, W, &font_m20, C_TEXT2, "TH/s", 'l', 0, 128);
    HV.sub = txt(t, W, &font_m14, C_TEXT2, "", 'l', MX, 160);
    canvas_create(&HV.mos, t, MX, 184, W - 2 * MX, HV_ROWS * MOS_CELL);
    for (int i = 0; i < 7; i++) HV.day[i] = txt(t, W, &font_m12, C_TEXT3, "", 'c', MX + 20 + i * 40, 340);
    static const char *tn[3] = {"DATEN", "STROM", "SHARES"}, *un[3] = {"%", "kWh", "in 7 Tagen"};
    int w = (W - 2 * MX - 10) / 3;
    for (int i = 0; i < 3; i++) {
        lv_obj_t *p = panel(t, MX + i * (w + 5), 360, w, 96);
        cap(p, w, tn[i], 'l', 10, 24);
        HV.val[i] = tight(txt(p, w, &font_g26, C_TEXT, "–", 'l', 10, 60), 1);
        txt(p, w, &font_m12, C_TEXT2, un[i], 'l', 10, 82);
    }
    HV.msg = txt(t, W, &font_m14, C_TEXT2, "", 'c', W / 2, 252);
    lv_obj_set_style_text_align(HV.msg, LV_TEXT_ALIGN_CENTER, 0);
}

static void build_chronicle(lv_obj_t *t)
{
    HC.tile = t;
    cap(t, W, "WIE NAH WARST DU DRAN?", 'l', MX, 30);
    HC.pct = tight(txt(t, W, &font_g72, C_PINK, "–", 'l', MX - 3, 98), 3);
    HC.sub = txt(t, W, &font_m14, C_TEXT2, "", 'l', MX, 126);
    for (int i = 0; i < HB_TOP; i++) {
        int y = 160 + i * 40;
        HC.share[i] = txt(t, W, &font_m16, i ? C_TEXT : C_PINK, "", 'l', MX, y);
        HC.when[i] = txt(t, W, &font_m12, C_TEXT3, "", 'r', W - MX, y);
        canvas_create(&HC.bar[i], t, MX, y + 9, W - 2 * MX, 7);
    }
    rect(t, MX, 276, W - 2 * MX, 1, C_LINE);
    cap(t, W, "CHRONIK", 'l', MX, 304);
    for (int i = 0; i < HB_EVENTS; i++) {
        int y = 334 + i * 30;
        HC.time[i] = txt(t, W, &font_m12, C_TEXT3, "", 'l', MX, y);
        HC.dot[i] = rect(t, MX + 51, y - 8, 7, 7, C_TEXT3);
        lv_obj_set_style_radius(HC.dot[i], 1, 0);
        lv_obj_add_flag(HC.dot[i], LV_OBJ_FLAG_HIDDEN);
        HC.ev[i] = txt(t, W, &font_m14, C_TEXT, "", 'l', MX + 68, y);
    }
    HC.msg = txt(t, W, &font_m14, C_TEXT2, "", 'l', MX, 336);
    lv_label_set_long_mode(HC.msg, LV_LABEL_LONG_WRAP);
    lv_obj_set_width(HC.msg, W - 2 * MX);
}

static void fmt_span(char *o, size_t l, uint32_t s)
{
    if (s >= 86400) snprintf(o, l, "%u T %u STD", (unsigned)(s / 86400), (unsigned)(s % 86400 / 3600));
    else if (s >= 3600) snprintf(o, l, "%u STD %u MIN", (unsigned)(s / 3600), (unsigned)(s % 3600 / 60));
    else snprintf(o, l, "%u MIN", (unsigned)(s / 60));
}

// Was fehlt noch, damit die Karten etwas zeigen können?
static const char *hb_hint(const hb_data_t *h)
{
    if (!hb_configured()) return "HashBoard-Link auf der\nBrowser-Seite eintragen";
    if (!hb_has_key()) return "Im HashBoard-Link fehlt\nder Schlüssel (/deck/…)";
    if (h->err[0]) return h->err;
    return "Noch keine Daten";
}

static void history_render(const hb_data_t *h)
{
    char b[64], n[24];
    bool have = h->ok && h->avg > 0;
    fmt_de(n, sizeof(n), h->avg, 2);
    lv_label_set_text(HV.avg, have ? n : "–");
    lv_obj_update_layout(HV.avg);
    lv_obj_set_x(HV.unit, lv_obj_get_x(HV.avg) + lv_obj_get_width(HV.avg) + 10);
    // Stunden auf Säulen verteilen; Stunden ohne Daten bleiben eine Lücke
    int cols = HV.mos.w / MOS_CELL;
    float v[64];
    double mn = 1e9, mx = 0;
    for (int c = 0; c < cols && c < 64; c++) {
        int a = c * HB_HOURS / cols, e = (c + 1) * HB_HOURS / cols, k = 0;
        float s = 0;
        for (int i = a; i < e; i++)
            if (h->h[i] > 0) { s += h->h[i]; k++; }
        v[c] = k ? s / k : 0;
        if (k) { mn = fmin(mn, v[c]); mx = fmax(mx, v[c]); }
    }
    if (mx > 0) { // ruhiger Verlauf: nicht jedes Zittern auf volle Höhe strecken
        double pad = fmax((mx - mn) * 0.6, mx * 0.06);
        mn = fmax(0, mn - pad);
    } else mn = 0;
    lv_canvas_fill_bg(HV.mos.cv, C_BG, LV_OPA_COVER);
    for (int c = 0; c < cols && c < 64; c++) {
        int hc = v[c] > 0 ? mos_cells(v[c], mn, mx, HV_ROWS) : 0;
        for (int r = 0; r < HV_ROWS; r++) {
            int fb = HV_ROWS - 1 - r;
            uint32_t q = hash2(c, r + 900);
            lv_color_t cl = fb < hc - 1    ? gray(0x1C + 0x2A * fb / HV_ROWS + (int)(q % 0x14))
                            : fb == hc - 1 ? (c == cols - 1 ? C_PINK : gray(0x8A + (int)(q % 0x20)))
                            : (q % 7) == 0 ? gray(0x10)
                                           : gray(0x08);
            fill_box(&HV.mos, c * MOS_CELL, r * MOS_CELL, MOS_CELL - 1, MOS_CELL - 1, cl);
        }
    }
    lv_obj_invalidate(HV.mos.cv);
    static const char *const WD[7] = {"SO", "MO", "DI", "MI", "DO", "FR", "SA"};
    for (int i = 0; i < 7; i++) {
        time_t t = (time_t)h->ts - (time_t)(6 - i) * 86400 - 43200; // Mitte des Tagesabschnitts
        struct tm tm;
        localtime_r(&t, &tm);
        lv_label_set_text(HV.day[i], have ? WD[tm.tm_wday] : "");
        lv_obj_set_style_text_color(HV.day[i], i == 6 ? C_TEXT2 : C_TEXT3, 0);
    }
    double lo = 1e9, hi = 0;
    for (int i = 0; i < HB_HOURS; i++)
        if (h->h[i] > 0) { lo = fmin(lo, h->h[i]); hi = fmax(hi, h->h[i]); }
    if (have) {
        char a[16], z[16];
        fmt_de(a, sizeof(a), hi, 2);
        fmt_de(z, sizeof(z), lo, 2);
        snprintf(b, sizeof(b), "Durchschnitt · H %s · T %s", a, z);
    } else b[0] = 0;
    lv_label_set_text(HV.sub, b);
    fmt_de(n, sizeof(n), h->cov * 100, 0);
    lv_label_set_text(HV.val[0], have ? n : "–");
    fmt_de(n, sizeof(n), h->kwh, 1);
    lv_label_set_text(HV.val[1], have ? n : "–");
    if (h->shares >= 10000) fmt_diff(n, sizeof(n), h->shares); // „10,6 K“: sonst zu breit
    else fmt_de(n, sizeof(n), h->shares, 0);
    lv_label_set_text(HV.val[2], have ? n : "–");
    lv_label_set_text(HV.msg, have ? "" : hb_hint(h));
}

static void chronicle_render(const hb_data_t *h, double net)
{
    char b[96], n[24];
    double best = h->top_n ? h->top[0].diff : 0, lnet = net > 1 ? log10(net) : 14;
    if (best > 0 && net > 0) {
        double p = best / net * 100;
        fmt_de(n, sizeof(n), p, p >= 10 ? 1 : p >= 1 ? 2 : p >= 0.001 ? 3 : 5);
        snprintf(b, sizeof(b), "%s%%", n);
        lv_label_set_text(HC.pct, b);
        double q = net / best;
        if (q < 1) snprintf(b, sizeof(b), "Das war ein Block!");
        else {
            if (q >= 1e6) { fmt_de(n, sizeof(n), q / 1e6, 1); strlcat(n, " Mio.", sizeof(n)); }
            else fmt_de(n, sizeof(n), q, 0);
            snprintf(b, sizeof(b), "Ein Block braucht das %s-Fache", n);
        }
        lv_label_set_text(HC.sub, b);
    } else {
        lv_label_set_text(HC.pct, "–");
        lv_label_set_text(HC.sub, "");
    }
    for (int i = 0; i < HB_TOP; i++) {
        bool on = i < h->top_n;
        canvas_t *c = &HC.bar[i];
        int cells = c->w / MOS_CELL, k = on && h->top[i].diff > 1 ? (int)(cells * fmin(1, log10(h->top[i].diff) / lnet) + 0.5) : 0;
        lv_canvas_fill_bg(c->cv, C_BG, LV_OPA_COVER);
        for (int x = 0; on && x < cells; x++)
            fill_box(c, x * MOS_CELL, 0, MOS_CELL - 1, MOS_CELL - 1,
                     x < k ? (i ? gray(0x50) : C_PINK_DIM) : x == cells - 1 ? C_PINK : C_LINE);
        if (k) fill_box(c, (k - 1) * MOS_CELL, 0, MOS_CELL - 1, MOS_CELL - 1, i ? C_TEXT : C_PINK);
        lv_obj_invalidate(c->cv);
        if (!on) {
            lv_label_set_text(HC.share[i], "");
            lv_label_set_text(HC.when[i], "");
            continue;
        }
        lv_label_set_text(HC.share[i], fmt_diff(n, sizeof(n), h->top[i].diff));
        if (h->top[i].ts) {
            time_t t = (time_t)h->top[i].ts;
            struct tm tm;
            localtime_r(&t, &tm);
            snprintf(b, sizeof(b), "%02d.%02d.%02d", tm.tm_mday, tm.tm_mon + 1, tm.tm_year % 100);
        } else strlcpy(b, "ALLZEIT", sizeof(b));
        lv_label_set_text(HC.when[i], b);
    }
    time_t now = time(NULL);
    struct tm tn;
    localtime_r(&now, &tn);
    for (int i = 0; i < HB_EVENTS; i++) {
        bool on = i < h->ev_n;
        if (on) lv_obj_clear_flag(HC.dot[i], LV_OBJ_FLAG_HIDDEN);
        else lv_obj_add_flag(HC.dot[i], LV_OBJ_FLAG_HIDDEN);
        if (!on) {
            lv_label_set_text(HC.time[i], "");
            lv_label_set_text(HC.ev[i], "");
            continue;
        }
        time_t t = (time_t)h->ev[i].ts;
        struct tm tm;
        localtime_r(&t, &tm);
        if (tm.tm_yday == tn.tm_yday && tm.tm_year == tn.tm_year) snprintf(b, sizeof(b), "%02d:%02d", tm.tm_hour, tm.tm_min);
        else snprintf(b, sizeof(b), "%02d.%02d.", tm.tm_mday, tm.tm_mon + 1);
        lv_label_set_text(HC.time[i], b);
        lv_color_t col = C_TEXT2;
        switch (h->ev[i].kind) {
        case HB_BITAXE_RESTART: strlcpy(b, "Bitaxe neu gestartet", sizeof(b)); break;
        case HB_DECK_RESTART: strlcpy(b, "Deck neu gestartet", sizeof(b)); break;
        case HB_OUTAGE: fmt_span(n, sizeof(n), h->ev[i].secs); snprintf(b, sizeof(b), "Ausfall %s", n); col = C_DOWN; break;
        case HB_HASH_LOST: strlcpy(b, "Miner ohne Hashrate", sizeof(b)); col = C_DOWN; break;
        case HB_HASH_BACK: strlcpy(b, "Miner läuft wieder", sizeof(b)); col = C_UP; break;
        case HB_SESSION_BEST: snprintf(b, sizeof(b), "Session-Best %s", fmt_diff(n, sizeof(n), h->ev[i].diff)); col = C_PINK_DIM; break;
        case HB_ALLTIME_BEST: snprintf(b, sizeof(b), "Allzeit-Best %s", fmt_diff(n, sizeof(n), h->ev[i].diff)); col = C_PINK; break;
        case HB_ERROR: strlcpy(b, "Verbindungsfehler", sizeof(b)); col = C_TEXT3; break;
        default: strlcpy(b, "Ereignis", sizeof(b)); break;
        }
        lv_label_set_text(HC.ev[i], b);
        lv_obj_set_style_bg_color(HC.dot[i], col, 0);
    }
    lv_label_set_text(HC.msg, h->ok ? (h->ev_n ? "" : "Noch nichts aufgezeichnet") : hb_hint(h));
}

static void update_hashboard(deck_data_t *d)
{
    static double net;
    static uint8_t last_st = 0xFF;
    hb_lock();
    const hb_data_t *h = hb_get();
    // Zustand der Übertragung: live, Miner aus, keine Verbindung, nicht eingerichtet
    bool fresh = h->sent_ms && esp_timer_get_time() / 1000 - h->sent_ms < 70000;
    uint8_t st = !hb_configured() ? 0 : fresh ? (h->miner_off ? 1 : 2) : 3;
    if (h->ver != v_hb || fabs(net - d->difficulty) > d->difficulty * 0.001 || st != last_st) {
        v_hb = h->ver;
        last_st = st;
        net = d->difficulty;
        static const char *const ST[4] = {"AUS", "MINER AUS", "LIVE", "WARTET"};
        lv_label_set_text(HV.status, ST[st]);
        lv_obj_set_style_bg_color(HV.dot, st == 2 ? C_PINK : st == 1 ? C_DOWN : C_TEXT3, 0);
        lv_obj_update_layout(HV.status);
        lv_obj_set_x(HV.dot, lv_obj_get_x(HV.status) - 14);
        history_render(h);
        chronicle_render(h, net);
    }
    hb_unlock();
}

// ------------------------------------------------------------------ Aktualisieren

static uint32_t v_price, v_chart, v_net, v_miner, v_cost, v_cost_p;
static void check_price_alarm(double px);
static void toast_show(const char *title, const char *msg, int ms);
static void block_anim_show(uint32_t old_h, uint32_t new_h, const char *pool, uint32_t tx, double reward, int64_t ts);
static void block_card_set(uint32_t h, const char *pool, uint32_t tx, double reward, int64_t ts);
static void block_card_age(void);

static void set_change(lv_obj_t *l, double pct, const char *suffix)
{
    char b[40], n[24];
    fmt_change(n, sizeof(n), pct);
    snprintf(b, sizeof(b), "%s%s", n, suffix);
    lv_label_set_text(l, b);
    lv_obj_set_style_text_color(l, pct >= 0 ? C_UP : C_DOWN, 0);
}

// Runde Tausendermarke nach oben geknackt: Feuerwerk und kurze Zeile oben. Gefeiert wird jede Marke einmal;
// erst wenn der Kurs gut 1.500 darunter fällt, gilt sie wieder als neu.
static bool overlay_open(void);
static bool night_window(void);
static lv_obj_t *s_rg, *s_rg_lbl;
static int64_t s_rg_until;
static void pill_show(lv_obj_t *p, lv_obj_t *lbl, const char *text, int cx, int y);
static void price_milestone(double px)
{
    static long mark = -1;
    static int cur = -1;
    if (px <= 0) return;
    long k = (long)(px / 1000);
    if (cur != g_settings.currency) { cur = g_settings.currency; mark = k; return; }
    if (k > mark) {
        mark = k;
        if (s_booting || overlay_open() || (lv_disp_get_inactive_time(NULL) > 30000 && night_window())) return;
        char n[24], b[48];
        fmt_de(n, sizeof(n), k * 1000.0, 0);
        snprintf(b, sizeof(b), "KURS ÜBER %s %s", n, cur_sym());
        lv_obj_add_flag(s_seg_box, LV_OBJ_FLAG_HIDDEN);
        pill_show(s_rg, s_rg_lbl, b, W / 2, -3);
        lv_obj_fade_in(s_rg, 250, 0);
        s_rg_until = esp_timer_get_time() / 1000 + 6000;
        fireworks();
    } else if (px < (mark - 1) * 1000.0 - 500) mark = k;
}

static void update_price(deck_data_t *d)
{
    if (!d->price_ok || d->price_ver == v_price) return;
    v_price = d->price_ver;
    char b[48], n[24];
    double px = g_settings.currency ? d->eur : d->usd, pchg = g_settings.currency ? d->chg24_eur : d->chg24;
    fit_big(A.px.lbl, px, MX - 5, 146);
    fit_big(B.usd.lbl, d->usd, MX - 5, 138);
    fit_big(B.eur.lbl, d->eur, MX - 5, 338);
    tween_flash(&A.px, px);
    tween_flash(&B.usd, d->usd);
    tween_flash(&B.eur, d->eur);
    tween_flash(&C.px, px);
    snprintf(b, sizeof(b), "BTC / %s", settings_cur());
    lv_label_set_text(A.cur, b);
    lv_label_set_text(C.cur, b);
    set_change(A.chg, pchg, "  24H");
    fmt_de(n, sizeof(n), g_settings.currency ? d->usd : d->eur, 0);
    snprintf(b, sizeof(b), "%s %s", n, g_settings.currency ? "USD" : "EUR");
    lv_label_set_text(A.alt, b);
    set_change(B.chg_usd, d->chg24, "");
    set_change(B.chg_eur, d->chg24_eur, "");
    if (px > 0) {
        fmt_de(b, sizeof(b), 1e8 / px, 0);
        lv_label_set_text(E.sats, b);
    }
    for (int i = 0; i < 2; i++) {
        double p2 = i ? d->eur : d->usd;
        if (p2 <= 0) continue;
        fmt_de(b, sizeof(b), 1e8 / p2, 0);
        lv_label_set_text(B.sats[i], b);
    }
    snprintf(b, sizeof(b), "SATS / 1 %s", settings_cur());
    lv_label_set_text(E.sats_t, b);
    check_price_alarm(px);
    price_milestone(px);
}

static void update_chart(deck_data_t *d)
{
    if (d->chart_ver == v_chart) return;
    v_chart = d->chart_ver;
    if (!d->chart_ok || d->chart_n < 2) {
        lv_label_set_text(C.msg, "PREISDATEN NICHT VERFÜGBAR");
        lv_obj_clear_flag(C.msg, LV_OBJ_FLAG_HIDDEN);
        return;
    }
    lv_obj_add_flag(C.msg, LV_OBJ_FLAG_HIDDEN);
    char b[48], n[24];
    double chg = (d->chart_last - d->chart_first) / d->chart_first * 100;
    set_change(C.chg, chg, "");
    snprintf(b, sizeof(b), "BTC / %s", settings_cur()); // Zeitraum steht im Knopf daneben
    lv_label_set_text(C.cur, b);
    lv_label_set_text(C.range_lbl, RANGE_NAMES[d->chart_range]);
    double pad = (d->chart_max - d->chart_min) * 0.12;
    memcpy(K.v, d->chart, sizeof(float) * d->chart_n);
    K.n = d->chart_n;
    K.mn = d->chart_min - pad;
    K.mx = d->chart_max + pad;
    K.t0 = d->chart_t0;
    K.t1 = d->chart_t1;
#ifdef CONFIG_DECK_PERF_LOG
    int64_t t_draw = esp_timer_get_time();
#endif
    chart_draw();
    mosaic_draw(K.v, K.n, d->chart_min, d->chart_max);
#ifdef CONFIG_DECK_PERF_LOG
    printf("BENCH Chart gezeichnet in %d ms\n", (int)((esp_timer_get_time() - t_draw) / 1000));
#endif
    // Hoch / Tief
    int ih = 0, il = 0;
    for (int i = 1; i < K.n; i++) {
        if (K.v[i] > K.v[ih]) ih = i;
        if (K.v[i] < K.v[il]) il = i;
    }
    int idx[2] = {ih, il};
    lv_obj_t *lbl[2] = {K.hi, K.lo};
    for (int k = 0; k < 2; k++) {
        int px = CH_X + idx[k] * (CH_W - 1) / (K.n - 1), py = CH_Y + val_y(K.v[idx[k]]);
        fmt_de(n, sizeof(n), K.v[idx[k]], 0);
        snprintf(b, sizeof(b), "%s %s", k == 0 ? "H" : "T", n);
        lv_label_set_text(lbl[k], b);
        lv_obj_set_style_bg_color(lbl[k], C_BG, 0); // im Pixel-Stil schwarz hinterlegt, sonst unlesbar
        lv_obj_set_style_bg_opa(lbl[k], chart_pixel() ? LV_OPA_COVER : LV_OPA_TRANSP, 0);
        lv_obj_set_style_pad_hor(lbl[k], chart_pixel() ? 4 : 0, 0);
        lv_obj_update_layout(lbl[k]);
        int lw = lv_obj_get_width(lbl[k]);
        int lx = px - lw / 2;
        if (lx < CH_X) lx = CH_X;
        if (lx + lw > CH_X + CH_W) lx = CH_X + CH_W - lw;
        int ly = k == 0 || chart_pixel() ? py - 22 : py + 10; // Pixel: Tief über seiner Säule
        if (ly < CH_Y - 8) ly = CH_Y - 8;
        if (ly > CH_Y + CH_H - 14) ly = CH_Y + CH_H - 14;
        lv_obj_align(lbl[k], LV_ALIGN_TOP_LEFT, lx, ly);
    }
    // Zeitachse
    for (int i = 0; i < 5; i++) {
        time_t ts = (time_t)((d->chart_t0 + (d->chart_t1 - d->chart_t0) * i / 4) / 1000);
        struct tm tm;
        localtime_r(&ts, &tm);
        strftime(b, sizeof(b), d->chart_range == RANGE_24H ? "%H:%M" : d->chart_range == RANGE_1Y ? "%m/%y" : "%d.%m.", &tm);
        lv_label_set_text(C.xlab[i], b);
    }
    // Hoch/Tief unter dem Mosaik der Preiskarte
    char a1[24], a2[24];
    fmt_de(a1, sizeof(a1), d->chart_max, 0);
    fmt_de(a2, sizeof(a2), d->chart_min, 0);
    snprintf(b, sizeof(b), "%s  H %s  T %s", RANGE_NAMES[d->chart_range], a1, a2);
    lv_label_set_text(A.hilo, b);
}

static double subsidy_at(uint32_t h) { return 50.0 / pow(2, h / 210000); }

static bool night_window(void);
static uint32_t s_card_h; // zuletzt auf der Karte „Neuer Block“ gezeigte Höhe (0 = neu aufbauen)
static block_info_t s_blk[BLOCKS_N];
static int s_blk_n;
static void update_network(deck_data_t *d)
{
    if (!d->net_ok || d->net_ver == v_net) return;
    v_net = d->net_ver;
    char b[96], n[24], n2[24];
    if (d->blocks_n && d->height != s_card_h) {
        const block_info_t *bi = &d->blocks[0];
        memcpy(s_blk, d->blocks, sizeof(s_blk));
        s_blk_n = d->blocks_n;
        if (s_card_h && d->height > s_card_h) {
            block_anim_show(s_card_h, d->height, bi->pool, bi->tx_count, bi->reward_btc, bi->timestamp);
            hg_drop();
            block_pulse();
            // Regie mit „Neuer Block“: für 15 s zur Karte springen und das Display wecken – nicht im Nachtmodus
            if (g_settings.regie_on && (g_settings.regie_mask & (1u << RG_BLOCK)) && card_on(CARD_NEWBLOCK) && !s_booting && !SW.down &&
                !K.scrub && !night_window())
                note_jump(CARD_NEWBLOCK);
        } else block_card_set(d->height, bi->pool, bi->tx_count, bi->reward_btc, bi->timestamp);
        s_card_h = d->height;
    }
    fmt_plain(b, sizeof(b), d->height);
    lv_label_set_text(D.height, b);
    lv_label_set_text(E.height, b);
    uint32_t next = (d->height / 210000 + 1) * 210000;
    fmt_de(n, sizeof(n), next - d->height, 0);
    fmt_de(n2, sizeof(n2), subsidy_at(next), 4);
    snprintf(b, sizeof(b), "%s Blöcke", n);
    lv_label_set_text(D.halving, b);
    snprintf(b, sizeof(b), "%s BTC", n2);
    lv_label_set_text(D.reward, b);
    double px = g_settings.currency ? d->eur : d->usd;
    int fees[3] = {d->fee_hour, d->fee_half, d->fee_fast};
    for (int i = 0; i < 3; i++) {
        lv_label_set_text_fmt(E.fee[i], "%d", fees[i]);
        lv_obj_update_layout(E.fee[i]);
        lv_obj_set_x(E.unit[i], lv_obj_get_x(E.fee[i]) + lv_obj_get_width(E.fee[i]) + 8);
        fmt_de(n, sizeof(n), fees[i] * 140.0 / 1e8 * px, 2); // typische Transaktion ~140 vB
        snprintf(b, sizeof(b), "%s %s", n, cur_sym());
        lv_label_set_text(E.fiat[i], px > 0 ? b : "");
    }
    fmt_de(n, sizeof(n), fabs(d->diff_change), 2);
    snprintf(b, sizeof(b), "%s%s %%", d->diff_change >= 0 ? "+" : "–", n);
    lv_label_set_text(F.chg, b);
    lv_obj_set_style_text_color(F.chg, d->diff_change >= 0 ? C_UP : C_DOWN, 0);
    cell_fill(F.cells, (int)(d->diff_progress * 55 / 100 + 0.5), C_PINK, 0, C_LINE);
    fmt_de(n, sizeof(n), d->remaining_blocks, 0);
    lv_label_set_text(F.blocks, n);
    fmt_de(n, sizeof(n), d->diff_progress, 1);
    snprintf(b, sizeof(b), "%s %%", n);
    lv_label_set_text(F.pct, b);
    v_miner = 0; // Netzwerk-Difficulty fließt in die Bitaxe-Karte ein
}

static void update_age(deck_data_t *d)
{
    if (!d->blocks_n || !net_time_valid()) return;
    int64_t s = time(NULL) - d->blocks[0].timestamp;
    char b[96];
    if (s < 60) strlcpy(b, "gerade eben", sizeof(b));
    else snprintf(b, sizeof(b), "vor %d Min", (int)(s / 60));
    if (strcmp(lv_label_get_text(D.age), b)) lv_label_set_text(D.age, b);
    if (strcmp(lv_label_get_text(D.pool), d->blocks[0].pool)) lv_label_set_text(D.pool, d->blocks[0].pool);
    block_card_age();
}

static void update_miner(deck_data_t *d)
{
    if (d->miner_ver == v_miner || d->miner_n < 1) return;
    v_miner = d->miner_ver;
    char b[220], n1[24], n2[24], n3[24];
    miner_t *m = &d->miners[0];
    double D = d->difficulty > 0 ? d->difficulty : 1e14;
    snprintf(b, sizeof(b), "BITAXE %s", m->board[0] ? (strcmp(m->board, "601") ? m->board : "GAMMA 601") : "");
    lv_label_set_text(HB.title, b);
    lv_color_t dc;
    if (m->mode == MINER_ONLINE) { lv_label_set_text(HB.status, m->host); dc = C_PINK; }
    else if (m->mode == MINER_OFFLINE) { snprintf(b, sizeof(b), "OFFLINE · %s", m->host); lv_label_set_text(HB.status, b); dc = C_DOWN; }
    else { lv_label_set_text(HB.status, "DEMO"); dc = C_TEXT3; }
    lv_obj_set_style_bg_color(HB.dot, dc, 0);
    lv_obj_update_layout(HB.status);
    fmt_de(n1, sizeof(n1), m->hashrate_gh / 1000, 2);
    lv_label_set_text(HB.hash, n1);
    lv_obj_update_layout(HB.hash);
    lv_obj_set_x(HB.unit, lv_obj_get_x(HB.hash) + lv_obj_get_width(HB.hash) + 10);
    // Session- und Best-Diff gegenüber Netzwerk (logarithmisch) als Kästchenreihe
    double ln = log10(D);
    int c1 = m->session_diff > 1 ? (int)(55 * fmin(1, log10(m->session_diff) / ln)) : 0;
    int c2 = m->best_diff > 1 ? (int)(55 * fmin(1, log10(m->best_diff) / ln)) : 0;
    cell_fill(HB.cells, c1, C_PINK, c2 > c1 ? c2 : c1, C_PINK_DIM);
    fmt_diff(n1, sizeof(n1), m->session_diff);
    fmt_diff(n2, sizeof(n2), m->best_diff);
    fmt_diff(n3, sizeof(n3), D);
    snprintf(b, sizeof(b), "#%s SESSION %s#   #9A9A9A BEST %s#   #5E5E5E NETZ %s#", s_acc_hex, n1, n2, n3);
    lv_label_set_text(HB.legend, b);
    fmt_de(n1, sizeof(n1), m->temp, 1);
    lv_label_set_text(HB.val[0], n1);
    fmt_de(n1, sizeof(n1), m->vrtemp, 1);
    lv_label_set_text(HB.val[1], m->vrtemp > 0 ? n1 : "–");
    lv_label_set_text_fmt(HB.val[2], "%d", m->fan_pct);
}

static void update_cost(deck_data_t *d)
{
    if (d->miner_n < 1 || (d->miner_ver == v_cost && d->price_ver == v_cost_p)) return;
    v_cost = d->miner_ver;
    v_cost_p = d->price_ver;
    miner_t *m = &d->miners[0];
    char b[96];
    lv_color_t dc;
    if (m->mode == MINER_ONLINE) { lv_label_set_text(KS.status, m->host); dc = C_PINK; }
    else if (m->mode == MINER_OFFLINE) { snprintf(b, sizeof(b), "OFFLINE · %s", m->host); lv_label_set_text(KS.status, b); dc = C_DOWN; }
    else { lv_label_set_text(KS.status, "DEMO"); dc = C_TEXT3; }
    lv_obj_set_style_bg_color(KS.dot, dc, 0);
    lv_obj_update_layout(KS.status);
    KS.power = m->power;
    KS.btc = d->price_ok ? d->eur : 0;
    KS.e_wh = d->energy_wh;
    KS.e_day_wh = d->energy_day_wh;
    KS.since = d->energy_since;
    KS.have = true;
    cost_render();
}

static void update_clock(void)
{
    static const char *days[7] = {"SONNTAG", "MONTAG", "DIENSTAG", "MITTWOCH", "DONNERSTAG", "FREITAG", "SAMSTAG"};
    if (!net_time_valid()) return;
    time_t now = time(NULL);
    struct tm tm;
    localtime_r(&now, &tm);
    char t[8], dt[16], full[40];
    strftime(t, sizeof(t), "%H:%M", &tm);
    strftime(dt, sizeof(dt), "%d.%m.%Y", &tm);
    if (strcmp(lv_label_get_text(G.time), t)) {
        lv_label_set_text(G.time, t);
        lv_label_set_text(A.time, t);
        lv_label_set_text(B.time, t);
        lv_obj_update_layout(A.time);
        lv_obj_set_x(A.live, lv_obj_get_x(A.time) - 12);
        lv_obj_clear_flag(A.live, LV_OBJ_FLAG_HIDDEN);
    }
    snprintf(full, sizeof(full), "%s · %s", days[tm.tm_wday], dt);
    if (strcmp(lv_label_get_text(G.date), full)) {
        lv_label_set_text(G.date, full);
        char gd[48];
        btc_day(&tm, gd, sizeof(gd));
        lv_label_set_text(G.day, gd);
        if (LD.built) lv_label_set_text(LD.day, gd);
        if (LD.on) { // LED: Datum ausgeschrieben
            static const char *mon[12] = {"JANUAR", "FEBRUAR", "MÄRZ", "APRIL", "MAI", "JUNI", "JULI", "AUGUST", "SEPTEMBER", "OKTOBER", "NOVEMBER", "DEZEMBER"};
            char d2[40];
            snprintf(d2, sizeof(d2), "%d. %s %d", tm.tm_mday, mon[tm.tm_mon], tm.tm_year + 1900);
            lv_label_set_text(LD.date, d2);
        }
    }
}

// ------------------------------------------------------------------ Hinweise (Preisalarm, neuer Block)

static lv_obj_t *s_toast, *s_toast_t, *s_toast_m;
static int64_t s_toast_until;

static void toast_hide_cb(lv_event_t *e) { lv_obj_add_flag(s_toast, LV_OBJ_FLAG_HIDDEN); s_toast_until = 0; }

static void toast_create(void)
{
    s_toast = panel(lv_layer_top(), MX, 176, W - 2 * MX, 112);
    lv_obj_set_style_bg_color(s_toast, C_PANEL, 0);
    lv_obj_set_style_radius(s_toast, 14, 0);
    lv_obj_set_style_border_color(s_toast, C_PINK, 0);
    lv_obj_add_flag(s_toast, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_clear_flag(s_toast, LV_OBJ_FLAG_EVENT_BUBBLE);
    lv_obj_add_event_cb(s_toast, toast_hide_cb, LV_EVENT_CLICKED, NULL);
    s_toast_t = txt(s_toast, W - 2 * MX, &font_m14, C_PINK, "", 'l', 20, 36);
    lv_obj_set_style_text_letter_space(s_toast_t, 2, 0);
    s_toast_m = txt(s_toast, W - 2 * MX, &font_g20, C_TEXT, "", 'l', 20, 76);
    lv_label_set_long_mode(s_toast_m, LV_LABEL_LONG_WRAP);
    lv_obj_set_width(s_toast_m, W - 2 * MX - 40);
    lv_obj_add_flag(s_toast, LV_OBJ_FLAG_HIDDEN);
}

static void toast_show(const char *title, const char *msg, int ms)
{
    lv_label_set_text(s_toast_t, title);
    lv_label_set_text(s_toast_m, msg);
    lv_obj_clear_flag(s_toast, LV_OBJ_FLAG_HIDDEN);
    s_toast_until = esp_timer_get_time() / 1000 + ms;
    lv_disp_trig_activity(NULL); // weckt aus dem Nachtmodus
}

static void toast_tick(void)
{
    if (!s_toast_until) return;
    int64_t now = esp_timer_get_time() / 1000;
    if (now > s_toast_until) { toast_hide_cb(NULL); return; }
    lv_obj_set_style_border_opa(s_toast, (now / 500) % 2 ? LV_OPA_COVER : LV_OPA_30, 0);
}

// ------------------------------------------------------------------ 4 Neuer Block (eigene Karte)
// Kette der letzten Blöcke als Pixel-Blöcke, der neueste in der Akzentfarbe, rechts ein freier Platz für
// den nächsten. Kommt ein Block, fällt er auf den freien Platz, die Höhe rollt wie ein Zählwerk hoch,
// dann rückt die Kette einen Platz weiter.
// Jeder Block ist sein Porträt: die 64 Hex-Ziffern seines Hashes als 8 × 8 Zellen, 0 = dunkel … F = hell.
// Die dunklen Reihen oben sind die führenden Nullen – der sichtbare Arbeitsnachweis.
#define BA_N 6                            // Plätze in der Kette (der letzte ist der nächste Block)
#define BA_SZ 40                          // Kantenlänge eines Blocks: 8 × 8 Zellen à 5 px
#define BA_CELL (BA_SZ / 8)
#define BA_PITCH 46                       // Hochformat: die Kette läuft nach unten, oben der freie Platz
#define BA_Y0 194
#define BA_NUM_Y 118                      // Grundlinie der Blockhöhe
// Lage eines Platzes: der nächste Block (i = BA_N - 1) oben, darunter der neueste, unten der älteste
#define BA_YPOS(i) (BA_Y0 + ((BA_N - 1) - (i)) * BA_PITCH)
#define BA_LS 3                           // engere Laufweite der großen Zahl
static struct {
    lv_obj_t *title, *time, *info, *pre, *num_box, *old_n, *new_n, *link[BA_N - 1];
    lv_obj_t *box[BA_N], *lbl[BA_N];      // Container: Block und Höhe darunter
    canvas_t cv[BA_N];
    int64_t ts;                           // Zeitstempel des neuesten Blocks
} BA;

// Höhe und, wenn bekannt, Pool eines Blocks als Beschriftung neben seinem Porträt
static void ba_label(lv_obj_t *l, uint32_t height)
{
    for (int i = 0; i < s_blk_n; i++)
        if (s_blk[i].height == height && s_blk[i].pool[0]) {
            lv_label_set_text_fmt(l, "%u  ·  %s", (unsigned)height, s_blk[i].pool);
            return;
        }
    lv_label_set_text_fmt(l, "%u", (unsigned)height);
}

// s_blk: die zuletzt geladenen Blöcke (für die Porträts), neuester zuerst
static const uint8_t *blk_hash(uint32_t height)
{
    for (int i = 0; i < s_blk_n; i++)
        if (s_blk[i].height == height && s_blk[i].has_hash) return s_blk[i].hash;
    return NULL;
}

// Porträt des Blocks mit dieser Höhe; ohne bekannten Hash ein Muster aus der Höhe
static void ba_paint(canvas_t *c, uint32_t height, bool fresh)
{
    const uint8_t *hash = blk_hash(height);
    lv_canvas_fill_bg(c->cv, C_BG, LV_OPA_COVER);
    for (int i = 0; i < 64; i++) {
        int n = hash ? (i & 1 ? hash[i / 2] & 15 : hash[i / 2] >> 4) : (int)(hash2((int)(height % 100000) * 7 + i, 31) % 16);
        lv_color_t col = fresh ? lv_color_mix(C_PINK, C_BG, (uint8_t)(30 + n * 15)) : gray(0x14 + n * 7);
        fill_box(c, (i % 8) * BA_CELL, (i / 8) * BA_CELL, BA_CELL - 1, BA_CELL - 1, col);
    }
    lv_obj_invalidate(c->cv);
}

static void ba_y(void *o, int32_t v) { lv_obj_set_y(o, v); }
static void ba_fade(void *o, int32_t v) { lv_obj_set_style_opa(o, (lv_opa_t)v, 0); }
static void ba_link(void *o, int32_t v) { lv_obj_set_style_bg_color(o, lv_color_mix(C_LINE2, C_PINK, (uint8_t)v), 0); }
static void ba_numcol(void *o, int32_t v) { lv_obj_set_style_text_color(o, lv_color_mix(C_TEXT, C_PINK, (uint8_t)v), 0); }

static void ba_anim(void *var, lv_anim_exec_xcb_t cb, int from, int to, int delay, int ms, lv_anim_path_cb_t path, bool early)
{
    lv_anim_t a;
    lv_anim_init(&a);
    lv_anim_set_var(&a, var);
    lv_anim_set_exec_cb(&a, cb);
    lv_anim_set_values(&a, from, to);
    lv_anim_set_delay(&a, delay);
    lv_anim_set_time(&a, ms);
    lv_anim_set_path_cb(&a, path ? path : lv_anim_path_ease_in_out);
    lv_anim_set_early_apply(&a, early);
    lv_anim_start(&a);
}

static void ba_stop(void)
{
    for (int i = 0; i < BA_N; i++) lv_anim_del(BA.box[i], NULL);
    for (int i = 0; i < BA_N - 1; i++) lv_anim_del(BA.link[i], NULL);
    lv_anim_del(BA.old_n, NULL);
    lv_anim_del(BA.new_n, NULL);
}

static void build_newblock(lv_obj_t *t)
{
    BA.title = cap(t, W, "NEUER BLOCK", 'l', MX, 30);
    BA.time = txt(t, W, &font_m12, C_TEXT2, "", 'r', W - MX, 30);
    // Verbindungen zwischen den Plätzen und oben ein leerer Platz für den nächsten Block
    for (int i = 0; i < BA_N - 1; i++)
        BA.link[i] = rect(t, MX + BA_SZ / 2 - 1, BA_YPOS(i + 1) + BA_SZ, 2, BA_PITCH - BA_SZ, C_LINE2);
    lv_obj_t *slot = rect(t, MX, BA_YPOS(BA_N - 1), BA_SZ - 1, BA_SZ - 1, C_BG);
    lv_obj_set_style_border_width(slot, 1, 0);
    lv_obj_set_style_border_color(slot, C_LINE2, 0);
    lv_obj_set_style_radius(slot, 2, 0);
    txt(t, W, &font_m12, C_TEXT3, "nächster Block", 'l', MX + BA_SZ + 14, BA_YPOS(BA_N - 1) + BA_SZ / 2 + 4);
    for (int i = 0; i < BA_N; i++) { // je Platz: Porträt links, Höhe und Pool rechts daneben
        BA.box[i] = rect(t, MX, BA_YPOS(i), W - 2 * MX, BA_SZ, C_BG);
        lv_obj_set_style_opa(BA.box[i], LV_OPA_TRANSP, 0);
        lv_obj_clear_flag(BA.box[i], LV_OBJ_FLAG_CLICKABLE);
        canvas_create(&BA.cv[i], BA.box[i], 0, 0, BA_SZ, BA_SZ);
        BA.lbl[i] = txt(BA.box[i], W - 2 * MX, &font_m14, C_TEXT3, "", 'l', BA_SZ + 14, BA_SZ / 2 + 5);
    }
    // Blockhöhe: gleicher Anfang fest, die geänderten Ziffern rollen in einem Fenster
    const lv_font_t *f = &font_g72;
    BA.pre = tight(txt(t, W, f, C_TEXT, "–", 'c', W / 2, BA_NUM_Y), BA_LS);
    BA.num_box = rect(t, 0, BA_NUM_Y - ascent(f), 10, f->line_height, C_BG);
    lv_obj_clear_flag(BA.num_box, LV_OBJ_FLAG_CLICKABLE);
    BA.old_n = tight(txt(BA.num_box, W, f, C_TEXT, "", 'l', 0, ascent(f)), BA_LS);
    BA.new_n = tight(txt(BA.num_box, W, f, C_PINK, "", 'l', 0, ascent(f)), BA_LS);
    BA.info = txt(t, W, &font_m14, C_TEXT2, "", 'c', W / 2, 150);
    lv_label_set_long_mode(BA.info, LV_LABEL_LONG_WRAP);
    lv_obj_set_width(BA.info, W - 2 * MX);
    lv_obj_set_style_text_align(BA.info, LV_TEXT_ALIGN_CENTER, 0);
}

// Zählwerk: gleicher Anfang steht, der Rest rollt von old_h auf new_h (gleich = nur anzeigen)
static void ba_number(uint32_t old_h, uint32_t new_h)
{
    char n1[24], n2[24], pre[24];
    fmt_plain(n1, sizeof(n1), old_h);
    fmt_plain(n2, sizeof(n2), new_h);
    int p = 0;
    if (strlen(n1) == strlen(n2))
        while (n1[p] && n1[p] == n2[p]) p++;
    memcpy(pre, n2, p);
    pre[p] = 0;
    lv_label_set_text(BA.pre, pre);
    lv_label_set_text(BA.old_n, n1 + p);
    lv_label_set_text(BA.new_n, n2 + p);
    const lv_font_t *f = &font_g72;
    int wp = p ? lv_txt_get_width(pre, strlen(pre), f, -BA_LS, LV_TEXT_FLAG_NONE) : 0;
    int wn = lv_txt_get_width(n2 + p, strlen(n2 + p), f, -BA_LS, LV_TEXT_FLAG_NONE);
    int wo = lv_txt_get_width(n1 + p, strlen(n1 + p), f, -BA_LS, LV_TEXT_FLAG_NONE);
    if (p && wn) wp -= BA_LS; // Laufweite zwischen festem und rollendem Teil
    int x0 = (W - wp - wn) / 2;
    lv_obj_align(BA.pre, LV_ALIGN_TOP_LEFT, x0, BA_NUM_Y - ascent(f));
    lv_obj_set_x(BA.num_box, x0 + wp);
    lv_obj_set_width(BA.num_box, (wn > wo ? wn : wo) + 6);
    lv_obj_set_y(BA.old_n, 0);
    lv_obj_set_y(BA.new_n, old_h == new_h ? 0 : f->line_height);
}

static void ba_info(const char *pool, uint32_t tx, double reward, int64_t ts)
{
    char b[96], n[24];
    int o = snprintf(b, sizeof(b), "%s", pool && pool[0] ? pool : "Unbekannter Pool");
    if (tx) {
        fmt_de(n, sizeof(n), tx, 0);
        o += snprintf(b + o, sizeof(b) - o, " · %s Tx", n);
    }
    if (reward > 0) {
        fmt_de(n, sizeof(n), reward, 3);
        snprintf(b + o, sizeof(b) - o, " · %s BTC", n);
    }
    lv_label_set_text(BA.info, b);
    BA.ts = ts;
    block_card_age();
}

// Überschrift und Uhrzeit/Alter des neuesten Blocks (alle paar Sekunden)
static void block_card_age(void)
{
    if (BA.ts <= 0 || !net_time_valid()) { lv_label_set_text(BA.time, ""); return; }
    int64_t age = time(NULL) - BA.ts;
    time_t t = (time_t)BA.ts;
    struct tm tm;
    localtime_r(&t, &tm);
    char hm[8], b[48];
    strftime(hm, sizeof(hm), "%H:%M", &tm);
    if (age < 60) snprintf(b, sizeof(b), "%s Uhr · gerade eben", hm);
    else snprintf(b, sizeof(b), "%s Uhr · vor %d Min", hm, (int)(age / 60));
    if (strcmp(lv_label_get_text(BA.time), b)) lv_label_set_text(BA.time, b);
    const char *ti = age < 600 ? "NEUER BLOCK" : "LETZTER BLOCK";
    if (strcmp(lv_label_get_text(BA.title), ti)) lv_label_set_text(BA.title, ti);
}

// Ruhezustand: die letzten fünf Blöcke, der neueste pink, rechts der freie Platz
static void block_card_set(uint32_t h, const char *pool, uint32_t tx, double reward, int64_t ts)
{
    ba_stop();
    for (int i = 0; i < BA_N; i++) {
        bool on = i < BA_N - 1;
        uint32_t hh = h - (BA_N - 2) + i;
        lv_obj_set_pos(BA.box[i], MX, BA_YPOS(i));
        lv_obj_set_style_opa(BA.box[i], on ? LV_OPA_COVER : LV_OPA_TRANSP, 0);
        if (!on) continue;
        ba_paint(&BA.cv[i], hh, i == BA_N - 2);
        ba_label(BA.lbl[i], hh);
        lv_obj_set_style_text_color(BA.lbl[i], i == BA_N - 2 ? C_PINK : C_TEXT3, 0);
    }
    for (int i = 0; i < BA_N - 1; i++) lv_obj_set_style_bg_color(BA.link[i], C_LINE2, 0);
    ba_number(h, h);
    lv_obj_set_style_text_color(BA.new_n, C_TEXT, 0);
    ba_info(pool, tx, reward, ts);
}

static void block_anim_show(uint32_t old_h, uint32_t new_h, const char *pool, uint32_t tx, double reward, int64_t ts)
{
    ba_stop();
    // Kette: die letzten fünf Blöcke, der neue wartet oberhalb seines Platzes
    for (int i = 0; i < BA_N; i++) {
        bool fresh = i == BA_N - 1;
        uint32_t hh = new_h - (BA_N - 1) + i;
        lv_obj_set_pos(BA.box[i], MX, fresh ? -BA_SZ - 40 : BA_YPOS(i));
        lv_obj_set_style_opa(BA.box[i], LV_OPA_COVER, 0);
        ba_paint(&BA.cv[i], hh, fresh);
        ba_label(BA.lbl[i], hh);
        lv_obj_set_style_text_color(BA.lbl[i], fresh ? C_PINK : C_TEXT3, 0);
    }
    for (int i = 0; i < BA_N - 1; i++) lv_obj_set_style_bg_color(BA.link[i], C_LINE2, 0);
    ba_number(old_h, new_h);
    lv_obj_set_style_text_color(BA.new_n, C_PINK, 0);
    ba_info(pool, tx, reward, ts);
    int lh = font_g72.line_height;
    // 1. der neue Block fällt oben auf den freien Platz
    ba_anim(BA.box[BA_N - 1], ba_y, -BA_SZ - 40, BA_YPOS(BA_N - 1), 350, 700, lv_anim_path_bounce, true);
    // 2. Verbindung leuchtet auf, die Höhe rollt hoch
    ba_anim(BA.link[BA_N - 2], ba_link, 0, 255, 1000, 1400, lv_anim_path_ease_out, false);
    ba_anim(BA.old_n, ba_y, 0, -lh, 1050, 520, lv_anim_path_ease_out, true);
    ba_anim(BA.new_n, ba_y, lh, 0, 1050, 520, lv_anim_path_ease_out, true);
    // 3. die Kette rückt nach unten, der älteste Block verschwindet unten; die neue Ziffer wird wieder hell
    for (int i = 0; i < BA_N; i++) ba_anim(BA.box[i], ba_y, BA_YPOS(i), BA_YPOS(i) + BA_PITCH, 3000, 650, NULL, false);
    ba_anim(BA.box[0], ba_fade, LV_OPA_COVER, LV_OPA_TRANSP, 3000, 450, NULL, false);
    ba_anim(BA.new_n, ba_numcol, 0, 255, 4200, 900, NULL, false);
}

// Preisalarm: einmal pro Überschreiten, erneut erst nach 0,5 % Rückkehr
// Zeitfenster des Nachtmodus (unabhängig davon, ob das Display gerade gedimmt ist)
static bool night_window(void)
{
    if (!g_settings.night_on || !net_time_valid()) return false;
    time_t t = time(NULL);
    struct tm tm;
    localtime_r(&t, &tm);
    int f = g_settings.night_from, to = g_settings.night_to, h = tm.tm_hour;
    return f <= to ? (h >= f && h < to) : (h >= f || h < to);
}

#define ALARM_MS NOTE_MS // so lange steht der Preisalarm höchstens

// Preisalarm: im Zeitfenster des Nachtmodus still (kein Wecken); steht der Kurs danach noch jenseits der
// Grenze, kommt der Alarm dann
static void check_price_alarm(double px)
{
    static int state = 0;
    if (!g_settings.alarm_on || px <= 0) { state = 0; return; }
    if (night_window()) return;
    char n[24], b[64];
    if (g_settings.alarm_hi > 0 && px >= g_settings.alarm_hi && state != 1) {
        state = 1;
        fmt_de(n, sizeof(n), g_settings.alarm_hi, 0);
        snprintf(b, sizeof(b), "Kurs über %s %s", n, cur_sym());
        toast_show("PREISALARM", b, ALARM_MS);
        note_jump(0);
    } else if (g_settings.alarm_lo > 0 && px <= g_settings.alarm_lo && state != -1) {
        state = -1;
        fmt_de(n, sizeof(n), g_settings.alarm_lo, 0);
        snprintf(b, sizeof(b), "Kurs unter %s %s", n, cur_sym());
        toast_show("PREISALARM", b, ALARM_MS);
        note_jump(0);
    } else if (state == 1 && px < g_settings.alarm_hi * 0.995) state = 0;
    else if (state == -1 && px > g_settings.alarm_lo * 1.005) state = 0;
}

// ------------------------------------------------------------------ Einstellungen & Kartenmenü

static lv_obj_t *s_cfg, *s_menu, *s_qr, *s_cfg_l1, *s_cfg_l2, *s_slider[2], *s_menu_tile[DECK_CARDS];
static lv_obj_t *s_rot_val, *s_range_val, *s_upd_pill, *s_upd_lbl;
static void open_wifi(bool from_portal);
static void wifi_btn_cb(lv_event_t *e);
static bool wf_open(void);
static void wf_hide(void);

// Update-Knopf oben rechts: „v1.4.2 · PRÜFEN“ sucht sofort, „UPDATE x →“ installiert
static int s_upd_ask;                  // 0 = nichts, 1 = am Gerät angefragt, 2 = Suche läuft
static int64_t s_upd_t0, s_upd_until;  // Zeitpunkt der Anfrage / „aktuell“ zeigen bis (ms)
static void ota_tick(void);

static void upd_cb(lv_event_t *e)
{
    ota_status_t o;
    ota_get(&o);
    if (o.state == OTA_AVAILABLE) { ota_install_now(); return; }
    if (o.state == OTA_CHECKING || o.state == OTA_INSTALLING || s_upd_ask) return;
    if (net_state() != NET_CONNECTED) { toast_show("KEIN WLAN", "Prüfen geht nur online", 5000); return; }
    s_upd_ask = 1;
    s_upd_t0 = esp_timer_get_time() / 1000;
    s_upd_until = 0;
    ota_check_now();
    ota_tick(); // sofort „SUCHE …“ zeigen
}

static void upd_pill_set(const char *s, bool accent)
{
    if (strcmp(lv_label_get_text(s_upd_lbl), s)) lv_label_set_text(s_upd_lbl, s);
    lv_obj_set_style_bg_color(s_upd_pill, accent ? C_PINK : C_BG, 0);
    lv_obj_set_style_border_width(s_upd_pill, accent ? 0 : 1, 0);
    lv_obj_set_style_text_color(s_upd_lbl, accent ? C_BG : C_TEXT, 0);
}

// Vollbild während der Installation eines Updates
static struct { lv_obj_t *scr, *ver, *pct, *cells[55]; } U;

static void build_update_screen(void)
{
    U.scr = rect(lv_layer_top(), 0, 0, W, H, C_BG);
    lv_obj_add_flag(U.scr, LV_OBJ_FLAG_CLICKABLE);
    cap(U.scr, W, "SOFTWARE-UPDATE", 'l', MX, 30);
    U.ver = tight(txt(U.scr, W, &font_g36, C_TEXT, "", 'l', MX - 1, 150), 1);
    cell_row(U.scr, U.cells, 176, 22, 25);
    U.pct = txt(U.scr, W, &font_m14, C_PINK, "", 'l', MX, 336);
    lv_obj_t *hint = txt(U.scr, W, &font_m14, C_TEXT2, "Bitte nicht ausschalten. Das Display startet danach neu.", 'l', MX, 380);
    lv_label_set_long_mode(hint, LV_LABEL_LONG_WRAP);
    lv_obj_set_width(hint, W - 2 * MX);
    lv_obj_add_flag(U.scr, LV_OBJ_FLAG_HIDDEN);
}

static void ota_tick(void)
{
    static ota_state_t prev = OTA_IDLE;
    static char announced[24] = "";
    ota_status_t o;
    ota_get(&o);
    int64_t now = esp_timer_get_time() / 1000;
    char b[64];
    // Prüfung am Gerät: Ergebnis abwarten und melden
    if (s_upd_ask == 1 && o.state == OTA_CHECKING) s_upd_ask = 2;
    if (s_upd_ask == 1 && now - s_upd_t0 > 20000) {
        s_upd_ask = 0;
        toast_show("UPDATE-PRÜFUNG", "Keine Antwort", 5000);
    }
    if (s_upd_ask == 2 && o.state != OTA_CHECKING) {
        s_upd_ask = 0;
        if (o.state == OTA_UPTODATE) s_upd_until = now + 5000;
        else if (o.state == OTA_FAILED) toast_show("UPDATE-PRÜFUNG", o.error, 6000);
    }
    if (o.state == OTA_AVAILABLE) {
        snprintf(b, sizeof(b), "UPDATE %s →", o.latest);
        upd_pill_set(b, true);
        if (strcmp(announced, o.latest) && !g_settings.auto_update) {
            strlcpy(announced, o.latest, sizeof(announced));
            snprintf(b, sizeof(b), "Version %s – in den Einstellungen", o.latest);
            toast_show("UPDATE VERFÜGBAR", b, 8000);
        }
    } else if (s_upd_ask || o.state == OTA_CHECKING) {
        upd_pill_set("SUCHE …", false);
    } else if (now < s_upd_until) {
        snprintf(b, sizeof(b), "v%s " LV_SYMBOL_OK " AKTUELL", deck_version());
        upd_pill_set(b, false);
    } else {
        snprintf(b, sizeof(b), "v%s · PRÜFEN", deck_version());
        upd_pill_set(b, false);
    }
    if (o.state == OTA_INSTALLING) {
        if (lv_obj_has_flag(U.scr, LV_OBJ_FLAG_HIDDEN)) {
            lv_label_set_text_fmt(U.ver, "Version %s", o.latest);
            lv_obj_clear_flag(U.scr, LV_OBJ_FLAG_HIDDEN);
            lv_disp_trig_activity(NULL);
        }
        int n = o.progress * 55 / 100;
        for (int i = 0; i < 55; i++) lv_obj_set_style_bg_color(U.cells[i], i < n ? C_PINK : C_LINE, 0);
        lv_label_set_text_fmt(U.pct, "%d %%", o.progress);
    } else {
        lv_obj_add_flag(U.scr, LV_OBJ_FLAG_HIDDEN);
        if (prev == OTA_INSTALLING && o.state == OTA_FAILED) toast_show("UPDATE FEHLGESCHLAGEN", o.error, 8000);
    }
    prev = o.state;
}

typedef struct { lv_obj_t *track, *knob, *val; bool on; const char *t_on, *t_off; void (*cb)(bool); } toggle_t;
static toggle_t T_cur, T_alarm, T_night, T_regie;

static void knob_exec(void *var, int32_t v) { lv_obj_set_x(var, v); }

static void toggle_set(toggle_t *t, bool on, bool anim)
{
    t->on = on;
    lv_obj_set_style_bg_color(t->track, on ? C_PINK : C_LINE, 0);
    lv_obj_set_style_bg_color(t->knob, on ? C_BG : C_TEXT2, 0);
    lv_label_set_text(t->val, on ? t->t_on : t->t_off);
    int to = on ? 44 - 18 - 4 : 4;
    if (!anim) { lv_obj_set_x(t->knob, to); return; }
    lv_anim_t a;
    lv_anim_init(&a);
    lv_anim_set_var(&a, t->knob);
    lv_anim_set_exec_cb(&a, knob_exec);
    lv_anim_set_values(&a, lv_obj_get_x(t->knob), to);
    lv_anim_set_time(&a, 160);
    lv_anim_set_path_cb(&a, lv_anim_path_ease_out);
    lv_anim_start(&a);
}

static void toggle_cb(lv_event_t *e)
{
    toggle_t *t = lv_event_get_user_data(e);
    toggle_set(t, !t->on, true);
    t->cb(t->on);
}

// Einstellungs-Kachel mit Beschriftung, Wert und Schalter
#define CFG_TW 137 // Kachel in den Einstellungen: 2 Spalten
static void toggle_tile(toggle_t *t, lv_obj_t *p, int x, int y, const char *title, const char *t_on, const char *t_off, bool on, void (*cb)(bool))
{
    lv_obj_t *pn = panel(p, x, y, CFG_TW, 78);
    cap(pn, CFG_TW, title, 'l', 12, 24);
    t->val = txt(pn, CFG_TW, &font_g20, C_TEXT, "", 'l', 12, 60);
    t->track = rect(pn, CFG_TW - 12 - 44, 40, 44, 26, C_LINE);
    lv_obj_set_style_radius(t->track, LV_RADIUS_CIRCLE, 0);
    lv_obj_add_flag(t->track, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_clear_flag(t->track, LV_OBJ_FLAG_EVENT_BUBBLE);
    lv_obj_set_ext_click_area(t->track, 18);
    lv_obj_add_event_cb(t->track, toggle_cb, LV_EVENT_CLICKED, t);
    t->knob = rect(t->track, 4, 4, 18, 18, C_TEXT2);
    lv_obj_set_style_radius(t->knob, LV_RADIUS_CIRCLE, 0);
    lv_obj_clear_flag(t->knob, LV_OBJ_FLAG_CLICKABLE);
    t->t_on = t_on;
    t->t_off = t_off;
    t->cb = cb;
    toggle_set(t, on, false);
}

static void apply_currency(void)
{
    v_price = 0;
    v_net = 0;
    data_request_chart((chart_range_t)g_settings.chart_range);
    chart_loading();
}

static void on_cur(bool usd) { g_settings.currency = usd ? 0 : 1; settings_save(); apply_currency(); }
static void on_alarm(bool on) { g_settings.alarm_on = on; settings_save(); }
static void on_night(bool on) { g_settings.night_on = on; settings_save(); }
static void on_regie(bool on) { g_settings.regie_on = on; settings_save(); }

static const uint16_t ROT_STEPS[] = {0, 5, 10, 15, 20, 30, 45, 60, 120, 300};
#define ROT_N (sizeof(ROT_STEPS) / sizeof(ROT_STEPS[0]))

static void stepper_labels(void)
{
    if (g_settings.rotate_s) lv_label_set_text_fmt(s_rot_val, "%d s", g_settings.rotate_s);
    else lv_label_set_text(s_rot_val, "AUS");
    lv_label_set_text(s_range_val, RANGE_NAMES[g_settings.chart_range]);
}

static void step_cb(lv_event_t *e)
{
    int code = (int)(intptr_t)lv_event_get_user_data(e); // 0/1 = Seitenwechsel -/+, 2/3 = Chart -/+
    if (code < 2) {
        int i = 0;
        while (i < (int)ROT_N - 1 && ROT_STEPS[i] < g_settings.rotate_s) i++;
        i += code ? 1 : -1;
        if (i < 0) i = 0;
        if (i >= (int)ROT_N) i = ROT_N - 1;
        g_settings.rotate_s = ROT_STEPS[i];
    } else {
        int r = g_settings.chart_range + (code == 3 ? 1 : -1);
        if (r < 0) r = 3;
        if (r > 3) r = 0;
        g_settings.chart_range = r;
        lv_label_set_text(C.range_lbl, RANGE_NAMES[r]);
        data_request_chart((chart_range_t)r);
        chart_loading();
    }
    settings_save();
    stepper_labels();
}

// runder Knopf mit Rahmen
static lv_obj_t *round_btn(lv_obj_t *p, int x, int y, int d, const char *s, const lv_font_t *f)
{
    lv_obj_t *b = rect(p, x, y, d, d, C_BG);
    lv_obj_set_style_radius(b, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_border_width(b, 1, 0);
    lv_obj_set_style_border_color(b, C_LINE2, 0);
    lv_obj_set_style_bg_color(b, lv_color_hex(0x161616), LV_STATE_PRESSED);
    lv_obj_add_flag(b, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_clear_flag(b, LV_OBJ_FLAG_EVENT_BUBBLE);
    lv_obj_set_ext_click_area(b, 8);
    if (s) {
        // Zeichen nach seinem tatsächlichen Umriss mittig setzen (nicht nach der Textzeile)
        lv_obj_t *l = lv_label_create(b);
        lv_obj_set_style_text_font(l, f, 0);
        lv_obj_set_style_text_color(l, C_TEXT, 0);
        lv_label_set_text(l, s);
        uint32_t i = 0, letter = _lv_txt_encoded_next(s, &i);
        lv_font_glyph_dsc_t g;
        float c = (d - 2) / 2.0f; // Innenmaß ohne 1-px-Rahmen
        if (lv_font_get_glyph_dsc(f, &g, letter, 0)) {
            float gx = c - g.ofs_x - g.box_w / 2.0f;
            float gy = c - ascent(f) + g.ofs_y + g.box_h / 2.0f;
            lv_obj_set_pos(l, (lv_coord_t)lroundf(gx), (lv_coord_t)lroundf(gy));
        } else {
            lv_obj_center(l);
        }
    }
    return b;
}

static lv_obj_t *stepper_tile(lv_obj_t *p, int x, int y, const char *title, int code_minus)
{
    lv_obj_t *pn = panel(p, x, y, CFG_TW, 78);
    cap(pn, CFG_TW, title, 'l', 12, 24);
    lv_obj_t *v = txt(pn, CFG_TW, &font_g20, C_TEXT, "", 'l', 12, 60);
    lv_obj_t *m = round_btn(pn, CFG_TW - 12 - 26 - 6 - 26, 39, 26, "–", &font_m20);
    lv_obj_add_event_cb(m, step_cb, LV_EVENT_CLICKED, (void *)(intptr_t)code_minus);
    lv_obj_t *pl = round_btn(pn, CFG_TW - 12 - 26, 39, 26, "+", &font_m20);
    lv_obj_add_event_cb(pl, step_cb, LV_EVENT_CLICKED, (void *)(intptr_t)(code_minus + 1));
    return v;
}

static void slider_cb(lv_event_t *e)
{
    lv_obj_t *sl = lv_event_get_target(e);
    int v = lv_slider_get_value(sl);
    g_settings.brightness = v;
    board_set_brightness(v);
    for (int i = 0; i < 2; i++) if (s_slider[i] && s_slider[i] != sl) lv_slider_set_value(s_slider[i], v, LV_ANIM_OFF);
    if (lv_event_get_code(e) == LV_EVENT_RELEASED) settings_save();
}

static void overlay_close(void)
{
    wf_hide();
    lv_obj_add_flag(s_cfg, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(s_menu, LV_OBJ_FLAG_HIDDEN);
}

static void close_cb(lv_event_t *e) { overlay_close(); }

static void open_cfg(void)
{
    char ip[20], qr[96], b[128];
    net_ip(ip, sizeof(ip));
    if (net_state() == NET_PORTAL) {
        snprintf(qr, sizeof(qr), "WIFI:T:WPA;S:%s;P:%s;;", DECK_AP_SSID, DECK_AP_PASS);
        snprintf(b, sizeof(b), "WLAN %s, PW %s", DECK_AP_SSID, DECK_AP_PASS);
        lv_label_set_text(s_cfg_l1, b);
        lv_label_set_text(s_cfg_l2, "Dann 192.168.4.1 öffnen →");
    } else {
        snprintf(qr, sizeof(qr), "http://%s", ip[0] ? ip : "192.168.4.1");
        lv_label_set_text(s_cfg_l1, "QR-Code scannen oder im Browser öffnen:");
        snprintf(b, sizeof(b), "%s.local · %s", DECK_HOSTNAME, ip[0] ? ip : "–");
        lv_label_set_text(s_cfg_l2, b);
    }
    lv_qrcode_update(s_qr, qr, strlen(qr));
    stepper_labels();
    if (T_regie.on != g_settings.regie_on) toggle_set(&T_regie, g_settings.regie_on, false);
    lv_obj_add_flag(s_menu, LV_OBJ_FLAG_HIDDEN);
    lv_obj_clear_flag(s_cfg, LV_OBJ_FLAG_HIDDEN);
}

static lv_obj_t *s_menu_sw[DECK_CARDS], *s_menu_knob[DECK_CARDS], *s_menu_name[DECK_CARDS], *s_menu_num[DECK_CARDS];

// Kartenmenü: Kachel halten und ziehen ordnet die Karten um; die anderen rücken während des Ziehens nach
#define MENU_COLS 2                     // Hochformat: 2 Spalten × 8 Reihen
#define MENU_PITCH_X 142
#define MENU_PITCH_Y 52
#define MENU_TW 138
#define MENU_TH 47
#define MENU_Y0 10
static struct {
    bool on;
    int id, slot;            // gezogene Karte, ihr Platz in order
    lv_point_t off;          // Finger relativ zur Kachel
    uint8_t order[DECK_CARDS];
} MV;

static void mv_x(void *o, int32_t v) { lv_obj_set_x(o, v); }
static void mv_y(void *o, int32_t v) { lv_obj_set_y(o, v); }

static void mv_anim(lv_obj_t *o, lv_anim_exec_xcb_t cb, int from, int to)
{
    if (from == to) return;
    lv_anim_t a;
    lv_anim_init(&a);
    lv_anim_set_var(&a, o);
    lv_anim_set_exec_cb(&a, cb);
    lv_anim_set_values(&a, from, to);
    lv_anim_set_time(&a, 180);
    lv_anim_set_path_cb(&a, lv_anim_path_ease_out);
    lv_anim_start(&a);
}

// Kacheln auf ihre Plätze (beim Ziehen nach der vorläufigen Reihenfolge), Nummern = Platz
static void menu_layout(bool anim)
{
    const uint8_t *order = MV.on ? MV.order : g_settings.card_order;
    for (int p = 0; p < DECK_CARDS; p++) {
        int id = order[p];
        lv_label_set_text_fmt(s_menu_num[id], "%02d", p + 1);
        if (MV.on && id == MV.id) continue;
        lv_obj_t *t = s_menu_tile[id];
        int x = MX + (p % MENU_COLS) * MENU_PITCH_X, y = MENU_Y0 + (p / MENU_COLS) * MENU_PITCH_Y;
        lv_anim_del(t, mv_x);
        lv_anim_del(t, mv_y);
        if (anim) {
            mv_anim(t, mv_x, lv_obj_get_x(t), x);
            mv_anim(t, mv_y, lv_obj_get_y(t), y);
        } else lv_obj_set_pos(t, x, y);
    }
}

static void menu_refresh(void);
static void menu_drag_cb(lv_event_t *e)
{
    int id = (int)(intptr_t)lv_event_get_user_data(e);
    lv_event_code_t code = lv_event_get_code(e);
    lv_indev_t *in = lv_indev_get_act();
    if (!in) return;
    lv_point_t p;
    lv_indev_get_point(in, &p);
    lv_obj_t *t = s_menu_tile[id];
    if (code == LV_EVENT_LONG_PRESSED) { // anheben
        MV.on = true;
        MV.id = id;
        memcpy(MV.order, g_settings.card_order, DECK_CARDS);
        MV.slot = card_pos(id);
        lv_anim_del(t, mv_x);
        lv_anim_del(t, mv_y);
        MV.off.x = p.x - lv_obj_get_x(t);
        MV.off.y = p.y - lv_obj_get_y(t);
        lv_obj_move_foreground(t);
        lv_obj_set_style_border_color(t, C_PINK, 0);
        lv_obj_set_style_bg_color(t, lv_color_hex(0x1C1C1C), LV_STATE_PRESSED); // angehoben: heller
    } else if (code == LV_EVENT_PRESSING && MV.on && MV.id == id) {
        int x = p.x - MV.off.x, y = p.y - MV.off.y;
        int ymax = MENU_Y0 + ((DECK_CARDS - 1) / MENU_COLS) * MENU_PITCH_Y;
        x = x < 0 ? 0 : x > W - MENU_TW ? W - MENU_TW : x;
        y = y < 0 ? 0 : y > ymax ? ymax : y;
        lv_obj_set_pos(t, x, y);
        // Ziel: der Platz unter der Mitte der Kachel
        int col = (x + MENU_TW / 2 - MX) / MENU_PITCH_X, row = (y + MENU_TH / 2 - MENU_Y0) / MENU_PITCH_Y;
        col = col < 0 ? 0 : col > MENU_COLS - 1 ? MENU_COLS - 1 : col;
        int slot = row * MENU_COLS + col;
        if (slot >= DECK_CARDS) slot = DECK_CARDS - 1;
        if (slot != MV.slot) {
            if (slot > MV.slot) memmove(MV.order + MV.slot, MV.order + MV.slot + 1, slot - MV.slot);
            else memmove(MV.order + slot + 1, MV.order + slot, MV.slot - slot);
            MV.order[slot] = id;
            MV.slot = slot;
            menu_layout(true);
        }
    } else if ((code == LV_EVENT_RELEASED || code == LV_EVENT_PRESS_LOST) && MV.on && MV.id == id) { // ablegen
        MV.on = false;
        if (memcmp(MV.order, g_settings.card_order, DECK_CARDS)) {
            memcpy(g_settings.card_order, MV.order, DECK_CARDS);
            settings_save();
        }
        lv_obj_set_style_bg_color(t, lv_color_hex(0x111111), LV_STATE_PRESSED);
        menu_layout(true);
        menu_refresh();
    }
}

#ifdef CONFIG_DECK_SNAPSHOT
// Testhilfe (Screenshot-Modus): Ziehen nachstellen – erste Karte angehoben über Platz 5 – bzw. beenden
static void menu_drag_test(bool on)
{
    int id = g_settings.card_order[0];
    lv_obj_t *t = s_menu_tile[id];
    MV.on = on;
    if (on) {
        MV.id = id;
        memcpy(MV.order, g_settings.card_order, DECK_CARDS);
        memmove(MV.order, MV.order + 1, 4);
        MV.order[4] = id;
        MV.slot = 4;
        lv_obj_move_foreground(t);
        lv_obj_set_style_border_color(t, C_PINK, 0);
        lv_obj_set_style_bg_color(t, lv_color_hex(0x1C1C1C), 0);
        lv_obj_set_pos(t, MX + 26, MENU_Y0 + 2 * MENU_PITCH_Y + 12);
    } else lv_obj_set_style_bg_color(t, C_BG, 0);
    menu_layout(false);
    menu_refresh();
    if (on) lv_obj_set_style_border_color(t, C_PINK, 0);
}
#endif

static void menu_refresh(void)
{
    for (int i = 0; i < DECK_CARDS; i++) {
        bool on = card_on(i);
        lv_obj_set_style_border_color(s_menu_tile[i], i == s_cur ? C_PINK : C_LINE, 0);
        lv_obj_set_style_text_color(s_menu_name[i], on ? C_TEXT : C_TEXT3, 0);
        lv_obj_set_style_bg_color(s_menu_sw[i], on ? C_PINK : C_LINE, 0);
        lv_obj_set_style_bg_color(s_menu_knob[i], on ? C_BG : C_TEXT2, 0);
        lv_obj_set_x(s_menu_knob[i], on ? 34 - 14 - 2 : 2);
    }
}

static void card_toggle_cb(lv_event_t *e)
{
    int i = (int)(intptr_t)lv_event_get_user_data(e);
    uint16_t m = g_settings.card_mask ^ (1u << i);
    if (!m) return; // mindestens eine Karte bleibt an
    g_settings.card_mask = m;
    settings_save();
    if (!card_on(s_cur)) car_jump(card_step(s_cur, 1), false);
    menu_refresh();
}

static void open_menu(void)
{
    menu_layout(false);
    menu_refresh();
    lv_obj_add_flag(s_cfg, LV_OBJ_FLAG_HIDDEN);
    lv_obj_clear_flag(s_menu, LV_OBJ_FLAG_HIDDEN);
}

static void to_menu_cb(lv_event_t *e) { open_menu(); }
static void to_cfg_cb(lv_event_t *e) { open_cfg(); }

static void menu_item_cb(lv_event_t *e)
{
    int idx = (int)(intptr_t)lv_event_get_user_data(e);
    if (!card_on(idx)) return; // ausgeschaltete Karte: erst einschalten
    overlay_close();
    car_jump(idx, false);
}


// Untere Leiste: runder Knopf links, Helligkeit, Schließen
static void bottom_bar(lv_obj_t *p, int si, bool gear)
{
    lv_obj_t *l = round_btn(p, MX, H - 46, 34, gear ? LV_SYMBOL_SETTINGS : NULL, &font_m16);
    if (!gear) {
        for (int r = 0; r < 3; r++)
            for (int c = 0; c < 3; c++) {
                lv_obj_t *q = rect(l, (34 - 2 - 13) / 2 + c * 5, (34 - 2 - 13) / 2 + r * 5, 3, 3, C_TEXT);
                lv_obj_clear_flag(q, LV_OBJ_FLAG_CLICKABLE);
            }
    }
    lv_obj_add_event_cb(l, gear ? to_cfg_cb : to_menu_cb, LV_EVENT_CLICKED, NULL);
    cap(p, W, "HELLIGKEIT", 'l', 70, H - 32);
    lv_obj_t *sl = lv_slider_create(p);
    lv_obj_set_pos(sl, 70, H - 22);
    lv_obj_set_size(sl, W - 70 - 70 - (gear ? 0 : 44), 4);
    if (!gear) { // Einstellungen: WLAN am Display wählen
        lv_obj_t *wb = round_btn(p, W - MX - 34 - 44, H - 46, 34, LV_SYMBOL_WIFI, &font_m16);
        lv_obj_add_event_cb(wb, wifi_btn_cb, LV_EVENT_CLICKED, NULL);
    }
    lv_slider_set_range(sl, 5, 100);
    lv_slider_set_value(sl, g_settings.brightness, LV_ANIM_OFF);
    lv_obj_set_style_bg_color(sl, C_LINE, LV_PART_MAIN);
    lv_obj_set_style_bg_opa(sl, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_bg_color(sl, C_PINK, LV_PART_INDICATOR);
    lv_obj_set_style_bg_color(sl, C_TEXT, LV_PART_KNOB);
    lv_obj_set_style_pad_all(sl, 7, LV_PART_KNOB);
    lv_obj_set_style_shadow_width(sl, 0, LV_PART_KNOB);
    lv_obj_set_ext_click_area(sl, 18);
    lv_obj_add_event_cb(sl, slider_cb, LV_EVENT_VALUE_CHANGED, NULL);
    lv_obj_add_event_cb(sl, slider_cb, LV_EVENT_RELEASED, NULL);
    s_slider[si] = sl;
    lv_obj_t *x = round_btn(p, W - MX - 34, H - 46, 34, LV_SYMBOL_CLOSE, &font_m16);
    lv_obj_add_event_cb(x, close_cb, LV_EVENT_CLICKED, NULL);
}

// PIN vergessen: das QR-Feld 3 s gedrückt halten löscht die PIN der Browser-Seite
static void pin_reset_cb(lv_event_t *e)
{
    static int64_t t0;
    static bool done;
    int64_t ms = esp_timer_get_time() / 1000;
    lv_event_code_t code = lv_event_get_code(e);
    if (code == LV_EVENT_PRESSED) {
        t0 = ms;
        done = false;
    } else if (code == LV_EVENT_LONG_PRESSED_REPEAT && !done && ms - t0 >= 3000 && g_settings.web_pin[0]) {
        done = true;
        g_settings.web_pin[0] = 0;
        settings_save();
        toast_show("BROWSER-SEITE", "PIN gelöscht", 4000);
    }
}

static void build_overlays(void)
{
    // Konfiguration
    s_cfg = rect(lv_scr_act(), 0, 0, W, H, C_BG);
    lv_obj_clear_flag(s_cfg, LV_OBJ_FLAG_EVENT_BUBBLE);
    lv_obj_t *qb = rect(s_cfg, MX, 14, 84, 84, C_TEXT);
    lv_obj_set_style_radius(qb, 10, 0);
    s_qr = lv_qrcode_create(qb, 72, lv_color_black(), C_TEXT);
    lv_obj_center(s_qr);
    lv_obj_clear_flag(qb, LV_OBJ_FLAG_EVENT_BUBBLE);
    lv_obj_clear_flag(s_qr, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(qb, pin_reset_cb, LV_EVENT_ALL, NULL);
    txt(s_cfg, W, &font_g26, C_TEXT, "Einstellungen", 'l', 118, 40);
    lv_obj_t *pl;
    int pw = W - MX - 118;
    s_upd_pill = pill(s_cfg, 118, 58, pw, 26, "", &pl);
    lv_obj_del(pl);
    s_upd_lbl = txt(s_upd_pill, pw, &font_m12, C_TEXT, "", 'c', pw / 2, 17);
    lv_obj_set_style_text_letter_space(s_upd_lbl, 1, 0);
    lv_obj_add_event_cb(s_upd_pill, upd_cb, LV_EVENT_CLICKED, NULL);
    s_cfg_l1 = txt(s_cfg, W, &font_m12, C_TEXT2, "", 'l', MX, 124);
    s_cfg_l2 = txt(s_cfg, W, &font_m14, C_PINK, "", 'l', MX, 148);
    lv_label_set_long_mode(s_cfg_l2, LV_LABEL_LONG_WRAP);
    lv_obj_set_width(s_cfg_l2, W - 2 * MX);
    static const int xs[2] = {MX, W - MX - CFG_TW}, ys[3] = {176, 262, 348};
    toggle_tile(&T_cur, s_cfg, xs[0], ys[0], "WÄHRUNG", "USD", "EUR", g_settings.currency == 0, on_cur);
    toggle_tile(&T_alarm, s_cfg, xs[1], ys[0], "PREISALARM", "EIN", "AUS", g_settings.alarm_on, on_alarm);
    s_rot_val = stepper_tile(s_cfg, xs[0], ys[1], "SEITENWECHSEL", 0);
    s_range_val = stepper_tile(s_cfg, xs[1], ys[1], "CHART", 2);
    toggle_tile(&T_night, s_cfg, xs[0], ys[2], "NACHTMODUS", "EIN", "AUS", g_settings.night_on, on_night);
    toggle_tile(&T_regie, s_cfg, xs[1], ys[2], "REGIE", "EIN", "AUS", g_settings.regie_on, on_regie);
    bottom_bar(s_cfg, 0, false);
    lv_obj_add_flag(s_cfg, LV_OBJ_FLAG_HIDDEN);

    // Kartenmenü
    s_menu = rect(lv_scr_act(), 0, 0, W, H, C_BG);
    lv_obj_clear_flag(s_menu, LV_OBJ_FLAG_EVENT_BUBBLE);
    const char *const *names = DECK_CARD_NAMES;
    // 2 Spalten × 8 Reihen, angeordnet nach der eingestellten Reihenfolge (menu_layout)
    for (int i = 0; i < DECK_CARDS; i++) {
        lv_obj_t *b = panel(s_menu, 0, 0, MENU_TW, MENU_TH);
        lv_obj_add_flag(b, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_clear_flag(b, LV_OBJ_FLAG_EVENT_BUBBLE);
        lv_obj_set_style_bg_color(b, lv_color_hex(0x111111), LV_STATE_PRESSED);
        s_menu_num[i] = txt(b, MENU_TW, &font_m12, C_TEXT3, "", 'l', 12, 17);
        s_menu_name[i] = txt(b, MENU_TW, &font_g20, C_TEXT, names[i], 'l', 12, 40);
        lv_obj_add_event_cb(b, menu_item_cb, LV_EVENT_SHORT_CLICKED, (void *)(intptr_t)i); // nicht nach dem Ziehen
        lv_obj_add_event_cb(b, menu_drag_cb, LV_EVENT_ALL, (void *)(intptr_t)i);
        s_menu_tile[i] = b;
        // Schalter: Karte ein/aus
        lv_obj_t *sw = rect(b, MENU_TW - 10 - 34, 4, 34, 18, C_LINE);
        lv_obj_set_style_radius(sw, LV_RADIUS_CIRCLE, 0);
        lv_obj_add_flag(sw, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_clear_flag(sw, LV_OBJ_FLAG_EVENT_BUBBLE);
        lv_obj_set_ext_click_area(sw, 14);
        lv_obj_add_event_cb(sw, card_toggle_cb, LV_EVENT_CLICKED, (void *)(intptr_t)i);
        s_menu_sw[i] = sw;
        s_menu_knob[i] = rect(sw, 2, 2, 14, 14, C_TEXT2);
        lv_obj_set_style_radius(s_menu_knob[i], LV_RADIUS_CIRCLE, 0);
        lv_obj_clear_flag(s_menu_knob[i], LV_OBJ_FLAG_CLICKABLE);
    }
    menu_layout(false);
    bottom_bar(s_menu, 1, true);
    lv_obj_add_flag(s_menu, LV_OBJ_FLAG_HIDDEN);
}

// ------------------------------------------------------------------ WLAN am Display wählen
// Liste der Netze in Reichweite (stärkstes zuerst, Signal als Balken); Tippen öffnet die Passwortseite mit
// eigener Tastatur (QWERTZ, große Tasten). „Verbinden“ speichert und startet neu. Klappt die Verbindung nicht,
// öffnet sich nach etwa einer halben Minute das Setup und damit diese Auswahl wieder.
#define WF_MAX 20
#define WF_ROW_H 46
#define WF_LIST_Y 108
#define WF_LIST_H (H - 58 - WF_LIST_Y)
#define WF_KB_Y 236
#define KB_SHIFT "\xEF\x81\xA2" // Pfeil nach oben (U+F062)
#define KB_SPACE "Leertaste"
static struct {
    lv_obj_t *scr, *list_pg, *list, *status, *scan_btn;
    lv_obj_t *pw_pg, *pw_cap, *pw_ssid, *ta, *kb, *show_lbl, *msg, *busy, *busy_ssid;
    net_ap_t ap[WF_MAX];
    int n, gen, mode;
    bool manual, show, auto_open;
    char ssid[33];
} WF;

static bool wf_open(void) { return WF.scr && !lv_obj_has_flag(WF.scr, LV_OBJ_FLAG_HIDDEN); }
static void wf_hide(void) { if (WF.scr) lv_obj_add_flag(WF.scr, LV_OBJ_FLAG_HIDDEN); }

// Signalbalken (4 Stufen) rechtsbündig bis x, Unterkante y
static void wf_bars(lv_obj_t *p, int x, int y, int rssi, lv_color_t on)
{
    int lvl = rssi >= -55 ? 4 : rssi >= -65 ? 3 : rssi >= -75 ? 2 : 1;
    for (int i = 0; i < 4; i++) {
        int h = 5 + i * 3;
        lv_obj_t *b = rect(p, x - (4 - i) * 6 + 2, y - h, 4, h, i < lvl ? on : C_LINE2);
        lv_obj_set_style_radius(b, 1, 0);
        lv_obj_clear_flag(b, LV_OBJ_FLAG_CLICKABLE);
    }
}

static void wf_status(void)
{
    char b[64];
    if (net_scan_busy()) snprintf(b, sizeof(b), "Suche läuft …");
    else if (!WF.n) snprintf(b, sizeof(b), "Keine Netze gefunden – neu suchen");
    else snprintf(b, sizeof(b), "%d %s in Reichweite", WF.n, WF.n == 1 ? "Netz" : "Netze");
    if (strcmp(lv_label_get_text(WF.status), b)) lv_label_set_text(WF.status, b);
    lv_obj_set_style_opa(WF.scan_btn, net_scan_busy() ? LV_OPA_40 : LV_OPA_COVER, 0);
}

static void wf_pw_page(const char *ssid, bool manual);
static void wf_row_cb(lv_event_t *e)
{
    int i = (int)(intptr_t)lv_event_get_user_data(e);
    if (i < 0) wf_pw_page("", true);
    else if (i < WF.n) wf_pw_page(WF.ap[i].ssid, false);
}

// Liste aus WF.ap neu aufbauen
static void wf_fill(void)
{
    lv_obj_clean(WF.list);
    const int rw = W - 2 * MX;
    bool connected = net_state() == NET_CONNECTED;
    for (int i = 0; i <= WF.n; i++) {
        lv_obj_t *r = panel(WF.list, 0, i * WF_ROW_H, rw, WF_ROW_H - 6);
        lv_obj_add_flag(r, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_set_style_bg_color(r, lv_color_hex(0x161616), LV_STATE_PRESSED);
        lv_obj_add_event_cb(r, wf_row_cb, LV_EVENT_CLICKED, (void *)(intptr_t)(i < WF.n ? i : -1));
        if (i == WF.n) { // freie Eingabe (verstecktes Netz)
            txt(r, rw, &font_g20, C_TEXT2, "Anderes Netzwerk", 'l', 14, 27);
            txt(r, rw, &font_m16, C_TEXT3, "\xE2\x86\x92", 'r', rw - 14, 26);
            break;
        }
        bool cur = connected && !strcmp(WF.ap[i].ssid, g_settings.wifi_ssid);
        lv_obj_t *l = txt(r, rw, &font_g20, cur ? C_PINK : C_TEXT, WF.ap[i].ssid, 'l', 14, 27);
        lv_label_set_long_mode(l, LV_LABEL_LONG_DOT);
        lv_obj_set_size(l, rw - 14 - (cur ? 70 : 46), font_g20.line_height); // einzeilig, lange Namen mit „…“
        if (cur) txt(r, rw, &font_m16, C_PINK, LV_SYMBOL_OK, 'r', rw - 14 - 30, 26);
        wf_bars(r, rw - 12, 28, WF.ap[i].rssi, cur ? C_PINK : C_TEXT);
    }
    lv_obj_scroll_to_y(WF.list, 0, LV_ANIM_OFF);
    wf_status();
}

static void wf_load(void)
{
    WF.n = net_scan_list(WF.ap, WF_MAX);
    WF.gen = net_scan_gen();
    wf_fill();
}

static void wf_scan_cb(lv_event_t *e)
{
    net_scan_start();
    wf_status();
}

static void wf_list_page(void)
{
    lv_obj_add_flag(WF.pw_pg, LV_OBJ_FLAG_HIDDEN);
    lv_obj_clear_flag(WF.list_pg, LV_OBJ_FLAG_HIDDEN);
}

static void open_wifi(bool from_portal)
{
    WF.auto_open = from_portal;
    lv_obj_add_flag(s_cfg, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(s_menu, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(WF.busy, LV_OBJ_FLAG_HIDDEN);
    wf_list_page();
    lv_obj_clear_flag(WF.scr, LV_OBJ_FLAG_HIDDEN);
    wf_load();
    // im Setup-Modus die Liste vom Start nehmen (eine neue Suche stört kurz das Setup-WLAN fürs Handy)
    if (net_state() != NET_PORTAL || !WF.n) net_scan_start();
    wf_status();
}

static void wf_to_cfg_cb(lv_event_t *e)
{
    lv_obj_add_flag(WF.scr, LV_OBJ_FLAG_HIDDEN);
    open_cfg();
}

static void wifi_btn_cb(lv_event_t *e) { open_wifi(false); }

// Tastatur: Kleinbuchstaben, Großbuchstaben (einmal), Zahlen, Zeichen
static const char *KB_LOW[] = {"q", "w", "e", "r", "t", "z", "u", "i", "o", "p", "\n",
                               " ", "a", "s", "d", "f", "g", "h", "j", "k", "l", " ", "\n",
                               KB_SHIFT, "y", "x", "c", "v", "b", "n", "m", LV_SYMBOL_BACKSPACE, "\n",
                               "123", KB_SPACE, LV_SYMBOL_OK, ""};
static const char *KB_UP[] = {"Q", "W", "E", "R", "T", "Z", "U", "I", "O", "P", "\n",
                              " ", "A", "S", "D", "F", "G", "H", "J", "K", "L", " ", "\n",
                              KB_SHIFT, "Y", "X", "C", "V", "B", "N", "M", LV_SYMBOL_BACKSPACE, "\n",
                              "123", KB_SPACE, LV_SYMBOL_OK, ""};
static const char *KB_NUM[] = {"1", "2", "3", "4", "5", "6", "7", "8", "9", "0", "\n",
                               "-", "/", ":", ";", "(", ")", "$", "&", "@", "\"", "\n",
                               "#+=", ".", ",", "?", "!", "'", "_", "*", LV_SYMBOL_BACKSPACE, "\n",
                               "abc", KB_SPACE, LV_SYMBOL_OK, ""};
static const char *KB_SYM[] = {"[", "]", "{", "}", "#", "%", "^", "*", "+", "=", "\n",
                               "_", "\\", "|", "~", "<", ">", "`", "'", "\"", "$", "\n",
                               "123", ".", ",", "?", "!", "@", "&", "-", LV_SYMBOL_BACKSPACE, "\n",
                               "abc", KB_SPACE, LV_SYMBOL_OK, ""};
#define K1 2
#define KH (LV_BTNMATRIX_CTRL_HIDDEN | 1)
#define KF (LV_BTNMATRIX_CTRL_NO_REPEAT | LV_BTNMATRIX_CTRL_CLICK_TRIG)
static const lv_btnmatrix_ctrl_t KB_CTRL_LET[] = {K1, K1, K1, K1, K1, K1, K1, K1, K1, K1,
                                                  KH, K1, K1, K1, K1, K1, K1, K1, K1, K1, KH,
                                                  KF | 3, K1, K1, K1, K1, K1, K1, K1, 3,
                                                  KF | 4, 10, KF | LV_BTNMATRIX_CTRL_CHECKED | 6};
static const lv_btnmatrix_ctrl_t KB_CTRL_UP[] = {K1, K1, K1, K1, K1, K1, K1, K1, K1, K1,
                                                 KH, K1, K1, K1, K1, K1, K1, K1, K1, K1, KH,
                                                 KF | LV_BTNMATRIX_CTRL_CHECKED | 3, K1, K1, K1, K1, K1, K1, K1, 3,
                                                 KF | 4, 10, KF | LV_BTNMATRIX_CTRL_CHECKED | 6};
static const lv_btnmatrix_ctrl_t KB_CTRL_NUM[] = {K1, K1, K1, K1, K1, K1, K1, K1, K1, K1,
                                                  K1, K1, K1, K1, K1, K1, K1, K1, K1, K1,
                                                  KF | 3, K1, K1, K1, K1, K1, K1, K1, 3,
                                                  KF | 4, 10, KF | LV_BTNMATRIX_CTRL_CHECKED | 6};

static void wf_kb_mode(int mode)
{
    WF.mode = mode;
    lv_keyboard_set_mode(WF.kb, mode);
}

static void wf_msg(const char *s, bool err)
{
    lv_label_set_text(WF.msg, s);
    lv_obj_set_style_text_color(WF.msg, err ? C_DOWN : C_TEXT2, 0);
}

static void wf_hint(void)
{
    if (WF.manual && !WF.ssid[0]) wf_msg("Name des Netzes, Groß-/Kleinschreibung beachten", false);
    else wf_msg("Offenes Netz: leer lassen", false);
}

static void wf_submit(void)
{
    const char *t = lv_textarea_get_text(WF.ta);
    if (WF.manual && !WF.ssid[0]) { // Schritt 1: Name
        if (!t[0]) { wf_msg("Bitte den Namen des Netzes eingeben", true); return; }
        char name[33];
        strlcpy(name, t, sizeof(name));
        wf_pw_page(name, false);
        WF.manual = true;
        return;
    }
    size_t n = strlen(t);
    if (n && n < 8) { wf_msg("Mindestens 8 Zeichen", true); return; }
    lv_label_set_text(WF.busy_ssid, WF.ssid);
    lv_obj_clear_flag(WF.busy, LV_OBJ_FLAG_HIDDEN);
    lv_obj_move_foreground(WF.busy);
    net_wifi_save_restart(WF.ssid, t);
}

static void wf_kb_cb(lv_event_t *e)
{
    lv_obj_t *kb = lv_event_get_target(e);
    uint16_t id = lv_btnmatrix_get_selected_btn(kb);
    if (id == LV_BTNMATRIX_BTN_NONE) return;
    const char *t = lv_btnmatrix_get_btn_text(kb, id);
    if (!t || !t[0] || !strcmp(t, " ")) return; // unsichtbare Platzhalter
    if (!strcmp(t, KB_SHIFT)) { wf_kb_mode(WF.mode == LV_KEYBOARD_MODE_TEXT_UPPER ? LV_KEYBOARD_MODE_TEXT_LOWER : LV_KEYBOARD_MODE_TEXT_UPPER); return; }
    if (!strcmp(t, "123")) { wf_kb_mode(LV_KEYBOARD_MODE_SPECIAL); return; }
    if (!strcmp(t, "#+=")) { wf_kb_mode(LV_KEYBOARD_MODE_USER_1); return; }
    if (!strcmp(t, "abc")) { wf_kb_mode(LV_KEYBOARD_MODE_TEXT_LOWER); return; }
    if (!strcmp(t, LV_SYMBOL_OK)) { wf_submit(); return; }
    if (!strcmp(t, LV_SYMBOL_BACKSPACE)) lv_textarea_del_char(WF.ta);
    else lv_textarea_add_text(WF.ta, strcmp(t, KB_SPACE) ? t : " ");
    wf_hint();
    if (WF.mode == LV_KEYBOARD_MODE_TEXT_UPPER && strcmp(t, LV_SYMBOL_BACKSPACE)) wf_kb_mode(LV_KEYBOARD_MODE_TEXT_LOWER);
}

static void wf_show_set(bool show)
{
    WF.show = show;
    lv_textarea_set_password_mode(WF.ta, !show && !(WF.manual && !WF.ssid[0]));
    lv_label_set_text(WF.show_lbl, show ? "VERBERGEN" : "ZEIGEN");
}

static void wf_show_cb(lv_event_t *e) { wf_show_set(!WF.show); }

static void wf_back_cb(lv_event_t *e)
{
    if (WF.manual && WF.ssid[0]) { wf_pw_page("", true); return; } // zurück zur Eingabe des Namens
    wf_list_page();
}

// Passwortseite (bzw. bei „Anderes Netzwerk“ zuerst die Eingabe des Namens)
static void wf_pw_page(const char *ssid, bool manual)
{
    WF.manual = manual;
    strlcpy(WF.ssid, ssid, sizeof(WF.ssid));
    bool name = manual && !ssid[0];
    lv_label_set_text(WF.pw_cap, name ? "ANDERES NETZWERK" : "PASSWORT FÜR");
    lv_label_set_text(WF.pw_ssid, name ? "Name eingeben" : ssid);
    lv_textarea_set_text(WF.ta, "");
    lv_textarea_set_max_length(WF.ta, name ? 32 : 63);
    lv_textarea_set_placeholder_text(WF.ta, name ? "Netzwerkname" : "Passwort");
    wf_show_set(false);
    if (name) lv_obj_add_flag(lv_obj_get_parent(WF.show_lbl), LV_OBJ_FLAG_HIDDEN);
    else lv_obj_clear_flag(lv_obj_get_parent(WF.show_lbl), LV_OBJ_FLAG_HIDDEN);
    wf_kb_mode(LV_KEYBOARD_MODE_TEXT_LOWER);
    wf_hint();
    lv_obj_add_flag(WF.list_pg, LV_OBJ_FLAG_HIDDEN);
    lv_obj_clear_flag(WF.pw_pg, LV_OBJ_FLAG_HIDDEN);
}

static void build_wifi(void)
{
    WF.scr = rect(lv_scr_act(), 0, 0, W, H, C_BG);
    lv_obj_add_flag(WF.scr, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_clear_flag(WF.scr, LV_OBJ_FLAG_EVENT_BUBBLE);

    // Seite 1: Liste
    WF.list_pg = rect(WF.scr, 0, 0, W, H, C_BG);
    lv_obj_clear_flag(WF.list_pg, LV_OBJ_FLAG_CLICKABLE);
    cap(WF.list_pg, W, "WLAN", 'l', MX, 30);
    txt(WF.list_pg, W, &font_g26, C_TEXT, "Netz wählen", 'l', MX, 66);
    WF.status = txt(WF.list_pg, W, &font_m12, C_TEXT2, "", 'l', MX, 92);
    WF.scan_btn = round_btn(WF.list_pg, W - MX - 34, 38, 34, LV_SYMBOL_REFRESH, &font_m16);
    lv_obj_add_event_cb(WF.scan_btn, wf_scan_cb, LV_EVENT_CLICKED, NULL);
    WF.list = lv_obj_create(WF.list_pg);
    lv_obj_remove_style_all(WF.list);
    lv_obj_set_pos(WF.list, MX, WF_LIST_Y);
    lv_obj_set_size(WF.list, W - 2 * MX, WF_LIST_H);
    lv_obj_set_scroll_dir(WF.list, LV_DIR_VER);
    lv_obj_set_scrollbar_mode(WF.list, LV_SCROLLBAR_MODE_OFF);
    lv_obj_t *hint = txt(WF.list_pg, W, &font_m12, C_TEXT3, "Per Handy: " LV_SYMBOL_CLOSE " und QR-Code scannen", 'l', MX, H - 24);
    (void)hint;
    lv_obj_t *x = round_btn(WF.list_pg, W - MX - 34, H - 46, 34, LV_SYMBOL_CLOSE, &font_m16);
    lv_obj_add_event_cb(x, wf_to_cfg_cb, LV_EVENT_CLICKED, NULL);

    // Seite 2: Passwort mit Tastatur
    WF.pw_pg = rect(WF.scr, 0, 0, W, H, C_BG);
    lv_obj_clear_flag(WF.pw_pg, LV_OBJ_FLAG_CLICKABLE);
    WF.pw_cap = cap(WF.pw_pg, W, "", 'l', MX, 30);
    WF.pw_ssid = txt(WF.pw_pg, W, &font_g26, C_TEXT, "", 'l', MX, 66);
    lv_label_set_long_mode(WF.pw_ssid, LV_LABEL_LONG_DOT);
    lv_obj_set_size(WF.pw_ssid, W - 2 * MX - 44, font_g26.line_height);
    lv_obj_t *bk = round_btn(WF.pw_pg, W - MX - 34, 12, 34, LV_SYMBOL_CLOSE, &font_m16);
    lv_obj_add_event_cb(bk, wf_back_cb, LV_EVENT_CLICKED, NULL);

    WF.ta = lv_textarea_create(WF.pw_pg);
    lv_obj_remove_style_all(WF.ta);
    lv_obj_set_pos(WF.ta, MX, 86);
    lv_obj_set_size(WF.ta, W - 2 * MX, 50);
    lv_textarea_set_one_line(WF.ta, true);
    lv_obj_set_style_bg_opa(WF.ta, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(WF.ta, C_PANEL, 0);
    lv_obj_set_style_radius(WF.ta, 10, 0);
    lv_obj_set_style_border_width(WF.ta, 1, 0);
    lv_obj_set_style_border_color(WF.ta, C_PINK, 0);
    lv_obj_set_style_text_font(WF.ta, &font_m16, 0);
    lv_obj_set_style_text_color(WF.ta, C_TEXT, 0);
    lv_obj_set_style_pad_hor(WF.ta, 14, 0);
    lv_obj_set_style_pad_ver(WF.ta, (50 - font_m16.line_height) / 2, 0);
    lv_obj_set_style_text_color(WF.ta, C_TEXT3, LV_PART_TEXTAREA_PLACEHOLDER);
    lv_obj_set_style_border_side(WF.ta, LV_BORDER_SIDE_LEFT, LV_PART_CURSOR);
    lv_obj_set_style_border_width(WF.ta, 2, LV_PART_CURSOR);
    lv_obj_set_style_border_color(WF.ta, C_PINK, LV_PART_CURSOR);
    lv_obj_set_style_border_opa(WF.ta, LV_OPA_COVER, LV_PART_CURSOR);
    lv_obj_set_style_anim_time(WF.ta, 500, LV_PART_CURSOR);
    lv_textarea_set_password_bullet(WF.ta, "\xE2\x80\xA2");
    lv_textarea_set_password_show_time(WF.ta, 0);
    lv_obj_clear_flag(WF.ta, LV_OBJ_FLAG_CLICK_FOCUSABLE);

    WF.msg = txt(WF.pw_pg, W, &font_m12, C_TEXT2, "", 'l', MX, 164);
    lv_label_set_long_mode(WF.msg, LV_LABEL_LONG_DOT);
    lv_obj_set_size(WF.msg, W - 2 * MX - 104, font_m12.line_height);
    lv_obj_t *sp = pill(WF.pw_pg, W - MX - 96, 146, 96, 28, "", &WF.show_lbl);
    lv_obj_set_style_text_font(WF.show_lbl, &font_m12, 0);
    lv_obj_set_style_text_letter_space(WF.show_lbl, 1, 0);
    lv_obj_align(WF.show_lbl, LV_ALIGN_CENTER, 0, 0);
    lv_obj_add_event_cb(sp, wf_show_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_t *h2 = txt(WF.pw_pg, W, &font_m12, C_TEXT3, LV_SYMBOL_OK " verbindet, das Display startet neu.", 'l', MX, 208);
    lv_obj_set_style_text_font(h2, &font_m12, 0);

    WF.kb = lv_keyboard_create(WF.pw_pg);
    lv_obj_remove_event_cb(WF.kb, lv_keyboard_def_event_cb);
    lv_obj_add_event_cb(WF.kb, wf_kb_cb, LV_EVENT_VALUE_CHANGED, NULL);
    lv_obj_remove_style_all(WF.kb);
    lv_obj_set_pos(WF.kb, 0, WF_KB_Y);
    lv_obj_set_size(WF.kb, W, H - WF_KB_Y);
    lv_obj_set_style_bg_opa(WF.kb, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(WF.kb, C_BG, 0);
    lv_obj_set_style_pad_hor(WF.kb, 6, 0);
    lv_obj_set_style_pad_ver(WF.kb, 6, 0);
    lv_obj_set_style_pad_row(WF.kb, 7, 0);
    lv_obj_set_style_pad_column(WF.kb, 5, 0);
    lv_obj_set_style_bg_opa(WF.kb, LV_OPA_COVER, LV_PART_ITEMS);
    lv_obj_set_style_bg_color(WF.kb, lv_color_hex(0x1C1C1C), LV_PART_ITEMS);
    lv_obj_set_style_radius(WF.kb, 7, LV_PART_ITEMS);
    lv_obj_set_style_text_font(WF.kb, &font_m16, LV_PART_ITEMS);
    lv_obj_set_style_text_color(WF.kb, C_TEXT, LV_PART_ITEMS);
    lv_obj_set_style_bg_color(WF.kb, C_PINK, LV_PART_ITEMS | LV_STATE_PRESSED);
    lv_obj_set_style_text_color(WF.kb, C_BG, LV_PART_ITEMS | LV_STATE_PRESSED);
    lv_obj_set_style_bg_color(WF.kb, C_PINK, LV_PART_ITEMS | LV_STATE_CHECKED);
    lv_obj_set_style_text_color(WF.kb, C_BG, LV_PART_ITEMS | LV_STATE_CHECKED);
    lv_keyboard_set_map(WF.kb, LV_KEYBOARD_MODE_TEXT_LOWER, KB_LOW, KB_CTRL_LET);
    lv_keyboard_set_map(WF.kb, LV_KEYBOARD_MODE_TEXT_UPPER, KB_UP, KB_CTRL_UP);
    lv_keyboard_set_map(WF.kb, LV_KEYBOARD_MODE_SPECIAL, KB_NUM, KB_CTRL_NUM);
    lv_keyboard_set_map(WF.kb, LV_KEYBOARD_MODE_USER_1, KB_SYM, KB_CTRL_NUM);
    wf_kb_mode(LV_KEYBOARD_MODE_TEXT_LOWER);

    // Verbinden: Hinweis bis zum Neustart
    WF.busy = rect(WF.scr, 0, 0, W, H, C_BG);
    cap(WF.busy, W, "WLAN", 'l', MX, 30);
    txt(WF.busy, W, &font_g26, C_TEXT, "Verbinde …", 'l', MX, 172);
    WF.busy_ssid = txt(WF.busy, W, &font_g20, C_PINK, "", 'l', MX, 208);
    lv_label_set_long_mode(WF.busy_ssid, LV_LABEL_LONG_DOT);
    lv_obj_set_size(WF.busy_ssid, W - 2 * MX, font_g20.line_height);
    lv_obj_t *bh = txt(WF.busy, W, &font_m14, C_TEXT2,
                       "Das Display startet neu und verbindet sich. Passt das Passwort nicht, erscheint die Auswahl "
                       "nach etwa einer halben Minute wieder.", 'l', MX, 252);
    lv_label_set_long_mode(bh, LV_LABEL_LONG_WRAP);
    lv_obj_set_width(bh, W - 2 * MX);
    lv_obj_add_flag(WF.busy, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(WF.pw_pg, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(WF.scr, LV_OBJ_FLAG_HIDDEN);
}

// im Takt der Oberfläche: neue Suchergebnisse übernehmen
static void wifi_tick(void)
{
    if (!wf_open()) return;
    if (net_scan_gen() != WF.gen && !lv_obj_has_flag(WF.pw_pg, LV_OBJ_FLAG_HIDDEN)) WF.gen = net_scan_gen(); // nicht beim Tippen umbauen
    if (net_scan_gen() != WF.gen) wf_load();
    else wf_status();
}

#ifdef CONFIG_DECK_SNAPSHOT
// Testhilfe: Liste mit Beispielnetzen bzw. Passwortseite mit eingetipptem Passwort
static void wifi_test(int step)
{
    static const struct { const char *s; int r; } demo[] = {
        {"FRITZ!Box 7590 KL", -48}, {"Vodafone-5G-A7F2", -61}, {"Magenta_Gast", -68},
        {"Satoshis Nakamoto Netzwerk im Erdgeschoss", -72}, {"o2-WLAN42", -79}, {"DIRECT-HP-Drucker", -84}, {"Nachbar", -88}};
    lv_obj_add_flag(s_cfg, LV_OBJ_FLAG_HIDDEN);
    lv_obj_clear_flag(WF.scr, LV_OBJ_FLAG_HIDDEN);
    if (step == 0) {
        WF.n = sizeof(demo) / sizeof(demo[0]);
        for (int i = 0; i < WF.n; i++) {
            strlcpy(WF.ap[i].ssid, demo[i].s, sizeof(WF.ap[i].ssid));
            WF.ap[i].rssi = demo[i].r;
        }
        WF.gen = net_scan_gen();
        wf_list_page();
        wf_fill();
    } else if (step == 1) {
        wf_pw_page(demo[0].s, false);
        lv_textarea_set_text(WF.ta, "satoshi21");
        wf_kb_mode(LV_KEYBOARD_MODE_TEXT_UPPER);
    } else lv_obj_add_flag(WF.scr, LV_OBJ_FLAG_HIDDEN);
}
#endif

// Seitenwechsel und Nachtmodus
static void auto_tick(void)
{
    uint32_t idle = lv_disp_get_inactive_time(NULL);
    bool overlay = !lv_obj_has_flag(s_cfg, LV_OBJ_FLAG_HIDDEN) || !lv_obj_has_flag(s_menu, LV_OBJ_FLAG_HIDDEN) || wf_open();
    static int64_t last_rot = 0;
    int64_t now = esp_timer_get_time() / 1000;
    if (s_booting) last_rot = now; // erste Karte nach dem Boot-Screen voll stehen lassen
#ifdef CONFIG_DECK_SNAPSHOT
    last_rot = now; // Aufnahmen nicht durch Blättern stören
#endif
    if (g_settings.rotate_s && !s_booting && !overlay && !K.scrub && !SW.down && idle >= g_settings.rotate_s * 1000u &&
        now - last_rot >= g_settings.rotate_s * 1000) {
        last_rot = now;
        car_go(1);
    }
    static int cur = -1, tint = -1;
    int want = g_settings.brightness;
    bool night = idle > 30000 && !s_toast_until && night_window();
    // Nachtmodus: schwache Beleuchtung, alles in einer sanften Farbe; Berührung weckt
    int want_tint = night && g_settings.night_color < NIGHT_COLORS ? g_settings.night_color : -1;
    if (night) want = NIGHT_BRIGHT;
    if (want != cur) { cur = want; board_set_brightness(want); }
    if (want_tint != tint) {
        tint = want_tint;
        board_set_tint(tint >= 0, tint >= 0 ? NIGHT_COLOR_RGB[tint] : 0);
        lv_obj_invalidate(lv_scr_act());
        lv_obj_invalidate(lv_layer_top());
    }
}

// ------------------------------------------------------------------ Regie, Alter der Daten, Akzentfarbe, Einstellungen im Betrieb

static bool overlay_open(void) { return !lv_obj_has_flag(s_cfg, LV_OBJ_FLAG_HIDDEN) || !lv_obj_has_flag(s_menu, LV_OBJ_FLAG_HIDDEN) || wf_open(); }

// Kleine Pille über den Karten: unten der Anlass der Regie, oben das Alter der Daten. Lässt Berührungen durch.
// Liegt auf dem Bildschirm selbst (nach den Karten und Einstellungen angelegt, also darüber), damit sie auch
// in den Aufnahmen des Screenshot-Modus erscheint.
static lv_obj_t *s_rg, *s_rg_lbl, *s_stale, *s_stale_lbl;
static int64_t s_rg_until;

static lv_obj_t *pill_create(lv_obj_t **lbl, lv_color_t dot, lv_color_t border)
{
    lv_obj_t *p = rect(lv_scr_act(), 0, 0, 60, 24, C_BG);
    lv_obj_set_style_bg_opa(p, LV_OPA_TRANSP, 0); // Hochformat: schlichte Zeile im freien Streifen über den Überschriften
    lv_obj_clear_flag(p, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_clear_flag(rect(p, 10, 9, 5, 5, dot), LV_OBJ_FLAG_CLICKABLE);
    *lbl = cap(p, 60, "", 'l', 22, 16);
    lv_obj_set_style_text_color(*lbl, C_TEXT, 0);
    lv_obj_add_flag(p, LV_OBJ_FLAG_HIDDEN);
    return p;
}

// Text setzen und die Pille mittig auf cx zeigen
static void pill_show(lv_obj_t *p, lv_obj_t *lbl, const char *text, int cx, int y)
{
    lv_label_set_text(lbl, text);
    lv_obj_update_layout(lbl);
    int w = 22 + lv_obj_get_width(lbl) + 11;
    lv_obj_set_size(p, w, 24);
    lv_obj_set_pos(p, cx - w / 2, y);
    lv_obj_clear_flag(p, LV_OBJ_FLAG_HIDDEN);
}

// Karte zum Ereignis (Reihenfolge wie regie_ev_t)
static const uint8_t RG_CARD[RG_N] = {CARD_NEWBLOCK, 0, 6, 10, 12, CARD_NEWS, CARD_WEATHER, 7};

// Ereignis zeigen: für 15 s zur Karte (danach zurück), unten steht kurz der Anlass
static void regie_show(const regie_hit_t *h)
{
    int card = RG_CARD[h->ev];
    if (h->ev == RG_SHARE && !card_on(card)) card = 10; // ohne Lotterie-Karte: Bitaxe
    if (!card_on(card)) return;
    if (card != s_cur) note_jump(card);
    lv_obj_add_flag(s_seg_box, LV_OBJ_FLAG_HIDDEN); // die Pille steht im selben Streifen
    if (h->ev == RG_SHARE && strstr(h->text, "REKORD")) fireworks();
    pill_show(s_rg, s_rg_lbl, h->text, W / 2, -3);
    lv_obj_fade_in(s_rg, 250, 0);
    s_rg_until = esp_timer_get_time() / 1000 + 6000;
}

static void regie_tick(deck_data_t *d)
{
    static int n;
    int64_t ms = esp_timer_get_time() / 1000;
    if (s_rg_until && (ms > s_rg_until || overlay_open())) {
        lv_obj_add_flag(s_rg, LV_OBJ_FLAG_HIDDEN);
        s_rg_until = 0;
    }
#ifdef CONFIG_DECK_SNAPSHOT
    if (n >= 0) return; // Aufnahmen nicht durch Sprünge stören
#endif
    if (++n % 4) return; // alle 2 s
    bool quiet = night_window() || !net_time_valid();
    regie_feed(d, g_settings.currency, ms, time(NULL), quiet);
    regie_hit_t h;
    if (!g_settings.regie_on) { // aus: Vorgemerktes verwerfen
        regie_take(ms, 0, &h);
        return;
    }
    // nur, wenn gerade niemand am Display ist und nichts anderes läuft; sonst bleibt es bis zu 3 min vorgemerkt
    bool idle = !s_booting && !overlay_open() && !SW.down && !K.scrub && !quiet && !s_note_t0 && !s_toast_until && !s_rg_until &&
                ms - s_note_end > 20000 && lv_disp_get_inactive_time(NULL) > 15000;
    if (idle && regie_take(ms, g_settings.regie_mask, &h)) regie_show(&h);
}

// Alter der Daten: Pille oben, wenn der letzte erfolgreiche Abruf für die aktuelle Karte zu lange her ist
#ifdef CONFIG_DECK_SNAPSHOT
static const char *s_stale_test; // Screenshot-Modus: fester Text
#endif
static void stale_tick(deck_data_t *d)
{
    static int64_t offline_since;
    int64_t ms = esp_timer_get_time() / 1000;
    int64_t age = -1, limit = 4 * 60000; // age -1: Karte ohne Internet-Daten oder mit eigener Anzeige
    bool never = false;
    switch (s_cur) {
    case 0: case 1: never = !d->price_ms; age = ms - d->price_ms; break;
    case 2: never = !d->chart_ms; age = ms - d->chart_ms; limit = 20 * 60000; break;
    case 3: case CARD_NEWBLOCK: case 6: case 7: never = !d->net_ms; age = ms - d->net_ms; break;
    case CARD_NEWS: never = !d->news.updated; age = (int64_t)(time(NULL) - d->news.updated) * 1000; limit = 30 * 60000; break;
    }
    if (net_state() == NET_CONNECTED) offline_since = 0;
    else if (!offline_since) offline_since = ms;
    char b[32] = "";
    if (age >= 0 && !s_booting && !overlay_open() && !s_animating && !SW.drag && !s_rg_until) { // Regie hat Vorrang
        if (offline_since && ms - offline_since > 20000) strlcpy(b, "KEIN WLAN", sizeof(b));
        else if (never) strlcpy(b, ms > 90000 ? "KEINE DATEN" : "", sizeof(b));
        else if (age > limit) {
            int min = (int)(age / 60000);
            if (min < 90) snprintf(b, sizeof(b), "VOR %d MIN", min);
            else snprintf(b, sizeof(b), "VOR %d STD", min / 60);
        }
#ifdef CONFIG_DECK_SNAPSHOT
        b[0] = 0;
        if (s_stale_test) strlcpy(b, s_stale_test, sizeof(b));
#endif
    }
    bool hidden = lv_obj_has_flag(s_stale, LV_OBJ_FLAG_HIDDEN);
    if (!b[0]) {
        if (!hidden) lv_obj_add_flag(s_stale, LV_OBJ_FLAG_HIDDEN);
    } else if (hidden || strcmp(lv_label_get_text(s_stale_lbl), b)) pill_show(s_stale, s_stale_lbl, b, W / 2, -3);
}

// Akzentfarbe aus der Liste setzen (nur die Werte; beim Start vor dem Aufbau der Oberfläche)
static void accent_set(int idx)
{
    uint32_t rgb = ACCENT_RGB[idx >= 0 && idx < ACCENTS ? idx : 0];
    s_acc = lv_color_hex(rgb);
    s_acc_dim = lv_color_mix(s_acc, C_BG, 122); // wie #7A6464 zu #FFD4D4
    snprintf(s_acc_hex, sizeof(s_acc_hex), "%06X", (unsigned)rgb);
}

// alle lokalen Farben eines Objekts und seiner Kinder von der alten auf die neue Akzentfarbe umstellen
static void restyle(lv_obj_t *o, const lv_color_t *from, const lv_color_t *to)
{
    static const lv_style_prop_t props[] = {LV_STYLE_BG_COLOR, LV_STYLE_TEXT_COLOR, LV_STYLE_BORDER_COLOR, LV_STYLE_LINE_COLOR,
                                            LV_STYLE_OUTLINE_COLOR};
    for (uint32_t i = 0; i < o->style_cnt; i++) {
        if (!o->styles[i].is_local) continue;
        for (unsigned p = 0; p < sizeof(props) / sizeof(props[0]); p++) {
            lv_style_value_t v;
            if (lv_style_get_prop(o->styles[i].style, props[p], &v) != LV_STYLE_RES_FOUND) continue;
            for (int k = 0; k < 2; k++)
                if (v.color.full == from[k].full) {
                    v.color = to[k];
                    lv_style_set_prop(o->styles[i].style, props[p], v);
                    break;
                }
        }
    }
    uint32_t n = lv_obj_get_child_cnt(o);
    for (uint32_t i = 0; i < n; i++) restyle(lv_obj_get_child(o, i), from, to);
}

// alles neu zeichnen, was Farben oder Einstellungen in Bildern und gefärbtem Text trägt
static void redraw_all(void)
{
    v_price = v_chart = v_net = v_miner = v_cost = v_cost_p = v_wx = v_news = v_hb = UINT32_MAX;
    s_card_h = 0;
    L.ver = 0;
    s_trend_key = INT32_MIN;
}

// Akzentfarbe im Betrieb wechseln
static void accent_apply(int idx)
{
    lv_color_t from[2] = {s_acc, s_acc_dim};
    accent_set(idx);
    lv_color_t to[2] = {s_acc, s_acc_dim};
    if (from[0].full == to[0].full) return;
    restyle(lv_scr_act(), from, to);
    restyle(lv_layer_top(), from, to);
    lv_obj_report_style_change(NULL);
    for (int i = 0; i < s_c8_n; i++) {
        canvas8_accent(s_c8[i]);
        lv_obj_invalidate(s_c8[i]->cv);
    }
    if (LD.built) ld_palette(); // eigene Paletten (Trendfarbe, Mini-Kurven)
    nw_palette();
    redraw_all();
}

static volatile bool s_settings_dirty;
void ui_settings_changed(void) { s_settings_dirty = true; }

// Einstellungen von der Browser-Seite übernehmen, ohne Neustart (läuft im Takt der Oberfläche)
static void settings_apply(void)
{
    board_set_flip(g_settings.flip);
    accent_apply(g_settings.accent);
    clock_style_apply();
    if (!card_on(s_cur)) car_jump(card_step(s_cur, 1), false);
    redraw_all(); // Chart-Fläche, Strompreis …
    regie_reset(); // Vergleichswerte passen evtl. nicht mehr (News-Quelle)
    if (T_regie.on != g_settings.regie_on) toggle_set(&T_regie, g_settings.regie_on, false);
    ESP_LOGI("ui", "Einstellungen übernommen (ohne Neustart)");
}

static void ui_timer_cb(lv_timer_t *t)
{
    static int ticks = 0;
    if (s_settings_dirty) {
        s_settings_dirty = false;
        settings_apply();
    }
    data_lock();
    deck_data_t *d = data_get();
    update_price(d);
    update_chart(d);
    update_network(d);
    update_miner(d);
    update_cost(d);
    clock_trend(d);
    update_weather(d);
    update_news(d);
    update_hashboard(d);
    update_halving(d);
    if (ticks % 10 == 0) update_age(d);
    regie_tick(d);
    stale_tick(d);
    data_unlock();
    if (ticks % 2 == 0) update_clock();
    toast_tick();
    note_tick(overlay_open());
    auto_tick();
    ota_tick();
    // Ohne WLAN: Konfiguration mit Einrichtungs-QR-Code öffnen
    static bool portal_shown = false;
    if (!portal_shown && net_state() == NET_PORTAL) {
        portal_shown = true;
        open_wifi(true); // Netz gleich am Display wählen (per Handy: Einstellungen)
    }
    if (portal_shown && net_state() == NET_CONNECTED && !lv_obj_has_flag(s_cfg, LV_OBJ_FLAG_HIDDEN) && ticks % 4 == 0) open_cfg();
    // wieder verbunden, während die Auswahl von selbst offen ist und niemand tippt: schließen
    if (WF.auto_open && wf_open() && net_state() == NET_CONNECTED && lv_obj_has_flag(WF.pw_pg, LV_OBJ_FLAG_HIDDEN)) {
        WF.auto_open = false;
        wf_hide();
    }
    wifi_tick();
    ticks++;
}

// ------------------------------------------------------------------ Rahmen

#ifdef CONFIG_DECK_SNAPSHOT
#include "mbedtls/base64.h"
// Aufnahmen brauchen 300 KB am Stück – einmal früh reservieren, bevor der Speicher zerstückelt
static uint8_t *s_snap_buf;
static lv_img_dsc_t s_snap_dsc;
static lv_img_dsc_t *snap_take(lv_obj_t *obj)
{
    if (!s_snap_buf) s_snap_buf = heap_caps_malloc(W * H * 2, MALLOC_CAP_SPIRAM);
    if (!s_snap_buf || lv_snapshot_take_to_buf(obj, LV_IMG_CF_TRUE_COLOR, &s_snap_dsc, s_snap_buf, W * H * 2) != LV_RES_OK) return NULL;
    return &s_snap_dsc;
}
// Layout-Prüfung: sichtbare Texte einer Karte, die sich überlappen oder über den Rand ragen, als „LAY …“
// ausgeben (tools/snapshots.py schreibt sie nach layout.txt). Kästen 2 px kleiner, weil Zeilenhöhen
// über die Glyphen hinausreichen.
static bool lay_visible(lv_obj_t *o)
{
    for (; o; o = lv_obj_get_parent(o))
        if (lv_obj_has_flag(o, LV_OBJ_FLAG_HIDDEN) || lv_obj_get_style_opa(o, 0) < 10) return false;
    return true;
}

static int lay_collect(lv_obj_t *o, lv_obj_t **out, int n, int max)
{
    uint32_t cnt = lv_obj_get_child_cnt(o);
    for (uint32_t i = 0; i < cnt; i++) {
        lv_obj_t *c = lv_obj_get_child(o, i);
        if (lv_obj_check_type(c, &lv_label_class)) {
            const char *t = lv_label_get_text(c);
            if (n < max && t && t[0] && lay_visible(c) && lv_obj_get_style_text_opa(c, 0) > 10) out[n++] = c;
        } else n = lay_collect(c, out, n, max);
    }
    return n;
}

// Textbreite ohne Farbcodes; Kasten eines Labels mit automatischer Breite auf den Text kürzen
static void lay_box(lv_obj_t *l, lv_area_t *a)
{
    lv_obj_get_coords(l, a);
    if (lv_label_get_long_mode(l) == LV_LABEL_LONG_WRAP || lv_label_get_long_mode(l) == LV_LABEL_LONG_DOT) return;
    lv_point_t sz;
    const lv_font_t *f = lv_obj_get_style_text_font(l, 0);
    lv_txt_get_size(&sz, lv_label_get_text(l), f, lv_obj_get_style_text_letter_space(l, 0), lv_obj_get_style_text_line_space(l, 0),
                    LV_COORD_MAX, lv_label_get_recolor(l) ? LV_TEXT_FLAG_RECOLOR : LV_TEXT_FLAG_NONE);
    lv_text_align_t al = lv_obj_get_style_text_align(l, 0);
    int w = a->x2 - a->x1 + 1;
    if (sz.x < w) {
        if (al == LV_TEXT_ALIGN_CENTER) a->x1 += (w - sz.x) / 2;
        else if (al == LV_TEXT_ALIGN_RIGHT) a->x1 += w - sz.x;
        a->x2 = a->x1 + sz.x - 1;
    }
}

static void lay_check(lv_obj_t *root, int sid)
{
    static lv_obj_t *ls[80];
    int n = lay_collect(root, ls, 0, 80);
    n = lay_collect(s_rg, ls, n, 80);    // Einblendungen über den Karten
    n = lay_collect(s_stale, ls, n, 80);
    for (int i = 0; i < n; i++) {
        lv_area_t a;
        lay_box(ls[i], &a);
        if (a.x1 < 0 || a.x2 >= W || a.y1 < 0 || a.y2 >= H) printf("LAY %d RAND „%.40s“ %d,%d–%d,%d\n", sid, lv_label_get_text(ls[i]), a.x1, a.y1, a.x2, a.y2);
        for (int k = i + 1; k < n; k++) {
            lv_area_t b;
            lay_box(ls[k], &b);
            if (a.x1 < b.x2 - 1 && b.x1 < a.x2 - 1 && a.y1 + 2 < b.y2 - 2 && b.y1 + 2 < a.y2 - 2)
                printf("LAY %d UEBER „%.30s“ / „%.30s“\n", sid, lv_label_get_text(ls[i]), lv_label_get_text(ls[k]));
        }
    }
}

// Screenshot-Modus: nach dem Laden der Live-Daten jede Karte (+ Einstellungen, Menü) über USB ausgeben
static void bench_cb(lv_timer_t *t)
{
    static int idx = -1, wait = 0, row = -1, ticks = 0, sid = 0;
    static lv_img_dsc_t *snap;
    static const int ba_at[4] = {700, 1250, 1900, 3500}; // Block-Animation: Aufnahmezeitpunkte (ms)
    static const int ld_at[2] = {450, 1300};         // Uhr: Aufnahmen während und nach dem Wechsel (ms)
    static const double tr_chg[2] = {2.34, -1.45};   // Uhr mit Trend rauf / runter
    ticks++;
    if (idx >= N_TILES + 3 + 4 + NIGHT_COLORS + 2 + 2 + 5) return;
    if (idx < 0) {
        deck_data_t *d = data_get();
        bool ready = d->price_ok && d->net_ok && d->chart_ok;
        if (s_booting || (!ready && ticks < 900)) return; // erst nach dem Boot-Screen (sein Puffer ist dann frei)
        idx = 0;
        car_jump(idx, false);
        wait = 0;
        return;
    }
    if (row < 0) {
        int k = idx - (N_TILES + 3); // davor: Karten, Einstellungen, Menü, Menü beim Ziehen
        if (k >= 4 + NIGHT_COLORS + 4) { // Akzentfarbe im Betrieb wechseln, Regie-Einblendung, Alter der Daten
            int q = k - 4 - NIGHT_COLORS - 4;
            if (wait++ == 0) {
                if (q == 0) {
                    accent_apply(1);
                    car_jump(CARD_NEWBLOCK, false);
                } else if (q == 1) {
                    accent_apply(4);
                    car_jump(0, false);
                    regie_hit_t h = {RG_PRICE, "KURS +1,2 % IN 15 MIN"};
                    regie_show(&h);
                } else if (q == 2) {
                    accent_apply(g_settings.accent);
                    s_rg_until = 1;
                    s_stale_test = "VOR 12 MIN";
                } else { // WLAN am Display: Liste, Passwort mit Tastatur
                    s_stale_test = NULL;
                    wifi_test(q - 3);
                }
                return;
            }
            if (wait < 36) return;
        } else if (k >= 4 + NIGHT_COLORS + 2) { // Uhr mit 24h-Trend rauf bzw. runter
            if (wait++ == 0) {
                car_jump(8, false);
                clock_trend_apply(tr_chg[k - 4 - NIGHT_COLORS - 2]);
                return;
            }
            if (wait < 12) return;
        } else if (k >= 4 + NIGHT_COLORS) { // LED-Uhr: 12:59 → 13:00
            static int64_t t0;
            int64_t now = esp_timer_get_time() / 1000;
            if (wait++ == 0) {
                car_jump(8, false);
                return;
            }
            if (wait == 10) {
                ld_test(12, 59);
                t0 = now;
                return;
            }
            if (wait < 10 || now - t0 < ld_at[k - 4 - NIGHT_COLORS]) return;
        } else if (k >= 4) { // Nachtfarben: Preiskarte, umgerechnet wie beim Übertragen ans Display
            if (wait++ == 0) {
                car_jump(0, false);
                return;
            }
            if (wait < 20) return;
        } else if (k >= 0) { // Block-Animation jeweils neu starten und zum Zeitpunkt k aufnehmen
            static int64_t t0;
            int64_t now = esp_timer_get_time() / 1000;
            if (wait++ == 0) {
                car_jump(CARD_NEWBLOCK, false);
                data_lock();
                deck_data_t *d = data_get();
                uint32_t h = d->height ? d->height : 920000;
                block_anim_show(h - 1, h, d->blocks_n ? d->blocks[0].pool : "", d->blocks_n ? d->blocks[0].tx_count : 0,
                                d->blocks_n ? d->blocks[0].reward_btc : 0, d->blocks_n ? d->blocks[0].timestamp : 0);
                data_unlock();
                t0 = now;
                return;
            }
            if (now - t0 < ba_at[k]) return;
        } else if (++wait < 20) return;
        sid = k >= 4 + NIGHT_COLORS + 4 ? 80 + k - 4 - NIGHT_COLORS - 4
            : k >= 4 + NIGHT_COLORS + 2 ? 70 + k - 4 - NIGHT_COLORS - 2
            : k >= 4 + NIGHT_COLORS     ? 60 + k - 4 - NIGHT_COLORS
            : k >= 4                    ? 50 + k - 4
            : k >= 0                    ? 30 + k
                                        : idx;
        if (sid >= 83) lay_check(WF.scr, sid);
        if (idx < N_TILES) lay_check(s_card[idx], sid);
        else if (idx <= N_TILES + 1) lay_check(idx == N_TILES ? s_cfg : s_menu, sid);
        snap = snap_take(lv_scr_act());
        if (!snap) { printf("SNAPERR %d\n", sid); idx++; wait = 0; return; }
        if (k >= 4 && k < 4 + NIGHT_COLORS) {
            board_set_tint(true, NIGHT_COLOR_RGB[k - 4]);
            board_tint_buf((void *)snap->data, snap->header.w * snap->header.h);
            board_set_tint(false, 0);
        }
        printf("\nSNAP %d %d %d\n", sid, (int)snap->header.w, (int)snap->header.h);
        row = 0;
    }
    static unsigned char out[480 * 2 * 8 * 4 / 3 + 8];
    for (int k = 0; k < 8 && row < (int)snap->header.h; k++, row++) {
        size_t olen = 0;
        mbedtls_base64_encode(out, sizeof(out), &olen, snap->data + row * snap->header.w * 2, snap->header.w * 2);
        out[olen] = 0;
        printf("R%d %s\n", row, out);
    }
    if (row >= (int)snap->header.h) {
        printf("SNAPEND %d\n", sid);
        
        snap = NULL;
        row = -1;
        wait = 0;
        ++idx;
        if (idx < N_TILES) car_jump(idx, false);
        else if (idx == N_TILES) open_cfg();
        else if (idx == N_TILES + 1) open_menu();
        else if (idx == N_TILES + 2) menu_drag_test(true);
        else if (idx == N_TILES + 3) { menu_drag_test(false); overlay_close(); }
    }
}
#elif defined(CONFIG_DECK_PERF_BENCH)
// Messmodus: jede Karte 1,5 s ständig neu zeichnen (Ø Renderzeit), danach echtes Blättern
extern volatile uint32_t g_perf_sum, g_perf_n;
static void bench_cb(lv_timer_t *t)
{
    static int idx = -1, frame = 0, k = 0, dir = 1;
    if (idx < N_TILES) {
        if (frame == 0) {
            idx++;
            if (idx < N_TILES) car_jump(idx, false);
        }
        if (idx >= N_TILES) return;
        if (frame == 3) { g_perf_sum = 0; g_perf_n = 0; }
        lv_obj_invalidate(lv_scr_act());
        if (++frame >= 30) {
            printf("BENCH Karte %d: %lu ms\n", idx, (unsigned long)(g_perf_n ? g_perf_sum / g_perf_n : 0));
            frame = 0;
        }
        return;
    }
    if (++frame % 25 == 0) {
        (void)k;
        (void)dir;
        car_go(1);
    }
}
#endif


// ------------------------------------------------------------------ Boot-Screen (bis alle Daten geladen sind)
// Pixel fallen von oben und stapeln sich zum Mosaik, Schriftzug blendet ein, darunter der echte
// Startvorgang (Display, WLAN, Bitaxe, Kurs, Block). Ein Tippen überspringt ihn.
#define BOOT_MAX_MS 45000 // höchstens so lange, falls etwas nicht lädt
#define BC 8 // Mosaik-Zelle
#define BOOT_COLS (W / BC)                           // Mosaik: 40 × 60 Zellen (Hochformat)
#define BOOT_ROWS (H / BC)
#define BOOT_BAND 16                                 // Reihen des Mosaiks oben (darunter der Text)
#define BOOT_FALL 480                                // Fallzeit einer Zelle (ms)
#define BOOT_STEP 60                                 // Versatz je Reihe: die unteren landen zuerst
#define BOOT_FALL_END ((BOOT_BAND + 1) * BOOT_STEP + 420 + BOOT_FALL) // bis dahin sind alle gelandet
static struct {
    lv_obj_t *scr, *word, *sub, *ver, *row_v[5], *row_d[5], *cells[55];
    canvas_t mos;
    lv_timer_t *tm;
    int64_t t0;
    bool closing;
    uint8_t target[BOOT_COLS * BOOT_ROWS]; // Ziel-Helligkeit je Zelle
    uint8_t cur[BOOT_COLS * BOOT_ROWS];
} BS;

static void boot_fade_exec(void *var, int32_t v) { lv_obj_set_style_opa(var, (lv_opa_t)v, 0); }
static void boot_done(lv_anim_t *a)
{
    lv_timer_del(BS.tm);
    lv_obj_del(BS.scr);
    heap_caps_free(BS.mos.buf); // 300 KB Mosaik-Puffer wieder freigeben
    BS.mos.buf = NULL;
    BS.scr = NULL;
    s_booting = false;
    ESP_LOGI("ui", "Boot fertig: PSRAM frei %u KB, größter Block %u KB, intern frei %u KB",
             (unsigned)(heap_caps_get_free_size(MALLOC_CAP_SPIRAM) / 1024),
             (unsigned)(heap_caps_get_largest_free_block(MALLOC_CAP_SPIRAM) / 1024),
             (unsigned)(heap_caps_get_free_size(MALLOC_CAP_INTERNAL) / 1024));
}

static void boot_close(void)
{
    if (BS.closing) return;
    BS.closing = true;
    lv_anim_t a;
    lv_anim_init(&a);
    lv_anim_set_var(&a, BS.scr);
    lv_anim_set_exec_cb(&a, boot_fade_exec);
    lv_anim_set_values(&a, LV_OPA_COVER, LV_OPA_TRANSP);
    lv_anim_set_time(&a, 450);
    lv_anim_set_path_cb(&a, lv_anim_path_ease_in);
    lv_anim_set_ready_cb(&a, boot_done);
    lv_anim_start(&a);
}

static void boot_tap_cb(lv_event_t *e) { boot_close(); }

static void boot_row(int i, const char *val, bool ok)
{
    lv_label_set_text(BS.row_v[i], val);
    lv_obj_set_style_text_color(BS.row_v[i], ok ? C_TEXT : C_TEXT3, 0);
    lv_obj_set_style_bg_color(BS.row_d[i], ok ? C_PINK : C_LINE, 0);
}

static void boot_tick(lv_timer_t *t)
{
    if (!BS.scr || BS.closing) return;
    int64_t ms = esp_timer_get_time() / 1000 - BS.t0;
    const int cols = BOOT_COLS, rows = BOOT_ROWS;
    bool dirty = false;
    if (ms < BOOT_FALL_END + 66) {
        // Mosaik: jede Zelle fällt von oben auf ihren Platz (schneller werdend), die unteren Reihen zuerst
        lv_canvas_fill_bg(BS.mos.cv, C_BG, LV_OPA_COVER);
        for (int r = 0; r < rows; r++)
            for (int c = 0; c < cols; c++) {
                int i = r * cols + c;
                if (!BS.target[i]) continue;
                int start = (BOOT_BAND - r) * BOOT_STEP + (int)(hash2(c, r) % 420);
                if (ms < start) continue;
                float p = (ms - start) / (float)BOOT_FALL;
                if (p > 1) p = 1;
                int y = -BC + (int)((r * BC + BC) * p * p);
                fill_box(&BS.mos, c * BC, y, BC - 1, BC - 1, BS.target[i] == 255 ? C_PINK : gray(BS.target[i]));
                BS.cur[i] = p >= 1 ? BS.target[i] : 0;
            }
        lv_obj_invalidate(BS.mos.cv);
    } else {
        // Ende des Falls: einmal das fertige Mosaik zeichnen (falls Bilder ausgefallen sind)
        static bool landed = false;
        if (!landed) {
            landed = true;
            lv_canvas_fill_bg(BS.mos.cv, C_BG, LV_OPA_COVER);
            for (int i = 0; i < cols * rows; i++) {
                BS.cur[i] = BS.target[i];
                if (BS.target[i])
                    fill_box(&BS.mos, (i % cols) * BC, (i / cols) * BC, BC - 1, BC - 1,
                             BS.target[i] == 255 ? C_PINK : gray(BS.target[i]));
            }
            dirty = true;
        }
    }
    // danach leichtes Flackern
    if (ms >= BOOT_FALL_END + 66)
    for (int r = 0; r < rows; r++)
        for (int c = 0; c < cols; c++) {
            int i = r * cols + c;
            int want = BS.target[i];
            if (ms > 3500 && BS.target[i] && (hash2(c * 7 + (int)(ms / 180), r) % 97) == 0) want = BS.target[i] / 3; // Flackern
            int v = BS.cur[i];
            if (v != want) {
                v += (want - v) / 3 + (want > v ? 1 : -1);
                if ((want > BS.cur[i] && v > want) || (want < BS.cur[i] && v < want)) v = want;
                BS.cur[i] = v;
                lv_color_t col = BS.target[i] == 255 ? lv_color_mix(C_PINK, C_BG, v) : gray(v);
                if (BS.target[i] == 255 && v < 255) col = lv_color_mix(C_PINK, C_BG, v);
                fill_box(&BS.mos, c * BC, r * BC, BC - 1, BC - 1, BS.target[i] == 255 ? col : gray(v));
                dirty = true;
            }
        }
    if (dirty) lv_obj_invalidate(BS.mos.cv);

    // Schriftzug einblenden
    int wo = ms < 1400 ? 0 : ms > 2400 ? 255 : (int)((ms - 1400) * 255 / 1000);
    lv_obj_set_style_text_opa(BS.word, wo, 0);
    lv_obj_set_style_text_opa(BS.sub, wo, 0);
    lv_obj_set_style_text_opa(BS.ver, wo, 0);

    // Startvorgang mit echten Daten: Zeilen erscheinen gestaffelt, der Screen bleibt,
    // bis alles geladen ist (mind. 4,5 s für die Animation, höchstens 45 s)
    char b[64], n[24];
    bool ok[5] = {true, false, false, false, false};
    char ip[20];
    net_ip(ip, sizeof(ip));
    net_state_t st = net_state();
    if (st == NET_PORTAL) {
        if (ms > 3000) { boot_close(); return; } // Einrichtung öffnet sich
    }
    if (ms > 2400) boot_row(0, "320 × 480 · LVGL 8.4", true);
    if (st == NET_CONNECTED && net_time_valid()) { ok[1] = true; snprintf(b, sizeof(b), "%s · %s", g_settings.wifi_ssid, ip); }
    else snprintf(b, sizeof(b), st == NET_CONNECTED ? "Uhrzeit …" : "verbinde …");
    if (ms > 2900) boot_row(1, b, ok[1]);
    data_lock();
    deck_data_t *d = data_get();
    miner_t *m = &d->miners[0];
    if (!g_settings.bitaxe_host[0][0]) { ok[2] = d->miner_n > 0; snprintf(b, sizeof(b), "Demo"); }
    else if (d->miner_n && m->mode == MINER_ONLINE) {
        ok[2] = true;
        fmt_de(n, sizeof(n), m->hashrate_gh / 1000, 2);
        snprintf(b, sizeof(b), "%s TH/s · %s", n, m->host);
    } else if (d->miner_n && m->mode == MINER_OFFLINE) { ok[2] = true; snprintf(b, sizeof(b), "nicht erreichbar · %s", m->host); }
    else snprintf(b, sizeof(b), "suche %s …", g_settings.bitaxe_host[0]);
    if (ms > 3400) boot_row(2, b, ok[2]);
    if (d->price_ok && d->chart_ok) {
        ok[3] = true;
        fmt_de(n, sizeof(n), g_settings.currency ? d->eur : d->usd, 0);
        snprintf(b, sizeof(b), "%s %s · Chart %s", n, settings_cur(), RANGE_NAMES[d->chart_range]);
    } else snprintf(b, sizeof(b), d->price_ok ? "Chart …" : "lade …");
    if (ms > 3900) boot_row(3, b, ok[3]);
    if (d->net_ok) { ok[4] = true; snprintf(b, sizeof(b), "%u · Gebühren · Difficulty", (unsigned)d->height); }
    else snprintf(b, sizeof(b), "lade …");
    if (ms > 4400) boot_row(4, b, ok[4]);
    data_unlock();
    int done = 0;
    for (int i = 0; i < 5; i++) done += ok[i];
    // Fortschritt: folgt den geladenen Daten, kriecht dazwischen langsam weiter
    static int shown = 0;
    int target = done * 11, crawl = done < 5 ? 9 : 0;
    int goal = target + (int)(crawl * (1.0f - expf(-(ms % 60000) / 8000.0f)));
    if (goal > 55) goal = 55;
    if (shown < goal && ms % 2 == 0) shown++;
    static int64_t all_ok_at = 0;
    if (done == 5 && !all_ok_at) all_ok_at = ms;
    if (done == 5) shown = shown + 2 > 55 ? 55 : shown + 2;
#ifdef CONFIG_DECK_SNAPSHOT
    static int shot = 0;
    static const int when[3] = {700, 1500, 3200};
    if (shot < 3 && ms >= when[shot]) {
        lv_refr_now(NULL);
        lv_img_dsc_t *sn = snap_take(BS.scr);
        if (sn) {
            printf("\nSNAP %d %d %d\n", 20 + shot, (int)sn->header.w, (int)sn->header.h);
            static unsigned char out[480 * 2 * 4 / 3 + 8];
            for (int r = 0; r < (int)sn->header.h; r++) {
                size_t olen = 0;
                mbedtls_base64_encode(out, sizeof(out), &olen, sn->data + r * sn->header.w * 2, sn->header.w * 2);
                out[olen] = 0;
                printf("R%d %s\n", r, out);
            }
            printf("SNAPEND %d\n", 20 + shot);
            
        }
        shot++;
    }
#endif
    for (int i = 0; i < 55; i++) lv_obj_set_style_bg_color(BS.cells[i], i < shown ? C_PINK : C_LINE, 0);
    if ((all_ok_at && ms >= 4800 && ms - all_ok_at > 600 && shown >= 55) || ms >= BOOT_MAX_MS) boot_close();
}

static void build_boot(void)
{
    BS.t0 = esp_timer_get_time() / 1000;
    BS.scr = rect(lv_layer_top(), 0, 0, W, H, C_BG);
    lv_obj_add_flag(BS.scr, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_clear_flag(BS.scr, LV_OBJ_FLAG_EVENT_BUBBLE);
    lv_obj_add_event_cb(BS.scr, boot_tap_cb, LV_EVENT_CLICKED, NULL);
    canvas_create(&BS.mos, BS.scr, 0, 0, W, H);
    // Zielbild: ein Band oben, ganz oben dicht und hell, nach unten ausfransend; darunter der Text
    for (int r = 0; r < BOOT_ROWS; r++)
        for (int c = 0; c < BOOT_COLS; c++) {
            uint32_t h = hash2(c + 101, r + 37);
            float x = c / (float)(BOOT_COLS - 1), y = r / (float)BOOT_BAND; // y: 0 = oben … 1 = Unterkante des Bands
            float dens = r > BOOT_BAND ? 0 : 1.25f - y * 1.25f + 0.12f * sinf(x * 9.0f + 1.3f);
            int v = 0;
            if ((h % 1000) / 1000.0f < dens) v = 0x14 + (int)((h >> 10) % 0x30) + (int)((1 - y) * 0x24);
            if (v && (h % 61) == 0) v = 255; // vereinzelte pinke Zellen
            BS.target[r * BOOT_COLS + c] = v;
        }
    BS.sub = cap(BS.scr, W, "BITCOIN DISPLAY", 'l', MX, 168);
    BS.word = tight(txt(BS.scr, W, &font_g50, C_TEXT, "Satoshi Deck", 'l', MX - 2, 222), 2);
    BS.ver = txt(BS.scr, W, &font_m12, C_TEXT3, "", 'l', MX, 246);
    lv_label_set_text_fmt(BS.ver, "v.%s", deck_version());
    static const char *names[5] = {"DISPLAY", "WLAN", "BITAXE", "KURS", "BLOCK"};
    for (int i = 0; i < 5; i++) {
        int y = 300 + i * 20;
        BS.row_d[i] = rect(BS.scr, MX, y - 7, 5, 5, C_LINE);
        lv_obj_set_style_radius(BS.row_d[i], 1, 0);
        cap(BS.scr, W, names[i], 'l', MX + 14, y);
        BS.row_v[i] = txt(BS.scr, W, &font_m12, C_TEXT3, "", 'l', MX + 90, y);
        lv_obj_set_size(BS.row_v[i], W - 2 * MX - 90, font_m12.line_height); // lange Netz- oder Hostnamen enden mit „…“
        lv_label_set_long_mode(BS.row_v[i], LV_LABEL_LONG_DOT);
    }
    for (int i = 0; i < 55; i++) {
        BS.cells[i] = rect(BS.scr, MX + (i % 28) * 10, 438 + (i / 28) * 10, 8, 4, C_LINE); // zwei Reihen
        lv_obj_set_style_radius(BS.cells[i], 1, 0);
    }
    lv_obj_set_style_text_opa(BS.word, 0, 0);
    lv_obj_set_style_text_opa(BS.sub, 0, 0);
    lv_obj_set_style_text_opa(BS.ver, 0, 0);
    BS.tm = lv_timer_create(boot_tick, 33, NULL);
}

void ui_init(void)
{
    accent_set(g_settings.accent);
    lv_obj_t *scr = lv_scr_act();
    lv_obj_clear_flag(scr, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_style_bg_color(scr, C_BG, 0);
    lv_obj_set_style_bg_opa(scr, LV_OPA_COVER, 0);
    lv_obj_set_style_text_font(scr, &font_m14, 0);
    lv_obj_set_style_text_color(scr, C_TEXT, 0);

#ifdef CONFIG_DECK_SNAPSHOT
    s_snap_buf = heap_caps_malloc(W * H * 2, MALLOC_CAP_SPIRAM);
#endif
    lv_obj_t *tiles[N_TILES];
    for (int i = 0; i < N_TILES; i++) {
        tiles[i] = rect(scr, 0, 0, W, H, C_BG);
        lv_obj_clear_flag(tiles[i], LV_OBJ_FLAG_EVENT_BUBBLE);
        lv_obj_add_event_cb(tiles[i], card_event_cb, LV_EVENT_ALL, NULL);
        s_card[i] = tiles[i];
        if (i) lv_obj_add_flag(tiles[i], LV_OBJ_FLAG_HIDDEN);
    }
    build_price(tiles[0]);
    build_dual(tiles[1]);
    build_chart(tiles[2]);
    build_block(tiles[3]);
    build_newblock(tiles[CARD_NEWBLOCK]);
    build_halving(tiles[5]);
    build_fees(tiles[6]);
    build_difficulty(tiles[7]);
    build_clock(tiles[8]);
    build_weather(tiles[CARD_WEATHER]);
    build_miner(tiles[10]);
    build_cost(tiles[11]);
    build_lottery(tiles[12]);
    build_news(tiles[CARD_NEWS]);
    build_history(tiles[CARD_HISTORY]);
    build_chronicle(tiles[CARD_CHRONICLE]);
    int first = g_settings.card_order[0]; // erste Karte der Reihenfolge
    car_jump(card_on(first) ? first : card_step(first, 1), false);
    build_overlays();
    build_wifi();
    toast_create();
    seg_build();
    bp_build();
    fw_build();
    s_rg = pill_create(&s_rg_lbl, C_PINK, C_PINK);
    s_stale = pill_create(&s_stale_lbl, C_DOWN, C_LINE2);
    build_update_screen();
    build_boot();

    lv_timer_create(ui_timer_cb, 500, NULL);
    lv_timer_create(lottery_tick, 120, NULL);
#if defined(CONFIG_DECK_SNAPSHOT) || defined(CONFIG_DECK_PERF_BENCH)
    lv_timer_create(bench_cb, 50, NULL);
#endif
}
