/*
 * import.c - see import.h.
 */
#include "import.h"
#include "devices.h"
#include "pattern.h"
#include "smf.h"
#include "sty.h"
#include "sounds.h"
#include <stdio.h>
#include <string.h>

typedef struct {
    smf_t          smf;
    sty_t          sty;
    storage_file_t all[IMPORT_MAX];             /* in the folder, of any kind */
    storage_file_t list[IMPORT_MAX];
} memory_t;

const char *const import_param_name[IMPORT_PARAMS] = { "OUTPUT", "SPLIT", "SOUNDS", "TEMPO", "METER", "BARS", "SECTIONS", "NOTES" };

static memory_t          *mem;
static int                count;
static bool               styles;               /* the list shows them */
static char               folder[2][STORAGE_FOLDER_BYTES] = { STORAGE_MIDI, STORAGE_STYLES };     /* the open one, [styles] */

static char               file_name[STORAGE_NAME_BYTES];
static bool               style;                /* this file is one */
static smf_options_t      opt;
static uint8_t            style_sounds;         /* sty_sounds_t */
static smf_err_t          result = SMF_NO_NOTES;
static project_settings_t setup;
static uint16_t           sections, steps, tempos;
static int                param, cursor = -1;
static bool               given;                /* the song waits to be played: hands off */
static struct { int param, sum; value_source_t from; } turn = { -1, 0, VALUE_KEY };

size_t import_memory_size(void) { return (sizeof(memory_t) + 31u) & ~(size_t)31u; }

void import_init(void *memory)
{
    mem = memory;
    count = 0;
    strcpy(folder[0], STORAGE_MIDI);
    strcpy(folder[1], STORAGE_STYLES);
    file_name[0] = 0;
    result = SMF_NO_NOTES;
}

/* ---- files ------------------------------------------------------------------------ */

static int lower(char c) { return c >= 'A' && c <= 'Z' ? c + 32 : (uint8_t)c; }

static int compare(const char *a, const char *b)
{
    while (*a && lower(*a) == lower(*b)) { a++; b++; }
    return lower(*a) - lower(*b);
}

/* Where the extension begins, NULL when it is a file of another kind. */
static const char *extension(const char *name, bool of_style)
{
    static const char *const midi[] = { ".mid", ".midi", ".kar", 0 }, *const yamaha[] = { ".sty", ".prs", ".sst", ".pcs", ".bcs", ".fps", 0 };
    const char *dot = strrchr(name, '.');
    if (dot == 0 || dot == name || name[0] == '.') return 0;        /* "._X.mid": made by macOS */
    for (const char *const *e = of_style ? yamaha : midi; *e; e++) if (compare(dot, *e) == 0) return dot;
    return 0;
}

int import_list(bool of_styles)
{
    count = 0;
    styles = of_styles;
    if (mem == 0) return -1;
    storage_file_t *list = mem->list;
    char *f = folder[styles];
    int n = storage_list(f, mem->all, IMPORT_MAX - 1), from = 0;
    if (n < 0 && strchr(f, '/')) {               /* another card, or the folder has another name now */
        strcpy(f, styles ? STORAGE_STYLES : STORAGE_MIDI);
        n = storage_list(f, mem->all, IMPORT_MAX - 1);
    }
    if (n < 0) return -1;
    if (strchr(f, '/')) {
        list[0] = (storage_file_t){ "..", 0u, true };
        from = count = 1;
    }
    for (int files = 0; files < 2; files++, from = count) {
        for (int i = 0; i < n; i++) {
            const storage_file_t *a = &mem->all[i];
            if (a->folder == (files != 0) || (a->folder ? a->name[0] == '.' : extension(a->name, styles) == 0)) continue;
            int k = count++;
            while (k > from && compare(list[k - 1].name, a->name) > 0) { list[k] = list[k - 1]; k--; }
            list[k] = *a;
        }
    }
    return count;
}

