/* Cheats for every emulator on the shared shell (included by emu_shell.c), after the HAN-CYD-GBC ones.
 *
 * Files: /sd/CHEATS/<system>/<game>.cht, RetroArch's format ("cheatN_desc / _code / _enable"), or plain
 * "Name = CODE" lines, or bare codes. The game is matched by name: exact first, then ignoring (region)
 * [tags], case and punctuation, then a single file whose name starts like the ROM's. A game without a
 * file gets one when a cheat is found with the finder.
 *
 * Codes write RAM before every frame (the core lists its RAM regions, emu_shell_t.cheat_mem):
 *   any system   ADDR:VAL or ADDR=VAL, ADDR up to 8 hex, VAL 2 / 4 / 8 hex = 1 / 2 / 4 bytes
 *   GB / GBC     GameShark ttVVLLHH (tt 9x = GBC work-RAM bank x)
 *   NES          AAAAVV, 00AAAAVV
 *   SNES         Pro Action Replay AAAAAAVV
 *   Genesis, Neo Geo   AAAAAAVVVV (16-bit)
 *   PS1          GameShark 80AAAAAA VVVV (16-bit), 30AAAAAA 00VV (8-bit)
 *   GBA          CodeBreaker 3AAAAAAA 00VV (8-bit), 8AAAAAAA VVVV (16-bit), unencrypted
 *   DS           Action Replay 0XXXXXXX YYYYYYYY / 1XXXXXXX 0000YYYY / 2XXXXXXX 000000YY
 * Several codes in one cheat are joined with '+'. Game Genie and encrypted codes patch the ROM or
 * need decrypting: they are listed as "n/a".
 * Find a cheat: the value on screen (lives, coins) is searched for in all of RAM, then searched again
 * after it changes, until a few places are left; one is locked at a chosen value as a new cheat. */

#include <ctype.h>
#include <stdlib.h>

#define CH_MAX   64
#define CH_PARTS 4
#define CH_REGIONS 12

typedef struct {
    char desc[80], code[64];
    uint8_t on, ok, n;
    struct { uint32_t addr, val; uint8_t bytes; int8_t bank; } c[CH_PARTS];
} cheat_t;

static cheat_t *s_ch;                   /* CH_MAX entries in PSRAM, while a game runs */
static int s_nch, s_ch_on;
static char s_ch_path[300], s_ch_sys[16];
static int s_ch_dirty;

enum { F_RAW, F_GB, F_NES, F_SNES, F_M68K, F_PSX, F_NDS, F_GBA };
static int ch_family(void)
{
    const char *s = s_ch_sys;
    if (!strcmp(s, "GB") || !strcmp(s, "GBC")) return F_GB;
    if (!strcmp(s, "NES")) return F_NES;
    if (!strcmp(s, "SNES")) return F_SNES;
    if (!strcmp(s, "GEN") || !strcmp(s, "NEOGEO")) return F_M68K;
    if (!strcmp(s, "PSX")) return F_PSX;
    if (!strcmp(s, "DS")) return F_NDS;
    if (!strcmp(s, "GBA")) return F_GBA;
    return F_RAW;
}

static int is_hex(const char *s, int n)
{
    if (n <= 0) return 0;
    for (int i = 0; i < n; i++) if (!isxdigit((unsigned char)s[i])) return 0;
    return 1;
}
static uint32_t hexn(const char *s, int n)
{
    char b[12];
    snprintf(b, sizeof b, "%.*s", n, s);
    return (uint32_t)strtoul(b, NULL, 16);
}

