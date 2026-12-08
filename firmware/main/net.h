#pragma once
#include <stdbool.h>
#include <stdint.h>

#define DECK_AP_SSID "SatoshiDeck-Setup"
#define DECK_AP_PASS "satoshi21"
#define DECK_HOSTNAME "satoshi-deck" // im Heimnetz: http://satoshi-deck.local

typedef enum {
    NET_CONNECTING = 0,
    NET_CONNECTED,
    NET_PORTAL, // eigener Access-Point aktiv, wartet auf Einrichtung
} net_state_t;

void net_init(void);
net_state_t net_state(void);
bool net_time_valid(void);
void net_ip(char *out, int len); // IP im Heimnetz oder 192.168.4.1 im Setup-Modus
int net_rssi(void);

// WLAN am Display wählen: Suche im Hintergrund, Ergebnis stärkstes zuerst
typedef struct { char ssid[33]; int8_t rssi; } net_ap_t;
void net_scan_start(void);
bool net_scan_busy(void);
int net_scan_gen(void);                     // zählt fertige Suchen (neue Liste da?)
int net_scan_list(net_ap_t *out, int max);  // letzte Liste kopieren, Anzahl zurück
void net_wifi_save_restart(const char *ssid, const char *pass); // speichern, nach 1,8 s Neustart