const char *import_folder(void) { return folder[styles]; }

int import_up(void)
{
    char left[STORAGE_NAME_BYTES];
    if (mem == 0 || !folder_up(folder[styles], left)) return -1;
    (void)import_list(styles);
    for (int i = 0; i < count; i++) if (mem->list[i].folder && compare(mem->list[i].name, left) == 0) return i;
    return 0;
}

int import_enter(int i)
{
    const storage_file_t *f = import_file(i);
    if (f == 0 || !f->folder) return -1;
    if (strcmp(f->name, "..") == 0) return import_up();
    if (!folder_enter(folder[styles], f->name)) return -1;
    (void)import_list(styles);
    return 0;
}

int import_count(void) { return count; }
const storage_file_t *import_file(int i) { return i >= 0 && i < count ? &mem->list[i] : 0; }

/* ---- the song ------------------------------------------------------------------------ */

static void rebuild(void)
{
    if (given) return;
    project_pool_t *pool = projects_spare();
    memset(&setup, 0, sizeof setup);
    const sty_options_t so = { opt.take, style_sounds, opt.port };
    result = style ? sty_build(&mem->smf, &mem->sty, &so, pool, &setup) : smf_build(&mem->smf, &opt, pool, &setup);
    if (result != SMF_OK) return;
    sections = pool->song.section_count;
    steps = pool->song.chain_count;
    tempos = pool->song.tempo_count;
}

const char *import_open(int i, uint8_t output)
{
    const storage_file_t *f = import_file(i);
    size_t cap;
    char path[STORAGE_PATH_BYTES];
    if (mem == 0) return "no memory";
    if (f == 0 || f->folder) return "no file chosen";
    uint8_t *b = projects_buffer(&cap);
    file_name[0] = 0;
    if (f->size > cap) return "the file is too big";
    snprintf(path, sizeof path, "%s/%s", folder[styles], f->name);
    int32_t n = storage_read(path, b, (uint32_t)cap);
    if (n < 0) return "cannot read the file";
    style = styles;
    result = style ? sty_read(b, (size_t)n, &mem->smf, &mem->sty) : smf_read(b, (size_t)n, &mem->smf);
    if (style && result == SMF_NOT_MIDI) return "not a Yamaha style";
    if (result != SMF_OK) return smf_err_text(result);
    snprintf(file_name, sizeof file_name, "%s", f->name);
    const char *dot = extension(file_name, style);
    if (dot) file_name[dot - file_name] = 0;
    opt.take = 0xFFFFFFFFu;
    opt.split = SMF_AUTO;
    opt.sounds = true;
    style_sounds = STY_GM;
    opt.port = output;
    param = IMPORT_OUTPUT;
    cursor = -1;
    given = false;
    rebuild();
    return 0;
}

const char *import_problem(void)
{
    return mem == 0 || file_name[0] == 0 ? "no file" : result != SMF_OK ? smf_err_text(result) : 0;
}

/* The lists of sounds know the names of banks and programs. */
typedef struct { uint8_t channel, *sound, *msb, *lsb, *program; char *list, *name; uint8_t found; } want_t;

static void look_up(want_t *w, int l)
{
    if (*w->sound == 0u || w->found == 2u) return;
    uint8_t msb = *w->sound & SEQ_SOUND_MSB ? *w->msb : 0u, lsb = *w->sound & SEQ_SOUND_LSB ? *w->lsb : 0u;
    for (int i = 0; i < sounds_count(); i++) {
        const sound_t *s = sounds_at(i);
        if (s->program != *w->program || sounds_is_kit(i) != (w->channel == 9u)) continue;
        if ((s->send & SEQ_SOUND_MSB ? s->msb : 0u) != msb || (s->send & SEQ_SOUND_LSB ? s->lsb : 0u) != lsb) continue;
        uint8_t how = s->send == *w->sound ? 2u : 1u;           /* 1: the same sound, chosen another way */
        if (how <= w->found) continue;
        w->found = how;
        sounds_copy_name(w->list, SEQ_LIST_BYTES, sounds_list_name(l));
        sounds_copy_name(w->name, SEQ_SOUND_BYTES, s->name);
    }
}

