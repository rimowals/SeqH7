/*
 * encoder.c - see encoder.h.
 */
#include "encoder.h"
#include "control.h"

#define DEBOUNCE_MS  20u
#define FAST_MS      30u            /* detents closer than this are a quick turn */
#define FAST         4
#define KEY_MS       200u           /* how long a pressed key of PATTERN sounds */
#define MANY         20             /* places: with more of them the rows come first */
#define MAX_ITEMS    96

typedef enum { G_TOP = 0, G_FIELDS, G_WORK, G_WORK2, G_SIDE, G_TABS, G_COUNT } group_t;
typedef enum { AREAS = 0, ROWS, PLACES, VALUE, CURSOR } level_t;

static bool    shown;
static bool    armed;               /* not shown, but a turn goes on from where a finger was */
static level_t level;
static int     group = G_WORK;
static int     at[G_COUNT];         /* the last place in each area */
static int     axis, question;      /* the cursor; the button of a question */
static int     layout = -1;

static bool     raw, down, used;
static uint32_t raw_at, down_at, turned_at, key_at;
static int      key = -1;

static ui_place_t items[MAX_ITEMS];
static int        n_items;

static int group_of(ui_target_t t)
{
    switch (t) {
    case UI_TRANSPORT: case UI_POSITION: case UI_TEMPO: case UI_PROJECT: case UI_SWITCH: case UI_CLICK: case UI_DEVICES:
        return G_TOP;
    case UI_PARAM: case UI_CORNER:
        return G_FIELDS;
    case UI_NEXT: case UI_SECTION: case UI_CELL: case UI_LAYER_PART: case UI_FILE: case UI_MAP: case UI_PART_CELL: case UI_IMPORT_PART: case UI_MIX: case UI_HAND_CARD: case UI_INPUT: case UI_HARM: case UI_CHORD_BAR:
    case UI_ROLL: case UI_STEP: case UI_LIST_ROW: case UI_JOB: case UI_SOUND_GROUP: case UI_CHAIN_STEP: case UI_TRACK: case UI_CONTROL: case UI_CONFIRM: case UI_INSTRUMENT: case UI_TYPE:
        return G_WORK;
    case UI_HAND: case UI_ONE_TOUCH: case UI_MIX_INIT: case UI_MIX_MUTE: case UI_MIX_LOCK: case UI_PART: case UI_BAR_STEP: case UI_BAR_PAGE: case UI_SECTION_OP: case UI_PART_OP: case UI_MAP_ACTION: case UI_EXECUTE:
    case UI_LIST_BUTTON: case UI_KEY: case UI_SOUND: case UI_FILE_PAGE: case UI_FILE_ACTION: case UI_ZONE: case UI_METRO_TEST:
        return G_WORK2;
    case UI_FILL: case UI_SECTION_BANK: case UI_PART_BANK: case UI_VIEW: case UI_PART_VIEW: case UI_PATTERN_VIEW:
    case UI_HAND_OP: case UI_MIX_OP: case UI_HARM_OP: case UI_IMPORT_OP: case UI_INIT_OP: case UI_SONG_VIEW: case UI_SONG_OP:
        return G_SIDE;
    case UI_TAB:
        return G_TABS;
    default:
        return -1;                  /* nothing to do there, or its cursor does it */
    }
}

static bool has_value(ui_target_t t) { return t == UI_PARAM || t == UI_TEMPO || t == UI_MIX; }
static bool has_cursor(ui_target_t t) { return t == UI_ROLL || t == UI_TRACK || t == UI_CONTROL || t == UI_LIST_ROW; }

/* the places of area g */
static int find(int g)
{
    ui_place_t p;
    bool roll = false;
    n_items = 0;
    for (int i = 0; ui_place(i, &p); i++) {
        if (p.target == UI_ROLL) roll = true;
        if (group_of(p.target) != g || (roll && p.target == UI_KEY)) continue;
        int k = 0;
        while (k < n_items && (items[k].target != p.target || items[k].arg != p.arg)) k++;
        if (k == n_items) {
            if (n_items < MAX_ITEMS) items[n_items++] = p;
            continue;
        }
        ui_place_t *q = &items[k];  /* drawn in several strips */
        int x1 = q->x + q->w > p.x + p.w ? q->x + q->w : p.x + p.w, y1 = q->y + q->h > p.y + p.h ? q->y + q->h : p.y + p.h;
        if (p.x < q->x) q->x = p.x;
        if (p.y < q->y) q->y = p.y;
        q->w = x1 - q->x;
        q->h = y1 - q->y;
    }
    if (n_items > 0 && roll && g == G_WORK2 && items[0].target == UI_KEY) n_items = 0;     /* the keys come before the notes */
    if (at[g] >= n_items) at[g] = n_items ? n_items - 1 : 0;
    return n_items;
}

/* the first place of the row of place i, and how many it has */
static int row_of(int i, int *n)
{
    int a = i, b = i;
    while (a > 0 && items[a - 1].y == items[i].y) a--;
    while (b < n_items - 1 && items[b + 1].y == items[i].y) b++;
    *n = b - a + 1;
    return a;
}

