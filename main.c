/* PS2 HTML Viewer v2 - graphical (gsKit): colors, simple CSS, scalable fonts */
#include <tamtypes.h>
#include <kernel.h>
#include <sifrpc.h>
#include <loadfile.h>
#include <libpad.h>
#include <gsKit.h>
#include <dmaKit.h>
#include <malloc.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include <dirent.h>
#include <sys/stat.h>
#include "font_data.h"

#ifndef GS_SETREG_ALPHA
#define GS_SETREG_ALPHA(A, B, C, D, FIX) \
    (((u64)(A) & 3) | (((u64)(B) & 3) << 2) | (((u64)(C) & 3) << 4) | (((u64)(D) & 3) << 6) | (((u64)(FIX) & 0xFF) << 32))
#endif

#define PATHLEN  256
#define MAXGLYPH 70000
#define MAXLINES 8000
#define MAXLINKS 256
#define MAXFILE  (1 << 20)
#define MAXENT   512
#define HIST     16
#define PADX     14
#define TOPBAR   30
#define BOTBAR   26
#define BASE_PX  16          /* CSS default font size (before zoom) */
#define MAXSTACK 64
#define MAXRULES 160
#define MAXBOX   900
#define MAXTSH   32

static GSGLOBAL *gs;
static GSTEXTURE atlas;
static int SW = 640, SH = 448;

/* ================= drawing primitives ================= */
static int ainv;                     /* fallback: invert alpha in software (SELECT toggles) */
static int alpha8(unsigned c) {
    int a = (int)(c >> 24), v = a >= 255 ? 128 : a * 128 / 255;
    return ainv ? 128 - v : v;
}
static u64 C_SOLID(unsigned c) { return GS_SETREG_RGBAQ((c >> 16) & 255, (c >> 8) & 255, c & 255, alpha8(c), 0); }
/* textured prims: in fallback mode only the texture alpha is inverted, the vertex alpha stays 1.0 */
static u64 C_TEX(unsigned c)   { return GS_SETREG_RGBAQ(((c >> 16) & 255) >> 1, ((c >> 8) & 255) >> 1, (c & 255) >> 1, ainv ? 128 : alpha8(c), 0); }
static unsigned lerpc(unsigned c1, unsigned c2, int t) {           /* t: 0..256 */
    unsigned r = 0; int k;
    for (k = 0; k < 32; k += 8) {
        int a = (c1 >> k) & 255, b = (c2 >> k) & 255;
        r |= (unsigned)((a * (256 - t) + b * t) >> 8) << k;
    }
    return r;
}
static int pbytes, pmax = 1500000;     /* per-frame GS queue budget (bytes) */
static int spend(int n) { if (pbytes + n > pmax) return 0; pbytes += n; return 1; }
static void rect(float x1, float y1, float x2, float y2, unsigned c) {
    if (x2 <= x1 || y2 <= y1 || (c >> 24) == 0 || !spend(112)) return;
    /* opaque shapes are drawn with blending OFF so they always show up, whatever the blend state is */
    gs->PrimAlphaEnable = ((c >> 24) == 255) ? GS_SETTING_OFF : GS_SETTING_ON;
    gsKit_prim_sprite(gs, x1, y1, x2, y2, 1, C_SOLID(c));
}
static void quadg(float x1, float y1, float x2, float y2, unsigned tl, unsigned tr, unsigned bl, unsigned br) {
    float w = x2 - x1, h = y2 - y1; int n, i;
    if (w <= 0 || h <= 0) return;
    if (tl == tr && bl == br && tl == bl) { rect(x1, y1, x2, y2, tl); return; }
    if (tl == bl && tr == br) {                       /* horizontal gradient */
        n = (int)(w / 4); if (n < 1) n = 1; if (n > 96) n = 96;
        for (i = 0; i < n; i++)
            rect(x1 + w * i / n, y1, x1 + w * (i + 1) / n, y2, lerpc(tl, tr, (2 * i + 1) * 256 / (2 * n)));
        return;
    }
    n = (int)(h / 4); if (n < 1) n = 1; if (n > 96) n = 96;   /* vertical gradient */
    for (i = 0; i < n; i++) {
        int t = (2 * i + 1) * 256 / (2 * n);
        rect(x1, y1 + h * i / n, x2, y1 + h * (i + 1) / n, lerpc(lerpc(tl, tr, 128), lerpc(bl, br, 128), t));
    }
}
/* ================= fonts: glyph store, dynamic atlas, emoji ================= */
#define EMO_FLAG 0x80000000u
#define TA_W 512
#define TA_H 256
#define EM_SLOT 34
typedef struct { unsigned cp; unsigned short adv16; unsigned char w[2], h[2]; short xo[2], yo[2]; unsigned off[2]; unsigned char src; } GRec;
static GRec *grec; static int ngrec; static GRec *gfast[256];
static FILE *ffont; static unsigned fpool; static unsigned char *embpool; static int fonts_ext;
static unsigned rd32(const unsigned char *p) { return p[0] | (p[1] << 8) | (p[2] << 16) | ((unsigned)p[3] << 24); }
static int rd16(const unsigned char *p) { return p[0] | (p[1] << 8); }
static int rds16(const unsigned char *p) { int v = rd16(p); return v >= 32768 ? v - 65536 : v; }

static void build_embedded(void) {         /* fallback: ASCII font compiled into the program */
    int i, cls; unsigned pl = 0;
    ngrec = 96; grec = (GRec *)malloc(sizeof(GRec) * ngrec); embpool = (unsigned char *)malloc(70000); memset(grec, 0, sizeof(GRec) * ngrec);
    for (i = 0; i < 96; i++) {
        GRec *g = &grec[i]; const FGlyph *fg[2]; fg[0] = &font_g0[i]; fg[1] = &font_g1[i];
        g->cp = (i == 95) ? 0x2022u : (unsigned)(32 + i); g->adv16 = fg[1]->adv16; g->src = 1;
        for (cls = 0; cls < 2; cls++) {
            int w = fg[cls]->w, h = fg[cls]->h, x, y; g->w[cls] = (unsigned char)w; g->h[cls] = (unsigned char)h; g->xo[cls] = fg[cls]->xo; g->yo[cls] = fg[cls]->yo;
            if (!w || !h) { g->off[cls] = 0xFFFFFFFFu; g->w[cls] = 0; continue; }
            g->off[cls] = pl;
            for (y = 0; y < h; y++) for (x = 0; x < w; x++) {
                int ai = (fg[cls]->v + y) * FA_W + fg[cls]->u + x, nib = (font_atlas4[ai >> 1] >> ((ai & 1) * 4)) & 15, k = y * w + x;
                if (!(k & 1)) embpool[pl + (k >> 1)] = (unsigned char)nib; else embpool[pl + (k >> 1)] |= (unsigned char)(nib << 4);
            }
            pl += (unsigned)((w * h + 1) / 2);
        }
    }
}
static GRec *frec(unsigned cp) {
    int lo = 0, hi = ngrec - 1;
    if (cp < 256) return gfast[cp];
    while (lo <= hi) { int m = (lo + hi) / 2; if (grec[m].cp == cp) return &grec[m]; if (grec[m].cp < cp) lo = m + 1; else hi = m - 1; }
    return NULL;
}
static GRec *frec_fb(unsigned cp) { GRec *g = frec(cp); if (!g) g = frec(0xFFFD); if (!g) g = frec('?'); return g; }
static void fonts_load(const char *dir) {
    char pth[PATHLEN + 24]; unsigned char hd[24]; int i;
    fonts_ext = 0;
    snprintf(pth, sizeof pth, "%sps2font.dat", dir);
    ffont = fopen(pth, "rb");
    if (ffont && fread(hd, 1, 24, ffont) == 24 && !memcmp(hd, "PFN1", 4)) {
        int n = (int)rd32(hd + 4); unsigned rs = rd32(hd + 20);
        fpool = rd32(hd + 16);
        if (rs == 28 && n > 0 && n < 200000) {
            unsigned char *rb = (unsigned char *)malloc((size_t)n * 28);
            if (rb && fread(rb, 1, (size_t)n * 28, ffont) == (size_t)n * 28) {
                grec = (GRec *)malloc(sizeof(GRec) * n);
                for (i = 0; i < n; i++) {
                    const unsigned char *r = rb + i * 28; GRec *g = &grec[i];
                    g->cp = rd32(r); g->adv16 = (unsigned short)rd16(r + 4); g->off[0] = rd32(r + 8); g->off[1] = rd32(r + 12);
                    g->w[0] = r[16]; g->h[0] = r[17]; g->w[1] = r[18]; g->h[1] = r[19];
                    g->xo[0] = (short)rds16(r + 20); g->yo[0] = (short)rds16(r + 22); g->xo[1] = (short)rds16(r + 24); g->yo[1] = (short)rds16(r + 26); g->src = 0;
                }
                ngrec = n; fonts_ext = 1;
            }
            free(rb);
        }
    }
    if (!fonts_ext) { if (ffont) { fclose(ffont); ffont = NULL; } build_embedded(); }
    for (i = 0; i < 256; i++) gfast[i] = NULL;
    for (i = 0; i < ngrec; i++) if (grec[i].cp < 256) gfast[grec[i].cp] = &grec[i];
}
static int adv8(unsigned ch, int px) {              /* advance in 1/8 pixel */
    GRec *g;
    if (ch & EMO_FLAG) return px * 96 / 10;
    g = frec_fb(ch);
    if (!g) return px * 4;
    return g->adv16 * px / (2 * FA_PX1);
}

/* ---- dynamic text atlas ---- */
typedef struct { unsigned key; short u, v; } Slot;
static Slot slots[2048];
static int nslots, sx_, sy_, sh_, ta_dirty, ta_full;
static unsigned char ta_a[TA_W * TA_H];
static u32 *ta_mem;
static unsigned char bmbuf[33000];
static u32 ta_px(int a) { if (ainv) a = 128 - a; return ((u32)a << 24) | 0x00FFFFFF; }
static void ta_clear(void) {
    int i;
    memset(ta_a, 0, sizeof ta_a); memset(slots, 0, sizeof slots); nslots = sx_ = sy_ = sh_ = 0; ta_full = 0; ta_dirty = 1;
    if (ta_mem) for (i = 0; i < TA_W * TA_H; i++) ta_mem[i] = ta_px(0);
}
static int read_bitmap(const GRec *g, int cls) {
    int n = (g->w[cls] * g->h[cls] + 1) / 2;
    if (g->src == 1) { memcpy(bmbuf, embpool + g->off[cls], n); return 1; }
    if (!ffont) return 0;
    if (fseek(ffont, (long)(fpool + g->off[cls]), SEEK_SET) != 0) return 0;
    return fread(bmbuf, 1, n, ffont) == (size_t)n;
}
static const Slot *tslot(const GRec *g, int cls) {
    unsigned key = ((g->cp << 1) | (unsigned)cls) + 1, h = (key * 2654435761u) >> 21;
    int w = g->w[cls], hh = g->h[cls], x, y;
    while (slots[h].key) { if (slots[h].key == key) return &slots[h]; h = (h + 1) & 2047; }
    if (nslots > 1400) { ta_full = 1; return NULL; }
    if (sx_ + w + 2 > TA_W) { sx_ = 0; sy_ += sh_; sh_ = 0; }
    if (sy_ + hh + 2 > TA_H) { ta_full = 1; return NULL; }
    if (!read_bitmap(g, cls)) return NULL;
    for (y = 0; y < hh; y++) for (x = 0; x < w; x++) {
        int k = y * w + x, nib = (bmbuf[k >> 1] >> ((k & 1) * 4)) & 15, a = nib * 128 / 15, o = (sy_ + 1 + y) * TA_W + sx_ + 1 + x;
        ta_a[o] = (unsigned char)a; if (ta_mem) ta_mem[o] = ta_px(a);
    }
    slots[h].key = key; slots[h].u = (short)(sx_ + 1); slots[h].v = (short)(sy_ + 1); nslots++;
    sx_ += w + 2; if (hh + 2 > sh_) sh_ = hh + 2; ta_dirty = 1;
    return &slots[h];
}

