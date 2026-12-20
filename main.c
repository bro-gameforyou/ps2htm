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
static int adv8(int ch, int px) {              /* advance in 1/8 pixel */
    if (ch < 32 || ch > 127) ch = '?';
    return font_g1[ch - 32].adv16 * px / (2 * FA_PX1);
}
static void glyph_draw(float x, float base, int px, int ch, unsigned color, int bold) {
    const FGlyph *g; float s, x1, y1; int pass;
    if (ch < 33 || ch > 127) return;
    if (px <= 26) { g = &font_g0[ch - 32]; s = (float)px / FA_PX0; }
    else          { g = &font_g1[ch - 32]; s = (float)px / FA_PX1; }
    if (!g->w) return;
    gs->PrimAlphaEnable = GS_SETTING_ON;
    y1 = base - g->yo * s;
    for (pass = 0; pass <= (bold ? 1 : 0); pass++) {
        if (!spend(176)) return;
        x1 = x + g->xo * s + pass * (px / 24 + 1);
        gsKit_prim_sprite_texture(gs, &atlas, x1, y1, (float)g->u, (float)g->v, x1 + g->w * s, y1 + g->h * s,
                                  (float)(g->u + g->w), (float)(g->v + g->h), 1, C_TEX(color));
    }
}
static float str_draw(float x, float base, int px, unsigned color, const char *s) {
    for (; *s; s++) { glyph_draw(x, base, px, (unsigned char)*s, color, 0); x += adv8((unsigned char)*s, px) / 8.0f; }
    return x;
}
static int str_w(const char *s, int px) {
    int w = 0; for (; *s; s++) w += adv8((unsigned char)*s, px);
    return w / 8;
}
static GSTEXTURE uitex;
static u32 *atlas_mem, *ui_mem;
static unsigned char ui_a[128 * 64];
static void fill_tex(void) {
    int n = FA_W * FA_H, i;
    for (i = 0; i < n; i++) {
        unsigned char b = font_atlas4[i >> 1];
        int v = (i & 1) ? (b >> 4) : (b & 15), a = v * 128 / 15;
        if (ainv) a = 128 - a;
        atlas_mem[i] = ((u32)a << 24) | 0x00FFFFFF;
    }
    for (i = 0; i < 128 * 64; i++) {
        int a = ui_a[i];
        if (ainv) a = 128 - a;
        ui_mem[i] = ((u32)a << 24) | 0x00FFFFFF;
    }
}
static void upload_tex(GSTEXTURE *t, int w, int h, u32 *mem) {
    memset(t, 0, sizeof *t);
    t->Width = w; t->Height = h; t->PSM = GS_PSM_CT32; t->Mem = mem; t->Filter = GS_FILTER_LINEAR;
    t->Vram = gsKit_vram_alloc(gs, gsKit_texture_size(w, h, GS_PSM_CT32), GSKIT_ALLOC_USERBUFFER);
    gsKit_texture_upload(gs, t);
}
static void make_textures(void) {
    int x, y;
    atlas_mem = (u32 *)memalign(128, FA_W * FA_H * 4);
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
    fill_tex();
    upload_tex(&atlas, FA_W, FA_H, atlas_mem);
    upload_tex(&uitex, 128, 64, ui_mem);
}
static void refresh_textures(void) {
    fill_tex();
    gsKit_texture_upload(gs, &atlas);
    gsKit_texture_upload(gs, &uitex);
}
static void frame_begin(void) {
    pbytes = 0;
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
    unsigned char bold, underline, align, nodisplay, pre, mauto, gdir, tsi;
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
        if (ieq_n(val, "center", 6)) s->align = 1; else if (ieq_n(val, "right", 5)) s->align = 2; else if (ieq_n(val, "left", 4)) s->align = 0;
    }
    else if (!strcmp(name, "display")) { if (ieq_n(val, "none", 4)) s->nodisplay = 1; }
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
typedef struct { unsigned short ch; unsigned char px, fl; int x8; short link; unsigned char tsi, pad; unsigned color, bg; } Glyph;
typedef struct { int first, count, y, h, base, x0, w, align, kind; } Line;
typedef struct { int x1, y1, x2, y2, bw, radius, blur, sdx, sdy, gdir; unsigned bg, bg2, border, shadow, under; } Box;
static Glyph glyphs[MAXGLYPH];
static Line lines[MAXLINES];
static Box boxes[MAXBOX];
static int nglyph, nline, nbox, open_line, pen8, cur_y, pend_margin, maxpx_open, doc_h;
static char hrefs[MAXLINKS][PATHLEN];
static int nlinks, linky[MAXLINKS], linkh[MAXLINKS];
static char title[64];

