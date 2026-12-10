/*
 * No board buttons, paddle or battery gauge on this board: input is USB, BLE (through the C6) and touch.
 * Safe boot (hold a button at power-on) will use the BOOT button once its GPIO is confirmed on hardware.
 */
#include "board_internal.h"

esp_err_t bsp_buttons_init(void)
{
    return ESP_ERR_NOT_FOUND;
}

uint32_t bsp_buttons_read(void)
{
    return 0;
}

int bsp_analog_read(int ch)
{
    return -1;
}

int bsp_battery_mv(void)
{
    return -1;
}

/* Safe boot: press and hold BOOT during the first 1.5 s after power-on. (Holding it *through* power-on
 * or reset is the chip's download mode, a strapping pin, so the app can only look right after it starts.)
 * Returns true once BOOT has been down for 300 ms in a row within that window. */
#include "board_pins.h"
#include "driver/gpio.h"
#include "esp_rom_sys.h"
bool bsp_safe_boot_requested(void)
{
    gpio_config_t io = { .pin_bit_mask = 1ULL << BOARD_BOOT_GPIO, .mode = GPIO_MODE_INPUT, .pull_up_en = GPIO_PULLUP_ENABLE };
    gpio_config(&io);
    int run = 0;
    for (int ms = 0; ms < 1500; ms += 10) {
        run = gpio_get_level(BOARD_BOOT_GPIO) == 0 ? run + 10 : 0;
        if (run >= 300) return true;
        esp_rom_delay_us(10000);
    }
    return false;
}
