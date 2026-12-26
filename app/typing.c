/*
 * typing.c - see typing.h.
 */
#include "typing.h"
#include <stdio.h>
#include <string.h>

static const char *const small = "1234567890qwertyuiopasdfghjkl-zxcvbnm.+&";
static const char *const large = "!#%/=()[]*QWERTYUIOPASDFGHJKL_ZXCVBNM,:'";
enum { K_SHIFT = 40, K_SPACE, K_ERASE, K_CANCEL, K_OK };

static char   text[64], title[64];
static size_t room;
static bool   on, shift, fresh;
static void (*finish)(const char *);

void typing_open(const char *t, const char *old, size_t bytes, void (*done)(const char *))
{
    snprintf(title, sizeof title, "%s", t);
    room = bytes < sizeof text ? bytes : sizeof text;
    snprintf(text, room, "%s", old);
    finish = done;
    on = fresh = shift = true;
}

void typing_cancel(void)         { on = false; }
bool typing_on(void)             { return on; }
const char *typing_title(void)   { return title; }
const char *typing_text(void)    { return text; }
bool typing_fresh(void)          { return fresh; }
bool typing_shift(void)          { return shift; }

void typing_label(int key, char b[8])
{
    static const char *const name[5] = { "SHIFT", "SPACE", "ERASE", "CANCEL", "OK" };
    if (key < K_SHIFT) { b[0] = (shift ? large : small)[key]; b[1] = 0; }
    else               snprintf(b, 8, "%s", name[key - K_SHIFT]);
}

static void add(char c)
{
    if (fresh) text[0] = 0;
    fresh = false;
    size_t n = strlen(text);
    if (n + 1u >= room || (c == ' ' && n == 0u)) return;
    text[n] = c;
    text[n + 1u] = 0;
}

static void erase(void)
{
    size_t n = strlen(text);
    fresh = false;
    while (n > 0u && ((uint8_t)text[--n] & 0xC0u) == 0x80u) { }     /* all bytes of a character */
    text[n] = 0;
}

static void ok(void)
{
    size_t n = strlen(text);
    while (n > 0u && text[n - 1u] == ' ') text[--n] = 0;
    if (n == 0u) return;
    on = false;
    finish(text);
}

void typing_tap(int key)
{
    if (!on || key < 0 || key >= TYPING_KEYS) return;
    if (key < K_SHIFT) {
        add((shift ? large : small)[key]);
        shift = false;                          /* a capital, then small letters */
    } else if (key == K_SHIFT) {
        shift = !shift;
    } else if (key == K_SPACE) {
        add(' ');
    } else if (key == K_ERASE) {
        erase();
    } else if (key == K_CANCEL) {
        on = false;
    } else {
        ok();
    }
}

void typing_hid(uint8_t u, uint8_t mods)
{
    static const char row[] = "1234567890", up[] = "!@#$%^&*()", other[] = "-=[]\\#;'`,./", other_up[] = "_+{}|~:\"~<>?";
    bool s = (mods & 0x22u) != 0u;
    if (!on || (mods & 0x11u) != 0u) return;    /* not with Ctrl */
    if (u >= 0x04u && u <= 0x1Du)      add((char)((s ? 'A' : 'a') + (u - 0x04u)));
    else if (u >= 0x1Eu && u <= 0x27u) add((s ? up : row)[u - 0x1Eu]);
    else if (u == 0x28u || u == 0x58u) ok();
    else if (u == 0x29u)               on = false;
    else if (u == 0x2Au || u == 0x4Cu) erase();
    else if (u == 0x2Cu)               add(' ');
    else if (u >= 0x2Du && u <= 0x38u) add((s ? other_up : other)[u - 0x2Du]);
}