/* The parts of One Touch are called what they play. */
static bool in_a_set(uint8_t part)
{
    for (unsigned i = 0; i < PROJECT_SETS * SEQ_HANDS; i++) if (setup.sets[i / SEQ_HANDS][i % SEQ_HANDS].part == part + 1u) return true;
    return false;
}

static int sets(void)
{
    int n = 0;
    for (unsigned i = 0; i < PROJECT_SETS; i++) for (unsigned h = 0; h < SEQ_HANDS; h++) if (setup.sets[i][h].part != 0u) { n++; break; }
    return n;
}

static void name_sounds(project_pool_t *pool)
{
    static want_t want[SEQ_MAX_PARTS + SEQ_MAX_INITS];
    seq_song_t *g = &pool->song;
    int n = 0, was = sounds_opened();
    for (uint8_t p = 0; p < g->part_count; p++) {
        seq_part_t *k = &g->parts[p];
        want[n++] = (want_t){ k->channel, &k->sound, &k->msb, &k->lsb, &k->program, k->list, k->sound_name, 0u };
    }
    for (uint8_t i = 0; i < g->init_count; i++) {
        seq_init_t *k = &pool->inits[i];
        want[n++] = (want_t){ g->parts[k->part].channel, &k->sound, &k->msb, &k->lsb, &k->program, k->list, k->sound_name, 0u };
    }
    for (int l = 0; l < sounds_lists(); l++) {
        bool more = false;
        for (int i = 0; i < n; i++) more = more || (*want[i].sound != 0u && want[i].found != 2u);
        if (!more) break;
        sounds_open(l);
        for (int i = 0; i < n; i++) look_up(&want[i], l);
    }
    if (was >= 0) sounds_open(was);
    for (uint8_t p = 0; p < g->part_count; p++) if (want[p].found != 0u && in_a_set(p)) sounds_copy_name(pool->part_name[p], PROJECT_NAME_BYTES, g->parts[p].sound_name);
    for (int i = 0; i < n; i++) {
        if (*want[i].sound == 0u || want[i].found != 0u) continue;
        sounds_copy_name(want[i].list, SEQ_LIST_BYTES, style ? "Yamaha style" : "MIDI file");
        snprintf(want[i].name, SEQ_SOUND_BYTES, "Program %u", *want[i].program + 1u);
    }
}

const seq_song_t *import_song(project_settings_t *set, const char **error)
{
    given = false;
    *error = import_problem();
    if (*error) return 0;
    rebuild();                                  /* the memory may have been used for something else */
    *error = import_problem();
    if (*error) return 0;
    project_pool_t *pool = projects_spare();
    name_sounds(pool);
    projects_free_name(file_name, false, pool->name);
    *set = setup;
    set->switch_mode = seq_engine_switch_mode();
    pattern_get_click(set);
    set->click_set = set->click.port != SEQ_PORT_OUT_A;     /* never chosen: it goes to the drums */
    given = true;
    return &pool->song;
}

/* ---- what the screen shows -------------------------------------------------------------- */

const char *import_name(void) { return file_name; }
bool import_is_style(void)    { return style; }
int  import_parts(void)       { return mem && file_name[0] ? mem->smf.part_count : 0; }
int  import_cursor(void)      { return cursor; }
int  import_param_now(void)   { return param; }

bool import_part(int i, bool *taken, const char **name, uint8_t *channel, uint32_t *notes)
{
    if (i < 0 || i >= import_parts()) return false;
    const smf_part_t *p = &mem->smf.part[i];
    *taken = (opt.take >> i & 1u) != 0u;
    *name = p->name[0] ? p->name : p->channel == 9u ? "Drums" : "";
    *channel = p->channel;
    *notes = p->notes;
    return true;
}