/* ---- emoji ---- */
typedef struct { unsigned short n, img; unsigned cps[12]; } ESeq;
static ESeq *eseq; static int neseq; static FILE *femoji; static unsigned em_img_off;
static u32 *em_mem, *em_can; static GSTEXTURE emtex;
static int em_slot_img[49], em_nslot, em_dirty, em_full;
static void emoji_load(const char *dir) {
    char pth[PATHLEN + 24]; unsigned char hd[20]; int i, k;
    neseq = 0;
    snprintf(pth, sizeof pth, "%sps2emoji.dat", dir);
    femoji = fopen(pth, "rb");
    if (!femoji) return;
    if (fread(hd, 1, 20, femoji) == 20 && !memcmp(hd, "PEMJ", 4) && rd32(hd + 16) == 32) {
        int n = (int)rd32(hd + 4); unsigned char *rb;
        em_img_off = rd32(hd + 12);
        if (n > 0 && n < 100000 && (rb = (unsigned char *)malloc((size_t)n * 52)) != NULL) {
            if (fread(rb, 1, (size_t)n * 52, femoji) == (size_t)n * 52) {
                eseq = (ESeq *)malloc(sizeof(ESeq) * n);
                for (i = 0; i < n; i++) { const unsigned char *r = rb + i * 52; eseq[i].n = (unsigned short)rd16(r); eseq[i].img = (unsigned short)rd16(r + 2); for (k = 0; k < 12; k++) eseq[i].cps[k] = rd32(r + 4 + k * 4); }
                neseq = n;
            }
            free(rb);
        }
    }
    if (!neseq) { fclose(femoji); femoji = NULL; }
}
static u32 em_px(unsigned w16, int inv) {
    int r = (w16 & 15) * 17, g = ((w16 >> 4) & 15) * 17, b = ((w16 >> 8) & 15) * 17, a = ((w16 >> 12) & 15) * 128 / 15;
    if (inv) a = 128 - a;
    return ((u32)a << 24) | ((u32)b << 16) | ((u32)g << 8) | (u32)r;
}
static void em_clear(void) {
    int i;
    em_nslot = 0; em_full = 0; em_dirty = 1;
    if (em_mem) for (i = 0; i < 256 * 256; i++) { em_can[i] = 0; em_mem[i] = em_px(0, ainv); }
}
static int em_get(int img, float *u, float *v) {
    int i, col, row; unsigned char raw[2048];
    for (i = 0; i < em_nslot; i++) if (em_slot_img[i] == img) goto found;
    if (em_nslot >= 49) { em_full = 1; return 0; }
    if (!femoji || fseek(femoji, (long)(em_img_off + (unsigned)img * 2048u), SEEK_SET) != 0 || fread(raw, 1, 2048, femoji) != 2048) return 0;
    i = em_nslot++; em_slot_img[i] = img;
    { int px, py, x0 = (i % 7) * EM_SLOT + 1, y0 = (i / 7) * EM_SLOT + 1;
      unsigned px16[32 * 32]; int it;
      for (py = 0; py < 32 * 32; py++) px16[py] = (unsigned)rd16(raw + py * 2);
      /* bleed colour into fully transparent pixels so bilinear filtering does not create dark halos */
      for (it = 0; it < 2; it++) {
          unsigned tmp[32 * 32]; memcpy(tmp, px16, sizeof tmp);
          for (py = 0; py < 32; py++) for (px = 0; px < 32; px++) {
              if (px16[py * 32 + px] >> 12) continue;
              { int dx, dy, n = 0, r = 0, g = 0, b = 0;
                for (dy = -1; dy <= 1; dy++) for (dx = -1; dx <= 1; dx++) {
                    int qx = px + dx, qy = py + dy; unsigned q;
                    if (qx < 0 || qy < 0 || qx > 31 || qy > 31) continue;
                    q = px16[qy * 32 + qx]; if (!(q >> 12)) continue;
                    r += q & 15; g += (q >> 4) & 15; b += (q >> 8) & 15; n++;
                }
                if (n) tmp[py * 32 + px] = (unsigned)((r / n) | ((g / n) << 4) | ((b / n) << 8)); }
          }
          memcpy(px16, tmp, sizeof tmp);
      }
      for (py = 0; py < 32; py++) for (px = 0; px < 32; px++) { unsigned w16 = px16[py * 32 + px]; int o = (y0 + py) * 256 + x0 + px; em_can[o] = em_px(w16, 0); em_mem[o] = em_px(w16, ainv); } }
    em_dirty = 1;
found:
    col = i % 7; row = i / 7; *u = (float)(col * EM_SLOT + 1); *v = (float)(row * EM_SLOT + 1); return 1;
}
static void glyph_draw(float x, float base, int px, unsigned ch, unsigned color, int bold) {
    const GRec *g; const Slot *sl; float s, x1, y1; int pass, cls;
    if (ch & EMO_FLAG) {
        float u, v, sz = px * 1.2f;
        if (!em_mem || !em_get((int)(ch & 0xFFFF), &u, &v) || !spend(176)) return;
        gs->PrimAlphaEnable = GS_SETTING_ON;
        x1 = x + px * 0.04f; y1 = base - px * 1.0f;
        gsKit_prim_sprite_texture(gs, &emtex, x1, y1, u, v, x1 + sz, y1 + sz, u + 32, v + 32, 1, C_TEX(0xFFFFFFFF));
        return;
    }
    if (ch < 33) return;
    g = frec_fb(ch);
    if (!g) return;
    cls = (px <= 26) ? 0 : 1;
    if (cls == 1 && g->w[1] == 0) cls = 0;
    if (g->w[cls] == 0) return;
    sl = tslot(g, cls);
    if (!sl) return;
    gs->PrimAlphaEnable = GS_SETTING_ON;
    s = (float)px / (cls ? FA_PX1 : FA_PX0);
    y1 = base - g->yo[cls] * s;
    for (pass = 0; pass <= (bold ? 1 : 0); pass++) {
        if (!spend(176)) return;
        x1 = x + g->xo[cls] * s + pass * (px / 24 + 1);
        gsKit_prim_sprite_texture(gs, &atlas, x1, y1, (float)sl->u, (float)sl->v, x1 + g->w[cls] * s, y1 + g->h[cls] * s,
                                  (float)(sl->u + g->w[cls]), (float)(sl->v + g->h[cls]), 1, C_TEX(color));
    }
}

/* ================= Arabic shaping + bidi (UAX #9, simplified) ================= */
/* generated by gen_text_font.py */
typedef struct { unsigned short base, iso, fin, ini, med; unsigned char jt; } ArForm; /* jt: 1 right-joining, 2 dual */
static const ArForm ar_forms[] = {
{0x0622,0xFE81,0xFE82,0xFE81,0xFE82,1},
{0x0623,0xFE83,0xFE84,0xFE83,0xFE84,1},
{0x0624,0xFE85,0xFE86,0xFE85,0xFE86,1},
{0x0625,0xFE87,0xFE88,0xFE87,0xFE88,1},
{0x0626,0xFE89,0xFE8A,0xFE8B,0xFE8C,2},
{0x0627,0xFE8D,0xFE8E,0xFE8D,0xFE8E,1},
{0x0628,0xFE8F,0xFE90,0xFE91,0xFE92,2},
{0x0629,0xFE93,0xFE94,0xFE93,0xFE94,1},
{0x062A,0xFE95,0xFE96,0xFE97,0xFE98,2},
{0x062B,0xFE99,0xFE9A,0xFE9B,0xFE9C,2},
{0x062C,0xFE9D,0xFE9E,0xFE9F,0xFEA0,2},
{0x062D,0xFEA1,0xFEA2,0xFEA3,0xFEA4,2},
{0x062E,0xFEA5,0xFEA6,0xFEA7,0xFEA8,2},
{0x062F,0xFEA9,0xFEAA,0xFEA9,0xFEAA,1},
{0x0630,0xFEAB,0xFEAC,0xFEAB,0xFEAC,1},
{0x0631,0xFEAD,0xFEAE,0xFEAD,0xFEAE,1},
{0x0632,0xFEAF,0xFEB0,0xFEAF,0xFEB0,1},
{0x0633,0xFEB1,0xFEB2,0xFEB3,0xFEB4,2},
{0x0634,0xFEB5,0xFEB6,0xFEB7,0xFEB8,2},
{0x0635,0xFEB9,0xFEBA,0xFEBB,0xFEBC,2},
{0x0636,0xFEBD,0xFEBE,0xFEBF,0xFEC0,2},
{0x0637,0xFEC1,0xFEC2,0xFEC3,0xFEC4,2},
{0x0638,0xFEC5,0xFEC6,0xFEC7,0xFEC8,2},
{0x0639,0xFEC9,0xFECA,0xFECB,0xFECC,2},
{0x063A,0xFECD,0xFECE,0xFECF,0xFED0,2},
{0x0640,0x0640,0x0640,0x0640,0x0640,2},
{0x0641,0xFED1,0xFED2,0xFED3,0xFED4,2},
{0x0642,0xFED5,0xFED6,0xFED7,0xFED8,2},
{0x0643,0xFED9,0xFEDA,0xFEDB,0xFEDC,2},
{0x0644,0xFEDD,0xFEDE,0xFEDF,0xFEE0,2},
{0x0645,0xFEE1,0xFEE2,0xFEE3,0xFEE4,2},
{0x0646,0xFEE5,0xFEE6,0xFEE7,0xFEE8,2},
{0x0647,0xFEE9,0xFEEA,0xFEEB,0xFEEC,2},
{0x0648,0xFEED,0xFEEE,0xFEED,0xFEEE,1},
{0x0649,0xFEEF,0xFEF0,0xFBE8,0xFBE9,2},
{0x064A,0xFEF1,0xFEF2,0xFEF3,0xFEF4,2},
{0x0679,0xFB66,0xFB67,0xFB68,0xFB69,2},
{0x067A,0xFB5E,0xFB5F,0xFB60,0xFB61,2},
{0x067B,0xFB52,0xFB53,0xFB54,0xFB55,2},
{0x067E,0xFB56,0xFB57,0xFB58,0xFB59,2},
{0x067F,0xFB62,0xFB63,0xFB64,0xFB65,2},
{0x0680,0xFB5A,0xFB5B,0xFB5C,0xFB5D,2},
{0x0683,0xFB76,0xFB77,0xFB78,0xFB79,2},
{0x0684,0xFB72,0xFB73,0xFB74,0xFB75,2},
{0x0686,0xFB7A,0xFB7B,0xFB7C,0xFB7D,2},
{0x0687,0xFB7E,0xFB7F,0xFB80,0xFB81,2},
{0x0688,0xFB88,0xFB89,0xFB88,0xFB89,1},
{0x068C,0xFB84,0xFB85,0xFB84,0xFB85,1},
{0x068D,0xFB82,0xFB83,0xFB82,0xFB83,1},
{0x068E,0xFB86,0xFB87,0xFB86,0xFB87,1},
{0x0691,0xFB8C,0xFB8D,0xFB8C,0xFB8D,1},
{0x0698,0xFB8A,0xFB8B,0xFB8A,0xFB8B,1},
{0x06A4,0xFB6A,0xFB6B,0xFB6C,0xFB6D,2},
{0x06A6,0xFB6E,0xFB6F,0xFB70,0xFB71,2},
{0x06A9,0xFB8E,0xFB8F,0xFB90,0xFB91,2},
{0x06AD,0xFBD3,0xFBD4,0xFBD5,0xFBD6,2},
{0x06AF,0xFB92,0xFB93,0xFB94,0xFB95,2},
{0x06B1,0xFB9A,0xFB9B,0xFB9C,0xFB9D,2},
{0x06B3,0xFB96,0xFB97,0xFB98,0xFB99,2},
{0x06BA,0xFB9E,0xFB9F,0xFB9E,0xFB9F,1},
{0x06BB,0xFBA0,0xFBA1,0xFBA2,0xFBA3,2},
{0x06BE,0xFBAA,0xFBAB,0xFBAC,0xFBAD,2},
{0x06C6,0xFBD9,0xFBDA,0xFBD9,0xFBDA,1},
{0x06C7,0xFBD7,0xFBD8,0xFBD7,0xFBD8,1},
{0x06C8,0xFBDB,0xFBDC,0xFBDB,0xFBDC,1},
{0x06CB,0xFBDE,0xFBDF,0xFBDE,0xFBDF,1},
{0x06CC,0xFBFC,0xFBFD,0xFBFE,0xFBFF,2},
{0x06D0,0xFBE4,0xFBE5,0xFBE6,0xFBE7,2}
};
#define N_AR_FORMS 68
/* lam+alef ligatures: alef variant, isolated, final */
static const unsigned short ar_lig[][3] = {
{0x0622,0xFEF5,0xFEF6},
{0x0623,0xFEF7,0xFEF8},
{0x0625,0xFEF9,0xFEFA},
{0x0627,0xFEFB,0xFEFC}
};
#define N_AR_LIG 4