static int ch_parse(cheat_t *ch)
{
    const int fam = ch_family();
    ch->n = 0;
    const char *p = ch->code;
    while (*p && ch->n < CH_PARTS) {
        char part[40];
        int k = 0;
        for (; *p && *p != '+'; p++)
            if (!isspace((unsigned char)*p) && *p != '-' && k < (int)sizeof part - 1) part[k++] = (char)toupper((unsigned char)*p);
        part[k] = 0;
        if (*p == '+') p++;
        if (!k) continue;
        uint32_t addr = 0, val = 0;
        int bytes = 1, bank = -1;
        char *sep = strchr(part, ':');
        if (!sep) sep = strchr(part, '=');
        if (sep) {
            int al = (int)(sep - part), vl = (int)strlen(sep + 1);
            if (!is_hex(part, al) || !is_hex(sep + 1, vl) || al > 8 || (vl != 2 && vl != 4 && vl != 8)) return 0;
            addr = hexn(part, al); val = hexn(sep + 1, vl); bytes = vl / 2;
        } else if (!is_hex(part, k)) {
            return 0;                                           /* Game Genie letters etc. */
        } else if (fam == F_GB && k == 8) {                     /* GameShark ttVVLLHH */
            int tt = (int)hexn(part, 2);
            val = hexn(part + 2, 2);
            addr = hexn(part + 6, 2) << 8 | hexn(part + 4, 2);
            if (tt >= 0x90 && tt <= 0x97) bank = tt & 7;
        } else if (fam == F_NES && (k == 6 || k == 8)) {
            addr = hexn(part + k - 6, 4); val = hexn(part + k - 2, 2);
        } else if (fam == F_SNES && k == 8) {
            addr = hexn(part, 6); val = hexn(part + 6, 2);
        } else if (fam == F_M68K && k == 10) {
            addr = hexn(part, 6); val = hexn(part + 6, 4); bytes = 2;
        } else if (fam == F_PSX && k == 12 && (part[0] == '8' || part[0] == '3') && part[1] == '0') {
            addr = 0x80000000u | (hexn(part + 2, 6) & 0x1FFFFF);
            if (part[0] == '8') { val = hexn(part + 8, 4); bytes = 2; }
            else val = hexn(part + 10, 2);
        } else if (fam == F_NDS && k == 16 && (part[0] == '0' || part[0] == '1' || part[0] == '2')) {
            addr = hexn(part + 1, 7);
            bytes = part[0] == '0' ? 4 : part[0] == '1' ? 2 : 1;
            val = hexn(part + 16 - bytes * 2, bytes * 2);
        } else if (fam == F_GBA && k == 12 && (part[0] == '8' || (part[0] == '3' && part[8] == '0' && part[9] == '0'))) {
            addr = hexn(part + 1, 7);                           /* CodeBreaker 3AAAAAAA 00VV / 8AAAAAAA VVVV */
            if (part[0] == '8') { val = hexn(part + 8, 4); bytes = 2; }
            else val = hexn(part + 10, 2);
        } else {
            return 0;
        }
        ch->c[ch->n].addr = addr; ch->c[ch->n].val = val; ch->c[ch->n].bytes = (uint8_t)bytes; ch->c[ch->n].bank = (int8_t)bank;
        ch->n++;
    }
    return ch->n > 0;
}

/* "Super Mario Land 2 - 6 Golden Coins (USA, Europe) [!]" -> "supermarioland26goldencoins" */
static void norm_name(const char *n, char *o, size_t len)
{
    size_t k = 0;
    int depth = 0;
    for (; *n && k + 1 < len; n++) {
        char c = *n;
        if (c == '(' || c == '[') depth++;
        else if ((c == ')' || c == ']') && depth) depth--;
        else if (!depth && isalnum((unsigned char)c)) o[k++] = (char)tolower((unsigned char)c);
    }
    o[k] = 0;
}

static void ch_find_file(const char *dir, const char *base)
{
    snprintf(s_ch_path, sizeof s_ch_path, "%s/%s.cht", dir, base);
    papp_stat_t st;
    if (papp_fs()->stat(s_ch_path, &st) == 0) return;
    char want[200], got[200], hit[300] = "";
    norm_name(base, want, sizeof want);
    if (strlen(want) < 4) return;
    papp_dir_t *d = papp_fs()->opendir(dir);
    if (!d) return;
    papp_dirent_t e;
    int prefix = 0;
    while (papp_fs()->readdir(d, &e) == 1) {
        size_t l = strlen(e.name);
        if (e.is_dir || l < 5 || strcasecmp(e.name + l - 4, ".cht")) continue;
        e.name[l - 4] = 0;
        norm_name(e.name, got, sizeof got);
        if (!strcmp(got, want)) { snprintf(s_ch_path, sizeof s_ch_path, "%s/%s.cht", dir, e.name); prefix = -1; break; }
        if (strlen(want) >= 8 && !strncmp(got, want, strlen(want))) { snprintf(hit, sizeof hit, "%s/%s.cht", dir, e.name); prefix++; }
    }
    papp_fs()->closedir(d);
    if (prefix == 1) snprintf(s_ch_path, sizeof s_ch_path, "%s", hit);
}

