#pragma once
// WT32-SC01 Plus: ST7796 (i80, 8 Bit) + FT6336U Touch, LVGL 8.4 Anbindung
#include <stdbool.h>
#include "esp_err.h"

#define LCD_H_RES 320 // Hochformat
#define LCD_V_RES 480

esp_err_t board_init(void);      // Display, Touch, LVGL, LVGL-Task
void board_set_flip(bool flip);  // Bild und Touch um 180° drehen (USB-Buchse oben statt unten); auch im Betrieb
bool board_lvgl_lock(int timeout_ms);
void board_lvgl_unlock(void);
void board_set_brightness(int pct); // 0..100 %
// Nachtfarbe: das ganze Bild wird beim Übertragen in Helligkeitsstufen einer Farbe umgerechnet
void board_set_tint(bool on, uint32_t rgb); // rgb = 0xRRGGBB
void board_tint_buf(void *px, int n);       // n Pixel (RGB565) mit der aktuellen Farbe umrechnen