static const ArForm *ar_find(unsigned cp) {
    int lo = 0, hi = N_AR_FORMS - 1;
    while (lo <= hi) { int m = (lo + hi) / 2; if (ar_forms[m].base == cp) return &ar_forms[m]; if (ar_forms[m].base < cp) lo = m + 1; else hi = m - 1; }
    return NULL;
}
static int ar_is_mark(unsigned cp) { return (cp >= 0x64B && cp <= 0x65F) || cp == 0x670 || (cp >= 0x6D6 && cp <= 0x6DC) || (cp >= 0x6DF && cp <= 0x6E4) || cp == 0x6E7 || cp == 0x6E8 || (cp >= 0x6EA && cp <= 0x6ED) || (cp >= 0x610 && cp <= 0x61A); }
static int ar_dual(unsigned cp) { const ArForm *f = ar_find(cp); return (f && f->jt == 2) || cp == 0x640 || cp == 0x200D; }
static int ar_joins_back(unsigned cp) { const ArForm *f = ar_find(cp); return (f && f->jt >= 1) || cp == 0x640 || cp == 0x200D; }
static int adv_tent(unsigned ch, int px) {       /* tentative width for Arabic letters: widest of all forms */
    const ArForm *f; int a, b;
    if (ch & EMO_FLAG) return adv8(ch, px);
    f = ar_find(ch);
    if (!f) return adv8(ch, px);
    a = adv8(f->iso, px); b = adv8(f->fin, px); if (b > a) a = b; b = adv8(f->ini, px); if (b > a) a = b; b = adv8(f->med, px); if (b > a) a = b;
    return a;
}
static int rtl_cp(unsigned cp) { return (cp >= 0x590 && cp <= 0x8FF) || (cp >= 0xFB1D && cp <= 0xFDFF) || (cp >= 0xFE70 && cp <= 0xFEFF) || cp == 0x200F || (cp >= 0x202A && cp <= 0x202E); }
enum { B_L, B_R, B_AL, B_EN, B_ES, B_ET, B_AN, B_CS, B_NSM, B_BN, B_WS, B_ON };
static int bidi_class(unsigned cp) {
    if (cp & EMO_FLAG) return B_ON;
    if (cp < 0x80) {
        if ((cp >= 'A' && cp <= 'Z') || (cp >= 'a' && cp <= 'z')) return B_L;
        if (cp >= '0' && cp <= '9') return B_EN;
        if (cp == '+' || cp == '-') return B_ES;
        if (cp == '#' || cp == '$' || cp == '%') return B_ET;
        if (cp == ',' || cp == '.' || cp == '/' || cp == ':') return B_CS;
        if (cp == ' ' || cp == '\t') return B_WS;
        return B_ON;
    }
    if (cp < 0xC0) { if (cp == 0xA0) return B_CS; if (cp == 0xAA || cp == 0xB5 || cp == 0xBA) return B_L; if (cp >= 0xA2 && cp <= 0xA5) return B_ET; if (cp == 0xB0 || cp == 0xB1) return B_ET; if (cp == 0xB2 || cp == 0xB3 || cp == 0xB9) return B_EN; return B_ON; }
    if (cp < 0x300) return (cp == 0xD7 || cp == 0xF7) ? B_ON : B_L;
    if (cp < 0x370) return B_NSM;
    if (cp < 0x590) return B_L;
    if (cp < 0x600) return B_R;
    if (cp < 0x700) {
        if (cp <= 0x605) return B_AN; if (cp <= 0x607) return B_ON; if (cp == 0x608) return B_AL; if (cp <= 0x60A) return B_ET; if (cp == 0x60B) return B_AL; if (cp == 0x60C) return B_CS;
        if (cp == 0x60D) return B_AL; if (cp <= 0x60F) return B_ON; if (cp <= 0x61A) return B_NSM; if (cp <= 0x61F) return B_AL; if (cp <= 0x64A) return B_AL; if (cp <= 0x65F) return B_NSM;
        if (cp <= 0x669) return B_AN; if (cp == 0x66A) return B_ET; if (cp <= 0x66C) return B_AN; if (cp <= 0x66F) return B_AL; if (cp == 0x670) return B_NSM; if (cp <= 0x6D5) return B_AL;
        if (cp <= 0x6DC) return B_NSM; if (cp == 0x6DD) return B_AN; if (cp == 0x6DE) return B_ON; if (cp <= 0x6E4) return B_NSM; if (cp <= 0x6E6) return B_AL; if (cp <= 0x6E8) return B_NSM;
        if (cp == 0x6E9) return B_ON; if (cp <= 0x6ED) return B_NSM; if (cp <= 0x6EF) return B_AL; if (cp <= 0x6F9) return B_EN; return B_AL;
    }
    if (cp < 0x900) return B_AL;
    if (cp >= 0x2000 && cp <= 0x200A) return B_WS;
    if (cp >= 0x200B && cp <= 0x200D) return B_BN;
    if (cp == 0x200E) return B_L; if (cp == 0x200F) return B_R;
    if (cp >= 0x2010 && cp <= 0x2027) return B_ON;
    if (cp >= 0x2030 && cp <= 0x2034) return B_ET;
    if (cp >= 0x2028 && cp <= 0x2BFF) return (cp >= 0x20A0 && cp <= 0x20CF) ? B_ET : B_ON;
    if (cp >= 0xFB1D && cp <= 0xFB4F) return B_R;
    if (cp >= 0xFB50 && cp <= 0xFDFF) return (cp == 0xFD3E || cp == 0xFD3F) ? B_ON : B_AL;
    if (cp >= 0xFE70 && cp <= 0xFEFF) return B_AL;
    if (cp == 0xFFFD) return B_ON;
    return B_L;
}
static unsigned mirror_cp(unsigned cp) {
    switch (cp) { case '(': return ')'; case ')': return '('; case '[': return ']'; case ']': return '['; case '{': return '}'; case '}': return '{'; case '<': return '>'; case '>': return '<';
        case 0xAB: return 0xBB; case 0xBB: return 0xAB; case 0x2039: return 0x203A; case 0x203A: return 0x2039; case 0x2190: return 0x2192; case 0x2192: return 0x2190; }
    return cp;
}
static unsigned char bd_t[MAXGLYPH], bd_l[MAXGLYPH];
static unsigned bd_c[MAXGLYPH], bd_o[MAXGLYPH];
static int bd_ord[MAXGLYPH];
/* input: logical cps c[0..n); output: shaped cps o[] (0 = hidden) and visual order ord[] */
static void bidi_shape(const unsigned *c, int n, int base, unsigned *o, int *ord) {
    int i, j, k, sos = base ? B_R : B_L, prev, ls, maxl = 0, minodd = 99, lv;
    for (i = 0; i < n; i++) o[i] = c[i];
    /* 1. Arabic joining */
    for (i = 0; i < n; i++) {
        const ArForm *f = ar_find(c[i]); int p, q, prevj, nextj;
        if (!f) continue;
        p = i - 1; while (p >= 0 && ar_is_mark(c[p])) p--;
        prevj = p >= 0 && ar_dual(c[p]);
        q = i + 1; while (q < n && ar_is_mark(c[q])) q++;
        if (c[i] == 0x644 && q < n && (c[q] == 0x622 || c[q] == 0x623 || c[q] == 0x625 || c[q] == 0x627)) {
            int t, done = 0;
            for (t = 0; t < N_AR_LIG; t++) if (ar_lig[t][0] == c[q]) { o[i] = prevj ? ar_lig[t][2] : ar_lig[t][1]; o[q] = 0; i = q; done = 1; break; }
            if (done) continue;
        }
        nextj = q < n && f->jt == 2 && ar_joins_back(c[q]);
        if (f->jt == 2) o[i] = prevj ? (nextj ? f->med : f->fin) : (nextj ? f->ini : f->iso);
        else o[i] = prevj ? f->fin : f->iso;
    }
    /* 2. bidi classes and weak rules */
    for (i = 0; i < n; i++) bd_t[i] = (unsigned char)bidi_class(c[i]);
    prev = sos; for (i = 0; i < n; i++) { if (bd_t[i] == B_NSM) bd_t[i] = (unsigned char)prev; else if (bd_t[i] != B_BN) prev = bd_t[i]; }
    ls = sos; for (i = 0; i < n; i++) { if (bd_t[i] == B_L || bd_t[i] == B_R || bd_t[i] == B_AL) ls = bd_t[i]; else if (bd_t[i] == B_EN && ls == B_AL) bd_t[i] = B_AN; }
    for (i = 0; i < n; i++) if (bd_t[i] == B_AL) bd_t[i] = B_R;
    for (i = 1; i + 1 < n; i++) {
        if (bd_t[i] == B_ES && bd_t[i - 1] == B_EN && bd_t[i + 1] == B_EN) bd_t[i] = B_EN;
        else if (bd_t[i] == B_CS && bd_t[i - 1] == bd_t[i + 1] && (bd_t[i - 1] == B_EN || bd_t[i - 1] == B_AN)) bd_t[i] = bd_t[i - 1];
    }
    for (i = 0; i < n;) {
        if (bd_t[i] == B_ET) { j = i; while (j < n && bd_t[j] == B_ET) j++; if ((i > 0 && bd_t[i - 1] == B_EN) || (j < n && bd_t[j] == B_EN)) for (k = i; k < j; k++) bd_t[k] = B_EN; i = j; } else i++;
    }
    for (i = 0; i < n; i++) if (bd_t[i] == B_ES || bd_t[i] == B_ET || bd_t[i] == B_CS) bd_t[i] = B_ON;
    ls = sos; for (i = 0; i < n; i++) { if (bd_t[i] == B_L || bd_t[i] == B_R) ls = bd_t[i]; else if (bd_t[i] == B_EN && ls == B_L) bd_t[i] = B_L; }
    /* 3. neutrals (N1/N2) */
    for (i = 0; i < n;) {
        if (bd_t[i] == B_WS || bd_t[i] == B_ON || bd_t[i] == B_BN) {
            int before, after; j = i; while (j < n && (bd_t[j] == B_WS || bd_t[j] == B_ON || bd_t[j] == B_BN)) j++;
            before = i == 0 ? sos : bd_t[i - 1]; after = j >= n ? sos : bd_t[j];
            if (before == B_EN || before == B_AN) before = B_R; if (after == B_EN || after == B_AN) after = B_R;
            { int d = (before == after) ? before : (base ? B_R : B_L); for (k = i; k < j; k++) bd_t[k] = (unsigned char)d; }
            i = j;
        } else i++;
    }
    /* 4. levels */
    for (i = 0; i < n; i++) {
        int t = bd_t[i];
        if (!base) bd_l[i] = (unsigned char)(t == B_L ? 0 : t == B_R ? 1 : 2);
        else bd_l[i] = (unsigned char)(t == B_R ? 1 : 2);
    }
    i = n - 1; while (i >= 0 && (bidi_class(c[i]) == B_WS || bidi_class(c[i]) == B_BN)) { bd_l[i] = (unsigned char)base; i--; }   /* L1 */
    for (i = 0; i < n; i++) { if (bd_l[i] > maxl) maxl = bd_l[i]; if ((bd_l[i] & 1) && bd_l[i] < minodd) minodd = bd_l[i]; if (bd_l[i] & 1) o[i] = mirror_cp(o[i]); }
    for (i = 0; i < n; i++) ord[i] = i;
    for (lv = maxl; lv >= minodd && lv >= 1; lv--) {
        for (i = 0; i < n;) {
            if (bd_l[ord[i]] >= lv) { j = i; while (j < n && bd_l[ord[j]] >= lv) j++; for (k = 0; k < (j - i) / 2; k++) { int t = ord[i + k]; ord[i + k] = ord[j - 1 - k]; ord[j - 1 - k] = t; } i = j; } else i++;
        }
    }
}
/* ---- UI strings (UTF-8): shaped + reordered ---- */
static int utf8_dec(const char **pp, const char *end) {
    const unsigned char *p = (const unsigned char *)*pp; int c = *p, extra = (c >= 0xF0) ? 3 : (c >= 0xE0) ? 2 : (c >= 0xC0) ? 1 : 0, cp;
    cp = extra == 3 ? (c & 7) : extra == 2 ? (c & 15) : extra == 1 ? (c & 31) : c; p++;
    while (extra-- > 0 && (const char *)p < end && (*p & 0xC0) == 0x80) cp = (cp << 6) | (*p++ & 63);
    *pp = (const char *)p; return cp;
}
static int neseq_ui(void); static int emo_exact_ui(unsigned cp);
static int ui_prepare(const char *s, unsigned *o, int *ord, int max) {
    unsigned c[256]; int n = 0, i, base = 0; const char *e = s + strlen(s);
    while (*s && n < max && n < 255) {
        unsigned cp = (unsigned)utf8_dec(&s, e);
        if (cp == 0xFE0F || cp == 0xFE0E || cp == 0x200D) continue;
        if (cp >= 0x2190 && neseq_ui()) { int im = emo_exact_ui(cp); if (im >= 0) cp = EMO_FLAG | (unsigned)im; }
        c[n++] = cp;
    }
    for (i = 0; i < n; i++) { int t = bidi_class(c[i]); if (t == B_L) { base = 0; break; } if (t == B_R || t == B_AL) { base = 1; break; } }
    bidi_shape(c, n, base, o, ord);
    return n;
}
static float str_draw(float x, float base, int px, unsigned color, const char *s) {
    unsigned o[256]; int ord[256], n = ui_prepare(s, o, ord, 256), k;
    for (k = 0; k < n; k++) { unsigned ch = o[ord[k]]; if (!ch) continue; glyph_draw(x, base, px, ch, color, 0); x += adv8(ch, px) / 8.0f; }
    return x;
}
static int str_w(const char *s, int px) {
    unsigned o[256]; int ord[256], n = ui_prepare(s, o, ord, 256), k, w = 0;
    for (k = 0; k < n; k++) if (o[k]) w += adv8(o[k], px);
    return w / 8;
}
static GSTEXTURE uitex;
static u32 *ui_mem;
static unsigned char ui_a[128 * 64];
static void fill_tex(void) {
    int i;
    for (i = 0; i < TA_W * TA_H; i++) ta_mem[i] = ta_px(ta_a[i]);
    for (i = 0; i < 128 * 64; i++) { int a = ui_a[i]; if (ainv) a = 128 - a; ui_mem[i] = ((u32)a << 24) | 0x00FFFFFF; }
    if (em_mem) for (i = 0; i < 256 * 256; i++) { u32 c = em_can[i]; int a = (int)(c >> 24); if (ainv) a = 128 - a; em_mem[i] = (c & 0x00FFFFFFu) | ((u32)a << 24); }
}
static void upload_tex(GSTEXTURE *t, int w, int h, u32 *mem) {
    memset(t, 0, sizeof *t);
    t->Width = w; t->Height = h; t->PSM = GS_PSM_CT32; t->Mem = mem; t->Filter = GS_FILTER_LINEAR;
    t->Vram = gsKit_vram_alloc(gs, gsKit_texture_size(w, h, GS_PSM_CT32), GSKIT_ALLOC_USERBUFFER);
    gsKit_texture_upload(gs, t);
}
static void make_textures(void) {
    int x, y;
    ta_mem = (u32 *)memalign(128, TA_W * TA_H * 4);
    ui_mem = (u32 *)memalign(128, 128 * 64 * 4);
    memset(ui_a, 0, sizeof ui_a);
    /* UI texture 128x64: [2..34]x[2..34] rounded-corner mask, [66..98]x[2..34] shadow falloff */
    for (y = 0; y < 32; y++) for (x = 0; x < 32; x++) {
        float dx = 32.0f - (x + 0.5f), dy = 32.0f - (y + 0.5f), d = sqrtf(dx * dx + dy * dy), a, t;
        a = 32.5f - d; if (a < 0) a = 0; if (a > 1) a = 1;
        ui_a[(y + 2) * 128 + (x + 2)] = (unsigned char)(a * 128);
        t = 1.0f - d / 32.0f; if (t < 0) t = 0;
        t = t * t * (3 - 2 * t);
        ui_a[(y + 2) * 128 + (x + 66)] = (unsigned char)(t * 128);
    }
    if (neseq) { em_can = (u32 *)malloc(256 * 256 * 4); em_mem = (u32 *)memalign(128, 256 * 256 * 4); }
    ta_clear();
    if (em_mem) em_clear();
    fill_tex();
    upload_tex(&atlas, TA_W, TA_H, ta_mem);
    upload_tex(&uitex, 128, 64, ui_mem);
    if (em_mem) upload_tex(&emtex, 256, 256, em_mem);
}
static void refresh_textures(void) {
    fill_tex();
    gsKit_texture_upload(gs, &atlas);
    gsKit_texture_upload(gs, &uitex);
    if (em_mem) gsKit_texture_upload(gs, &emtex);
}
static void tex_flush(void) {                  /* send glyphs/emoji loaded during this frame to VRAM */
    if (ta_dirty) { gsKit_texture_upload(gs, &atlas); ta_dirty = 0; }
    if (em_dirty && em_mem) { gsKit_texture_upload(gs, &emtex); em_dirty = 0; }
}
static void frame_begin(void) {
    pbytes = 0;
    if (ta_full) ta_clear();
    if (em_full) em_clear();
    gsKit_clear(gs, GS_SETREG_RGBAQ(0, 0, 0, 0, 0));
    gs->PrimAlphaEnable = GS_SETTING_ON;
    gsKit_set_primalpha(gs, GS_SETREG_ALPHA(0, 1, 0, 1, 0), 0);
}
/* one corner piece: kind 0 = rounded mask, 1 = shadow falloff; flips mirror the top-left master */
static void corner(float x, float y, float sz, int fx, int fy, int kind, unsigned color) {
    float u0 = (kind ? 66.0f : 2.0f), v0 = 2.0f, ua = u0, ub = u0 + 32, va = v0, vb = v0 + 32, t;
    if (sz < 1 || (color >> 24) == 0 || (ainv && kind == 1) || !spend(176)) return;
    gs->PrimAlphaEnable = GS_SETTING_ON;
    if (fx) { t = ua; ua = ub; ub = t; }
    if (fy) { t = va; va = vb; vb = t; }
    gsKit_prim_sprite_texture(gs, &uitex, x, y, ua, va, x + sz, y + sz, ub, vb, 1, C_TEX(color));
}
/* rounded rect with vertical gradient ctop->cbot (r = corner radius) */
static void rrect(float x1, float y1, float x2, float y2, int r, unsigned ctop, unsigned cbot) {
    float w = x2 - x1, h = y2 - y1, rr; unsigned cm, c1, c2;
    if (w <= 0 || h <= 0) return;
    rr = (float)r; if (rr > w / 2) rr = w / 2; if (rr > h / 2) rr = h / 2; if (rr > 48) rr = 48;
    if (rr < 1.0f) { quadg(x1, y1, x2, y2, ctop, ctop, cbot, cbot); return; }
    c1 = lerpc(ctop, cbot, (int)(256 * rr / h)); c2 = lerpc(ctop, cbot, (int)(256 * (h - rr) / h));
    quadg(x1 + rr, y1, x2 - rr, y1 + rr, ctop, ctop, c1, c1);
    quadg(x1, y1 + rr, x2, y2 - rr, c1, c1, c2, c2);
    quadg(x1 + rr, y2 - rr, x2 - rr, y2, c2, c2, cbot, cbot);
    cm = lerpc(ctop, cbot, (int)(256 * rr / (2 * h)));
    corner(x1, y1, rr, 0, 0, 0, cm);       corner(x2 - rr, y1, rr, 1, 0, 0, cm);
    cm = lerpc(ctop, cbot, 256 - (int)(256 * rr / (2 * h)));
    corner(x1, y2 - rr, rr, 0, 1, 0, cm);  corner(x2 - rr, y2 - rr, rr, 1, 1, 0, cm);
}
static void soft_shadow(float x1, float y1, float x2, float y2, float b, unsigned c) {
    unsigned c0 = c & 0x00FFFFFF;
    if (b < 1) return;
    rect(x1, y1, x2, y2, c);
    if (ainv) {                                   /* fallback: texture-free concentric rings */
        int n = (int)b, i;
        for (i = 0; i < n; i++) {
            float t = 1.0f - (float)i / n, o = (float)i;
            unsigned cc = c0 | ((unsigned)((c >> 24) * t * t) << 24);
            rect(x1 - o - 1, y1 - o - 1, x2 + o + 1, y1 - o, cc);
            rect(x1 - o - 1, y2 + o, x2 + o + 1, y2 + o + 1, cc);
            rect(x1 - o - 1, y1 - o, x1 - o, y2 + o, cc);
            rect(x2 + o, y1 - o, x2 + o + 1, y2 + o, cc);
        }
        return;
    }
    quadg(x1, y1 - b, x2, y1, c0, c0, c, c);          /* top */
    quadg(x1, y2, x2, y2 + b, c, c, c0, c0);          /* bottom */
    quadg(x1 - b, y1, x1, y2, c0, c, c0, c);          /* left */
    quadg(x2, y1, x2 + b, y2, c, c0, c, c0);          /* right */
    corner(x1 - b, y1 - b, b, 0, 0, 1, c);  corner(x2, y1 - b, b, 1, 0, 1, c);
    corner(x1 - b, y2, b, 0, 1, 1, c);      corner(x2, y2, b, 1, 1, 1, c);
}