int import_taken(void)
{
    int n = 0;
    for (int i = 0; i < import_parts(); i++) n += (int)(opt.take >> i & 1u);
    return n;
}

void import_notes(char *a, char *b, size_t n, bool *error)
{
    const smf_t *s = &mem->smf;
    *error = false;
    a[0] = b[0] = 0;
    if (import_parts() == 0) return;
    const sty_t *y = &mem->sty;
    if (style) snprintf(a, n, y->format ? "%.40s: Yamaha style, SFF%u" : "%.40s: Yamaha style", file_name, y->format);
    else       snprintf(a, n, "%.40s: format %u, %u track%s", file_name, s->format, s->tracks, s->tracks == 1u ? "" : "s");
    if (result != SMF_OK) {
        *error = true;
        snprintf(b, n, "%s", smf_err_text(result));
        return;
    }
    size_t at = strlen(a);
    if (style) {
        int k[4] = { 0 };
        for (uint8_t i = 0; i < y->section_count; i++) k[y->section[i].kind]++;
        snprintf(a + at, n - at, " | Main %d, Intro %d, Ending %d, Fill In %d", k[STY_MAIN], k[STY_INTRO], k[STY_ENDING], k[STY_FILL]);
    } else snprintf(a + at, n - at, " | chain: %u step%s, %u tempo change%s", steps, steps == 1u ? "" : "s", tempos, tempos == 1u ? "" : "s");
    if (!devices_ready(opt.port))  snprintf(b, n, "%s is not plugged in", devices_name(opt.port));
    else if (s->cut)               snprintf(b, n, "The file is damaged: only a part of it could be read");
    else if (style && !y->casm)    snprintf(b, n, "No chord rules in the file: each part gets the usual ones");
    else if (style && sets() > 0)  snprintf(b, n, "IMPORT makes a new project of it with %d One Touch set%s; SysEx effects are left out", sets(), sets() == 1 ? "" : "s");
    else if (style)                snprintf(b, n, "IMPORT makes a new project of it; effects and voices of SysEx are left out");
    else if (s->meter_changes)     snprintf(b, n, "The meter changes in the file: the notes are right, bars are counted in %u/%u", s->meter_num, s->meter_den);
    else if (s->left_out && opt.sounds) snprintf(b, n, "Too many changes of the sound: the last ones are left out");
    else                           snprintf(b, n, "IMPORT makes a new project of it");
}

static void split_text(char *b, size_t n, uint8_t split)
{
    if (split == SMF_AUTO)         snprintf(b, n, "auto");
    else if (split == SMF_MARKERS) snprintf(b, n, "markers");
    else                           snprintf(b, n, "%u bars", split);
}

void import_value(int p, char *b, size_t n)
{
    snprintf(b, n, "-");
    if (import_parts() == 0) return;
    const smf_t *s = &mem->smf;
    switch (p) {
    case IMPORT_OUTPUT:   snprintf(b, n, "%s", devices_name(opt.port)); break;
    case IMPORT_SPLIT:    if (!style) split_text(b, n, opt.split); break;
    case IMPORT_SOUNDS:
        if (style) snprintf(b, n, "%s", style_sounds == STY_GM ? "GM" : style_sounds == STY_YAMAHA ? "Yamaha" : "no");
        else       snprintf(b, n, opt.sounds ? "yes" : "no");
        break;
    case IMPORT_TEMPO:    if (result == SMF_OK) snprintf(b, n, "%u.%02u", setup.tempo_x100 / 100u, setup.tempo_x100 % 100u); break;
    case IMPORT_METER:    snprintf(b, n, "%u/%u", s->meter_num, s->meter_den); break;
    case IMPORT_BARS:     snprintf(b, n, "%lu", (unsigned long)s->bars); break;
    case IMPORT_SECTIONS: if (result == SMF_OK) snprintf(b, n, "%u", sections); break;
    default:              snprintf(b, n, "%lu", (unsigned long)s->notes); break;
    }
}