static void unquote(char *v)
{
    while (isspace((unsigned char)*v)) memmove(v, v + 1, strlen(v));
    size_t l = strlen(v);
    while (l && isspace((unsigned char)v[l - 1])) v[--l] = 0;
    if (l >= 2 && v[0] == '"' && v[l - 1] == '"') { memmove(v, v + 1, l - 2); v[l - 2] = 0; }
}

static void ch_count_on(void)
{
    s_ch_on = 0;
    for (int i = 0; i < s_nch; i++) if (s_ch[i].on && s_ch[i].ok) s_ch_on++;
}

static void cheats_load(const char *sys, const char *base)
{
    s_nch = 0;
    s_ch_dirty = 0;
    snprintf(s_ch_sys, sizeof s_ch_sys, "%s", sys);
    if (!s_ch) s_ch = papp_alloc(sizeof(cheat_t) * CH_MAX, PAPP_MEM_LARGE, 4);
    if (!s_ch) return;
    char dir[64];
    snprintf(dir, sizeof dir, "/sd/CHEATS/%s", sys);
    ch_find_file(dir, base);
    if (!strcmp(sys, "GB") || !strcmp(sys, "GBC")) {            /* a GB game's cheats may sit with the GBC ones */
        papp_stat_t st;
        if (papp_fs()->stat(s_ch_path, &st) != 0) {
            char keep[300];
            snprintf(keep, sizeof keep, "%s", s_ch_path);
            snprintf(dir, sizeof dir, "/sd/CHEATS/%s", strcmp(sys, "GB") ? "GB" : "GBC");
            ch_find_file(dir, base);
            if (papp_fs()->stat(s_ch_path, &st) != 0) snprintf(s_ch_path, sizeof s_ch_path, "%s", keep);
        }
    }
    FILE *f = fopen(s_ch_path, "r");
    if (f) {
        char line[200];
        while (fgets(line, sizeof line, f)) {
            unquote(line);
            if (!line[0] || line[0] == '#') continue;
            char *eq = strchr(line, '=');
            if (!eq) {                                           /* a bare code */
                if (s_nch < CH_MAX) {
                    cheat_t *c = &s_ch[s_nch++];
                    memset(c, 0, sizeof *c);
                    snprintf(c->desc, sizeof c->desc, "%s", line);
                    snprintf(c->code, sizeof c->code, "%s", line);
                }
                continue;
            }
            *eq = 0;
            char *key = line, *val = eq + 1;
            unquote(key);
            unquote(val);
            char *us = strchr(key, '_');
            if (!strncmp(key, "cheat", 5) && us && us > key + 5) {      /* cheatN_desc / _code / _enable */
                int idx = atoi(key + 5);
                if (idx < 0 || idx >= CH_MAX) continue;
                while (s_nch <= idx) memset(&s_ch[s_nch++], 0, sizeof(cheat_t));
                if (!strcmp(us + 1, "desc")) snprintf(s_ch[idx].desc, sizeof s_ch[idx].desc, "%s", val);
                else if (!strcmp(us + 1, "code")) snprintf(s_ch[idx].code, sizeof s_ch[idx].code, "%s", val);
                else if (!strcmp(us + 1, "enable")) s_ch[idx].on = !strcmp(val, "true");
            } else if (strcmp(key, "cheats") && s_nch < CH_MAX) {        /* "Name = CODE" */
                cheat_t *c = &s_ch[s_nch++];
                memset(c, 0, sizeof *c);
                snprintf(c->desc, sizeof c->desc, "%s", key);
                snprintf(c->code, sizeof c->code, "%s", val);
            }
        }
        fclose(f);
    }
    int k = 0;
    for (int i = 0; i < s_nch; i++) {
        if (!s_ch[i].code[0]) continue;
        if (!s_ch[i].desc[0]) snprintf(s_ch[i].desc, sizeof s_ch[i].desc, "%s", s_ch[i].code);
        s_ch[i].ok = (uint8_t)ch_parse(&s_ch[i]);
        if (!s_ch[i].ok) s_ch[i].on = 0;
        if (k != i) s_ch[k] = s_ch[i];
        k++;
    }
    s_nch = k;
    ch_count_on();
    if (s_nch) papp_log("cheats: %d from %s\n", s_nch, s_ch_path);
}