/* ================= style / css ================= */
typedef struct {
    unsigned color, bg, bg2, border, shadow, under;   /* 0xAArrggbb, 0 = none */
    int size, il, ir, mt, mb, ml, mr, pt, pb, pl, pr, bw, radius, blur, sdx, sdy, maxw, wpct;
    unsigned char bold, underline, align, nodisplay, pre, mauto, gdir, tsi, dir;
    short link;
} Style;

static int zoom = 125;               /* percent */
static unsigned page_bg = 0xFFFFFFFF, page_bg2 = 0;
static int page_gdir = 0;
static Style cur, root_style;

typedef struct { char tag[16], cls[24], id[24]; short spec; char decl[260]; } Rule;
static Rule rules[MAXRULES];
static int nrules;
typedef struct { int dx, dy; unsigned c; } TShadow;
static TShadow tsh[MAXTSH]; static int ntsh = 1;

static int ieq_n(const char *a, const char *b, int n) {
    int i;
    for (i = 0; i < n; i++) if (!a[i] || tolower((unsigned char)a[i]) != tolower((unsigned char)b[i])) return 0;
    return 1;
}
static const char *stristr_(const char *h, const char *needle) {
    int l = (int)strlen(needle);
    for (; *h; h++) if (ieq_n(h, needle, l)) return h;
    return NULL;
}
static int hexv(int c) { return isdigit(c) ? c - '0' : (tolower(c) - 'a' + 10); }

static const struct { const char *n; unsigned c; } cnames[] = {
    {"black",0x000000},{"white",0xFFFFFF},{"red",0xFF0000},{"green",0x008000},{"blue",0x0000FF},
    {"yellow",0xFFFF00},{"cyan",0x00FFFF},{"aqua",0x00FFFF},{"magenta",0xFF00FF},{"fuchsia",0xFF00FF},
    {"gray",0x808080},{"grey",0x808080},{"silver",0xC0C0C0},{"maroon",0x800000},{"olive",0x808000},
    {"navy",0x000080},{"purple",0x800080},{"teal",0x008080},{"lime",0x00FF00},{"orange",0xFFA500},
    {"pink",0xFFC0CB},{"brown",0xA52A2A},{"gold",0xFFD700},{"darkgray",0xA9A9A9},{"lightgray",0xD3D3D3},
    {"lightgrey",0xD3D3D3},{"darkred",0x8B0000},{"darkblue",0x00008B},{"darkgreen",0x006400},
    {"crimson",0xDC143C},{"coral",0xFF7F50},{"tomato",0xFF6347},{"skyblue",0x87CEEB},{"lightblue",0xADD8E6},
    {"steelblue",0x4682B4},{"royalblue",0x4169E1},{"indigo",0x4B0082},{"violet",0xEE82EE},{"khaki",0xF0E68C},
    {"beige",0xF5F5DC},{"ivory",0xFFFFF0},{"salmon",0xFA8072},{"tan",0xD2B48C},{"whitesmoke",0xF5F5F5},
    {"dimgray",0x696969},{"darkorange",0xFF8C00},{"limegreen",0x32CD32},{"forestgreen",0x228B22},
    {"midnightblue",0x191970},{"slategray",0x708090},{"lightgreen",0x90EE90},{"lightyellow",0xFFFFE0}
};
/* result: 0xAArrggbb (alpha FF = opaque); "transparent" -> 0 */
static int parse_color(const char *v, unsigned *out) {
    int i;
    while (isspace((unsigned char)*v)) v++;
    if (*v == '#') {
        int n = 0; const char *p = v + 1;
        while (isxdigit((unsigned char)p[n])) n++;
        if (n == 3) { *out = 0xFF000000 | (hexv(p[0]) * 17 << 16) | (hexv(p[1]) * 17 << 8) | (hexv(p[2]) * 17); return 1; }
        if (n == 6 || n == 8) {
            unsigned a = (n == 8) ? (unsigned)(hexv(p[6]) * 16 + hexv(p[7])) : 255;
            *out = (a << 24) | ((hexv(p[0]) * 16 + hexv(p[1])) << 16) | ((hexv(p[2]) * 16 + hexv(p[3])) << 8) | (hexv(p[4]) * 16 + hexv(p[5]));
            return 1;
        }
        return 0;
    }
    if (ieq_n(v, "rgb", 3)) {
        const char *p = strchr(v, '(');
        int c[3], k; double al = 1.0;
        if (!p) return 0;
        p++;
        for (k = 0; k < 3; k++) {
            c[k] = (int)strtol(p, (char **)&p, 10);
            while (*p && *p != ',' && *p != ')' && *p != ' ') p++;
            while (*p == ',' || *p == ' ') p++;
        }
        if (ieq_n(v, "rgba", 4) && *p && *p != ')') { char *e; al = strtod(p, &e); if (*e == '%') al /= 100.0; }
        for (k = 0; k < 3; k++) { if (c[k] < 0) c[k] = 0; if (c[k] > 255) c[k] = 255; }
        if (al < 0) al = 0; if (al > 1) al = 1;
        *out = ((unsigned)(al * 255 + 0.5) << 24) | (c[0] << 16) | (c[1] << 8) | c[2]; return 1;
    }
    if (ieq_n(v, "transparent", 11)) { *out = 0; return 1; }
    for (i = 0; i < (int)(sizeof cnames / sizeof cnames[0]); i++) {
        int l = (int)strlen(cnames[i].n);
        if (ieq_n(v, cnames[i].n, l) && !isalnum((unsigned char)v[l])) { *out = 0xFF000000 | cnames[i].c; return 1; }
    }
    return 0;
}
/* length -> pixels (zoomed). basepx is used for em/% */
static int parse_len(const char *v, int basepx, int *out) {
    char *e; double f;
    while (isspace((unsigned char)*v)) v++;
    if (!(isdigit((unsigned char)*v) || *v == '.' || *v == '-' || *v == '+')) return 0;
    f = strtod(v, &e);
    if (e == v) return 0;
    if (ieq_n(e, "px", 2)) *out = (int)(f * zoom / 100.0 + (f >= 0 ? 0.5 : -0.5));
    else if (ieq_n(e, "pt", 2)) *out = (int)(f * 4.0 / 3.0 * zoom / 100.0 + 0.5);
    else if (ieq_n(e, "em", 2) || ieq_n(e, "rem", 3)) *out = (int)(f * basepx + 0.5);
    else if (*e == '%') *out = (int)(f * basepx / 100.0 + 0.5);
    else if (f == 0) *out = 0;
    else *out = (int)(f * zoom / 100.0 + 0.5);
    return 1;
}
/* linear-gradient(dir?, c1, ..., cN) -> first/last colour, direction */
static int parse_gradient(const char *v, unsigned *c1, unsigned *c2, int *dir) {
    const char *p = stristr_(v, "linear-gradient(");
    char args[8][72]; int na = 0, depth = 0, n = 0, first = 0, rev = 0, k;
    unsigned a, b;
    if (!p) return 0;
    p += 16;
    for (; *p && !(depth == 0 && *p == ')') && na < 8; p++) {
        if (*p == '(') depth++;
        if (*p == ')') depth--;
        if (*p == ',' && depth == 0) { args[na][n] = 0; na++; n = 0; continue; }
        if (n < 71) args[na][n++] = *p;
    }
    if (na >= 8) return 0;
    args[na][n] = 0; na++;
    if (na < 2) return 0;
    *dir = 0;
    { const char *t = args[0]; while (isspace((unsigned char)*t)) t++;
      if (ieq_n(t, "to ", 3)) {
          if (stristr_(t, "right")) *dir = 1;
          else if (stristr_(t, "left")) { *dir = 1; rev = 1; }
          else if (stristr_(t, "top")) rev = 1;
          first = 1;
      } else if (stristr_(t, "deg")) {
          int d = atoi(t);
          if (d == 90) *dir = 1; else if (d == 270) { *dir = 1; rev = 1; } else if (d == 0) rev = 1;
          first = 1;
      } }
    if (na - first < 2) return 0;
    k = na - 1;
    if (!parse_color(args[first], &a) || !parse_color(args[k], &b)) return 0;
    if (rev) { *c1 = b; *c2 = a; } else { *c1 = a; *c2 = b; }
    return 1;
}
static int tsh_get(int dx, int dy, unsigned c) {
    int i;
    for (i = 1; i < ntsh; i++) if (tsh[i].dx == dx && tsh[i].dy == dy && tsh[i].c == c) return i;
    if (ntsh >= MAXTSH) return 0;
    tsh[ntsh].dx = dx; tsh[ntsh].dy = dy; tsh[ntsh].c = c;
    return ntsh++;
}
/* split "a b c" tokens (parenthesis aware) */
static int tokenize(char *val, char **tok, int max) {
    int n = 0, depth = 0; char *p = val;
    while (*p && n < max) {
        while (isspace((unsigned char)*p)) p++;
        if (!*p) break;
        tok[n++] = p;
        while (*p && (depth > 0 || !isspace((unsigned char)*p))) { if (*p == '(') depth++; if (*p == ')') depth--; p++; }
        if (*p) *p++ = 0;
    }
    return n;
}
static void four_lengths(Style *s, char *val, int *t, int *r, int *b, int *l, int *autoh) {
    char *tok[4]; int v[4], k, n = tokenize(val, tok, 4), au[4] = {0,0,0,0};
    if (n == 0) { *t = *r = *b = *l = 0; return; }
    for (k = 0; k < n; k++) {
        if (ieq_n(tok[k], "auto", 4)) { v[k] = 0; au[k] = 1; }
        else if (!parse_len(tok[k], s->size, &v[k])) v[k] = 0;
    }
    *t = v[0]; *r = n > 1 ? v[1] : v[0]; *b = n > 2 ? v[2] : v[0]; *l = n > 3 ? v[3] : *r;
    { int ar = n > 1 ? au[1] : au[0], al = n > 3 ? au[3] : ar; *autoh = (ar && al); }
}
static void apply_prop(Style *s, const char *name, char *val, int pass, int psize) {
    unsigned c, c2; int n, d;
    if (pass == 0) {
        if (!strcmp(name, "font-size")) {
            static const struct { const char *k; int px; } kw[] = {{"xx-small",9},{"x-small",10},{"small",13},{"medium",16},{"large",18},{"x-large",24},{"xx-large",32}};
            int i, done = 0;
            for (i = 0; i < 7; i++) if (ieq_n(val, kw[i].k, (int)strlen(kw[i].k)) && !val[strlen(kw[i].k)]) { s->size = kw[i].px * zoom / 100; done = 1; }
            if (!done && !strcmp(val, "smaller")) { s->size = psize * 5 / 6; done = 1; }
            if (!done && !strcmp(val, "larger")) { s->size = psize * 6 / 5; done = 1; }
            if (!done && parse_len(val, psize, &n) && n > 0) s->size = n;
            if (s->size < 6) s->size = 6;
            if (s->size > 150) s->size = 150;
        }
        return;
    }
    if (!strcmp(name, "color")) { if (parse_color(val, &c) && c) s->color = c; }
    else if (!strcmp(name, "background-color")) { if (parse_color(val, &c)) { s->bg = c; s->bg2 = 0; } }
    else if (!strcmp(name, "background") || !strcmp(name, "background-image")) {
        if (parse_gradient(val, &c, &c2, &d)) { s->bg = c; s->bg2 = c2; s->gdir = (unsigned char)d; }
        else if (!strcmp(name, "background")) {
            char *t = val;
            while (*t) {
                while (isspace((unsigned char)*t)) t++;
                if (!*t) break;
                if (ieq_n(t, "url(", 4)) { while (*t && *t != ')') t++; if (*t) t++; continue; }
                if (parse_color(t, &c)) { s->bg = c; s->bg2 = 0; break; }
                while (*t && !isspace((unsigned char)*t)) t++;
            }
        }
    }
    else if (!strcmp(name, "font-weight")) {
        if (ieq_n(val, "bold", 4)) s->bold = 1;
        else if (ieq_n(val, "normal", 6)) s->bold = 0;
        else if (isdigit((unsigned char)val[0])) s->bold = atoi(val) >= 600;
    }
    else if (!strcmp(name, "text-decoration")) { s->underline = stristr_(val, "underline") != NULL; }
    else if (!strcmp(name, "text-align")) {
        if (ieq_n(val, "center", 6)) s->align = 1; else if (ieq_n(val, "right", 5)) s->align = 2; else if (ieq_n(val, "left", 4)) s->align = 3; else if (ieq_n(val, "start", 5)) s->align = 0; else if (ieq_n(val, "end", 3)) s->align = s->dir == 2 ? 3 : 2;
    }
    else if (!strcmp(name, "display")) { if (ieq_n(val, "none", 4)) s->nodisplay = 1; }
    else if (!strcmp(name, "direction")) { s->dir = ieq_n(val, "rtl", 3) ? 2 : ieq_n(val, "ltr", 3) ? 1 : 0; }
    else if (!strcmp(name, "white-space")) { s->pre = ieq_n(val, "pre", 3); }
    else if (!strcmp(name, "margin")) { int ah = 0; four_lengths(s, val, &s->mt, &s->mr, &s->mb, &s->ml, &ah); s->mauto = (unsigned char)ah; }
    else if (!strcmp(name, "padding")) { int ah; four_lengths(s, val, &s->pt, &s->pr, &s->pb, &s->pl, &ah); }
    else if (!strcmp(name, "margin-top")) { if (parse_len(val, s->size, &n)) s->mt = n; }
    else if (!strcmp(name, "margin-bottom")) { if (parse_len(val, s->size, &n)) s->mb = n; }
    else if (!strcmp(name, "margin-left")) { if (ieq_n(val, "auto", 4)) s->mauto = 1; else if (parse_len(val, s->size, &n)) s->ml = n; }
    else if (!strcmp(name, "margin-right")) { if (ieq_n(val, "auto", 4)) s->mauto = 1; else if (parse_len(val, s->size, &n)) s->mr = n; }
    else if (!strcmp(name, "padding-top")) { if (parse_len(val, s->size, &n)) s->pt = n; }
    else if (!strcmp(name, "padding-bottom")) { if (parse_len(val, s->size, &n)) s->pb = n; }
    else if (!strcmp(name, "padding-left")) { if (parse_len(val, s->size, &n)) s->pl = n; }
    else if (!strcmp(name, "padding-right")) { if (parse_len(val, s->size, &n)) s->pr = n; }
    else if (!strcmp(name, "max-width") || !strcmp(name, "width")) {
        if (strchr(val, '%')) { n = atoi(val); if (n > 0 && n <= 100) s->wpct = n; }
        else if (parse_len(val, s->size, &n) && n > 0) s->maxw = n;
    }
    else if (!strcmp(name, "border")) {
        char *tok[4]; int k, nt = tokenize(val, tok, 4), w = -1; unsigned bc = 0; int none = 0;
        for (k = 0; k < nt; k++) {
            if (ieq_n(tok[k], "none", 4) || ieq_n(tok[k], "hidden", 6)) none = 1;
            else if (parse_len(tok[k], s->size, &n)) w = n;
            else if (parse_color(tok[k], &bc)) { }
        }
        if (none) s->bw = 0;
        else { s->bw = (w >= 0 ? w : 1 * zoom / 100); if (s->bw == 0 && w < 0) s->bw = 1; s->border = bc ? bc : 0xFF808080; }
    }
    else if (!strcmp(name, "border-width")) { if (parse_len(val, s->size, &n)) s->bw = n; if (s->bw && !s->border) s->border = 0xFF808080; }
    else if (!strcmp(name, "border-color")) { if (parse_color(val, &c)) s->border = c; }
    else if (!strcmp(name, "border-style")) { if (ieq_n(val, "none", 4)) s->bw = 0; }
    else if (!strcmp(name, "border-radius")) {
        if (strchr(val, '%')) s->radius = 999;
        else if (parse_len(val, s->size, &n)) s->radius = n;
    }
    else if (!strcmp(name, "box-shadow")) {
        char *tok[8]; int k, nt, v[4], nv = 0; unsigned sc = 0xB0000000;
        if (ieq_n(val, "none", 4)) { s->shadow = 0; return; }
        nt = tokenize(val, tok, 8);
        for (k = 0; k < nt; k++) {
            if (ieq_n(tok[k], "inset", 5)) { s->shadow = 0; return; }
            if (nv < 4 && parse_len(tok[k], s->size, &v[nv])) nv++;
            else if (parse_color(tok[k], &c)) sc = c;
        }
        if (nv >= 2) { s->sdx = v[0]; s->sdy = v[1]; s->blur = nv > 2 ? v[2] : 0; if (s->blur < 2) s->blur = 2; s->shadow = sc; }
    }
    else if (!strcmp(name, "text-shadow")) {
        char *tok[6]; int k, nt, v[3], nv = 0; unsigned sc = 0xFF000000;
        if (ieq_n(val, "none", 4)) { s->tsi = 0; return; }
        nt = tokenize(val, tok, 6);
        for (k = 0; k < nt; k++) {
            if (nv < 3 && parse_len(tok[k], s->size, &v[nv])) nv++;
            else if (parse_color(tok[k], &c)) sc = c;
        }
        if (nv >= 2) s->tsi = (unsigned char)tsh_get(v[0], v[1], sc);
    }
}
static void apply_decl(Style *s, const char *decl, int psize) {
    int pass;
    for (pass = 0; pass < 2; pass++) {
        const char *p = decl;
        while (*p) {
            char name[28], val[160]; int n = 0, m = 0; char *imp;
            while (*p && (isspace((unsigned char)*p) || *p == ';')) p++;
            while (*p && *p != ':' && *p != ';' && n < 27) name[n++] = (char)tolower((unsigned char)*p++);
            name[n] = 0;
            while (n > 0 && isspace((unsigned char)name[n - 1])) name[--n] = 0;
            if (*p != ':') { while (*p && *p != ';') p++; continue; }
            p++;
            while (isspace((unsigned char)*p)) p++;
            { int depth = 0; while (*p && (depth > 0 || *p != ';') && m < 159) { if (*p == '(') depth++; if (*p == ')') depth--; val[m++] = *p++; } }
            val[m] = 0;
            if ((imp = strstr(val, "!important")) != NULL) *imp = 0;
            m = (int)strlen(val);
            while (m > 0 && isspace((unsigned char)val[m - 1])) val[--m] = 0;
            apply_prop(s, name, val, pass, psize);
        }
    }
}
static void parse_css(const char *css, int len) {
    char *b = (char *)malloc(len + 1), *p, *o;
    int i = 0;
    if (!b) return;
    o = b;
    while (i < len) {
        if (css[i] == '/' && i + 1 < len && css[i + 1] == '*') {
            i += 2; while (i + 1 < len && !(css[i] == '*' && css[i + 1] == '/')) i++;
            i += 2; continue;
        }
        *o++ = css[i++];
    }
    *o = 0; p = b;
    while (*p) {
        char *sel, *decl, *q; int depth;
        while (isspace((unsigned char)*p)) p++;
        if (!*p) break;
        if (*p == '@') {
            while (*p && *p != ';' && *p != '{') p++;
            if (*p == '{') { depth = 1; p++; while (*p && depth) { if (*p == '{') depth++; if (*p == '}') depth--; p++; } }
            else if (*p) p++;
            continue;
        }
        sel = p;
        while (*p && *p != '{') p++;
        if (!*p) break;
        *p++ = 0; decl = p;
        { int dp = 0; while (*p && !(*p == '}' && dp == 0)) { if (*p == '(') dp++; if (*p == ')') dp--; p++; } }
        if (*p) *p++ = 0;
        for (q = strtok(sel, ","); q; q = strtok(NULL, ",")) {
            char *last = q, *t; Rule r; int n;
            { int ql = (int)strlen(q); while (ql > 0 && isspace((unsigned char)q[ql - 1])) q[--ql] = 0; }
            for (t = q; *t; t++) if (isspace((unsigned char)*t) || *t == '>' || *t == '+' || *t == '~') last = t + 1;
            while (isspace((unsigned char)*last)) last++;
            if (strchr(last, ':') || strchr(last, '[') || !*last || nrules >= MAXRULES) continue;
            memset(&r, 0, sizeof r);
            t = last;
            n = 0; while (isalnum((unsigned char)*t) && n < 15) r.tag[n++] = (char)tolower((unsigned char)*t++);
            if (*t == '*') t++;
            while (*t == '#' || *t == '.') {
                char kind = *t++; char *dst = kind == '#' ? r.id : r.cls; n = 0;
                while ((isalnum((unsigned char)*t) || *t == '-' || *t == '_') && n < 23) dst[n++] = *t++;
            }
            r.spec = (short)((r.id[0] ? 100 : 0) + (r.cls[0] ? 10 : 0) + (r.tag[0] ? 1 : 0));
            strncpy(r.decl, decl, 259);
            { int k = nrules++; while (k > 0 && rules[k - 1].spec > r.spec) { rules[k] = rules[k - 1]; k--; } rules[k] = r; }
        }
    }
    free(b);
}
static int has_class(const char *list, const char *cls) {
    int l = (int)strlen(cls);
    const char *p = list;
    while (*p) {
        while (isspace((unsigned char)*p)) p++;
        if (!strncmp(p, cls, l) && (!p[l] || isspace((unsigned char)p[l]))) return 1;
        while (*p && !isspace((unsigned char)*p)) p++;
    }
    return 0;
}

