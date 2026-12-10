/*
 * H@N texture-page + CLUT cache for gpu_unai (HN_TEXCACHE): copies of the 4/8 bpp texture pages and CLUTs the
 * primitives use, in FAST memory (internal SRAM) instead of VRAM (PSRAM).
 *   pages  3 units of 32 KB: a 4 bpp page (64 halfwords x 256 rows) = 1 unit, stride 128 bytes; an 8 bpp page
 *          (128 x 256) = 2 neighbouring units, stride 256 bytes. 15 bpp pages and pages under a texture window
 *          offset stay in VRAM. The span drivers index rows with (row * 2048) >> inn.tshift (0 = VRAM).
 *   CLUTs  16 slots of 256 entries (4 bpp: 16 used).
 * Everything that writes VRAM drops the copies it overlaps: drawing commands (bounding box of the vertices,
 * clipped to the drawing area; lines = the whole drawing area), fills, and gpulib's renderer_update_caches (DMA
 * writes, VRAM copies, state loads). All of it runs on the GPU thread (or after a sync).
 * hn_texcache_mode (flags): 1 = CLUTs, 2 = pages (96 KB FAST taken at the first page), 4 = verify (every hit compared
 * with VRAM, mismatches counted in stale_pages / stale_cluts).
 */
#ifndef HN_TEXCACHE_H
#define HN_TEXCACHE_H
#ifdef HN_TEXCACHE
#include <papp/papp.h>

#define TC_UNITS      3
#define TC_UNIT_BYTES (32 * 1024)
#define TC_CLUTS      16

struct hn_tc_stats { unsigned page_hits, page_misses, clut_hits, clut_misses, kb_copied, drops, stale_pages, stale_cluts; };
extern "C" { int hn_texcache_mode; struct hn_tc_stats hn_tc_stats; }

static u8 (*tc_mem)[TC_UNIT_BYTES];                /* TC_UNITS units in FAST, taken on the first page */
PAPP_FAST_BSS static le16_t tc_clut_mem[TC_CLUTS][256] __attribute__((aligned(64)));

struct tc_rect { s16 x0, y0, x1, y1; };          /* VRAM halfwords, x1/y1 exclusive */
static struct { tc_rect r; u16 px, py; u8 bpp, valid; u32 used; } tc_page[TC_UNITS];   /* page starts at its unit */
static struct { tc_rect r; u16 clut, n; u8 valid; u32 used; } tc_clut[TC_CLUTS];
static u32 tc_tick;
static tc_rect tc_union;                          /* covers every valid copy: quick reject for drops */
static u16 tc_clut_val;
static u8 tc_clut_bpp;
static u8 tc_cur_dropped;                         /* a drop happened: re-pick TBA/CBA (they may point at a dropped copy) */
static inline bool tc_overlap(const tc_rect &a, int x0, int y0, int x1, int y1)
{
	return a.x0 < x1 && x0 < a.x1 && a.y0 < y1 && y0 < a.y1;
}

static void tc_recalc_union(void)
{
	tc_rect u = { 1024, 512, 0, 0 };
	for (int i = 0; i < TC_UNITS; i++) if (tc_page[i].valid) {
		const tc_rect &r = tc_page[i].r;
		if (r.x0 < u.x0) u.x0 = r.x0; if (r.y0 < u.y0) u.y0 = r.y0;
		if (r.x1 > u.x1) u.x1 = r.x1; if (r.y1 > u.y1) u.y1 = r.y1;
	}
	for (int i = 0; i < TC_CLUTS; i++) if (tc_clut[i].valid) {
		const tc_rect &r = tc_clut[i].r;
		if (r.x0 < u.x0) u.x0 = r.x0; if (r.y0 < u.y0) u.y0 = r.y0;
		if (r.x1 > u.x1) u.x1 = r.x1; if (r.y1 > u.y1) u.y1 = r.y1;
	}
	tc_union = u;
}

