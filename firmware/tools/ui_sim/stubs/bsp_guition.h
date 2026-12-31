#pragma once
#include "esp_err.h"
#define BSP_LCD_H_RES 800
#define BSP_LCD_V_RES 1280
uint16_t *bsp_display_framebuffer(void);
esp_err_t bsp_display_flush(int x0, int y0, int x1, int y1);
void bsp_display_backlight_pct(int percent);
