/* Waveshare ESP32-P4-WIFI6-Touch-LCD-4.3 (480x800 ST7701 MIPI-DSI, GT911, ES8311 + ES7210) pin map.
 * From Waveshare's BSP waveshare/esp32_p4_wifi6_touch_lcd_4_3 1.0.1 (include/bsp headers); not yet checked on hardware. */
#pragma once

#define BOARD_LCD_H_RES     480
#define BOARD_LCD_V_RES     800
#define BOARD_LCD_BL_GPIO   26
#define BOARD_LCD_RST_GPIO  27
#define BOARD_DSI_PHY_LDO_CHAN 3
#define BOARD_DSI_PHY_LDO_MV   2500
#define BOARD_DPI_CLOCK_MHZ    30      /* Waveshare BSP; 30e6 / (576 x 870) = 59.9 Hz */

#define BOARD_TP_I2C_SDA    7
#define BOARD_TP_I2C_SCL    8

#define BOARD_I2S_MCLK      13
#define BOARD_I2S_BCLK      12
#define BOARD_I2S_WS        10
#define BOARD_I2S_DOUT      9
#define BOARD_I2S_DIN       11      /* ES7210 mic ADC */
#define BOARD_AUDIO_PA      53      /* active high */

#define BOARD_SD_CLK        43
#define BOARD_SD_CMD        44
#define BOARD_SD_D0         39
#define BOARD_SD_D1         40
#define BOARD_SD_D2         41
#define BOARD_SD_D3         42
#define BOARD_SD_LDO_CHAN   4

#define BOARD_I2C_PORT      1       /* shared by GT911, ES8311, ES7210 */
#define BOARD_TP_RST        -1
#define BOARD_TP_INT        -1
#define BOARD_AUDIO_RATE    48000
#define BOARD_BOOT_GPIO     35      /* BOOT key, active low: safe boot = hold it in the first 1.5 s after power-on. TODO confirm on the board */