/* ---- changes -------------------------------------------------------------------------------- */

void import_tap(int i)
{
    if (i < 0 || i >= import_parts()) return;
    opt.take ^= 1ul << i;
    rebuild();
}

void import_take(bool all)
{
    if (import_parts() == 0) return;
    opt.take = all ? 0xFFFFFFFFu : 0u;
    rebuild();
}

void import_move(int dx, int dy)
{
    int i = cursor < 0 ? 0 : cursor + dx + 8 * dy;
    if (i >= 0 && i < import_parts()) cursor = i;
}

void import_param(int p) { if (p < IMPORT_CHANGE && !(style && p == IMPORT_SPLIT)) param = p; }
void import_next_param(int dir)
{
    do param = (param + IMPORT_CHANGE + dir) % IMPORT_CHANGE; while (style && param == IMPORT_SPLIT);
}

static const uint8_t splits[] = { SMF_AUTO, SMF_MARKERS, 4u, 8u, 16u, 32u, 64u };

int import_choices(int p)
{
    return import_parts() == 0 ? 0 : p == IMPORT_OUTPUT ? devices_count() : p == IMPORT_SPLIT ? (style ? 0 : (int)sizeof splits) : p == IMPORT_SOUNDS ? (style ? 3 : 2) : 0;
}

static int chosen(int p)
{
    int i = 0;
    if (p == IMPORT_OUTPUT) return devices_row(opt.port);
    if (p == IMPORT_SOUNDS) return style ? style_sounds : opt.sounds;
    while (splits[i] != opt.split) i++;
    return i;
}

void import_choice(int p, int i, ui_menu_item_t *item)
{
    static char t[UI_MENU_MAX][40];
    char *b = t[i % (int)UI_MENU_MAX];
    memset(item, 0, sizeof *item);
    item->name = b;
    item->now = i == chosen(p);
    if (p == IMPORT_SPLIT)       split_text(b, sizeof t[0], splits[i]);
    else if (p == IMPORT_SOUNDS && style) snprintf(b, sizeof t[0], "%s", i == STY_GM ? "General MIDI, drums on channel 10" : i == STY_YAMAHA ? "banks of Yamaha, as in the file" : "no banks and programs");
    else if (p == IMPORT_SOUNDS) snprintf(b, sizeof t[0], i ? "yes, as in the file" : "no banks and programs");
    else {
        uint8_t k = (uint8_t)devices_at(i);
        snprintf(b, sizeof t[0], devices_ready(k) ? "%s" : "%s  (away)", devices_name(k));
    }
}

void import_choose(int p, int i)
{
    if (i < 0 || i >= import_choices(p)) return;
    param = p;
    if (p == IMPORT_OUTPUT)      opt.port = (uint8_t)devices_at(i);
    else if (p == IMPORT_SPLIT)  opt.split = splits[i];
    else if (style)              style_sounds = (uint8_t)i;
    else                         opt.sounds = i != 0;
    rebuild();
}

void import_change(int p, int d, value_source_t from)
{
    if (p < 0) p = param;
    int n = import_choices(p), div = from == VALUE_KEY ? 1 : from == VALUE_KNOB ? 4 : 3;
    if (n == 0) return;
    param = p;
    if (turn.param != p || turn.from != from || (turn.sum > 0) != (d > 0)) turn.sum = 0;
    turn.param = p;
    turn.from = from;
    turn.sum += d;
    d = turn.sum / div;
    turn.sum -= d * div;
    int i = chosen(p) + d;
    i = i < 0 ? 0 : i >= n ? n - 1 : i;
    if (d != 0 && i != chosen(p)) import_choose(p, i);
}

const char *import_choice_title(int p)
{
    return p == IMPORT_OUTPUT ? "All parts play on" : p == IMPORT_SPLIT ? "Sections" : "Sounds";
}
