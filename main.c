/* PS2 HTML Viewer - text-mode viewer for a subset of HTML (PS2SDK, debug screen) */
#include <tamtypes.h>
#include <kernel.h>
#include <sifrpc.h>
#include <loadfile.h>
#include <libpad.h>
#include <debug.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include <dirent.h>
#include <sys/stat.h>

#define COLS     78
#define ROWS     24          /* raise if your screen has more text rows */
#define VIEW     (ROWS - 1)  /* last row = status line */
#define PATHLEN  256
#define MAXLINES 6000
#define MAXLINKS 256
#define MAXFILE  (1 << 20)
#define MAXENT   512
#define HIST     16

/* ---------- layout ---------- */
typedef struct { char c; unsigned char st; short link; } Cell;
static Cell page[MAXLINES][COLS];
static int nlines, cx, cy;
static int bold, heading, pre, dim, curlink;
static char hrefs[MAXLINKS][PATHLEN];
static int nlinks, linkline[MAXLINKS];
static char title[64];

static void blank_line(int y) {
    int i;
    for (i = 0; i < COLS; i++) { page[y][i].c = ' '; page[y][i].st = 0; page[y][i].link = -1; }
}
static int line_blank(int y) {
    int i;
    for (i = 0; i < COLS; i++) if (page[y][i].c != ' ') return 0;
    return 1;
}
static void nl(void) {
    if (cy < MAXLINES - 1) cy++;
    blank_line(cy);
    cx = 0;
    nlines = cy + 1;
}
static void block(void) { if (cx > 0) nl(); }
static void para(void) { block(); if (cy > 0 && !line_blank(cy - 1)) nl(); }
static unsigned char curstyle(void) {
    if (dim) return 4;
    if (curlink >= 0) return 3;
    if (heading) return 1;
    if (bold) return 2;
    return 0;
}
static void emit(char ch) {
    Cell *c;
    if ((unsigned char)ch < 32 || (unsigned char)ch > 126) ch = '?';
    if (cx >= COLS) {
        int s = COLS - 1;
        if (ch == ' ') { nl(); return; }
        while (s > 0 && page[cy][s].c != ' ') s--;
        if (s > 0) {
            Cell tmp[COLS]; int n = 0, k;
            for (k = s + 1; k < COLS; k++) tmp[n++] = page[cy][k];
            for (k = s; k < COLS; k++) { page[cy][k].c = ' '; page[cy][k].st = 0; page[cy][k].link = -1; }
            nl();
            for (k = 0; k < n; k++) page[cy][k] = tmp[k];
            cx = n;
        } else nl();
    }
    c = &page[cy][cx++];
    c->c = ch; c->st = curstyle(); c->link = (short)curlink;
}
static void emit_str(const char *s) { while (*s) emit(*s++); }

static void text_char(unsigned char ch) {
    if (pre) {
        if (ch == '\r') return;
        if (ch == '\n') { nl(); return; }
        if (ch == '\t') { do emit(' '); while (cx % 4); return; }
        emit((char)ch);
        return;
    }
    if (isspace(ch)) {
        if (cx == 0 || page[cy][cx - 1].c == ' ') return;
        emit(' ');
        return;
    }
    emit((char)ch);
}

/* ---------- helpers ---------- */
static int ieq_n(const char *a, const char *b, int n) {
    int i;
    for (i = 0; i < n; i++) {
        if (!a[i] || tolower((unsigned char)a[i]) != tolower((unsigned char)b[i])) return 0;
    }
    return 1;
}
static const char *stristr_(const char *h, const char *needle) {
    int nl_ = (int)strlen(needle);
    for (; *h; h++) if (ieq_n(h, needle, nl_)) return h;
    return NULL;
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
            if (*q == '"' || *q == '\'') {
                char qc = *q++;
                while (*q && *q != qc && k < size - 1) out[k++] = *q++;
            } else {
                while (*q && !isspace((unsigned char)*q) && k < size - 1) out[k++] = *q++;
            }
            out[k] = 0;
            return 1;
        }
    }
    return 0;
}
static int entity(const char *s, int *len) {
    const char *semi = strchr(s, ';');
    int l;
    if (!semi || semi - s > 9) return -1;
    l = (int)(semi - s) + 1;
    *len = l;
    if (!strncmp(s, "&amp;", l))  return '&';
    if (!strncmp(s, "&lt;", l))   return '<';
    if (!strncmp(s, "&gt;", l))   return '>';
    if (!strncmp(s, "&quot;", l)) return '"';
    if (!strncmp(s, "&apos;", l)) return '\'';
    if (!strncmp(s, "&nbsp;", l)) return ' ';
    if (s[1] == '#') {
        long v = (s[2] == 'x' || s[2] == 'X') ? strtol(s + 3, NULL, 16) : strtol(s + 2, NULL, 10);
        return (v > 0 && v < 128) ? (int)v : '?';
    }
    return -1;
}