static int cheats_save(void)
{
    (papp_fs()->mkdir)("/sd/CHEATS");
    char dir[300];
    snprintf(dir, sizeof dir, "%s", s_ch_path);
    char *sl = strrchr(dir, '/');
    if (sl) { *sl = 0; (papp_fs()->mkdir)(dir); }
    char tmp[310];
    snprintf(tmp, sizeof tmp, "%s.tmp", s_ch_path);
    FILE *f = fopen(tmp, "w");
    if (!f) return 0;
    fprintf(f, "cheats = %d\n\n", s_nch);
    for (int i = 0; i < s_nch; i++) {
        fprintf(f, "cheat%d_desc = \"%s\"\n", i, s_ch[i].desc);
        fprintf(f, "cheat%d_code = \"%s\"\n", i, s_ch[i].code);
        fprintf(f, "cheat%d_enable = %s\n\n", i, s_ch[i].on ? "true" : "false");
    }
    if (fclose(f) != 0) { remove(tmp); return 0; }
    s_ch_dirty = 0;
    return (papp_fs()->rename)(tmp, s_ch_path) == 0;
}

/* RAM regions from the core */
static emu_mem_t s_reg[CH_REGIONS];
static int s_nreg;
static void ch_regions(void) { s_nreg = s_app && s_app->cheat_mem ? s_app->cheat_mem(s_reg, CH_REGIONS) : 0; }

static uint8_t *ch_byte(uint32_t a, int bank)
{
    for (int r = 0; r < s_nreg; r++) {
        const emu_mem_t *m = &s_reg[r];
        if (a < m->base || a - m->base >= m->size || !m->p) continue;
        if (bank >= 0 && m->bank >= 0 && m->bank != bank) continue;
        uint32_t o = a - m->base;
        return &m->p[(m->flags & EMU_MEM_SWAP16) ? o ^ 1 : o];
    }
    return NULL;
}

static int ch_be(uint32_t a)
{
    for (int r = 0; r < s_nreg; r++)
        if (a >= s_reg[r].base && a - s_reg[r].base < s_reg[r].size) return (s_reg[r].flags & EMU_MEM_BE) != 0;
    return 0;
}

/* before every frame */
static void cheats_apply(void)
{
    static int frames;
    if (!s_ch_on) return;
    ch_regions();
    const int check = ++frames == 600;          /* one log line per cheat: bytes mapped, did last frame's write hold */
    for (int i = 0; i < s_nch; i++) {
        const cheat_t *c = &s_ch[i];
        if (!c->on || !c->ok) continue;
        int bytes = 0, mapped = 0, held = 0;
        for (int k = 0; k < c->n; k++) {
            const int nb = c->c[k].bytes, be = ch_be(c->c[k].addr);
            for (int b = 0; b < nb; b++) {
                uint8_t *p = ch_byte(c->c[k].addr + b, c->c[k].bank);
                const uint8_t v = (uint8_t)(c->c[k].val >> (8 * (be ? nb - 1 - b : b)));
                bytes++;
                if (p) { mapped++; held += *p == v; *p = v; }
            }
        }
        if (check) papp_log("cheat check: %s = %s: %d/%d bytes mapped, %d held\n", c->desc, c->code, mapped, bytes, held);
    }
}

/* ── the finder ── */
static uint8_t *s_fmask;
static uint32_t s_fspace, s_fcount;