/* ================= layout ================= */
typedef struct { unsigned ch; unsigned short w8; unsigned char px, fl, tsi, lvl; int x8; short link; unsigned color, bg; } Glyph;
typedef struct { int first, count, y, h, base, x0, w, align, kind; unsigned char cx, dirsty; } Line;
typedef struct { int x1, y1, x2, y2, bw, radius, blur, sdx, sdy, gdir; unsigned bg, bg2, border, shadow, under; } Box;
static Glyph glyphs[MAXGLYPH];
static Line lines[MAXLINES];
static Box boxes[MAXBOX];
static int nglyph, nline, nbox, open_line, pen8, cur_y, pend_margin, maxpx_open, doc_h;
static char hrefs[MAXLINKS][PATHLEN];
static int nlinks, linky[MAXLINKS], linkh[MAXLINKS];
static char title[128];
static int para_rtl = -1;

static void set_margin(int m) { if (m > pend_margin) pend_margin = m; }
static void line_begin(void) {
    Line *L;
    if (nline >= MAXLINES - 2) return;
    cur_y += pend_margin; pend_margin = 0;
    L = &lines[nline]; memset(L, 0, sizeof *L);
    L->first = nglyph; L->y = cur_y; L->x0 = PADX + cur.il;
    L->w = SW - 2 * PADX - cur.il - cur.ir; if (L->w < 100) L->w = 100;
    L->align = cur.align; L->dirsty = cur.dir;
    open_line = 1; pen8 = 0; maxpx_open = 0;
}
static int line_complex(Line *L, int end) {        /* shaping + bidi reordering; returns visible width (1/8 px) */
    int n = end - L->first, i, k, x = 0, trail; Glyph *g = &glyphs[L->first];
    int rtl = L->dirsty == 2 ? 1 : (L->dirsty == 1 ? 0 : para_rtl == 1);
    for (i = 0; i < n; i++) bd_c[i] = g[i].ch;
    bidi_shape(bd_c, n, rtl, bd_o, bd_ord);
    for (i = 0; i < n; i++) if (g[i].ch != bd_o[i]) { g[i].ch = bd_o[i]; g[i].w8 = (unsigned short)(bd_o[i] ? adv8(bd_o[i], g[i].px) : 0); }
    trail = n; while (trail > 0 && (g[trail - 1].ch == ' ' || g[trail - 1].ch == 0)) trail--;
    for (k = 0; k < n; k++) { i = bd_ord[k]; g[i].x8 = x; if (i < trail) x += g[i].w8; }
    return x;
}
static void line_end(void) {
    Line *L; int i, last, w8, sh, rtl, a, end;
    if (!open_line) return;
    L = &lines[nline]; end = nglyph; L->count = end - L->first;
    rtl = L->dirsty == 2 ? 1 : (L->dirsty == 1 ? 0 : para_rtl == 1);
    if (L->kind == 0 && (L->cx || rtl)) w8 = line_complex(L, end);
    else {
        last = end - 1;
        while (last >= L->first && glyphs[last].ch == ' ') last--;
        w8 = last >= L->first ? glyphs[last].x8 + glyphs[last].w8 : 0;
    }
    a = L->align; if (a == 0) a = rtl ? 2 : 3;
    if (a != 3 && L->kind == 0) {
        sh = (a == 1) ? (L->w * 8 - w8) / 2 : (L->w * 8 - w8);
        if (sh > 0) for (i = L->first; i < end; i++) glyphs[i].x8 += sh;
    }
    if (maxpx_open == 0) maxpx_open = cur.size;
    if (L->kind == 0) { L->base = maxpx_open; L->h = maxpx_open * 13 / 10; }
    cur_y += L->h; nline++; open_line = 0;
}
static void wrap(void) {
    Line *L = &lines[nline];
    int s = nglyph - 1, mv, nmv, i, save, base8, mx = 0;
    unsigned char cxs = L->cx;
    while (s >= L->first && glyphs[s].ch != ' ') s--;
    if (s < L->first) { line_end(); line_begin(); return; }
    mv = s + 1; nmv = nglyph - mv; save = nglyph;
    nglyph = mv; line_end(); line_begin();
    nglyph = save;
    lines[nline].cx = cxs;
    base8 = glyphs[mv].x8;
    for (i = mv; i < nglyph; i++) { glyphs[i].x8 -= base8; if (glyphs[i].px > mx) mx = glyphs[i].px; }
    pen8 = nmv ? glyphs[nglyph - 1].x8 + glyphs[nglyph - 1].w8 : 0;
    maxpx_open = mx;
}
static void add_glyph(unsigned ch) {
    Glyph *g; int a, bc;
    if (cur.nodisplay || nglyph >= MAXGLYPH - 2 || nline >= MAXLINES - 3) return;
    if (!(ch & EMO_FLAG) && ch != ' ' && ch != 0xA0 && !frec(ch)) ch = frec(0xFFFD) ? 0xFFFDu : (unsigned)'?';
    if (!open_line) {
        if (ch == ' ' && !cur.pre) return;
        line_begin();
        if (!open_line) return;
    }
    if (ch == ' ' && !cur.pre) {
        if (nglyph == lines[nline].first) return;
        if (glyphs[nglyph - 1].ch == ' ') return;
    }
    a = adv_tent(ch, cur.size);
    if (!cur.pre && ch != ' ' && pen8 + a > lines[nline].w * 8) wrap();
    if (pen8 > 30000) return;
    g = &glyphs[nglyph++];
    g->ch = ch; g->w8 = (unsigned short)a; g->px = (unsigned char)cur.size; g->fl = (unsigned char)((cur.bold ? 1 : 0) | (cur.underline ? 2 : 0));
    g->x8 = pen8; g->link = cur.link; g->color = cur.color; g->bg = cur.bg; g->tsi = cur.tsi; g->lvl = 0;
    pen8 += a;
    if (cur.size > maxpx_open) maxpx_open = cur.size;
    if (rtl_cp(ch)) lines[nline].cx = 1;
    if (para_rtl < 0) { bc = bidi_class(ch); if (bc == B_L) para_rtl = 0; else if (bc == B_R || bc == B_AL) para_rtl = 1; }
}
static void add_str(const char *s) { while (*s) add_glyph((unsigned char)*s++); }
static void flush_line(void) { if (open_line) line_end(); }
static void br(void) {
    if (cur.nodisplay) return;
    if (!open_line) line_begin();
    line_end();
}