/* so many places that a row comes first; the letters are one long row */
static bool many(void) { return n_items > MANY && items[0].target != UI_TYPE; }

/* the area that is shown exists on this screen */
static void check_group(void)
{
    for (int k = 0; k < G_COUNT && find(group) == 0; k++) {
        group = (group + 1) % G_COUNT;
        level = AREAS;
    }
}

void encoder_reset(void)
{
    shown = armed = raw = down = used = false;
    level = AREAS;
    group = G_WORK;
    for (int i = 0; i < G_COUNT; i++) at[i] = 0;
    layout = -1;
    key = -1;
}

void encoder_hide(bool keep)
{
    armed = keep && (armed || shown) && level != AREAS;
    shown = false;
    if (!armed) level = AREAS;
}

void encoder_touched(ui_target_t target, int arg)
{
    int g = group_of(target);
    if (g < 0 || g == G_TABS || (g == G_TOP && target != UI_TEMPO) || encoder_do_modal() == 2) return;
    find(g);
    for (int i = 0; i < n_items; i++) {
        if (items[i].target != target || items[i].arg != arg) continue;
        group = g;
        at[g] = i;
        axis = 0;
        level = has_value(target) ? VALUE : has_cursor(items[0].target) ? CURSOR : PLACES;
        armed = !shown;
        layout = ui_layout();
        return;
    }
}

/* true: this one only showed the frame */
static bool show(void)
{
    if (shown) return false;
    shown = true;
    if (armed) { armed = false; return false; }
    level = AREAS;
    group = G_WORK;
    check_group();
    return true;
}

static void move_place(int steps)
{
    ui_target_t t = items[at[group]].target;
    int n, i = at[group] + steps, first = 0, last = n_items - 1;
    if (level == ROWS) {
        int dir = steps > 0 ? 1 : -1, column = at[group] - row_of(at[group], &n);
        i = at[group];
        for (; steps != 0; steps -= dir) {
            int a = row_of(i, &n), next = dir > 0 ? a + n : a - 1;
            if (next < 0 || next >= n_items) {
                if (!encoder_do_page(t, dir)) break;
                next = dir > 0 ? 0 : n_items - 1;
            }
            a = row_of(next, &n);
            i = a + (column < n ? column : n - 1);
        }
        at[group] = i;
        return;
    }
    if (many()) {                   /* only this row */
        first = row_of(at[group], &n);
        last = first + n - 1;
    }
    if (!many() && i < first && encoder_do_page(t, -1))     i = last;
    else if (!many() && i > last && encoder_do_page(t, 1))  i = first;
    at[group] = i < first ? first : i > last ? last : i;
    while (!encoder_do_moved(t, items[at[group]].arg) && at[group] > first) at[group]--;
}

static void turn(int steps, uint32_t now)
{
    bool fast = (uint32_t)(now - turned_at) < FAST_MS || steps > 1 || steps < -1;
    turned_at = now;
    int modal = encoder_do_modal();
    if (modal) shown = true;
    if (modal == 1) { encoder_do_menu(steps, false); return; }
    if (modal == 2) { question = steps > 0; return; }
    if (show()) return;
    check_group();
    if (n_items == 0) return;
    const ui_place_t *p = &items[at[group]];
    switch (level) {
    case AREAS:
        for (int dir = steps > 0 ? 1 : -1; steps != 0; steps -= dir) {
            do group = (group + dir + G_COUNT) % G_COUNT; while (find(group) == 0);
        }
        break;
    case ROWS:
    case PLACES: move_place(steps); break;
    case VALUE:  encoder_do_value(p->target, p->arg, fast ? steps * FAST : steps); break;
    case CURSOR: encoder_do_cursor(items[0].target, axis, steps); break;
    }
}

static void press(uint32_t now)
{
    int modal = encoder_do_modal();
    if (modal) shown = true;
    if (modal == 1) { encoder_do_menu(0, true); return; }
    if (modal == 2) { encoder_do_tap(UI_CONFIRM, question); return; }
    if (show()) return;
    check_group();
    if (n_items == 0) return;
    ui_place_t p = items[at[group]];
    switch (level) {
    case AREAS: {
        axis = 0;
        if (has_cursor(items[0].target)) { level = CURSOR; break; }
        int s = encoder_do_selected(items[0].target);
        for (int i = 0; s >= 0 && i < n_items; i++) if (items[i].target == items[0].target && items[i].arg == s) at[group] = i;
        level = many() ? ROWS : PLACES;
        break;
    }
    case ROWS:
        level = PLACES;
        break;
    case PLACES:
        if (p.target == UI_KEY) {
            if (key >= 0) encoder_do_key(key, false);
            key = p.arg;
            key_at = now;
            encoder_do_key(key, true);
            break;
        }
        encoder_do_tap(p.target, p.arg);
        if (has_value(p.target)) level = VALUE;
        break;
    case VALUE:
        level = PLACES;
        break;
    case CURSOR:
        if (p.target == UI_LIST_ROW) {      /* the event is chosen: its fields */
            group = G_FIELDS;
            level = PLACES;
            break;
        }
        if (p.target == UI_CONTROL && axis == 1) {
            if (!encoder_do_cursor_press(p.target, axis)) break;
            group = G_FIELDS;               /* there is a change now: its tempo or its sound */
            at[group] = control_value_param();
            encoder_do_tap(UI_PARAM, at[group]);
            level = VALUE;
            break;
        }
        axis = encoder_do_cursor_press(items[0].target, axis) ? 1 : 0;
        break;
    }
}

