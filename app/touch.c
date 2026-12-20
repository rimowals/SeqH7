/*
 * touch.c - see touch.h.
 */
#include "touch.h"

typedef enum { IDLE = 0, PRESSED, DRAGGED, MOVED, DONE } phase_t;

typedef struct {
    phase_t     phase;
    uint8_t     id;
    ui_target_t target;
    int         arg;
    int16_t     x, y;           /* last position */
    int16_t     from_x, from_y; /* where it came down */
    int         anchor;         /* x - y where the last drag step was made */
    uint32_t    since;
} finger_t;

static finger_t fingers[BOARD_TOUCH_MAX];
static const finger_t *current = &fingers[0];

void touch_point(int *x, int *y) { *x = current->x; *y = current->y; }

static bool on_target(const finger_t *f)
{
    int arg;
    return ui_hit(f->x, f->y, &arg) == f->target && arg == f->arg;
}

static const board_touch_t *find(const board_touch_t *t, int n, uint8_t id)
{
    for (int i = 0; i < n; i++) if (t[i].id == id) return &t[i];
    return 0;
}

void touch_reset(void)
{
    for (unsigned i = 0; i < BOARD_TOUCH_MAX; i++) {
        if (fingers[i].phase == IDLE) continue;
        fingers[i].phase = DONE;
    }
}

void touch_update(const board_touch_t *t, int n, uint32_t now, touch_handler_t handler)
{
    /* fingers already known */
    for (unsigned i = 0; i < BOARD_TOUCH_MAX; i++) {
        finger_t *f = &fingers[i];
        if (f->phase == IDLE) continue;
        current = f;
        const board_touch_t *p = find(t, n, f->id);
        if (p == 0) {
            bool tap = f->phase == PRESSED && on_target(f);
            f->phase = IDLE;
            if (tap) (void)handler(TOUCH_TAP, f->target, f->arg, 0);
            (void)handler(TOUCH_UP, f->target, f->arg, 0);
            continue;
        }
        bool moved = f->x != p->x || f->y != p->y;
        f->x = p->x;
        f->y = p->y;
        if (f->phase == DONE) continue;
        if (f->phase == MOVED || moved) {
            if (moved && handler(TOUCH_MOVE, f->target, f->arg, 0)) f->phase = MOVED;
            if (f->phase == MOVED) continue;
        }

        /* the anchor follows in whole steps, so a trembling finger does not
         * jump between two values */
        int steps = (f->x - f->y - f->anchor) / TOUCH_DRAG_STEP;
        if (steps != 0) {
            f->anchor += steps * TOUCH_DRAG_STEP;
            if (handler(TOUCH_DRAG, f->target, f->arg, steps)) f->phase = DRAGGED;
        }
        int dx = f->from_x - f->x, dy = f->from_y - f->y, ax = dx < 0 ? -dx : dx, ay = dy < 0 ? -dy : dy;
        if (f->phase == PRESSED && (ax >= TOUCH_SWIPE || ay >= TOUCH_SWIPE)) {
            bool used = ax > ay ? handler(TOUCH_SWIPE_X, f->target, f->arg, dx > 0 ? 1 : -1)
                                : handler(TOUCH_SWIPE_Y, f->target, f->arg, dy > 0 ? 1 : -1);
            if (used) f->phase = DONE;
        }
        if (f->phase == PRESSED && (uint32_t)(now - f->since) >= TOUCH_HOLD_MS && on_target(f)) {
            if (handler(TOUCH_HOLD, f->target, f->arg, 0)) f->phase = DONE;
        }
    }
    /* new ones */
    for (int k = 0; k < n; k++) {
        finger_t *slot = 0;
        bool known = false;
        for (unsigned i = 0; i < BOARD_TOUCH_MAX; i++) {
            if (fingers[i].phase == IDLE) { if (slot == 0) slot = &fingers[i]; }
            else if (fingers[i].id == t[k].id) known = true;
        }
        if (known || slot == 0) continue;
        current = slot;
        slot->id = t[k].id;
        slot->x = t[k].x;
        slot->y = t[k].y;
        slot->from_x = slot->x;
        slot->from_y = slot->y;
        slot->anchor = slot->x - slot->y;
        slot->since = now;
        slot->target = ui_hit(slot->x, slot->y, &slot->arg);
        slot->phase = slot->target == UI_NONE || handler(TOUCH_DOWN, slot->target, slot->arg, 0) ? DONE : PRESSED;
    }
}