/* ---- tag stack ---- */
typedef struct { char name[12]; Style st; int block, ctr, box, padafter; } Frame;
static Frame stk[MAXSTACK];
static int sp;

static int is_void(const char *n) {
    static const char *v[] = {"br","hr","img","meta","link","input","base","col","area","wbr","source","param","embed"};
    int i; for (i = 0; i < 13; i++) if (!strcmp(n, v[i])) return 1; return 0;
}
static int is_block(const char *n) {
    static const char *b[] = {"p","div","h1","h2","h3","h4","h5","h6","ul","ol","li","blockquote","pre","table","tr",
        "section","article","header","footer","nav","main","form","center","dl","dt","dd","body","html","fieldset","address","figure","caption","aside"};
    int i; for (i = 0; i < 33; i++) if (!strcmp(n, b[i])) return 1; return 0;
}
static void pop_frame(void) {
    Frame *f;
    if (sp <= 0) return;
    f = &stk[sp - 1];
    if (f->block && !f->st.nodisplay) {
        flush_line();
        if (f->padafter > 0) { cur_y += pend_margin; pend_margin = 0; cur_y += f->padafter; }
        if (f->box >= 0) boxes[f->box].y2 = cur_y;
        set_margin(f->st.mb);
        para_rtl = -1;
    }
    sp--;
    cur = sp > 0 ? stk[sp - 1].st : root_style;
}
static void close_tag(const char *name) {
    int i;
    for (i = sp - 1; i >= 0; i--) if (!strcmp(stk[i].name, name)) break;
    if (i < 0) return;
    while (sp > i) pop_frame();
}
static void auto_close(const char *name) {
    static const char *pc[] = {"p","div","h1","h2","h3","h4","h5","h6","ul","ol","pre","table","blockquote","dl","form","section","article","header","footer","nav","main","center","aside"};
    int i, k;
    if (sp <= 0) return;
    for (i = 0; i < 23; i++) {
        if (strcmp(name, pc[i])) continue;
        for (k = sp - 1; k >= 0; k--) if (!strcmp(stk[k].name, "p")) { close_tag("p"); break; }
        break;
    }
    if (sp <= 0) return;
    if (!strcmp(name, "p") || !strcmp(name, "li") || !strcmp(name, "dt") || !strcmp(name, "dd") || !strcmp(name, "tr")) {
        if (!strcmp(stk[sp - 1].name, name)) pop_frame();
    } else if (!strcmp(name, "td") || !strcmp(name, "th")) {
        if (!strcmp(stk[sp - 1].name, "td") || !strcmp(stk[sp - 1].name, "th")) pop_frame();
    }
}
static int get_attr(const char *attrs, const char *name, char *out, int size) {
    int nlen = (int)strlen(name);
    const char *p;
    for (p = attrs; *p; p++) {
        if (ieq_n(p, name, nlen) && (p == attrs || isspace((unsigned char)p[-1]))) {
            const char *q = p + nlen; int k = 0;
            while (isspace((unsigned char)*q)) q++;
            if (*q != '=') continue;
            q++;
            while (isspace((unsigned char)*q)) q++;
            if (*q == '"' || *q == '\'') { char qc = *q++; while (*q && *q != qc && k < size - 1) out[k++] = *q++; }
            else while (*q && !isspace((unsigned char)*q) && k < size - 1) out[k++] = *q++;
            out[k] = 0;
            return 1;
        }
    }
    return 0;
}
static void ua_style(Style *s, const char *n, int psize) {
    static const int hs[6] = {200,150,117,100,83,67}, hm[6] = {67,83,100,133,167,233};
    if (n[0] == 'h' && n[1] >= '1' && n[1] <= '6' && !n[2]) {
        int k = n[1] - '1';
        s->size = psize * hs[k] / 100; s->bold = 1; s->mt = s->mb = s->size * hm[k] / 100;
    } else if (!strcmp(n, "p") || !strcmp(n, "dl")) { s->mt = s->mb = psize; }
    else if (!strcmp(n, "ul") || !strcmp(n, "ol")) { s->mt = s->mb = psize; s->pl = 28 * zoom / 100; }
    else if (!strcmp(n, "dd")) { s->pl = 28 * zoom / 100; }
    else if (!strcmp(n, "blockquote")) { s->mt = s->mb = psize; s->pl = 32 * zoom / 100; }
    else if (!strcmp(n, "pre")) { s->pre = 1; s->mt = s->mb = psize; }
    else if (!strcmp(n, "b") || !strcmp(n, "strong")) s->bold = 1;
    else if (!strcmp(n, "th")) { s->bold = 1; s->align = 1; }
    else if (!strcmp(n, "u") || !strcmp(n, "ins")) s->underline = 1;
    else if (!strcmp(n, "center")) s->align = 1;
    else if (!strcmp(n, "small")) s->size = psize * 83 / 100;
    else if (!strcmp(n, "big")) s->size = psize * 120 / 100;
    else if (!strcmp(n, "mark")) { s->bg = 0xFFFFFF00; s->color = 0xFF000000; }
    else if (!strcmp(n, "caption")) { s->align = 1; s->bold = 1; }
}
static void open_tag(const char *name, const char *attrs) {
    Style s; char buf[300]; unsigned c; int psize = cur.size, n, k, block, boxi = -1, padafter = 0;
    if (is_void(name)) {
        if (!strcmp(name, "br")) br();
        else if (!strcmp(name, "hr") && !cur.nodisplay) {
            flush_line(); set_margin(8 * zoom / 100);
            line_begin();
            if (open_line) { lines[nline].kind = 1; lines[nline].h = 10 * zoom / 100 + 2; lines[nline].count = 0; cur_y += lines[nline].h; nline++; open_line = 0; }
            set_margin(8 * zoom / 100);
        } else if (!strcmp(name, "img") && !cur.nodisplay) {
            Style sv = cur;
            cur.color = 0xFF808080; cur.bg = 0;
            add_str("[img");
            if (get_attr(attrs, "alt", buf, 60) && buf[0]) { add_str(": "); for (k = 0; buf[k]; k++) add_glyph((unsigned char)(buf[k] < 127 && buf[k] >= 32 ? buf[k] : '?')); }
            add_glyph(']');
            cur = sv;
        }
        return;
    }
    auto_close(name);
    if (sp >= MAXSTACK - 1) return;
    s = cur;
    s.bg = s.bg2 = 0; s.gdir = 0; s.border = s.shadow = 0; s.bw = s.radius = s.blur = s.sdx = s.sdy = 0;
    s.mt = s.mb = s.ml = s.mr = s.pt = s.pb = s.pl = s.pr = 0; s.maxw = s.wpct = 0; s.mauto = 0;
    block = is_block(name);
    ua_style(&s, name, psize);
    if (!strcmp(name, "a") && get_attr(attrs, "href", buf, 255) && nlinks < MAXLINKS) {
        strcpy(hrefs[nlinks], buf); s.link = (short)nlinks++; s.color = 0xFF0000EE; s.underline = 1;
    }
    if (!strcmp(name, "font")) {
        if (get_attr(attrs, "color", buf, 40) && parse_color(buf, &c) && c) s.color = c;
        if (get_attr(attrs, "size", buf, 8)) {
            static const int fs[8] = {10,10,13,16,18,24,32,48};
            int v = atoi(buf); if (buf[0] == '+' || buf[0] == '-') v += 3;
            if (v < 1) v = 1;
            if (v > 7) v = 7;
            s.size = fs[v] * zoom / 100;
        }
    }
    if (get_attr(attrs, "bgcolor", buf, 40) && parse_color(buf, &c)) s.bg = c;
    if ((!strcmp(name, "body")) && get_attr(attrs, "text", buf, 40) && parse_color(buf, &c) && c) s.color = c;
    if (get_attr(attrs, "align", buf, 12)) { if (ieq_n(buf, "center", 6)) s.align = 1; else if (ieq_n(buf, "right", 5)) s.align = 2; else if (ieq_n(buf, "left", 4)) s.align = 3; }
    if (get_attr(attrs, "dir", buf, 8)) { s.dir = ieq_n(buf, "rtl", 3) ? 2 : ieq_n(buf, "ltr", 3) ? 1 : 0; }
    for (k = 0; k < nrules; k++) {
        Rule *r = &rules[k];
        if (r->tag[0] && strcmp(r->tag, name)) continue;
        if (r->cls[0]) { if (!get_attr(attrs, "class", buf, 120) || !has_class(buf, r->cls)) continue; }
        if (r->id[0]) { if (!get_attr(attrs, "id", buf, 60) || strcmp(buf, r->id)) continue; }
        apply_decl(&s, r->decl, psize);
    }
    { char st[300]; if (get_attr(attrs, "style", st, 299)) apply_decl(&s, st, psize); }
    if (!strcmp(name, "html") || !strcmp(name, "body")) {
        if (s.bg) { page_bg = s.bg; page_bg2 = s.bg2; page_gdir = s.gdir; s.bg = s.bg2 = 0; s.under = page_bg; }
    }
    if (block && !s.nodisplay) {
        int il0, ir0, avail, mw, top, hasbox;
        flush_line(); set_margin(s.mt); para_rtl = -1;
        il0 = cur.il + s.ml; ir0 = cur.ir + s.mr;
        avail = SW - 2 * PADX - il0 - ir0;
        mw = s.wpct ? avail * s.wpct / 100 : s.maxw;
        if (mw > 0 && avail > mw) {
            int extra = avail - mw;
            if (s.mauto) { il0 += extra / 2; ir0 += extra - extra / 2; } else ir0 += extra;
        }
        hasbox = ((s.bg || s.shadow || (s.bw > 0 && s.border)) && nbox < MAXBOX - 1);
        top = cur_y + pend_margin;
        if (hasbox || s.pt || s.pb || s.bw) {
            cur_y = top + s.bw + s.pt; pend_margin = 0;
            padafter = s.pb + s.bw;
        }
        if (hasbox) {
            Box *b = &boxes[nbox]; boxi = nbox++;
            b->x1 = PADX + il0; b->x2 = SW - PADX - ir0; b->y1 = top; b->y2 = top;
            b->bw = s.bw; b->radius = s.radius; b->blur = s.blur; b->sdx = s.sdx; b->sdy = s.sdy; b->gdir = s.gdir;
            b->bg = s.bg; b->bg2 = s.bg2; b->border = s.bw ? s.border : 0; b->shadow = s.shadow; b->under = cur.under;
            if (s.bg && (s.bg >> 24) == 255) s.under = s.bg;
        }
        s.il = il0 + s.bw + s.pl; s.ir = ir0 + s.bw + s.pr;
        s.bg = s.bg2 = 0;
    }
    n = sp++;
    strncpy(stk[n].name, name, 11); stk[n].name[11] = 0; stk[n].st = s; stk[n].block = block;
    stk[n].ctr = 0; stk[n].box = boxi; stk[n].padafter = padafter;
    cur = s;
    if (!strcmp(name, "li") && !cur.nodisplay) {
        int j; char num[16];
        for (j = n - 1; j >= 0; j--) if (!strcmp(stk[j].name, "ul") || !strcmp(stk[j].name, "ol")) break;
        if (j >= 0 && !strcmp(stk[j].name, "ol")) { snprintf(num, sizeof num, "%d. ", ++stk[j].ctr); add_str(num); }
        else { add_glyph(0x2022); add_glyph(' '); }
    }
    if ((!strcmp(name, "td") || !strcmp(name, "th")) && !cur.nodisplay && open_line && nglyph > lines[nline].first) {
        Style sv = cur; cur.color = 0xFF808080; cur.bold = 0; cur.underline = 0; cur.bg = 0; cur.link = -1; cur.tsi = 0;
        add_str("  |  "); cur = sv;
    }
}

