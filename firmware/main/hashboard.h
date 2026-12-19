#pragma once
// HashBoard-Brücke (optional): schickt die Werte des Bitaxe an eine eigene Firebase-Datenbank und holt von dort
// eine Zusammenfassung (7 Tage Hashrate, beste Shares, letzte Ereignisse) für die Karten „Verlauf“ und „Chronik“.
// Ohne eingetragenen Link passiert nichts.
#include <stdbool.h>
#include <stdint.h>

#define HB_HOURS 168
#define HB_TOP 3
#define HB_EVENTS 5

typedef enum {
    HB_OTHER = 0,
    HB_BITAXE_RESTART,
    HB_DECK_RESTART,
    HB_OUTAGE,
    HB_HASH_LOST,
    HB_HASH_BACK,
    HB_SESSION_BEST,
    HB_ALLTIME_BEST,
    HB_ERROR,
} hb_ev_t;

typedef struct {
    bool ok;            // Zusammenfassung vorhanden
    int64_t sent_ms;    // letzte erfolgreiche Übertragung (ms seit Start, 0 = noch keine)
    bool miner_off;     // zuletzt „Miner aus“ übertragen
    char err[40];       // letzter Fehler, leer = in Ordnung
    int64_t ts;         // Stand der Zusammenfassung (Unix-Sekunden)
    float h[HB_HOURS];  // Ø TH/s je Stunde, älteste zuerst, 0 = keine Daten
    double avg, cov, kwh;
    uint32_t shares;
    int top_n, ev_n;
    struct { double diff; int64_t ts; } top[HB_TOP];                       // ts 0 = vor der Aufzeichnung
    struct { hb_ev_t kind; int64_t ts; double diff; uint32_t secs; } ev[HB_EVENTS]; // neueste zuerst
    uint32_t ver;
} hb_data_t;

void hb_start(void);          // startet die Task, sobald ein Link eingetragen ist (auch später aufrufbar)
void hb_lock(void);
void hb_unlock(void);
const hb_data_t *hb_get(void); // nur zwischen lock/unlock lesen
bool hb_configured(void);      // Link eingetragen
bool hb_has_key(void);         // Link enthält auch den Leseschlüssel (…/deck/<schlüssel>)