/* ---------- tags ---------- */
static int do_tag(const char *buf, int i, int n, char *tag) {
    const char *p = tag, *attrs;
    int closing = 0, k = 0;
    char name[16], tmp[PATHLEN];
    if (*p == '/') { closing = 1; p++; }
    while (*p && !isspace((unsigned char)*p) && *p != '/' && k < 15) name[k++] = (char)tolower((unsigned char)*p++);
    name[k] = 0;
    attrs = p;

    if ((!strcmp(name, "script") || !strcmp(name, "style")) && !closing) {
        char pat[24]; const char *q;
        snprintf(pat, sizeof pat, "</%s", name);
        q = stristr_(buf + i, pat);
        return q ? (int)(q - buf) : n;
    }
    if (!strcmp(name, "title") && !closing) {
        const char *q = stristr_(buf + i, "</title");
        int end = q ? (int)(q - buf) : n, j, t = 0;
        for (j = i; j < end && t < 63; j++) {
            unsigned char c = (unsigned char)buf[j];
            if (c == '\r' || c == '\n' || c == '\t') c = ' ';
            if (c >= 32 && c < 127 && !(c == ' ' && (t == 0 || title[t - 1] == ' '))) title[t++] = (char)c;
        }
        title[t] = 0;
        return end;
    }
    if (!strcmp(name, "br")) { nl(); return -1; }
    if (name[0] == 'h' && isdigit((unsigned char)name[1]) && !name[2]) {
        para(); heading = !closing; return -1;
    }
    if (!strcmp(name, "p") || !strcmp(name, "blockquote") || !strcmp(name, "table") ||
        !strcmp(name, "ul") || !strcmp(name, "ol")) { para(); return -1; }
    if (!strcmp(name, "div") || !strcmp(name, "section") || !strcmp(name, "article") ||
        !strcmp(name, "header") || !strcmp(name, "footer") || !strcmp(name, "nav") ||
        !strcmp(name, "main") || !strcmp(name, "form") || !strcmp(name, "tr")) { block(); return -1; }
    if (!strcmp(name, "b") || !strcmp(name, "strong")) {
        bold += closing ? -1 : 1; if (bold < 0) bold = 0; return -1;
    }
    if (!strcmp(name, "pre")) { block(); pre = !closing; return -1; }
    if (!strcmp(name, "li") && !closing) { block(); emit_str(" * "); return -1; }
    if ((!strcmp(name, "td") || !strcmp(name, "th")) && !closing) {
        if (cx > 0) emit_str(" | ");
        return -1;
    }
    if (!strcmp(name, "hr")) {
        int j; block(); dim = 1;
        for (j = 0; j < 60; j++) emit('-');
        dim = 0; block(); return -1;
    }
    if (!strcmp(name, "img")) {
        dim = 1; emit_str("[img");
        if (get_attr(attrs, "alt", tmp, 60) && tmp[0]) { emit_str(": "); emit_str(tmp); }
        emit(']'); dim = 0; return -1;
    }
    if (!strcmp(name, "a")) {
        if (closing) { curlink = -1; }
        else if (get_attr(attrs, "href", tmp, PATHLEN) && nlinks < MAXLINKS) {
            strcpy(hrefs[nlinks], tmp);
            linkline[nlinks] = cy;
            curlink = nlinks++;
        }
        return -1;
    }
    return -1;
}