static void set_margin(int m) { if (m > pend_margin) pend_margin = m; }
static void line_begin(void) {
    Line *L;
    if (nline >= MAXLINES - 2) return;
    cur_y += pend_margin; pend_margin = 0;
    L = &lines[nline]; memset(L, 0, sizeof *L);
    L->first = nglyph; L->y = cur_y; L->x0 = PADX + cur.il;
    L->w = SW - 2 * PADX - cur.il - cur.ir; if (L->w < 100) L->w = 100;
    L->align = cur.align;
    open_line = 1; pen8 = 0; maxpx_open = 0;
}
static void line_end(void) {
    Line *L; int i, last, w8, sh;
    if (!open_line) return;
    L = &lines[nline]; L->count = nglyph - L->first;
    last = nglyph - 1;
    while (last >= L->first && glyphs[last].ch == ' ') last--;
    w8 = last >= L->first ? glyphs[last].x8 + adv8(glyphs[last].ch, glyphs[last].px) : 0;
    if (L->align && L->kind == 0) {
        sh = (L->align == 1) ? (L->w * 8 - w8) / 2 : (L->w * 8 - w8);
        if (sh > 0) for (i = L->first; i < nglyph; i++) glyphs[i].x8 += sh;
    }
    if (maxpx_open == 0) maxpx_open = cur.size;
    if (L->kind == 0) { L->base = maxpx_open; L->h = maxpx_open * 13 / 10; }
    cur_y += L->h; nline++; open_line = 0;
}
static void wrap(void) {
    Line *L = &lines[nline];
    int s = nglyph - 1, mv, nmv, i, save, base8, mx = 0;
    while (s >= L->first && glyphs[s].ch != ' ') s--;
    if (s < L->first) { line_end(); line_begin(); return; }
    mv = s + 1; nmv = nglyph - mv; save = nglyph;
    nglyph = mv; line_end(); line_begin();
    nglyph = save;
    base8 = glyphs[mv].x8;
    for (i = mv; i < nglyph; i++) { glyphs[i].x8 -= base8; if (glyphs[i].px > mx) mx = glyphs[i].px; }
    pen8 = nmv ? glyphs[nglyph - 1].x8 + adv8(glyphs[nglyph - 1].ch, glyphs[nglyph - 1].px) : 0;
    maxpx_open = mx;
}
static void add_glyph(int ch) {
    Glyph *g; int a;
    if (cur.nodisplay || nglyph >= MAXGLYPH - 2 || nline >= MAXLINES - 3) return;
    if (!open_line) {
        if (ch == ' ' && !cur.pre) return;
        line_begin();
        if (!open_line) return;
    }
    if (ch == ' ' && !cur.pre) {
        if (nglyph == lines[nline].first) return;
        if (glyphs[nglyph - 1].ch == ' ') return;
    }
    a = adv8(ch, cur.size);
    if (!cur.pre && ch != ' ' && pen8 + a > lines[nline].w * 8) wrap();
    if (pen8 > 30000) return;
    g = &glyphs[nglyph++];
    g->ch = (unsigned short)ch; g->px = (unsigned char)cur.size; g->fl = (unsigned char)((cur.bold ? 1 : 0) | (cur.underline ? 2 : 0));
    g->x8 = pen8; g->link = cur.link; g->color = cur.color; g->bg = cur.bg; g->tsi = cur.tsi;
    pen8 += a;
    if (cur.size > maxpx_open) maxpx_open = cur.size;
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
    if (get_attr(attrs, "align", buf, 12)) { if (ieq_n(buf, "center", 6)) s.align = 1; else if (ieq_n(buf, "right", 5)) s.align = 2; else if (ieq_n(buf, "left", 4)) s.align = 0; }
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
        flush_line(); set_margin(s.mt);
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
        else { add_glyph(127); add_glyph(' '); }
    }
    if ((!strcmp(name, "td") || !strcmp(name, "th")) && !cur.nodisplay && open_line && nglyph > lines[nline].first) {
        Style sv = cur; cur.color = 0xFF808080; cur.bold = 0; cur.underline = 0; cur.bg = 0; cur.link = -1; cur.tsi = 0;
        add_str("  |  "); cur = sv;
    }
}

