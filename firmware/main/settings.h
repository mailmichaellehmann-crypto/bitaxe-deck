#pragma once
// Einstellungen im NVS (am Gerät per langem Druck oder im Browser änderbar)
#include <stdbool.h>
#include <stdint.h>

#define DECK_MAX_MINERS 1
#define DECK_CARDS 16 // mehr passen nicht in card_mask (16 Bit)
#define DECK_CARDS_ALL ((1u << DECK_CARDS) - 1)
#define DECK_CARDS_HB (3u << 14) // „Verlauf“ und „Chronik“: erst mit HashBoard-Link sinnvoll
#define DECK_CARDS_STD (DECK_CARDS_ALL & ~DECK_CARDS_HB)
extern const char *const DECK_CARD_NAMES[DECK_CARDS];
#define NIGHT_COLORS 6 // Farbtöne; danach als letzte Wahl „Originalfarben“
extern const char *const NIGHT_COLOR_NAMES[NIGHT_COLORS + 1];
extern const uint32_t NIGHT_COLOR_RGB[NIGHT_COLORS];
#define ACCENTS 6 // Akzentfarben
extern const char *const ACCENT_NAMES[ACCENTS];
extern const uint32_t ACCENT_RGB[ACCENTS];
#define NEWS_SOURCES 3
extern const char *const NEWS_SOURCE_NAMES[NEWS_SOURCES];

typedef struct {
    char wifi_ssid[33];
    char wifi_pass[65];
    char bitaxe_host[DECK_MAX_MINERS][64]; // z. B. 192.168.1.42, leer = nicht genutzt
    float kwh_price;     // Strompreis in €/kWh (Standard 0,30)
    uint8_t currency;    // 0 = USD, 1 = EUR
    bool alarm_on;       // Preisalarm
    float alarm_hi;      // obere Grenze (0 = aus), in gewählter Währung
    float alarm_lo;      // untere Grenze (0 = aus)
    uint16_t rotate_s;   // automatischer Seitenwechsel in Sekunden, 0 = aus
    bool night_on;       // Nachtmodus
    uint8_t night_from;  // Stunde, ab der gedimmt wird
    uint8_t night_to;    // Stunde, bis zu der gedimmt wird
    uint8_t clock_style; // Uhr: 0 = klassisch, 3 = LED-Punktanzeige (1 war die Pixel-Uhr, 2 die Klappzahlen)
    uint8_t night_color; // Farbe im Nachtmodus: Index in NIGHT_COLOR_NAMES (NIGHT_COLORS = Originalfarben)
    bool regie_on;       // Regie: bei Ereignissen kurz die passende Karte zeigen (früher nur „Neuer Block“)
    uint16_t regie_mask; // Ereignisse der Regie (Bits wie regie_ev_t in regie.h)
    char web_pin[9];     // PIN für die Browser-Seite (4–8 Ziffern), leer = ohne
    uint8_t chart_range; // 0 = 24h, 1 = 7T, 2 = 30T, 3 = 1J
    uint8_t brightness;  // 5..100 %
    uint8_t chart_style; // Chart-Fläche: 0 = Punkte, 1 = ohne Verlauf, 2 = Pixel (Mosaik)
    bool auto_update;    // OTA-Updates automatisch installieren
    uint16_t card_mask;  // eingeschaltete Karten (Bit 0 = Preis … Bit 15 = Chronik, siehe DECK_CARD_NAMES)
    uint8_t card_order[DECK_CARDS]; // Reihenfolge beim Blättern: Kartennummern (Index in DECK_CARD_NAMES)
    char wx_place[48];   // Ort fürs Wetter: Name, Postleitzahl oder „Breite, Länge“; leer = nicht eingestellt
    bool wx_ll;          // Koordinaten aus der Ortssuche im Browser (dann ohne eigene Suche)
    float wx_lat, wx_lon;
    uint8_t news_src;    // News-Quelle: Index in NEWS_SOURCE_NAMES
    uint8_t accent;      // Akzentfarbe: Index in ACCENT_NAMES
    char hb_url[160];    // HashBoard-Link: https://<datenbank>/deck/<schlüssel>, leer = aus
    bool flip;           // Bild um 180° gedreht (USB-Buchse oben)
} deck_settings_t;

extern deck_settings_t g_settings;

void settings_load(void);
void settings_order_fix(uint8_t *order, int n); // jede Karte genau einmal, fehlende hinten anhängen
void settings_save(void);
bool settings_has_wifi(void);
const char *settings_cur(void); // "USD" oder "EUR"
const char *deck_version(void); // Firmware-Version, z. B. "1.4.0"