static void back(void)
{
    if (encoder_do_modal()) { shown = true; encoder_do_back(); return; }
    if (show()) return;
    check_group();
    switch (level) {
    case AREAS:  encoder_do_back(); break;
    case ROWS:   level = AREAS; break;
    case PLACES: level = many() ? ROWS : AREAS; break;
    case VALUE:  level = PLACES; break;
    case CURSOR: if (axis) axis = 0; else level = AREAS; break;
    }
}

void encoder_poll(uint32_t now, int detents, bool pressed)
{
    int modal = encoder_do_modal(), l = ui_layout();
    if (modal != 2) question = 0;                   /* a question begins at CANCEL */
    if (modal == 0 && !ui_layout_modal() && l != layout) {      /* another screen: from its middle */
        layout = l;
        armed = false;
        level = AREAS;
        group = G_WORK;
        for (int i = 0; i < G_COUNT; i++) if (i != G_TABS && i != G_TOP) at[i] = 0;
        if (find(G_WORK) > 0 && items[0].target == UI_TYPE) level = PLACES;     /* a letter at once */
    }
    if (key >= 0 && (uint32_t)(now - key_at) >= KEY_MS) {
        encoder_do_key(key, false);
        key = -1;
    }
    if (pressed != raw) {
        raw = pressed;
        raw_at = now;
    } else if (raw != down && (uint32_t)(now - raw_at) >= DEBOUNCE_MS) {
        down = raw;
        if (down) { down_at = now; used = false; }
        else if (!used) press(now);
    }
    if (down && !used && (uint32_t)(now - down_at) >= ENCODER_HOLD_MS) {
        used = true;
        back();
    }
    if (detents != 0 && !raw && !down) turn(detents, now);      /* pressing often turns it a little */
}

void encoder_model(ui_model_t *m)
{
    m->focus = (ui_focus_t){ 0, 0, 0, 0, false };
    m->hint = 0;
    int modal = encoder_do_modal();
    if (!shown) return;
    if (modal == 1) { m->hint = "encoder: choose | press: do it | hold: close"; return; }
    if (modal != 0 || ui_layout_modal()) {
        ui_place_t p;
        for (int i = 0; modal == 2 && ui_place(i, &p); i++) {
            if (p.target == UI_CONFIRM && p.arg == question) m->focus = (ui_focus_t){ p.x, p.y, p.w, p.h, false };
        }
        m->hint = "encoder: choose | press: do it | hold: CANCEL";
        return;
    }
    check_group();
    if (n_items == 0) return;
    const ui_place_t *p = &items[at[group]];
    int a = 0, n = n_items;
    if (level == ROWS) a = row_of(at[group], &n);
    if (level == PLACES || level == VALUE) { a = at[group]; n = 1; }
    int x0 = items[a].x, y0 = items[a].y, x1 = x0, y1 = y0;
    for (int i = a; i < a + n; i++) {
        const ui_place_t *q = &items[i];
        if (q->x < x0) x0 = q->x;
        if (q->y < y0) y0 = q->y;
        if (q->x + q->w > x1) x1 = q->x + q->w;
        if (q->y + q->h > y1) y1 = q->y + q->h;
    }
    m->focus = (ui_focus_t){ x0, y0, x1 - x0, y1 - y0, level == VALUE || level == CURSOR };
    bool field = has_value(p->target);
    switch (level) {
    case AREAS:  m->hint = "encoder: area of the screen | press: go in | hold: BACK"; break;
    case ROWS:   m->hint = "encoder: row | press: go in | hold: areas"; break;
    case PLACES: m->hint = field ? "encoder: field | press: change it | hold: areas" : "encoder: choose | press: like a touch | hold: back"; break;
    case VALUE:  m->hint = "encoder: change, quick turn: more | press: done"; break;
    case CURSOR:
        m->hint = p->target == UI_LIST_ROW ? "encoder: event | press: its fields | hold: areas"
                : p->target == UI_TRACK ? (axis ? "encoder: bar | press: PATTERN | hold: part" : "encoder: part | press: then bars | hold: areas")
                : p->target == UI_CONTROL ? (axis ? "encoder: beat | press: a change there | hold: bar" : "encoder: bar | press: then beat | hold: areas")
                : !m->pat_cursor ? "encoder: bars | hold: areas"
                : axis ? "encoder: pitch | press: note on, off | hold: time" : "encoder: time | press: then pitch | hold: areas";
        break;
    }
}