static int entity(const char *s, int *len) {
    static const struct { const char *n; int c; } en[] = {{"amp",'&'},{"lt",'<'},{"gt",'>'},{"quot",'"'},{"apos",'\''},{"nbsp",' '},
        {"mdash",'-'},{"ndash",'-'},{"lsquo",'\''},{"rsquo",'\''},{"ldquo",'"'},{"rdquo",'"'},{"bull",127},{"hellip",'.'},{"copy",'c'},{"middot",127}};
    const char *semi = strchr(s, ';'); int l, i;
    if (!semi || semi - s > 9) return -1;
    l = (int)(semi - s) - 1; *len = l + 2;
    if (s[1] == '#') {
        long v = (s[2] == 'x' || s[2] == 'X') ? strtol(s + 3, NULL, 16) : strtol(s + 2, NULL, 10);
        return (v >= 32 && v < 127) ? (int)v : (v == 0x2022 ? 127 : '?');
    }
    for (i = 0; i < 16; i++) if ((int)strlen(en[i].n) == l && !strncmp(s + 1, en[i].n, l)) return en[i].c;
    return -1;
}
static int map_cp(int cp) {
    if (cp < 128) return cp;
    switch (cp) {
        case 0x2018: case 0x2019: return '\'';
        case 0x201C: case 0x201D: return '"';
        case 0x2013: case 0x2014: return '-';
        case 0x2022: case 0xB7: return 127;
        case 0xA0: return ' ';
    }
    return '?';
}
static void text_char(int ch) {
    if (cur.pre) {
        if (ch == '\r') return;
        if (ch == '\n') { br(); return; }
        if (ch == '\t') { add_str("    "); return; }
        add_glyph(ch); return;
    }
    if (ch == ' ' || ch == '\n' || ch == '\r' || ch == '\t') add_glyph(' ');
    else add_glyph(ch);
}

static void layout(const char *buf, int n) {
    int i = 0, k;
    nglyph = nline = nbox = open_line = pen8 = pend_margin = 0; cur_y = 8 * zoom / 100;
    nlinks = 0; nrules = 0; ntsh = 1; title[0] = 0; sp = 0; page_bg = 0xFFFFFFFF; page_bg2 = 0; page_gdir = 0;
    memset(&cur, 0, sizeof cur);
    cur.color = 0xFF000000; cur.size = BASE_PX * zoom / 100; cur.link = -1; cur.under = 0xFFFFFFFF;
    root_style = cur;
    while (i < n) {
        unsigned char c = (unsigned char)buf[i];
        if (c == '<') {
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
                    for (k = i; k < end && t < 63; k++) {
                        unsigned char ch = (unsigned char)buf[k]; if (ch == '\r' || ch == '\n' || ch == '\t') ch = ' ';
                        if (ch >= 32 && ch < 127 && !(ch == ' ' && (t == 0 || title[t - 1] == ' '))) title[t++] = (char)ch;
                    }
                    title[t] = 0; i = end; continue;
                }
                open_tag(name, attrs);
                continue;
            }
        }
        if (c == '&') { int l, v = entity(buf + i, &l); if (v >= 0) { text_char(v); i += l; continue; } }
        if (c >= 0x80) {
            int cp = 0, extra = (c >= 0xF0) ? 3 : (c >= 0xE0) ? 2 : (c >= 0xC0) ? 1 : 0;
            cp = extra == 3 ? (c & 7) : extra == 2 ? (c & 15) : extra == 1 ? (c & 31) : 0;
            i++;
            while (extra-- > 0 && i < n && (buf[i] & 0xC0) == 0x80) cp = (cp << 6) | (buf[i++] & 63);
            text_char(map_cp(cp)); continue;
        }
        text_char(c); i++;
    }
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
                    float x = L->x0 + g->x8 / 8.0f, e = x + adv8(g->ch, g->px) / 8.0f;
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
            if (g && bgc && bgc == runbg) { runx2 = L->x0 + g->x8 / 8.0f + adv8(g->ch, g->px) / 8.0f; continue; }
            if (runbg) rrect(runx1, (float)(sy + 1), runx2, (float)(sy + L->h - 1), 3, runbg, runbg);
            runbg = bgc;
            if (g && bgc) { runx1 = L->x0 + g->x8 / 8.0f; runx2 = runx1 + adv8(g->ch, g->px) / 8.0f; }
        }
        for (j = 0; j < L->count; j++) {
            Glyph *g = &glyphs[L->first + j];
            float x = L->x0 + g->x8 / 8.0f, base = (float)(sy + L->base), aw = adv8(g->ch, g->px) / 8.0f;
            if (g->tsi) glyph_draw(x + tsh[g->tsi].dx, base + tsh[g->tsi].dy, g->px, g->ch, tsh[g->tsi].c, g->fl & 1);
            glyph_draw(x, base, g->px, g->ch, (sel >= 0 && g->link == sel) ? 0xFF1A2040 : g->color, g->fl & 1);
            if ((g->fl & 2) && g->ch != ' ') rect(x, base + g->px / 8 + 1, x + aw, base + g->px / 8 + 2 + g->px / 20, (sel >= 0 && g->link == sel) ? 0xFF1A2040 : g->color);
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
        gsKit_queue_exec(gs);
        gsKit_sync_flip(gs);
    }
    return 0;
}
#endif