static uint32_t ch_space(void)
{
    uint32_t n = 0;
    for (int r = 0; r < s_nreg; r++) n += s_reg[r].size;
    return n;
}
/* search index i -> its address (and region in s_at_reg) */
static int s_at_reg;
static int ch_at(uint32_t i, uint32_t *addr)
{
    for (int r = 0; r < s_nreg; r++) {
        if (i < s_reg[r].size) {
            *addr = s_reg[r].base + i;
            s_at_reg = r;
            const emu_mem_t *m = &s_reg[r];
            return m->p ? m->p[(m->flags & EMU_MEM_SWAP16) ? i ^ 1 : i] : -1;
        }
        i -= s_reg[r].size;
    }
    return -1;
}

static void find_free(void)
{
    papp_free(s_fmask);
    s_fmask = NULL;
    s_fspace = s_fcount = 0;
}

static int find_start(int v)
{
    find_free();
    ch_regions();
    s_fspace = ch_space();
    s_fmask = papp_alloc((s_fspace + 7) / 8, PAPP_MEM_LARGE, 4);
    if (!s_fmask) return 0;
    memset(s_fmask, 0, (s_fspace + 7) / 8);
    uint32_t a;
    for (uint32_t i = 0; i < s_fspace; i++)
        if (ch_at(i, &a) == v) { s_fmask[i >> 3] |= (uint8_t)(1 << (i & 7)); s_fcount++; }
    return 1;
}

static void find_refine(int v)
{
    ch_regions();
    if (ch_space() != s_fspace) { find_free(); return; }
    s_fcount = 0;
    uint32_t a;
    for (uint32_t i = 0; i < s_fspace; i++)
        if (s_fmask[i >> 3] & (1 << (i & 7))) {
            if (ch_at(i, &a) == v) s_fcount++;
            else s_fmask[i >> 3] &= (uint8_t)~(1 << (i & 7));
        }
}

/* a number 0..255 with menu lines; -1 = back */
static int pick_number(const char *title, int v)
{
    int sel = 1;
    for (;;) {
        char val[40];
        snprintf(val, sizeof val, "Value\t%d  (hex %02X)", v, v);
        const char *items[] = { val, "+1", "-1", "+10", "-10", "Use this value" };
        int r = papp_ui_menu(title, items, 6, sel);
        if (r < 0 || papp_exit_requested()) return -1;
        sel = r;
        if (r == 5) return v;
        static const int step[] = { 0, 1, -1, 10, -10 };
        if (r >= 1 && r <= 4) v += step[r];
        if (v < 0) v = 0;
        if (v > 255) v = 255;
    }
}

static void ch_note(const char *text) { papp_ui_message("Cheats", text); }

static void find_lock(uint32_t i)
{
    uint32_t addr;
    int cur = ch_at(i, &addr);
    int v = pick_number("Lock at", cur < 0 ? 0 : cur);
    if (v < 0) return;
    if (s_nch >= CH_MAX) { ch_note("The cheat list is full: remove some from the .cht file."); return; }
    cheat_t *c = &s_ch[s_nch];
    memset(c, 0, sizeof *c);
    if (ch_family() == F_GB && s_reg[s_at_reg].bank >= 0)            /* GameShark naming the GBC bank */
        snprintf(c->code, sizeof c->code, "%02X%02X%02X%02X", 0x90 | s_reg[s_at_reg].bank, v, (unsigned)(addr & 0xFF),
                 (unsigned)(addr >> 8));
    else
        snprintf(c->code, sizeof c->code, "%X:%02X", (unsigned)addr, v);
    snprintf(c->desc, sizeof c->desc, "Found %X = %d", (unsigned)addr, v);
    c->on = 1;
    c->ok = (uint8_t)ch_parse(c);
    s_nch++;
    ch_count_on();
    find_free();
    ch_note(cheats_save() ? "Cheat added and switched on." : "Cheat on (the file could not be saved).");
}