static int entity(const char *s, int *len) {
    static const struct { const char *n; int c; } en[] = {{"amp",'&'},{"lt",'<'},{"gt",'>'},{"quot",'"'},{"apos",'\''},{"nbsp",0xA0},
        {"mdash",0x2014},{"ndash",0x2013},{"lsquo",0x2018},{"rsquo",0x2019},{"ldquo",0x201C},{"rdquo",0x201D},{"bull",0x2022},{"hellip",0x2026},{"copy",0xA9},{"reg",0xAE},
        {"trade",0x2122},{"laquo",0xAB},{"raquo",0xBB},{"euro",0x20AC},{"pound",0xA3},{"yen",0xA5},{"cent",0xA2},{"deg",0xB0},{"times",0xD7},{"divide",0xF7},{"plusmn",0xB1},
        {"larr",0x2190},{"rarr",0x2192},{"uarr",0x2191},{"darr",0x2193},{"hearts",0x2665},{"middot",0xB7},{"lrm",0x200E},{"rlm",0x200F},{"zwj",0x200D},{"zwnj",0x200C},
        {"shy",0xAD},{"para",0xB6},{"sect",0xA7},{"check",0x2713},{"star",0x2606},{"infin",0x221E},{"ne",0x2260},{"le",0x2264},{"ge",0x2265}};
    const char *semi = strchr(s, ';'); int l, i;
    if (!semi || semi - s > 10) return -1;
    l = (int)(semi - s) - 1; *len = l + 2;
    if (s[1] == '#') {
        long v = (s[2] == 'x' || s[2] == 'X') ? strtol(s + 3, NULL, 16) : strtol(s + 2, NULL, 10);
        return (v > 0 && v < 0x110000) ? (int)v : -1;
    }
    for (i = 0; i < (int)(sizeof en / sizeof en[0]); i++) if ((int)strlen(en[i].n) == l && !strncmp(s + 1, en[i].n, l)) return en[i].c;
    return -1;
}
static void text_char(unsigned ch) {
    if (ch == 0xFE0F || ch == 0xFE0E || ch == 0xAD || ch == 0x200B || ch == 0xFEFF) return;
    if (ch < 32 && ch != '\n' && ch != '\r' && ch != '\t') return;
    if (cur.pre) {
        if (ch == '\r') return;
        if (ch == '\n') { br(); return; }
        if (ch == '\t') { add_str("    "); return; }
        add_glyph(ch); return;
    }
    if (ch == ' ' || ch == '\n' || ch == '\r' || ch == '\t') add_glyph(' ');
    else add_glyph(ch);
}
/* ---- emoji sequence matching (longest match against the table in ps2emoji.dat) ---- */
static unsigned ebuf[12]; static int en_;
static int emo_cmp(const ESeq *e, const unsigned *c, int n) {
    int m = e->n < n ? e->n : n, i;
    for (i = 0; i < m; i++) if (e->cps[i] != c[i]) return e->cps[i] < c[i] ? -1 : 1;
    return e->n == n ? 0 : (e->n < n ? -1 : 1);
}
static int emo_lb(const unsigned *c, int n) { int lo = 0, hi = neseq; while (lo < hi) { int m = (lo + hi) / 2; if (emo_cmp(&eseq[m], c, n) < 0) lo = m + 1; else hi = m; } return lo; }
static int emo_isprefix(const unsigned *c, int n) { int i = emo_lb(c, n), k; if (i >= neseq || eseq[i].n < n) return 0; for (k = 0; k < n; k++) if (eseq[i].cps[k] != c[k]) return 0; return 1; }
static int emo_exact(const unsigned *c, int n) { int i = emo_lb(c, n); if (i < neseq && eseq[i].n == n && emo_cmp(&eseq[i], c, n) == 0) return eseq[i].img; return -1; }
static int neseq_ui(void) { return neseq > 0; }
static int emo_exact_ui(unsigned cp) { unsigned c1[1]; c1[0] = cp; return emo_exact(c1, 1); }
static void emo_emit(int final) {
    while (en_ > 0) {
        int k, img = -1;
        if (!final && en_ < 12 && emo_isprefix(ebuf, en_)) return;
        for (k = en_; k >= 1; k--) { img = emo_exact(ebuf, k); if (img >= 0) break; }
        if (img >= 0) add_glyph(EMO_FLAG | (unsigned)img); else { k = 1; text_char(ebuf[0]); }
        memmove(ebuf, ebuf + k, (en_ - k) * sizeof(unsigned)); en_ -= k;
    }
}
static void emo_flush(void) { emo_emit(1); }
static void text_cp(unsigned cp) {
    if (!neseq || (en_ == 0 && cp < 0x80 && !(cp >= '0' && cp <= '9') && cp != '#' && cp != '*')) { text_char(cp); return; }
    ebuf[en_++] = cp; emo_emit(0);
}

static void layout(const char *buf, int n) {
    int i = 0, k;
    en_ = 0; para_rtl = -1;
    nglyph = nline = nbox = open_line = pen8 = pend_margin = 0; cur_y = 8 * zoom / 100;
    nlinks = 0; nrules = 0; ntsh = 1; title[0] = 0; sp = 0; page_bg = 0xFFFFFFFF; page_bg2 = 0; page_gdir = 0;
    memset(&cur, 0, sizeof cur);
    cur.color = 0xFF000000; cur.size = BASE_PX * zoom / 100; cur.link = -1; cur.under = 0xFFFFFFFF;
    root_style = cur;
    while (i < n) {
        unsigned char c = (unsigned char)buf[i];
        if (c == '<') {
            emo_flush();
            if (!strncmp(buf + i, "<!--", 4)) { const char *e = strstr(buf + i + 4, "-->"); i = e ? (int)(e - buf) + 3 : n; continue; }
            {
                const char *e = strchr(buf + i, '>');
                char tag[640], name[16]; const char *p, *attrs; int len, closing = 0, j = 0;
                if (!e) break;
                len = (int)(e - (buf + i + 1)); if (len > 639) len = 639;
                memcpy(tag, buf + i + 1, len); tag[len] = 0;
                i = (int)(e - buf) + 1;
                p = tag; if (*p == '/') { closing = 1; p++; }
                while (*p && !isspace((unsigned char)*p) && *p != '/' && j < 15) name[j++] = (char)tolower((unsigned char)*p++);
                name[j] = 0; attrs = p;
                if (name[0] == '!' || name[0] == '?') continue;
                if (closing) { close_tag(name); continue; }
                if (!strcmp(name, "script") || !strcmp(name, "style")) {
                    char pat[24]; const char *q;
                    snprintf(pat, sizeof pat, "</%s", name);
                    q = stristr_(buf + i, pat);
                    if (!strcmp(name, "style") && q) parse_css(buf + i, (int)(q - (buf + i)));
                    i = q ? (int)(q - buf) : n; continue;
                }
                if (!strcmp(name, "title")) {
                    const char *q = stristr_(buf + i, "</title"); int end = q ? (int)(q - buf) : n, t = 0;
                    for (k = i; k < end && t < 126; k++) {
                        unsigned char ch = (unsigned char)buf[k]; if (ch == '\r' || ch == '\n' || ch == '\t') ch = ' ';
                        if (ch >= 32 && ch != 127 && !(ch == ' ' && (t == 0 || title[t - 1] == ' '))) title[t++] = (char)ch;
                    }
                    title[t] = 0; i = end; continue;
                }
                open_tag(name, attrs);
                continue;
            }
        }
        if (c == '&') { int l, v = entity(buf + i, &l); if (v >= 0) { text_cp((unsigned)v); i += l; continue; } }
        if (c >= 0x80) {
            int cp = 0, extra = (c >= 0xF0) ? 3 : (c >= 0xE0) ? 2 : (c >= 0xC0) ? 1 : 0;
            cp = extra == 3 ? (c & 7) : extra == 2 ? (c & 15) : extra == 1 ? (c & 31) : 0;
            i++;
            while (extra-- > 0 && i < n && (buf[i] & 0xC0) == 0x80) cp = (cp << 6) | (buf[i++] & 63);
            text_cp((unsigned)cp); continue;
        }
        text_cp(c); i++;
    }
    emo_flush();
    while (sp > 0) pop_frame();
    flush_line();
    doc_h = cur_y + 16;
    for (k = 0; k < nlinks; k++) linky[k] = -1;
    for (i = 0; i < nline; i++) {
        int j;
        for (j = 0; j < lines[i].count; j++) {
            int lk = glyphs[lines[i].first + j].link;
            if (lk >= 0 && lk < nlinks && linky[lk] < 0) { linky[lk] = lines[i].y; linkh[lk] = lines[i].h; }
        }
    }
    for (k = 0; k < nlinks; k++) if (linky[k] < 0) { linky[k] = 0; linkh[k] = 0; }
}

/* ================= paths / files ================= */
static void normalize(char *path) {
    char *colon = strchr(path, ':'), *p, copy[PATHLEN], *segs[64], *s;
    int ns = 0, k;
    p = colon ? colon + 1 : path;
    strncpy(copy, p, PATHLEN - 1); copy[PATHLEN - 1] = 0;
    for (s = strtok(copy, "/"); s; s = strtok(NULL, "/")) {
        if (!strcmp(s, ".")) continue;
        if (!strcmp(s, "..")) { if (ns > 0) ns--; continue; }
        if (ns < 64) segs[ns++] = s;
    }
    *p = 0;
    for (k = 0; k < ns; k++) { if (strlen(path) + strlen(segs[k]) + 2 >= PATHLEN) break; strcat(path, "/"); strcat(path, segs[k]); }
    if (ns == 0) strcat(path, "/");
}
static void join(const char *dir, const char *name, char *out) {
    int l = (int)strlen(dir);
    snprintf(out, PATHLEN, "%s%s%s", dir, (l && dir[l - 1] == '/') ? "" : "/", name);
}
static void dir_of(const char *file, char *out) {
    char *s; strncpy(out, file, PATHLEN - 1); out[PATHLEN - 1] = 0;
    s = strrchr(out, '/'); if (s) s[1] = 0;
}
static int resolve(const char *curfile, const char *href, char *out) {
    char h[PATHLEN], dir[PATHLEN], *x; const char *colon, *slash;
    strncpy(h, href, PATHLEN - 1); h[PATHLEN - 1] = 0;
    if ((x = strchr(h, '#')) != NULL) *x = 0;
    if ((x = strchr(h, '?')) != NULL) *x = 0;
    if (!h[0]) return 0;
    colon = strchr(h, ':'); slash = strchr(h, '/');
    if (colon && (!slash || colon < slash)) {
        if (!strncmp(h, "http", 4) || !strncmp(h, "mailto", 6) || !strncmp(h, "ftp", 3)) return 0;
        strcpy(out, h);
    } else if (h[0] == '/') {
        const char *c = strchr(curfile, ':'); int dl = c ? (int)(c - curfile) + 1 : 0;
        snprintf(out, PATHLEN, "%.*s%s", dl, curfile, h);
    } else { dir_of(curfile, dir); join(dir, h, out); }
    normalize(out);
    return 1;
}
static void parent(char *path) {
    int l = (int)strlen(path); char *s, *colon = strchr(path, ':');
    if (colon && colon[1] == '/' && colon[2] == 0) { path[0] = 0; return; }
    while (l > 1 && path[l - 1] == '/') path[--l] = 0;
    s = strrchr(path, '/'); if (s) s[1] = 0;
    l = (int)strlen(path); if (l && path[l - 1] == ':') strcat(path, "/");
}

enum { M_BROWSER, M_VIEW };
static int mode = M_BROWSER;
static char path[PATHLEN], curfile[PATHLEN], msg[96];
static char hist[HIST][PATHLEN]; static int hscroll[HIST], hn;
static int scroll, scroll_t, sel = -1, fade;
static char *srcbuf; static int srcn;

typedef struct { char name[96]; int dir; } Ent;
static Ent ents[MAXENT];
static int nent, bsel, bscroll;
static const char *devs[] = { "mc0:/", "mc1:/", "mass:/", "host:/", "cdrom0:/" };

static int cmp_ent(const void *a, const void *b) {
    const Ent *x = (const Ent *)a, *y = (const Ent *)b; const char *p = x->name, *q = y->name;
    if (x->dir != y->dir) return y->dir - x->dir;
    while (*p && *q && tolower((unsigned char)*p) == tolower((unsigned char)*q)) { p++; q++; }
    return tolower((unsigned char)*p) - tolower((unsigned char)*q);
}
static int list_dir(const char *dir) {
    nent = 0; bsel = bscroll = 0;
    if (!dir[0]) { int i; for (i = 0; i < 5; i++) { strcpy(ents[nent].name, devs[i]); ents[nent++].dir = 1; } return 1; }
    else {
        DIR *d = opendir(dir); struct dirent *e;
        if (!d) return 0;
        strcpy(ents[nent].name, ".."); ents[nent++].dir = 1;
        while ((e = readdir(d)) != NULL && nent < MAXENT) {
            char full[PATHLEN]; struct stat st;
            if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue;
            join(dir, e->d_name, full);
            strncpy(ents[nent].name, e->d_name, 95); ents[nent].name[95] = 0;
            ents[nent].dir = (stat(full, &st) == 0 && S_ISDIR(st.st_mode));
            nent++;
        }
        closedir(d);
        if (nent > 2) qsort(ents + 1, nent - 1, sizeof(Ent), cmp_ent);
        return 1;
    }
}
static int view_h(void) { return SH - TOPBAR - BOTBAR; }
static void clamp_scroll(void) {
    int mx = doc_h - view_h();
    if (mx < 0) mx = 0;
    if (scroll_t > mx) scroll_t = mx;
    if (scroll_t < 0) scroll_t = 0;
    if (scroll > mx) scroll = mx;
    if (scroll < 0) scroll = 0;
}
static void ensure_visible(void) {
    if (sel >= 0 && sel < nlinks) {
        int y = linky[sel], h = linkh[sel];
        if (y < scroll_t + 12) scroll_t = y - 12;
        if (y + h > scroll_t + view_h() - 12) scroll_t = y + h - view_h() + 12;
    }
    clamp_scroll();
}
static int load_page(const char *file) {
    FILE *f = fopen(file, "rb"); long size; char *buf;
    if (!f) { snprintf(msg, sizeof msg, "Cannot open: %.70s", file); return 0; }
    fseek(f, 0, SEEK_END); size = ftell(f); fseek(f, 0, SEEK_SET);
    if (size < 0) size = 0;
    if (size > MAXFILE) size = MAXFILE;
    buf = (char *)malloc(size + 1);
    if (!buf) { fclose(f); strcpy(msg, "Out of memory"); return 0; }
    size = (long)fread(buf, 1, size, f); buf[size] = 0; fclose(f);
    free(srcbuf); srcbuf = buf; srcn = (int)size;
    layout(srcbuf, srcn);
    strncpy(curfile, file, PATHLEN - 1); curfile[PATHLEN - 1] = 0;
    scroll = scroll_t = 0; sel = nlinks ? 0 : -1; msg[0] = 0; fade = 14;
    ensure_visible();
    return 1;
}
static void relayout(void) {
    int old = doc_h > 0 ? doc_h : 1; long sc = scroll_t;
    if (!srcbuf) return;
    layout(srcbuf, srcn);
    scroll_t = (int)(sc * doc_h / old); scroll = scroll_t;
    ensure_visible();
}