/* VRAM rectangle written: drop the copies under it (wrapping rectangles drop everything they could touch) */
static void tc_drop(int x, int y, int w, int h)
{
	if (w <= 0 || h <= 0) return;
	int x1 = x + w, y1 = y + h;
	if (x1 > 1024 || y1 > 512) { if (x1 > 1024) { x = 0; x1 = 1024; } if (y1 > 512) { y = 0; y1 = 512; } }
	if (!tc_overlap(tc_union, x, y, x1, y1)) return;
	bool any = false;
	for (int i = 0; i < TC_UNITS; i++)
		if (tc_page[i].valid && tc_overlap(tc_page[i].r, x, y, x1, y1)) { tc_page[i].valid = 0; any = true; }
	for (int i = 0; i < TC_CLUTS; i++)
		if (tc_clut[i].valid && tc_overlap(tc_clut[i].r, x, y, x1, y1)) { tc_clut[i].valid = 0; any = true; }
	if (any) { hn_tc_stats.drops++; tc_cur_dropped = 1; tc_recalc_union(); }
}

static void tc_drop_all(void)
{
	tc_cur_dropped = 1;
	for (int i = 0; i < TC_UNITS; i++) tc_page[i].valid = 0;
	for (int i = 0; i < TC_CLUTS; i++) tc_clut[i].valid = 0;
	tc_union = (tc_rect){ 1024, 512, 0, 0 };
}

static inline int tc_sx(u32 w) { return (s32)(w << 21) >> 21; }        /* 11-bit signed vertex x */
static inline int tc_sy(u32 w) { return (s32)((w >> 16) << 21) >> 21; }

/* A drawing command (0x20..0x7f) is about to write VRAM: drop what its bounding box covers */
static void tc_draw(u32 cmd, const le32_t *list)
{
	if (tc_union.x0 >= tc_union.x1) return;          /* nothing cached */
	int ax0 = gpu_unai.DrawingArea[0], ay0 = gpu_unai.DrawingArea[1];
	int ax1 = gpu_unai.DrawingArea[2], ay1 = gpu_unai.DrawingArea[3];
	int x0 = ax0, y0 = ay0, x1 = ax1, y1 = ay1;
	if (cmd < 0x40) {                                 /* polygon: 3 or 4 vertices */
		int n = (cmd & 8) ? 4 : 3, step = 1 + ((cmd & 4) ? 1 : 0) + ((cmd & 0x10) ? 1 : 0);
		int mx0 = 4096, my0 = 4096, mx1 = -4096, my1 = -4096;
		for (int i = 0; i < n; i++) {
			u32 w = le32_to_u32(list[1 + i * step]);
			int vx = tc_sx(w), vy = tc_sy(w);
			if (vx < mx0) mx0 = vx; if (vx > mx1) mx1 = vx;
			if (vy < my0) my0 = vy; if (vy > my1) my1 = vy;
		}
		x0 = mx0 + gpu_unai.DrawingOffset[0]; x1 = mx1 + gpu_unai.DrawingOffset[0] + 1;
		y0 = my0 + gpu_unai.DrawingOffset[1]; y1 = my1 + gpu_unai.DrawingOffset[1] + 1;
	} else if (cmd >= 0x60) {                         /* rectangle */
		u32 w = le32_to_u32(list[1]);
		int sw, sh;
		switch ((cmd >> 3) & 3) {
		case 0: { u32 s = le32_to_u32(list[(cmd & 4) ? 3 : 2]); sw = s & 0x3ff; sh = (s >> 16) & 0x1ff; } break;
		case 1: sw = sh = 1; break;
		case 2: sw = sh = 8; break;
		default: sw = sh = 16; break;
		}
		x0 = tc_sx(w) + gpu_unai.DrawingOffset[0]; x1 = x0 + sw;
		y0 = tc_sy(w) + gpu_unai.DrawingOffset[1]; y1 = y0 + sh;
	}                                                 /* lines: the whole drawing area */
	if (x0 < ax0) x0 = ax0; if (y0 < ay0) y0 = ay0;
	if (x1 > ax1) x1 = ax1; if (y1 > ay1) y1 = ay1;
	if (x0 < x1 && y0 < y1) tc_drop(x0, y0, x1 - x0, y1 - y0);
}

static void tc_verify_page(int i)
{
	int w = tc_page[i].bpp == 4 ? 64 : 128;
	const u8 *c = tc_mem[i];
	for (int y = 0; y < 256; y++)
		if (memcmp(c + y * w * 2, &gpu_unai.vram[FRAME_OFFSET(tc_page[i].px, tc_page[i].py + y)], w * 2)) {
			hn_tc_stats.stale_pages++;
			return;
		}
}