static void layout(const char *buf, int n) {
    int i = 0;
    nlines = 1; cx = cy = 0; blank_line(0);
    bold = heading = pre = dim = 0; curlink = -1; nlinks = 0; title[0] = 0;
    while (i < n) {
        unsigned char c = (unsigned char)buf[i];
        if (c == '<') {
            if (!strncmp(buf + i, "<!--", 4)) {
                const char *e = strstr(buf + i + 4, "-->");
                i = e ? (int)(e - buf) + 3 : n;
                continue;
            } else {
                const char *e = strchr(buf + i, '>');
                char tag[512]; int len, skip;
                if (!e) break;
                len = (int)(e - (buf + i + 1));
                if (len > 511) len = 511;
                memcpy(tag, buf + i + 1, len); tag[len] = 0;
                i = (int)(e - buf) + 1;
                skip = do_tag(buf, i, n, tag);
                if (skip >= 0) i = skip;
                continue;
            }
        }
        if (c == '&') {
            int l, v = entity(buf + i, &l);
            if (v >= 0) { text_char((unsigned char)v); i += l; continue; }
        }
        if (c >= 0x80) {                      /* UTF-8: font is ASCII only */
            if ((c & 0xC0) != 0x80) text_char('?');
            i++; continue;
        }
        text_char(c); i++;
    }
    curlink = -1;
}

/* ---------- paths ---------- */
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
    for (k = 0; k < ns; k++) {
        if (strlen(path) + strlen(segs[k]) + 2 >= PATHLEN) break;
        strcat(path, "/"); strcat(path, segs[k]);
    }
    if (ns == 0) strcat(path, "/");
}
static void join(const char *dir, const char *name, char *out) {
    int l = (int)strlen(dir);
    snprintf(out, PATHLEN, "%s%s%s", dir, (l && dir[l - 1] == '/') ? "" : "/", name);
}
static void dir_of(const char *file, char *out) {
    char *s;
    strncpy(out, file, PATHLEN - 1); out[PATHLEN - 1] = 0;
    s = strrchr(out, '/');
    if (s) s[1] = 0;
}
/* returns 0 if href is not a local file */
static int resolve(const char *curfile, const char *href, char *out) {
    char h[PATHLEN], dir[PATHLEN], *x;
    const char *colon, *slash;
    strncpy(h, href, PATHLEN - 1); h[PATHLEN - 1] = 0;
    if ((x = strchr(h, '#')) != NULL) *x = 0;
    if ((x = strchr(h, '?')) != NULL) *x = 0;
    if (!h[0]) return 0;
    colon = strchr(h, ':'); slash = strchr(h, '/');
    if (colon && (!slash || colon < slash)) {
        if (!strncmp(h, "http", 4) || !strncmp(h, "mailto", 6) || !strncmp(h, "ftp", 3)) return 0;
        strcpy(out, h);
    } else if (h[0] == '/') {
        const char *c = strchr(curfile, ':');
        int dl = c ? (int)(c - curfile) + 1 : 0;
        snprintf(out, PATHLEN, "%.*s%s", dl, curfile, h);
    } else {
        dir_of(curfile, dir);
        join(dir, h, out);
    }
    normalize(out);
    return 1;
}
static void parent(char *path) {
    int l = (int)strlen(path);
    char *s, *colon = strchr(path, ':');
    if (colon && colon[1] == '/' && colon[2] == 0) { path[0] = 0; return; }  /* root -> devices */
    while (l > 1 && path[l - 1] == '/') path[--l] = 0;
    s = strrchr(path, '/');
    if (s) s[1] = 0;
    l = (int)strlen(path);
    if (l && path[l - 1] == ':') strcat(path, "/");
}

/* ---------- state ---------- */
enum { M_BROWSER, M_VIEW };
static int mode = M_BROWSER;
static char path[PATHLEN], curfile[PATHLEN], msg[80];
static char hist[HIST][PATHLEN]; static int hscroll[HIST], hn;
static int scroll, sel, dirty = 1;

typedef struct { char name[96]; int dir; } Ent;
static Ent ents[MAXENT];
static int nent, bsel, bscroll;
static const char *devs[] = { "mc0:/", "mc1:/", "mass:/", "host:/", "cdrom0:/" };