static void cheat_finder(void)
{
    if (!s_fmask) {
        int v = pick_number("Find a cheat: the value on screen now", 3);
        if (v < 0) return;
        if (!find_start(v)) { ch_note("Not enough memory to search."); return; }
        char b[96];
        snprintf(b, sizeof b, "%u places hold %d. Play until it changes, then search again.", (unsigned)s_fcount, v);
        ch_note(b);
        return;
    }
    while (s_fmask) {
        char left[48], show[48];
        snprintf(left, sizeof left, "Search the new value\t%u left", (unsigned)s_fcount);
        snprintf(show, sizeof show, "Show the matches\t%s", s_fcount <= 16 ? ">" : "too many");
        const char *items[] = { left, show, "Start over" };
        int i = papp_ui_menu("Find a cheat", items, 3, 0);
        if (i < 0 || papp_exit_requested()) return;
        if (i == 0) {
            int v = pick_number("The value on screen now", 0);
            if (v < 0) continue;
            find_refine(v);
            if (!s_fmask || s_fcount == 0) { find_free(); ch_note("No matches left. Start over with a new search."); return; }
            char b[96];
            snprintf(b, sizeof b, "%u place%s left. %s", (unsigned)s_fcount, s_fcount == 1 ? "" : "s",
                     s_fcount <= 16 ? "Show the matches to lock one." : "Play until it changes again.");
            ch_note(b);
            if (s_fcount > 16) return;
        } else if (i == 1) {
            if (s_fcount > 16) { ch_note("Too many matches to list. Search again after it changes."); continue; }
            static char lab[16][48];
            const char *m[16];
            uint32_t idx[16];
            int n = 0;
            for (uint32_t k = 0; k < s_fspace && n < 16; k++)
                if (s_fmask[k >> 3] & (1 << (k & 7))) {
                    uint32_t a;
                    int v = ch_at(k, &a);
                    snprintf(lab[n], sizeof lab[n], "%X\t= %d", (unsigned)a, v);
                    m[n] = lab[n];
                    idx[n++] = k;
                }
            int j = papp_ui_menu("Matches: pick one", m, n, 0);
            if (j >= 0 && j < n) { find_lock(idx[j]); return; }
        } else {
            find_free();
            cheat_finder();
            return;
        }
    }
}

static void shell_cheats_menu(void)
{
    if (!s_ch) return;
    int sel = 0, page = 0;
    const int per = 20;
    for (;;) {
        static char lab[24][112];
        const char *items[24];
        int ids[24], n = 0;
        int first = page * per, last = first + per < s_nch ? first + per : s_nch;
        for (int i = first; i < last; i++) {
            snprintf(lab[n], sizeof lab[n], "%s\t%s", s_ch[i].desc, s_ch[i].ok ? (s_ch[i].on ? "On" : "Off") : "n/a");
            items[n] = lab[n]; ids[n++] = i;
        }
        if (last < s_nch) { items[n] = "More cheats\t>"; ids[n++] = -2; }
        else if (page) { items[n] = "First cheats\t<"; ids[n++] = -3; }
        snprintf(lab[n], sizeof lab[n], "Find a cheat...%s%s", s_fmask ? "\t" : "", "");
        if (s_fmask) snprintf(lab[n], sizeof lab[n], "Find a cheat...\t%u left", (unsigned)s_fcount);
        items[n] = lab[n]; ids[n++] = -4;
        if (s_ch_on) { items[n] = "All cheats off"; ids[n++] = -5; }
        int r = papp_ui_menu(s_nch ? "Cheats" : "Cheats (no file yet)", items, n, sel < n ? sel : 0);
        if (r < 0 || papp_exit_requested()) break;
        sel = r;
        int id = ids[r];
        if (id >= 0) {
            if (!s_ch[id].ok) ch_note("This code type can't be used: Game Genie and encrypted codes patch the ROM.");
            else { s_ch[id].on ^= 1; s_ch_dirty = 1; }
        } else if (id == -2) { page++; sel = 0; }
        else if (id == -3) { page = 0; sel = 0; }
        else if (id == -4) cheat_finder();
        else if (id == -5) { for (int i = 0; i < s_nch; i++) s_ch[i].on = 0; s_ch_dirty = 1; }
        ch_count_on();
    }
    if (s_ch_dirty) cheats_save();
}

static void cheats_end(void)
{
    if (s_ch_dirty) cheats_save();
    find_free();
    papp_free(s_ch);
    s_ch = NULL;
    s_nch = s_ch_on = 0;
}