/* The page at (px, py) in 4 or 8 bpp: its copy (loaded on a miss), or NULL = use VRAM */
static const u8 *tc_get_page(u32 px, u32 py, u32 bpp)
{
	if (!tc_mem) {
		tc_mem = (u8 (*)[TC_UNIT_BYTES])papp_alloc(TC_UNITS * TC_UNIT_BYTES, PAPP_MEM_FAST, 64);
		if (!tc_mem) { hn_texcache_mode &= ~2; return NULL; }
	}
	int units = bpp == 4 ? 1 : 2;
	for (int i = 0; i + units <= TC_UNITS; i++)
		if (tc_page[i].valid && tc_page[i].px == px && tc_page[i].py == py && tc_page[i].bpp == bpp) {
			tc_page[i].used = ++tc_tick;
			hn_tc_stats.page_hits++;
			if (hn_texcache_mode & 4) tc_verify_page(i);
			return tc_mem[i];
		}
	int w = bpp == 4 ? 64 : 128;                      /* halfwords per row */
	if (px + w > 1024) return NULL;                   /* 8 bpp page at x 960: wraps in VRAM */
	int best = 0; u32 best_age = 0xffffffff;          /* least recently used unit run */
	for (int i = 0; i + units <= TC_UNITS; i++) {
		u32 age = 0;
		for (int k = 0; k < units; k++) {
			const int j = i + k;                      /* the second unit of an 8 bpp page belongs to the page before it */
			u32 u = tc_page[j].valid ? tc_page[j].used
			      : (j > 0 && tc_page[j - 1].valid && tc_page[j - 1].bpp == 8) ? tc_page[j - 1].used : 0;
			if (u > age) age = u;
		}
		if (age < best_age) { best_age = age; best = i; }
	}
	for (int k = 0; k < units; k++) tc_page[best + k].valid = 0;      /* an 8 bpp page owns both units */
	if (best > 0 && tc_page[best - 1].valid && tc_page[best - 1].bpp == 8)
		tc_page[best - 1].valid = 0;                  /* an 8 bpp page whose second unit is overwritten (stale hits in Gex) */
	u8 *dst = tc_mem[best];
	for (int y = 0; y < 256; y++)
		memcpy(dst + y * w * 2, &gpu_unai.vram[FRAME_OFFSET(px, py + y)], w * 2);
	tc_page[best].r = (tc_rect){ (s16)px, (s16)py, (s16)(px + w), (s16)(py + 256) };
	tc_page[best].px = px; tc_page[best].py = py; tc_page[best].bpp = bpp;
	tc_page[best].valid = 1; tc_page[best].used = ++tc_tick;
	hn_tc_stats.page_misses++;
	hn_tc_stats.kb_copied += w * 2 * 256 / 1024;
	tc_recalc_union();
	return dst;
}

static const le16_t *tc_get_clut(u16 clut, u32 bpp)
{
	u32 n = bpp == 4 ? 16 : 256, x = (clut & 0x3f) << 4, y = (clut >> 6) & 0x1ff;
	if (x + n > 1024) return NULL;
	int lru = -1;
	for (int i = 0; i < TC_CLUTS; i++) {
		if (!tc_clut[i].valid) { if (lru < 0 || tc_clut[lru].valid) lru = i; continue; }
		if (tc_clut[i].clut == clut && tc_clut[i].n == n) {
			tc_clut[i].used = ++tc_tick;
			hn_tc_stats.clut_hits++;
			if ((hn_texcache_mode & 4) && memcmp(tc_clut_mem[i], &gpu_unai.vram[FRAME_OFFSET(x, y)], n * 2))
				hn_tc_stats.stale_pages++;
			return tc_clut_mem[i];
		}
		if (lru < 0 || (tc_clut[lru].valid && tc_clut[i].used < tc_clut[lru].used)) lru = i;
	}
	memcpy(tc_clut_mem[lru], &gpu_unai.vram[FRAME_OFFSET(x, y)], n * 2);
	tc_clut[lru].r = (tc_rect){ (s16)x, (s16)y, (s16)(x + n), (s16)(y + 1) };
	tc_clut[lru].clut = clut; tc_clut[lru].n = n; tc_clut[lru].valid = 1; tc_clut[lru].used = ++tc_tick;
	hn_tc_stats.clut_misses++;
	tc_recalc_union();
	return tc_clut_mem[lru];
}

#endif /* HN_TEXCACHE */
#endif