static int cmp_ent(const void *a, const void *b) {
    const Ent *x = a, *y = b;
    const char *p = x->name, *q = y->name;
    if (x->dir != y->dir) return y->dir - x->dir;
    while (*p && *q && tolower((unsigned char)*p) == tolower((unsigned char)*q)) { p++; q++; }
    return tolower((unsigned char)*p) - tolower((unsigned char)*q);
}
static int list_dir(const char *dir) {
    nent = 0; bsel = bscroll = 0;
    if (!dir[0]) {
        int i;
        for (i = 0; i < 5; i++) { strcpy(ents[nent].name, devs[i]); ents[nent++].dir = 1; }
        return 1;
    } else {
        DIR *d = opendir(dir);
        struct dirent *e;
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

static void ensure_visible(void) {
    int maxs = nlines - VIEW;
    if (sel >= 0 && sel < nlinks) {
        int ln = linkline[sel];
        if (ln < scroll) scroll = ln;
        if (ln >= scroll + VIEW) scroll = ln - VIEW + 1;
    }
    if (maxs < 0) maxs = 0;
    if (scroll > maxs) scroll = maxs;
    if (scroll < 0) scroll = 0;
}
static int load_page(const char *file) {
    FILE *f = fopen(file, "rb");
    long size; char *buf;
    if (!f) { snprintf(msg, sizeof msg, "Cannot open: %s", file); return 0; }
    fseek(f, 0, SEEK_END); size = ftell(f); fseek(f, 0, SEEK_SET);
    if (size < 0) size = 0;
    if (size > MAXFILE) size = MAXFILE;
    buf = malloc(size + 1);
    if (!buf) { fclose(f); strcpy(msg, "Out of memory"); return 0; }
    size = (long)fread(buf, 1, size, f); buf[size] = 0;
    fclose(f);
    layout(buf, (int)size);
    free(buf);
    strncpy(curfile, file, PATHLEN - 1); curfile[PATHLEN - 1] = 0;
    scroll = 0; sel = nlinks ? 0 : -1; msg[0] = 0;
    ensure_visible();
    return 1;
}

/* ---------- drawing ---------- */
static const unsigned int st_fg[5] = { 0xFFFFFF, 0x00FFFF, 0x80FF80, 0xFF8000, 0x909090 };
static void put_run(int x, int y, const char *s, unsigned int fg, unsigned int bg) {
    scr_setXY(x, y); scr_setfontcolor(fg); scr_setbgcolor(bg); scr_printf("%s", s);
}
static void put_line(int y, const char *text, unsigned int fg, unsigned int bg) {
    char b[COLS + 1]; int i = 0;
    while (i < COLS && text[i]) { b[i] = text[i]; i++; }
    while (i < COLS) b[i++] = ' ';
    b[COLS] = 0;
    put_run(0, y, b, fg, bg);
}
static void draw_view(void) {
    int r;
    for (r = 0; r < VIEW; r++) {
        int ln = scroll + r, x = 0;
        if (ln >= nlines) { put_line(r, "", 0xFFFFFF, 0); continue; }
        while (x < COLS) {
            char run[COLS + 1]; int n = 0;
            unsigned char st = page[ln][x].st;
            int hl = (page[ln][x].link >= 0 && page[ln][x].link == sel);
            while (x + n < COLS && page[ln][x + n].st == st &&
                   ((page[ln][x + n].link >= 0 && page[ln][x + n].link == sel) == hl)) {
                run[n] = page[ln][x + n].c; n++;
            }
            run[n] = 0;
            put_run(x, r, run, hl ? 0xFFFFFF : st_fg[st], hl ? 0x800000 : 0);
            x += n;
        }
    }
    {
        char st[COLS + 1];
        if (msg[0]) snprintf(st, sizeof st, "%s", msg);
        else if (sel >= 0) snprintf(st, sizeof st, "> %s", hrefs[sel]);
        else snprintf(st, sizeof st, "%s", title[0] ? title : curfile);
        put_line(VIEW, st, 0x00FF00, 0x303030);
    }
}
static void draw_browser(void) {
    int r;
    char h[COLS + 1];
    snprintf(h, sizeof h, "PS2 HTML Viewer  %s", path[0] ? path : "(devices)");
    put_line(0, h, 0x00FFFF, 0x303030);
    for (r = 1; r < ROWS - 1; r++) {
        int i = bscroll + r - 1;
        if (i >= nent) { put_line(r, "", 0xFFFFFF, 0); continue; }
        snprintf(h, sizeof h, "%c %s%s", i == bsel ? '>' : ' ', ents[i].name, ents[i].dir ? "/" : "");
        put_line(r, h, ents[i].dir ? 0x80FF80 : 0xFFFFFF, i == bsel ? 0x800000 : 0);
    }
    put_line(ROWS - 1, msg[0] ? msg : "X:open  O:up  START:exit", 0x00FF00, 0x303030);
}
static void draw(void) { if (mode == M_VIEW) draw_view(); else draw_browser(); }

/* ---------- pad ---------- */
static char padBuf[256] __attribute__((aligned(64)));
static void pad_init(void) {
    int s;
    SifLoadModule("rom0:SIO2MAN", 0, NULL);
    SifLoadModule("rom0:PADMAN", 0, NULL);
    padInit(0);
    padPortOpen(0, 0, padBuf);
    do { s = padGetState(0, 0); } while (s != PAD_STATE_STABLE && s != PAD_STATE_FINDCTP1);
}

static void follow(int id) {
    char target[PATHLEN];
    if (!resolve(curfile, hrefs[id], target)) {
        snprintf(msg, sizeof msg, "Unsupported link: %.60s", hrefs[id]); return;
    }
    if (hn < HIST) { strcpy(hist[hn], curfile); hscroll[hn] = scroll; hn++; }
    if (!load_page(target)) {
        if (hn > 0) hn--;
    }
}

int main(int argc, char **argv) {
    unsigned short old = 0;
    int hold = 0;
    SifInitRpc(0);
    init_scr();
    pad_init();
    path[0] = 0;
    if (argc > 0 && argv[0] && strchr(argv[0], ':')) {
        dir_of(argv[0], path);
        if (!strchr(path, '/')) path[0] = 0;
    }
    if (!list_dir(path)) { path[0] = 0; list_dir(path); }

    for (;;) {
        struct padButtonStatus b;
        unsigned short cur = 0, trig, act;
        volatile int d;
        if (dirty) { draw(); dirty = 0; }
        if (padRead(0, 0, &b)) cur = 0xffff ^ b.btns;
        trig = cur & ~old; old = cur;
        if (cur & (PAD_UP | PAD_DOWN)) hold++; else hold = 0;
        act = trig;
        if (hold > 12) act |= cur & (PAD_UP | PAD_DOWN);

        if (act) {
            msg[0] = 0; dirty = 1;
            if (trig & PAD_START) Exit(0);
            if (mode == M_BROWSER) {
                if (act & PAD_UP) { if (bsel > 0) bsel--; }
                if (act & PAD_DOWN) { if (bsel < nent - 1) bsel++; }
                if (bsel < bscroll) bscroll = bsel;
                if (bsel >= bscroll + ROWS - 2) bscroll = bsel - (ROWS - 2) + 1;
                if (trig & PAD_CIRCLE) { parent(path); list_dir(path); }
                if ((trig & PAD_CROSS) && nent > 0) {
                    char np[PATHLEN]; Ent *e = &ents[bsel];
                    if (!path[0]) strcpy(np, e->name);
                    else if (!strcmp(e->name, "..")) { strcpy(np, path); parent(np); }
                    else join(path, e->name, np);
                    if (e->dir) {
                        char old_path[PATHLEN]; strcpy(old_path, path);
                        strcpy(path, np);
                        if (!list_dir(path)) {
                            snprintf(msg, sizeof msg, "Cannot open %s", np);
                            strcpy(path, old_path); list_dir(path);
                        }
                    } else {
                        hn = 0;
                        if (load_page(np)) mode = M_VIEW;
                    }
                }
            } else {
                if (act & PAD_UP) scroll--;
                if (act & PAD_DOWN) scroll++;
                if (trig & PAD_L1) scroll -= VIEW - 1;
                if (trig & PAD_R1) scroll += VIEW - 1;
                if (scroll < 0) scroll = 0;
                if (nlinks > 0) {
                    if (trig & PAD_RIGHT) { sel = (sel + 1) % nlinks; ensure_visible(); }
                    if (trig & PAD_LEFT)  { sel = (sel + nlinks - 1) % nlinks; ensure_visible(); }
                    if ((trig & PAD_CROSS) && sel >= 0) follow(sel);
                }
                if (trig & PAD_CIRCLE) {
                    if (hn > 0) {
                        hn--;
                        if (load_page(hist[hn])) { scroll = hscroll[hn]; ensure_visible(); }
                    } else mode = M_BROWSER;
                }
                if (trig & PAD_TRIANGLE) mode = M_BROWSER;
                ensure_visible();
            }
        }
        for (d = 0; d < 1500000; d++) ;
    }
    return 0;
}