/* ================= screens ================= */
#define COL_BAR1 0xFF34466E
#define COL_BAR2 0xFF1B2640
static void top_bar(const char *text, const char *right) {
    soft_shadow(0, 0, (float)SW, (float)TOPBAR, 8, 0x60000000);
    rrect(0, 0, (float)SW, (float)TOPBAR, 0, COL_BAR1, COL_BAR2);
    rect(0, (float)TOPBAR - 1, (float)SW, (float)TOPBAR, 0x40FFFFFF);
    str_draw(9, 22, 18, 0xFF000000 | 0x101010, text);           /* text shadow */
    str_draw(8, 21, 18, 0xFFFFFFFF, text);
    if (right) str_draw((float)(SW - 10 - str_w(right, 16)), 21, 16, 0xFFA8B8E0, right);
}
static void bottom_bar(const char *text, unsigned col) {
    soft_shadow(0, (float)(SH - BOTBAR), (float)SW, (float)SH, 8, 0x60000000);
    rrect(0, (float)(SH - BOTBAR), (float)SW, (float)SH, 0, COL_BAR2, 0xFF0F1626);
    rect(0, (float)(SH - BOTBAR), (float)SW, (float)(SH - BOTBAR + 1), 0x30FFFFFF);
    str_draw(8, (float)(SH - 8), 16, col, text);
}
static void draw_box(const Box *b, int dy) {
    float x1 = (float)b->x1, x2 = (float)b->x2, y1 = (float)(b->y1 + dy), y2 = (float)(b->y2 + dy);
    int bw = b->bw, r = b->radius;
    unsigned c2;
    if (y2 <= y1) return;
    if (r > 48) r = 48;
    if (b->shadow) soft_shadow(x1 + b->sdx, y1 + b->sdy, x2 + b->sdx, y2 + b->sdy, (float)b->blur, b->shadow);
    if (bw > 0 && b->border) {
        rrect(x1, y1, x2, y2, r, b->border, b->border);
        x1 += bw; y1 += bw; x2 -= bw; y2 -= bw; r = r > bw ? r - bw : 0;
        if (!b->bg) { rrect(x1, y1, x2, y2, r, b->under, b->under); return; }
        rrect(x1, y1, x2, y2, r, b->under, b->under);
    }
    if (!b->bg) return;
    c2 = b->bg2 ? b->bg2 : b->bg;
    if (b->gdir == 1) {
        if (r < 1) quadg(x1, y1, x2, y2, b->bg, c2, b->bg, c2);
        else rrect(x1, y1, x2, y2, r, lerpc(b->bg, c2, 128), lerpc(b->bg, c2, 128));
    } else rrect(x1, y1, x2, y2, r, b->bg, c2);
}
static void draw_page_bg(void) {
    unsigned c2 = page_bg2 ? page_bg2 : page_bg;
    if (page_gdir == 1) quadg(0, 0, (float)SW, (float)SH, page_bg, c2, page_bg, c2);
    else quadg(0, 0, (float)SW, (float)SH, page_bg, page_bg, c2, c2);
}
static void draw_view(void) {
    int i, j, top = TOPBAR, dy = top - scroll; char b[160];
    frame_begin();
    draw_page_bg();
    for (i = 0; i < nbox; i++) {
        const Box *bx = &boxes[i];
        if (bx->y2 + dy + 40 < top || bx->y1 + dy - 40 > SH - BOTBAR) continue;
        draw_box(bx, dy);
    }
    for (i = 0; i < nline; i++) {
        Line *L = &lines[i]; int sy = L->y + dy; float runx1 = 0, runx2 = 0; unsigned runbg = 0;
        if (sy + L->h < top) continue;
        if (sy > SH - BOTBAR) break;
        if (L->kind == 1) { rect((float)L->x0, (float)(sy + L->h / 2 - 1), (float)(L->x0 + L->w), (float)(sy + L->h / 2 + 1), 0xA0808080); continue; }
        if (sel >= 0) {                              /* soft highlight for the selected link */
            float mn = 1e9f, mx = -1e9f;
            for (j = 0; j < L->count; j++) {
                Glyph *g = &glyphs[L->first + j];
                if (g->link == sel) {
                    float x = L->x0 + g->x8 / 8.0f, e = x + g->w8 / 8.0f;
                    if (x < mn) mn = x; if (e > mx) mx = e;
                }
            }
            if (mx > mn) {
                soft_shadow(mn - 2, (float)(sy + 1), mx + 2, (float)(sy + L->h - 1), 6, 0x50FFC040);
                rrect(mn - 3, (float)(sy + 1), mx + 3, (float)(sy + L->h - 1), 6, 0xF0FFF4B0, 0xF0FFD060);
            }
        }
        for (j = 0; j <= L->count; j++) {            /* inline backgrounds, merged into runs */
            Glyph *g = j < L->count ? &glyphs[L->first + j] : NULL;
            unsigned bgc = g ? g->bg : 0;
            if (g && bgc && bgc == runbg) { runx2 = L->x0 + g->x8 / 8.0f + g->w8 / 8.0f; continue; }
            if (runbg) rrect(runx1, (float)(sy + 1), runx2, (float)(sy + L->h - 1), 3, runbg, runbg);
            runbg = bgc;
            if (g && bgc) { runx1 = L->x0 + g->x8 / 8.0f; runx2 = runx1 + g->w8 / 8.0f; }
        }
        for (j = 0; j < L->count; j++) {
            Glyph *g = &glyphs[L->first + j];
            float x = L->x0 + g->x8 / 8.0f, base = (float)(sy + L->base), aw = g->w8 / 8.0f;
            if (!g->ch) continue;
            if (g->tsi) glyph_draw(x + tsh[g->tsi].dx, base + tsh[g->tsi].dy, g->px, g->ch, tsh[g->tsi].c, g->fl & 1);
            glyph_draw(x, base, g->px, g->ch, (sel >= 0 && g->link == sel) ? 0xFF1A2040 : g->color, g->fl & 1);
            if ((g->fl & 2) && g->ch != ' ' && !(g->ch & EMO_FLAG)) rect(x, base + g->px / 8 + 1, x + aw, base + g->px / 8 + 2 + g->px / 20, (sel >= 0 && g->link == sel) ? 0xFF1A2040 : g->color);
        }
    }
    snprintf(b, sizeof b, "%d%%", zoom);
    top_bar(title[0] ? title : curfile, b);
    if (msg[0]) snprintf(b, sizeof b, "%s", msg);
    else if (sel >= 0) snprintf(b, sizeof b, "> %s", hrefs[sel]);
    else snprintf(b, sizeof b, "X:link O:back L/R:links L2/R2:zoom TRI:files SEL:fix");
    bottom_bar(b, msg[0] ? 0xFFFFC040 : 0xFFB0F0B0);
    if (doc_h > view_h()) {                          /* scrollbar */
        float th = (float)view_h() * view_h() / doc_h, ty = (float)top + (float)view_h() * scroll / doc_h;
        if (th < 24) th = 24;
        rrect((float)(SW - 9), (float)top + 2, (float)(SW - 3), (float)(SH - BOTBAR - 2), 3, 0x30000000, 0x30000000);
        rrect((float)(SW - 9), ty, (float)(SW - 3), ty + th, 3, 0xD0B8C8F0, 0xD08098D0);
    }
    if (fade > 0) rect(0, 0, (float)SW, (float)SH, ((unsigned)(fade * 15) << 24));
}
static void draw_icon(int dir, float x, float y) {
    if (dir) {
        rrect(x, y + 2, x + 12, y + 7, 2, 0xFFE0A020, 0xFFE0A020);
        rrect(x, y + 5, x + 26, y + 21, 3, 0xFFFFD060, 0xFFE8A820);
    } else {
        rrect(x + 3, y, x + 21, y + 22, 3, 0xFFFFFFFF, 0xFFC8D4EC);
        rect(x + 7, y + 6, x + 17, y + 8, 0xFF8090B8); rect(x + 7, y + 11, x + 17, y + 13, 0xFF8090B8); rect(x + 7, y + 16, x + 14, y + 18, 0xFF8090B8);
    }
}
static void draw_browser(void) {
    int r, rows = (SH - TOPBAR - BOTBAR) / 30; char b[PATHLEN + 16];
    frame_begin();
    quadg(0, 0, (float)SW, (float)SH, 0xFF18284A, 0xFF18284A, 0xFF080C18, 0xFF080C18);
    if (bsel < bscroll) bscroll = bsel;
    if (bsel >= bscroll + rows) bscroll = bsel - rows + 1;
    for (r = 0; r < rows; r++) {
        int i = bscroll + r; float y = (float)(TOPBAR + 4 + r * 30);
        if (i >= nent) break;
        if (i == bsel) {
            soft_shadow(10, y + 1, (float)SW - 10, y + 28, 6, 0x604080FF);
            rrect(10, y + 1, (float)SW - 10, y + 28, 7, 0xFF5A88DC, 0xFF3560B0);
        }
        draw_icon(ents[i].dir, 18, y + 4);
        snprintf(b, sizeof b, "%s%s", ents[i].name, ents[i].dir ? "/" : "");
        str_draw(54, y + 22, 20, ents[i].dir ? 0xFFB8FFB8 : 0xFFF0F0F0, b);
    }
    snprintf(b, sizeof b, "HTML Viewer  %s", path[0] ? path : "(devices)");
    top_bar(b, NULL);
    bottom_bar(msg[0] ? msg : "X:open  O:up  SELECT:fix-colors  START:exit", msg[0] ? 0xFFFFC040 : 0xFFB0F0B0);
}

#ifndef HOST_TEST
/* ================= pad / main ================= */
static char padBuf[256] __attribute__((aligned(64)));
static void pad_init(void) {
    int s;
    SifLoadModule("rom0:SIO2MAN", 0, NULL);
    SifLoadModule("rom0:PADMAN", 0, NULL);
    padInit(0); padPortOpen(0, 0, padBuf);
    do { s = padGetState(0, 0); } while (s != PAD_STATE_STABLE && s != PAD_STATE_FINDCTP1);
}
static char fontdir[PATHLEN];
static void gfx_init(void) {
    gs = gsKit_init_global_custom(2 * 1024 * 1024, 64 * 1024);
    gs->Height = (gs->Mode == GS_MODE_PAL) ? 512 : 448;
    gs->PSM = GS_PSM_CT32; gs->PSMZ = GS_PSMZ_16S;
    gs->ZBuffering = GS_SETTING_OFF; gs->DoubleBuffering = GS_SETTING_ON;
    gs->PrimAlphaEnable = GS_SETTING_ON;
    dmaKit_init(D_CTRL_RELE_OFF, D_CTRL_MFD_OFF, D_CTRL_STS_UNSPEC, D_CTRL_STD_OFF, D_CTRL_RCYC_8, 1 << DMA_CHANNEL_GIF);
    dmaKit_chan_init(DMA_CHANNEL_GIF);
    gsKit_init_screen(gs);
    gsKit_mode_switch(gs, GS_ONESHOT);
    gsKit_set_primalpha(gs, GS_SETREG_ALPHA(0, 1, 0, 1, 0), 0);
    SW = gs->Width; SH = gs->Height;
    fonts_load(fontdir); emoji_load(fontdir);
    make_textures();
}
static char cfgpath[PATHLEN];
static void cfg_load(void) {
    FILE *f; int c;
    if (!cfgpath[0] || !(f = fopen(cfgpath, "rb"))) return;
    c = fgetc(f); fclose(f);
    ainv = (c == '1');
}
static void cfg_save(void) {
    FILE *f;
    if (!cfgpath[0] || !(f = fopen(cfgpath, "wb"))) return;
    fputc(ainv ? '1' : '0', f); fclose(f);
}
static void follow(int id) {
    char target[PATHLEN];
    if (!resolve(curfile, hrefs[id], target)) { snprintf(msg, sizeof msg, "Unsupported link: %.70s", hrefs[id]); return; }
    if (hn < HIST) { strcpy(hist[hn], curfile); hscroll[hn] = scroll_t; hn++; }
    if (!load_page(target)) { if (hn > 0) hn--; }
}

int main(int argc, char **argv) {
    unsigned short old = 0; int hold = 0;
    SifInitRpc(0);
    pad_init();
    path[0] = 0; cfgpath[0] = 0;
    if (argc > 0 && argv[0] && strchr(argv[0], ':')) {
        dir_of(argv[0], path);
        if (!strchr(path, '/')) path[0] = 0;
        else snprintf(cfgpath, sizeof cfgpath, "%shtmlviewer.cfg", path);
    }
    cfg_load();
    strcpy(fontdir, path);
    gfx_init();
    if (!list_dir(path)) { path[0] = 0; list_dir(path); }
    for (;;) {
        struct padButtonStatus b; unsigned short cur_b = 0, trig, act;
        if (padRead(0, 0, &b)) cur_b = 0xffff ^ b.btns;
        trig = cur_b & ~old; old = cur_b;
        if (cur_b & (PAD_UP | PAD_DOWN)) hold++; else hold = 0;
        act = trig;
        if (hold > 14 && (hold % 3) == 0) act |= cur_b & (PAD_UP | PAD_DOWN);
        if (trig & PAD_START) Exit(0);
        if (act) msg[0] = 0;
        if (trig & PAD_SELECT) { ainv = !ainv; refresh_textures(); cfg_save(); snprintf(msg, sizeof msg, "Blend fix %s (saved)", ainv ? "ON" : "OFF"); }
        if (mode == M_BROWSER) {
            if (act & PAD_UP) { if (bsel > 0) bsel--; }
            if (act & PAD_DOWN) { if (bsel < nent - 1) bsel++; }
            if (trig & PAD_CIRCLE) { parent(path); list_dir(path); }
            if ((trig & PAD_CROSS) && nent > 0) {
                char np[PATHLEN]; Ent *e = &ents[bsel];
                if (!path[0]) strcpy(np, e->name);
                else if (!strcmp(e->name, "..")) { strcpy(np, path); parent(np); }
                else join(path, e->name, np);
                if (e->dir) {
                    char op[PATHLEN]; strcpy(op, path); strcpy(path, np);
                    if (!list_dir(path)) { snprintf(msg, sizeof msg, "Cannot open %.70s", np); strcpy(path, op); list_dir(path); }
                } else { hn = 0; if (load_page(np)) mode = M_VIEW; }
            }
            draw_browser();
        } else {
            if (cur_b & PAD_UP) scroll_t -= 14;
            if (cur_b & PAD_DOWN) scroll_t += 14;
            if (trig & PAD_L1) scroll_t -= view_h() - 30;
            if (trig & PAD_R1) scroll_t += view_h() - 30;
            if (trig & PAD_R2) { if (zoom < 250) { zoom += 25; relayout(); } }
            if (trig & PAD_L2) { if (zoom > 75) { zoom -= 25; relayout(); } }
            if (nlinks > 0) {
                if (trig & PAD_RIGHT) { sel = (sel + 1) % nlinks; ensure_visible(); }
                if (trig & PAD_LEFT) { sel = (sel + nlinks - 1) % nlinks; ensure_visible(); }
                if ((trig & PAD_CROSS) && sel >= 0) follow(sel);
            }
            if (trig & PAD_CIRCLE) {
                if (hn > 0) { hn--; if (load_page(hist[hn])) { scroll_t = hscroll[hn]; scroll = scroll_t; ensure_visible(); } }
                else mode = M_BROWSER;
            }
            if (trig & PAD_TRIANGLE) mode = M_BROWSER;
            clamp_scroll();
            { int d = scroll_t - scroll, st = d / 4; if (st == 0 && d) st = d > 0 ? 1 : -1; scroll += st; }
            if (fade > 0) fade--;
            draw_view();
        }
        tex_flush();
        gsKit_queue_exec(gs);
        gsKit_sync_flip(gs);
    }
    return 0;
}
#endif
