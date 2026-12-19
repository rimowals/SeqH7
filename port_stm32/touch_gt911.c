/*
 * touch_gt911.c - see touch_gt911.h.
 *
 * Registers used (16-bit addresses), as in ST's gt911 component and its
 * BSP_TS for this board (address 0xBA >> 1, no axis swapped):
 *   0x8140  product ID, "911" in ASCII
 *   0x814E  status: bit 7 = new report, bits 3..0 = fingers; we write 0 back
 *   0x814F  8 bytes per finger: id, x low, x high, y low, y high, size (2), -
 * The controller keeps a report until it is confirmed, so a short tap is not
 * lost when the main loop is late. Its settings are left as they are.
 */
#include "touch_gt911.h"
#include "i2c1.h"
#include "main.h"

#define GT911_ADDR7    0x5Du
#define REG_ID         0x8140u
#define REG_STATUS     0x814Eu
#define REG_POINTS     0x814Fu
#define STATUS_READY   0x80u
#define POINT_BYTES    8u

#define POLL_MS        10u
#define FIND_MS        1000u
#define MAX_ERRORS     5u          /* in a row: the controller is gone */

static bool          found;
static uint32_t      last_ms, errors;
static board_touch_t now_down[BOARD_TOUCH_MAX];
static int           count;

static bool find(void)
{
    uint8_t id[3];
    i2c1_init();
    return i2c1_read_reg16(GT911_ADDR7, REG_ID, id, sizeof id) &&
           id[0] == '9' && id[1] == '1' && id[2] == '1';
}

static int16_t limit(uint32_t v, uint32_t size) { return (int16_t)(v < size ? v : size - 1u); }

static bool read_report(void)
{
    uint8_t status, b[BOARD_TOUCH_MAX * POINT_BYTES];
    const uint8_t confirm[3] = { (uint8_t)(REG_STATUS >> 8), (uint8_t)(REG_STATUS & 0xFFu), 0u };

    if (!i2c1_read_reg16(GT911_ADDR7, REG_STATUS, &status, 1u)) return false;
    if ((status & STATUS_READY) == 0u) return true;         /* nothing new: the fingers stay */
    uint32_t n = status & 0x0Fu;
    if (n <= BOARD_TOUCH_MAX) {
        if (n > 0u && !i2c1_read_reg16(GT911_ADDR7, REG_POINTS, b, n * POINT_BYTES)) return false;
        for (uint32_t i = 0; i < n; i++) {
            const uint8_t *p = &b[i * POINT_BYTES];
            now_down[i].id = p[0];
            now_down[i].x = limit((uint32_t)p[1] | (uint32_t)p[2] << 8, BOARD_FB_W);
            now_down[i].y = limit((uint32_t)p[3] | (uint32_t)p[4] << 8, BOARD_FB_H);
        }
        count = (int)n;
    }
    return i2c1_write(GT911_ADDR7, confirm, sizeof confirm);
}

int gt911_touches(board_touch_t t[BOARD_TOUCH_MAX])
{
    uint32_t now = HAL_GetTick();
    if ((uint32_t)(now - last_ms) >= (found ? POLL_MS : FIND_MS)) {
        last_ms = now;
        if (!found) {
            found = find();
            errors = 0u;
            count = 0;
        } else if (read_report()) {
            errors = 0u;
        } else if (++errors >= MAX_ERRORS) {
            found = false;
        }
    }
    if (!found) return -1;
    for (int i = 0; i < count; i++) t[i] = now_down[i];
    return count;
}
