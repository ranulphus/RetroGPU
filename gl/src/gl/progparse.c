/* progparse.c - GL_ARB_vertex_program 1.0 and GL_ARB_fragment_program 1.0 into pir (progparse.h; gl/docs/dx9.md,
 * D7 and D8). Written from the two extensions' grammars and binding tables (the specifications), not from any
 * driver's parser. One pass: declarations name temps, attributes, results and parameter slots; instructions are
 * pir's as they come; the options append what they ask for at the end (fog) or the start (the fixed function's
 * position). Errors stop the parse with the offending token's offset and a line of text, as
 * GL_PROGRAM_ERROR_POSITION_ARB and GL_PROGRAM_ERROR_STRING_ARB report them. */
#include "progparse.h"
#include <setjmp.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { T_EOF, T_ID, T_NUM, T_CH };
enum { S_ATTRIB, S_PARAM, S_TEMP, S_ADDR, S_OUTPUT };

typedef struct {
    char name[64];
    int kind;
    int index;                          /* ATTRIB: the input; PARAM: the first slot; TEMP, ADDR: the register;
                                         * OUTPUT: the result */
    int size;                           /* PARAM: 0 a single one, else the array's length */
} sym;

/* A parameter binding before it has a slot: a constant's source, or a literal */
typedef struct { int literal; dgl_pconst k; float v[4]; } bind;
#define MAX_BINDS 64

typedef struct {
    const char *src;
    int len, pos, kind, shadow_ok, rect_ok;
    int unit_target[16];                /* (D10b) each image unit's one target (0: none yet; PIR_TEX_* + 1) */
    dgl_arbprog *o;
    sym syms[256];
    int nsyms, ntemps, naddr;
    int fog_temp;                       /* fragment, ARB_fog_*: result.color's stand-in (-1 none) */
    unsigned alu_written;               /* fragment: temps written since the last texture indirection (bit t, t < 32) */
    int tk;                             /* the current token */
    char id[64];
    float num;
    int ch, tpos;
    jmp_buf fail;
} P;

static void err(P *p, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(p->o->error, sizeof p->o->error, fmt, ap);
    va_end(ap);
    p->o->error_pos = p->tpos;
    longjmp(p->fail, 1);
}

/* ---- Tokens ----------------------------------------------------------------------------------------------------- */

static int is_idc(int c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_' || c == '$'; }
static int is_dig(int c) { return c >= '0' && c <= '9'; }

static void next(P *p)
{
    const char *s = p->src;
    for (;;) {
        while (p->pos < p->len && (s[p->pos] == ' ' || s[p->pos] == '\t' || s[p->pos] == '\r' || s[p->pos] == '\n'))
            p->pos++;
        if (p->pos < p->len && s[p->pos] == '#') {
            while (p->pos < p->len && s[p->pos] != '\n')
                p->pos++;
            continue;
        }
        break;
    }
    p->tpos = p->pos;
    if (p->pos >= p->len) {
        p->tk = T_EOF;
        return;
    }
    /* (the texture targets 1D, 2D, 3D: words, not a number and a D) */
    if (p->pos + 1 < p->len && s[p->pos] >= '1' && s[p->pos] <= '3' && s[p->pos + 1] == 'D' &&
        !(p->pos + 2 < p->len && (is_idc(s[p->pos + 2]) || is_dig(s[p->pos + 2])))) {
        p->id[0] = s[p->pos], p->id[1] = 'D', p->id[2] = 0;
        p->pos += 2;
        p->tk = T_ID;
        return;
    }
    if (is_idc(s[p->pos])) {
        int n = 0;
        while (p->pos < p->len && (is_idc(s[p->pos]) || is_dig(s[p->pos]))) {
            if (n < (int)sizeof p->id - 1)
                p->id[n++] = s[p->pos];
            p->pos++;
        }
        p->id[n] = 0;
        p->tk = T_ID;
        return;
    }
    if (is_dig(s[p->pos]) ||
        (s[p->pos] == '.' && p->pos + 1 < p->len && is_dig(s[p->pos + 1]) && !(p->pos > 0 && s[p->pos - 1] == '.'))) {
        char buf[64];
        int n = 0, start = p->pos;
        while (p->pos < p->len && is_dig(s[p->pos]))
            p->pos++;
        if (p->pos < p->len && s[p->pos] == '.' && !(p->pos + 1 < p->len && s[p->pos + 1] == '.')) {  /* (not "1..3") */
            p->pos++;
            while (p->pos < p->len && is_dig(s[p->pos]))
                p->pos++;
        }
        if (p->pos < p->len && (s[p->pos] == 'e' || s[p->pos] == 'E')) {
            int q = p->pos + 1;
            if (q < p->len && (s[q] == '+' || s[q] == '-'))
                q++;
            if (q < p->len && is_dig(s[q])) {
                p->pos = q;
                while (p->pos < p->len && is_dig(s[p->pos]))
                    p->pos++;
            }
        }
        n = p->pos - start;
        if (n >= (int)sizeof buf)
            n = (int)sizeof buf - 1;
        memcpy(buf, s + start, (size_t)n);
        buf[n] = 0;
        p->num = (float)strtod(buf, NULL);
        p->tk = T_NUM;
        return;
    }
    p->ch = (unsigned char)s[p->pos++];
    p->tk = T_CH;
}

static int is_ch(P *p, int c) { return p->tk == T_CH && p->ch == c; }
static int is_id(P *p, const char *w) { return p->tk == T_ID && !strcmp(p->id, w); }

static void want_ch(P *p, int c)
{
    if (!is_ch(p, c))
        err(p, "'%c' expected", c);
    next(p);
}

static void want_id(P *p, const char *w)
{
    if (!is_id(p, w))
        err(p, "'%s' expected", w);
    next(p);
}

static int want_int(P *p)
{
    int v;
    if (p->tk != T_NUM || p->num != (float)(int)p->num || p->num < 0)
        err(p, "a whole number expected");
    v = (int)p->num;
    next(p);
    return v;
}

static float signed_float(P *p)
{
    float sg = 1.0f, v;
    if (is_ch(p, '-'))
        sg = -1.0f, next(p);
    else if (is_ch(p, '+'))
        next(p);
    if (p->tk != T_NUM)
        err(p, "a number expected");
    v = p->num * sg;
    next(p);
    return v;
}

/* [n] with n below lim; def when there are no brackets (and def >= 0) */
/* The renderer's own limits (dgl_arb_limits): texcoord[] and texture[] indices below them */
static int lim_coords = DGL_ARB_MAX_COORDS, lim_units = DGL_ARB_MAX_UNITS;

void dgl_arb_limits(int coords, int units)
{
    lim_coords = coords < 1 ? 1 : coords > DGL_ARB_MAX_COORDS ? DGL_ARB_MAX_COORDS : coords;
    lim_units = units < 1 ? 1 : units > DGL_ARB_MAX_UNITS ? DGL_ARB_MAX_UNITS : units;
}

static int opt_index(P *p, int def, int lim)
{
    int v;
    if (!is_ch(p, '[')) {
        if (def < 0)
            err(p, "'[' expected");
        return def;
    }
    next(p);
    if (p->tk == T_NUM && p->num >= (float)lim) {
        err(p, "index %d too large (at most %d)", (int)p->num, lim - 1);
    }
    v = want_int(p);
    want_ch(p, ']');
    return v;
}

/* [a] or [a..b] (b == a when single) */
static void range(P *p, int lim, int *a, int *b)
{
    want_ch(p, '[');
    *a = *b = want_int(p);
    if (is_ch(p, '.')) {
        next(p);
        want_ch(p, '.');
        *b = want_int(p);
    }
    want_ch(p, ']');
    if (*b < *a || *b >= lim)
        err(p, "bad range [%d..%d] (at most %d)", *a, *b, lim - 1);
}

/* ---- Symbols ---------------------------------------------------------------------------------------------------- */

static sym *find(P *p, const char *name)
{
    int i;
    for (i = 0; i < p->nsyms; i++)
        if (!strcmp(p->syms[i].name, name))
            return &p->syms[i];
    return NULL;
}

static int reserved(const char *w)
{
    static const char *const r[] = { "ATTRIB", "PARAM", "TEMP", "ADDRESS", "OUTPUT", "ALIAS", "OPTION", "END",
                                     "vertex", "fragment", "state", "program", "result", "texture", NULL };
    int i;
    for (i = 0; r[i]; i++)
        if (!strcmp(r[i], w))
            return 1;
    return 0;
}

static sym *declare(P *p, int kind, int index, int size)
{
    sym *s;
    if (p->tk != T_ID)
        err(p, "a name expected");
    if (reserved(p->id))
        err(p, "'%s' is a reserved word", p->id);
    if (find(p, p->id))
        err(p, "'%s' is already declared", p->id);
    if (p->nsyms >= (int)(sizeof p->syms / sizeof p->syms[0]))
        err(p, "too many names");
    s = &p->syms[p->nsyms++];
    snprintf(s->name, sizeof s->name, "%s", p->id);
    s->kind = kind, s->index = index, s->size = size;
    next(p);
    return s;
}

/* ---- Bindings: attributes, results, state, program parameters -------------------------------------------------- */

static int is_swizzle_word(P *p)
{
    const char *w = p->id;
    size_t n = strlen(w), i;
    if (n != 1 && n != 4)
        return 0;
    for (i = 0; i < n; i++)
        if (!strchr(p->kind == PIR_FRAGMENT ? "xyzwrgba" : "xyzw", w[i]))
            return 0;
    return 1;
}

/* After '.': the member name, unless it's a swizzle or mask (then the caller's) */
static int member(P *p, const char *w)
{
    return is_id(p, w);
}

/* vertex.* or fragment.*: the input number (the keyword already read) */
static int input_binding(P *p)
{
    want_ch(p, '.');
    if (p->kind == PIR_VERTEX) {
        if (member(p, "position")) { next(p); return PIR_VI_POS; }
        if (member(p, "normal")) { next(p); return PIR_VI_NORMAL; }
        if (member(p, "fogcoord")) { next(p); return PIR_VI_FOG; }
        if (member(p, "color")) {
            next(p);
            if (is_ch(p, '.') && p->pos < p->len) {
                int save = p->pos, tpos = p->tpos;
                next(p);
                if (is_id(p, "primary")) { next(p); return PIR_VI_COL0; }
                if (is_id(p, "secondary")) { next(p); return PIR_VI_COL1; }
                p->pos = save, p->tpos = tpos, p->tk = T_CH, p->ch = '.';   /* (a swizzle: the caller's) */
            }
            return PIR_VI_COL0;
        }
        if (member(p, "texcoord")) { next(p); return PIR_VI_TEX0 + opt_index(p, 0, lim_coords); }
        if (member(p, "attrib")) {
            int n;
            next(p);
            n = opt_index(p, -1, DGL_ARB_MAX_ATTRIBS);
            return n == 0 ? PIR_VI_POS : PIR_VI_GENERIC0 + n;        /* (generic 0 aliases the position) */
        }
        if (member(p, "weight") || member(p, "matrixindex"))
            err(p, "vertex.%s is not supported (no vertex blending)", p->id);
        err(p, "a vertex attribute expected");
    }
    if (member(p, "position")) { next(p); return PIR_FI_WPOS; }
    if (member(p, "fogcoord")) { next(p); return PIR_FI_FOGC; }
    if (member(p, "color")) {
        next(p);
        if (is_ch(p, '.') && p->pos < p->len) {
            int save = p->pos, tpos = p->tpos;
            next(p);
            if (is_id(p, "primary")) { next(p); return PIR_FI_COL0; }
            if (is_id(p, "secondary")) { next(p); return PIR_FI_COL1; }
            p->pos = save, p->tpos = tpos, p->tk = T_CH, p->ch = '.';
        }
        return PIR_FI_COL0;
    }
    if (member(p, "texcoord")) { next(p); return PIR_FI_TEX0 + opt_index(p, 0, lim_coords); }
    err(p, "a fragment attribute expected");
    return 0;
}

/* result.*: the output number (the keyword already read) */
static int output_binding(P *p)
{
    want_ch(p, '.');
    if (p->kind == PIR_FRAGMENT) {
        if (member(p, "color")) { next(p); return PIR_FO_COLOR; }
        if (member(p, "depth")) { next(p); return PIR_FO_DEPTH; }
        err(p, "result.color or result.depth expected");
    }
    if (member(p, "position")) { next(p); return PIR_VO_HPOS; }
    if (member(p, "fogcoord")) { next(p); return PIR_VO_FOGC; }
    if (member(p, "pointsize")) { next(p); return PIR_VO_PSIZ; }
    if (member(p, "texcoord")) { next(p); return PIR_VO_TEX0 + opt_index(p, 0, lim_coords); }
    if (member(p, "color")) {
        int back = 0, sec = 0, k;
        next(p);
        for (k = 0; k < 2 && is_ch(p, '.'); k++) {
            int save = p->pos, tpos = p->tpos;
            next(p);
            if (k == 0 && (is_id(p, "front") || is_id(p, "back"))) { back = is_id(p, "back"); next(p); continue; }
            if (is_id(p, "primary") || is_id(p, "secondary")) { sec = is_id(p, "secondary"); next(p); break; }
            p->pos = save, p->tpos = tpos, p->tk = T_CH, p->ch = '.';           /* (a write mask) */
            break;
        }
        return back ? (sec ? PIR_VO_BCOL1 : PIR_VO_BCOL0) : (sec ? PIR_VO_COL1 : PIR_VO_COL0);
    }
    err(p, "a vertex result expected");
    return 0;
}

static int face(P *p)               /* [.front|.back] (default front): the '.' before it already consumed */
{
    if (is_id(p, "front")) { next(p); want_ch(p, '.'); return 0; }
    if (is_id(p, "back")) { next(p); want_ch(p, '.'); return 1; }
    return 0;
}

static void add_bind(P *p, bind *b, int *n, int kind, int a, int bb, int c)
{
    if (*n >= MAX_BINDS)
        err(p, "too many parameters in one binding");
    memset(&b[*n], 0, sizeof b[*n]);
    b[*n].k.kind = (uint8_t)kind, b[*n].k.a = (uint8_t)a, b[*n].k.b = (uint8_t)bb, b[*n].k.c = (uint8_t)c;
    (*n)++;
}

/* state.matrix.<name>[<n>][.modifier][.row[a(..b)]]: rows into b (all four when no row is named and many is set) */
static void matrix_binding(P *p, bind *b, int *n, int many)
{
    int which, mod = 0, r0 = 0, r1 = 3, i;
    want_ch(p, '.');
    if (is_id(p, "modelview")) {
        next(p);
        if (opt_index(p, 0, 1) != 0)
            err(p, "only modelview[0] (no vertex blending)");
        which = DGL_PM_MV;
    } else if (is_id(p, "projection")) {
        next(p);
        which = DGL_PM_PROJ;
    } else if (is_id(p, "mvp")) {
        next(p);
        which = DGL_PM_MVP;
    } else if (is_id(p, "texture")) {
        next(p);
        which = DGL_PM_TEX0 + opt_index(p, 0, lim_coords);
    } else if (is_id(p, "program")) {
        next(p);
        which = DGL_PM_PROG0 + opt_index(p, -1, DGL_ARB_MAX_MATRICES);
    } else if (is_id(p, "palette")) {
        err(p, "state.matrix.palette is not supported");
        return;
    } else {
        err(p, "a matrix name expected");
        return;
    }
    while (is_ch(p, '.')) {
        int save = p->pos, tpos = p->tpos;
        next(p);
        if (is_id(p, "inverse")) { mod = 1; next(p); continue; }
        if (is_id(p, "transpose")) { mod = 2; next(p); continue; }
        if (is_id(p, "invtrans")) { mod = 3; next(p); continue; }
        if (is_id(p, "row")) {
            next(p);
            range(p, 4, &r0, &r1);
            if (!many && r1 != r0)
                err(p, "one row expected here");
            for (i = r0; i <= r1; i++)
                add_bind(p, b, n, DGL_PK_MATRIX, which, mod, i);
            return;
        }
        p->pos = save, p->tpos = tpos, p->tk = T_CH, p->ch = '.';             /* (a swizzle) */
        break;
    }
    if (!many)
        err(p, "a matrix row expected here (.row[n])");
    for (i = 0; i < 4; i++)
        add_bind(p, b, n, DGL_PK_MATRIX, which, mod, i);
}

/* state.* (the keyword already read) */
static void state_binding(P *p, bind *b, int *n, int many)
{
    want_ch(p, '.');
    if (is_id(p, "matrix")) {
        next(p);
        matrix_binding(p, b, n, many);
        return;
    }
    if (is_id(p, "material")) {
        int f, c;
        next(p);
        want_ch(p, '.');
        f = face(p);
        if (is_id(p, "ambient")) c = 0; else if (is_id(p, "diffuse")) c = 1; else if (is_id(p, "specular")) c = 2;
        else if (is_id(p, "emission")) c = 3; else if (is_id(p, "shininess")) c = 4;
        else { err(p, "a material property expected"); return; }
        next(p);
        add_bind(p, b, n, DGL_PK_MATERIAL, 0, f, c);
        return;
    }
    if (is_id(p, "light")) {
        int l;
        next(p);
        l = opt_index(p, -1, 8);
        want_ch(p, '.');
        if (is_id(p, "ambient")) add_bind(p, b, n, DGL_PK_LIGHT, l, 0, 0);
        else if (is_id(p, "diffuse")) add_bind(p, b, n, DGL_PK_LIGHT, l, 1, 0);
        else if (is_id(p, "specular")) add_bind(p, b, n, DGL_PK_LIGHT, l, 2, 0);
        else if (is_id(p, "position")) add_bind(p, b, n, DGL_PK_LIGHT, l, 3, 0);
        else if (is_id(p, "attenuation")) add_bind(p, b, n, DGL_PK_LIGHT, l, 4, 0);
        else if (is_id(p, "half")) add_bind(p, b, n, DGL_PK_LIGHTHALF, l, 0, 0);
        else if (is_id(p, "spot")) {
            next(p);
            want_ch(p, '.');
            if (!is_id(p, "direction"))
                err(p, "'direction' expected");
            add_bind(p, b, n, DGL_PK_LIGHT, l, 5, 1);
        } else
            err(p, "a light property expected");
        next(p);
        return;
    }
    if (is_id(p, "lightmodel")) {
        next(p);
        want_ch(p, '.');
        if (is_id(p, "ambient")) {
            next(p);
            add_bind(p, b, n, DGL_PK_LIGHTMODEL, 0, 0, 0);
            return;
        }
        {
            int f = face(p);
            want_id(p, "scenecolor");
            add_bind(p, b, n, DGL_PK_LIGHTMODEL, 1, f, 0);
        }
        return;
    }
    if (is_id(p, "lightprod")) {
        int l, f, c;
        next(p);
        l = opt_index(p, -1, 8);
        want_ch(p, '.');
        f = face(p);
        if (is_id(p, "ambient")) c = 0; else if (is_id(p, "diffuse")) c = 1; else if (is_id(p, "specular")) c = 2;
        else { err(p, "ambient, diffuse or specular expected"); return; }
        next(p);
        add_bind(p, b, n, DGL_PK_LIGHTPROD, l, f, c);
        return;
    }
    if (is_id(p, "texgen")) {
        int u, eye, c;
        next(p);
        u = opt_index(p, 0, lim_coords);
        want_ch(p, '.');
        if (is_id(p, "eye")) eye = 1; else if (is_id(p, "object")) eye = 0;
        else { err(p, "'eye' or 'object' expected"); return; }
        next(p);
        want_ch(p, '.');
        if (is_id(p, "s")) c = 0; else if (is_id(p, "t")) c = 1; else if (is_id(p, "r")) c = 2;
        else if (is_id(p, "q")) c = 3; else { err(p, "s, t, r or q expected"); return; }
        next(p);
        add_bind(p, b, n, DGL_PK_TEXGEN, u, eye ? 0 : 1, c);
        return;
    }
    if (is_id(p, "fog")) {
        next(p);
        want_ch(p, '.');
        if (is_id(p, "color")) add_bind(p, b, n, DGL_PK_FOG, 0, 0, 0);
        else if (is_id(p, "params")) add_bind(p, b, n, DGL_PK_FOG, 1, 0, 0);
        else err(p, "'color' or 'params' expected");
        next(p);
        return;
    }
    if (is_id(p, "clip")) {
        int c;
        next(p);
        c = opt_index(p, -1, 6);
        want_ch(p, '.');
        want_id(p, "plane");
        add_bind(p, b, n, DGL_PK_CLIP, c, 0, 0);
        return;
    }
    if (is_id(p, "point")) {
        next(p);
        want_ch(p, '.');
        if (is_id(p, "size")) add_bind(p, b, n, DGL_PK_POINT, 0, 0, 0);
        else if (is_id(p, "attenuation")) add_bind(p, b, n, DGL_PK_POINT, 1, 0, 0);
        else err(p, "'size' or 'attenuation' expected");
        next(p);
        return;
    }
    if (p->kind == PIR_FRAGMENT && is_id(p, "texenv")) {
        int u;
        next(p);
        u = opt_index(p, 0, DGL_ARB_MAX_UNITS);
        want_ch(p, '.');
        want_id(p, "color");
        add_bind(p, b, n, DGL_PK_TEXENV, u, 0, 0);
        return;
    }
    if (p->kind == PIR_FRAGMENT && is_id(p, "depth")) {
        next(p);
        want_ch(p, '.');
        want_id(p, "range");
        add_bind(p, b, n, DGL_PK_DEPTH, 0, 0, 0);
        return;
    }
    err(p, "a state binding expected");
}

/* program.env[...] or program.local[...] (the keyword already read) */
static void program_binding(P *p, bind *b, int *n, int many)
{
    int env, a0, a1, i;
    want_ch(p, '.');
    if (is_id(p, "env")) env = 1;
    else if (is_id(p, "local")) env = 0;
    else { err(p, "'env' or 'local' expected"); return; }
    next(p);
    range(p, env ? DGL_ARB_MAX_ENV : DGL_ARB_MAX_LOCAL, &a0, &a1);
    if (!many && a1 != a0)
        err(p, "one parameter expected here");
    for (i = a0; i <= a1; i++)
        add_bind(p, b, n, env ? DGL_PK_PROG_ENV : DGL_PK_PROG_LOCAL, p->kind == PIR_FRAGMENT, i, 0);
}

/* {x[, y[, z[, w]]]}: the rest (0, 0, 1) */
static void vector_literal(P *p, float v[4])
{
    int i = 0;
    v[0] = v[1] = v[2] = 0.0f, v[3] = 1.0f;
    want_ch(p, '{');
    v[i++] = signed_float(p);
    while (is_ch(p, ',') && i < 4) {
        next(p);
        v[i++] = signed_float(p);
    }
    want_ch(p, '}');
}

/* One parameter item (a literal, a state or program binding) into b; many: arrays' multi-entry bindings allowed */
static void param_item(P *p, bind *b, int *n, int many)
{
    if (is_id(p, "state")) {
        next(p);
        state_binding(p, b, n, many);
    } else if (is_id(p, "program")) {
        next(p);
        program_binding(p, b, n, many);
    } else if (is_ch(p, '{')) {
        if (*n >= MAX_BINDS)
            err(p, "too many parameters");
        memset(&b[*n], 0, sizeof b[*n]);
        b[*n].literal = 1;
        vector_literal(p, b[*n].v);
        (*n)++;
    } else if (p->tk == T_NUM || is_ch(p, '-') || is_ch(p, '+')) {
        float s = signed_float(p);
        if (*n >= MAX_BINDS)
            err(p, "too many parameters");
        memset(&b[*n], 0, sizeof b[*n]);
        b[*n].literal = 1;
        b[*n].v[0] = b[*n].v[1] = b[*n].v[2] = b[*n].v[3] = s;      /* (a scalar: all four) */
        (*n)++;
    } else
        err(p, "a parameter binding expected");
}

/* The bindings' slots: contiguous (arrays), the first's index */
static int place(P *p, const bind *b, int n, int contiguous)
{
    int i, first = -1, k;
    dgl_ptable *t = &p->o->tab;
    for (i = 0; i < n; i++) {
        if (contiguous)
            k = b[i].literal ? dgl_ptable_append_literal(t, b[i].v)
                             : dgl_ptable_append(t, b[i].k.kind, b[i].k.a, b[i].k.b, b[i].k.c);
        else
            k = b[i].literal ? dgl_ptable_literal(t, b[i].v[0], b[i].v[1], b[i].v[2], b[i].v[3])
                             : dgl_ptable_add(t, b[i].k.kind, b[i].k.a, b[i].k.b, b[i].k.c);
        if (k < 0)
            err(p, "too many parameters (at most %d)", PIR_MAX_CONSTS);
        if (i == 0)
            first = k;
    }
    return first;
}

/* ---- Declarations ----------------------------------------------------------------------------------------------- */

static void decl_attrib(P *p)
{
    sym *s = declare(p, S_ATTRIB, 0, 0);
    want_ch(p, '=');
    if (!is_id(p, p->kind == PIR_VERTEX ? "vertex" : "fragment"))
        err(p, "'%s' expected", p->kind == PIR_VERTEX ? "vertex" : "fragment");
    next(p);
    s->index = input_binding(p);
}

static void decl_param(P *p)
{
    bind b[MAX_BINDS];
    int n = 0, size = -1;
    sym *s = declare(p, S_PARAM, 0, 0);
    if (is_ch(p, '[')) {
        next(p);
        size = is_ch(p, ']') ? 0 : want_int(p);
        want_ch(p, ']');
        want_ch(p, '=');
        want_ch(p, '{');
        param_item(p, b, &n, 1);
        while (is_ch(p, ',')) {
            next(p);
            param_item(p, b, &n, 1);
        }
        want_ch(p, '}');
        if (size > 0 && n != size)
            err(p, "the array has %d entries, %d given", size, n);
        s->size = n;
        s->index = place(p, b, n, 1);
        return;
    }
    want_ch(p, '=');
    param_item(p, b, &n, 0);
    s->index = place(p, b, n, 0);
}

static void decl_temp(P *p)
{
    for (;;) {
        if (p->ntemps >= DGL_ARB_MAX_TEMPS)
            err(p, "too many temporaries (at most %d)", DGL_ARB_MAX_TEMPS);
        declare(p, S_TEMP, p->ntemps++, 0);
        if (!is_ch(p, ','))
            break;
        next(p);
    }
}

static void decl_address(P *p)
{
    if (p->kind != PIR_VERTEX)
        err(p, "ADDRESS is for vertex programs");
    for (;;) {
        if (p->naddr >= DGL_ARB_MAX_ADDR)
            err(p, "too many address registers (at most %d)", DGL_ARB_MAX_ADDR);
        declare(p, S_ADDR, p->naddr++, 0);
        if (!is_ch(p, ','))
            break;
        next(p);
    }
}

static void decl_output(P *p)
{
    sym *s = declare(p, S_OUTPUT, 0, 0);
    want_ch(p, '=');
    want_id(p, "result");
    s->index = output_binding(p);
}

static void decl_alias(P *p)
{
    sym *s = declare(p, 0, 0, 0), *t;
    want_ch(p, '=');
    if (p->tk != T_ID || !(t = find(p, p->id)))
        err(p, "a declared name expected");
    s->kind = t->kind, s->index = t->index, s->size = t->size;
    next(p);
}

/* ---- Operands --------------------------------------------------------------------------------------------------- */

static int comp_of(P *p, char c)
{
    switch (c) {
    case 'x': case 'r': return 0;
    case 'y': case 'g': return 1;
    case 'z': case 'b': return 2;
    case 'w': case 'a': return 3;
    }
    err(p, "a component expected");
    return 0;
}

/* .mask (ascending, no repeats); 0xF without one */
static unsigned dst_mask(P *p)
{
    unsigned m = 0;
    int last = -1;
    size_t i;
    if (!is_ch(p, '.'))
        return 0xFu;
    next(p);
    if (p->tk != T_ID || !is_swizzle_word(p))
        if (!(p->tk == T_ID && strlen(p->id) >= 1 && strlen(p->id) <= 4))
            err(p, "a write mask expected");
    for (i = 0; p->id[i]; i++) {
        int c = comp_of(p, p->id[i]);
        if (c <= last)
            err(p, "a write mask's components go x, y, z, w, each once");
        m |= 1u << c;
        last = c;
    }
    next(p);
    return m;
}

/* .s or .abcd: s's swizzle applied */
static void swizzle(P *p, pir_src *s, int scalar)
{
    int sel[4], i;
    size_t n;
    if (!is_ch(p, '.')) {
        if (scalar)
            err(p, "a scalar operand needs one component (.x)");
        return;
    }
    next(p);
    if (p->tk != T_ID)
        err(p, "a swizzle expected");
    n = strlen(p->id);
    if (n != 1 && n != 4)
        err(p, "a swizzle has one or four components");
    if (scalar && n != 1)
        err(p, "a scalar operand needs one component (.x)");
    for (i = 0; i < 4; i++)
        sel[i] = comp_of(p, p->id[n == 1 ? 0 : i]);
    next(p);
    *s = pir_sw(*s, sel[0], sel[1], sel[2], sel[3]);
}

/* A destination register */
static pir_dst dst_operand(P *p, int *is_addr)
{
    sym *s;
    unsigned m;
    int file, index;
    *is_addr = 0;
    if (is_id(p, "result")) {
        next(p);
        file = PIR_OUTPUT, index = output_binding(p);
    } else {
        if (p->tk != T_ID || !(s = find(p, p->id)))
            err(p, "a destination register expected");
        if (s->kind == S_TEMP) file = PIR_TEMP, index = s->index;
        else if (s->kind == S_OUTPUT) file = PIR_OUTPUT, index = s->index;
        else if (s->kind == S_ADDR) file = PIR_ADDR, index = s->index, *is_addr = 1;
        else { err(p, "'%s' can't be written", p->id); return pir_d(0, 0, 0); }
        next(p);
    }
    m = dst_mask(p);
    if (file == PIR_OUTPUT) {
        if (p->kind == PIR_VERTEX && index == PIR_VO_HPOS && p->o->position_invariant)
            err(p, "result.position is the fixed function's (ARB_position_invariant)");
        if (p->kind == PIR_FRAGMENT && index == PIR_FO_COLOR && p->fog_temp >= 0)
            return pir_d(PIR_TEMP, p->fog_temp, m);                 /* (fogged at the end) */
        p->o->prog.outputs |= 1u << index;
    }
    return pir_d(file, index, m);
}

/* A source register: [-] (a name[index] | a binding | a literal) [.swizzle] */
static pir_src src_operand(P *p, int scalar)
{
    pir_src s;
    int neg = 0;
    if (is_ch(p, '-'))
        neg = 1, next(p);
    else if (is_ch(p, '+'))
        next(p);
    if (p->tk == T_NUM || is_ch(p, '{')) {
        float v[4];
        int k;
        if (p->tk == T_NUM) {
            v[0] = v[1] = v[2] = v[3] = p->num;
            next(p);
        } else
            vector_literal(p, v);
        k = dgl_ptable_literal(&p->o->tab, v[0], v[1], v[2], v[3]);
        if (k < 0)
            err(p, "too many parameters");
        s = pir_s(PIR_CONST, k);
    } else if (is_id(p, "vertex") || is_id(p, "fragment")) {
        if (!is_id(p, p->kind == PIR_VERTEX ? "vertex" : "fragment"))
            err(p, "'%s' isn't readable here", p->id);
        next(p);
        s = pir_s(PIR_INPUT, input_binding(p));
    } else if (is_id(p, "state") || is_id(p, "program")) {
        bind b[MAX_BINDS];
        int n = 0;
        param_item(p, b, &n, 0);
        s = pir_s(PIR_CONST, place(p, b, n, 0));
    } else {
        sym *y;
        if (p->tk != T_ID || !(y = find(p, p->id)))
            err(p, "a source register expected");
        next(p);
        switch (y->kind) {
        case S_ATTRIB: s = pir_s(PIR_INPUT, y->index); break;
        case S_TEMP: s = pir_s(PIR_TEMP, y->index); break;
        case S_PARAM:
            if (y->size) {
                want_ch(p, '[');
                if (p->tk == T_NUM) {
                    int i = want_int(p);
                    if (i >= y->size)
                        err(p, "index %d past the array's %d", i, y->size);
                    s = pir_s(PIR_CONST, y->index + i);
                } else {
                    sym *a;
                    int off = 0;
                    if (p->kind != PIR_VERTEX || p->tk != T_ID || !(a = find(p, p->id)) || a->kind != S_ADDR)
                        err(p, "an index or an address register expected");
                    next(p);
                    want_ch(p, '.');
                    if (!is_id(p, "x"))
                        err(p, "the address register's .x expected");
                    next(p);
                    if (is_ch(p, '+') || is_ch(p, '-')) {
                        int sg = is_ch(p, '-') ? -1 : 1;
                        next(p);
                        off = sg * want_int(p);
                        if (off < -64 || off > 63)
                            err(p, "a relative offset is -64 to 63");
                    }
                    s = pir_s(PIR_CONST, y->index + off);
                    s.rel = 1;
                    p->o->prog.uses_addr = 1;
                }
                want_ch(p, ']');
            } else
                s = pir_s(PIR_CONST, y->index);
            break;
        case S_OUTPUT: err(p, "'%s' is a result: not readable", y->name); return s;
        default: err(p, "'%s' isn't readable here", y->name); return s;
        }
    }
    if (s.file == PIR_INPUT) {
        if (p->kind == PIR_VERTEX && s.index >= PIR_VI_GENERIC0 + DGL_ARB_MAX_ATTRIBS)
            err(p, "no such attribute");
        p->o->prog.inputs |= 1u << s.index;
    }
    swizzle(p, &s, scalar);
    if (neg)
        s = pir_neg(s);
    return s;
}

/* ---- Instructions ----------------------------------------------------------------------------------------------- */

enum { C_V1, C_S1, C_S2, C_V2, C_V3, C_ARL, C_SWZ, C_TEX, C_KIL };
static const struct { const char *name; int op, cls, kinds; } ops[] = {     /* kinds: 1 vertex, 2 fragment */
    { "ABS", PIR_ABS, C_V1, 3 }, { "ADD", PIR_ADD, C_V2, 3 }, { "ARL", PIR_ARL, C_ARL, 1 },
    { "CMP", PIR_CMP, C_V3, 2 }, { "COS", PIR_COS, C_S1, 2 }, { "DP3", PIR_DP3, C_V2, 3 },
    { "DP4", PIR_DP4, C_V2, 3 }, { "DPH", PIR_DPH, C_V2, 3 }, { "DST", PIR_DST, C_V2, 3 },
    { "EX2", PIR_EX2, C_S1, 3 }, { "EXP", PIR_EXP, C_S1, 1 }, { "FLR", PIR_FLR, C_V1, 3 },
    { "FRC", PIR_FRC, C_V1, 3 }, { "KIL", PIR_KIL, C_KIL, 2 }, { "LG2", PIR_LG2, C_S1, 3 },
    { "LIT", PIR_LIT, C_V1, 3 }, { "LOG", PIR_LOG, C_S1, 1 }, { "LRP", PIR_LRP, C_V3, 2 },
    { "MAD", PIR_MAD, C_V3, 3 }, { "MAX", PIR_MAX, C_V2, 3 }, { "MIN", PIR_MIN, C_V2, 3 },
    { "MOV", PIR_MOV, C_V1, 3 }, { "MUL", PIR_MUL, C_V2, 3 }, { "POW", PIR_POW, C_S2, 3 },
    { "RCP", PIR_RCP, C_S1, 3 }, { "RSQ", PIR_RSQ, C_S1, 3 }, { "SCS", PIR_SCS, C_S1, 2 },
    { "SGE", PIR_SGE, C_V2, 3 }, { "SIN", PIR_SIN, C_S1, 2 }, { "SLT", PIR_SLT, C_V2, 3 },
    { "SUB", PIR_SUB, C_V2, 3 }, { "SWZ", PIR_MOV, C_SWZ, 3 }, { "TEX", PIR_TEX, C_TEX, 2 },
    { "TXB", PIR_TXB, C_TEX, 2 }, { "TXP", PIR_TXP, C_TEX, 2 }, { "XPD", PIR_XPD, C_V2, 3 },
};

static void emit(P *p, int op, int sat, pir_dst d, pir_src a, pir_src b, pir_src c, int unit, int target)
{
    int i = pir_emit(&p->o->prog, op, d, a, b, c);
    if (i < 0)
        err(p, "too many instructions (at most %d)", PIR_MAX_INST);
    p->o->prog.ins[i].sat = (uint8_t)sat;
    p->o->prog.ins[i].unit = (uint8_t)unit;
    p->o->prog.ins[i].target = (uint8_t)target;
    if (p->kind == PIR_FRAGMENT) {
        if (op == PIR_TEX || op == PIR_TXB || op == PIR_TXP) {
            p->o->n_tex++;
            if (a.file == PIR_TEMP && a.index < 32 && (p->alu_written >> a.index & 1u)) {
                p->o->n_indirections++;                 /* (a coordinate computed since the last level) */
                p->alu_written = 0;
            }
        } else if (op != PIR_KIL)
            p->o->n_alu++;
        if (d.file == PIR_TEMP && d.index < 32 && op != PIR_KIL)
            p->alu_written |= 1u << d.index;
    }
}

static void instruction(P *p)
{
    char name[64];
    int k, sat = 0, is_addr;
    pir_dst d;
    pir_src a, b, c;
    const pir_src none = pir_s(PIR_NONE, 0);
    snprintf(name, sizeof name, "%s", p->id);
    if (p->kind == PIR_FRAGMENT) {
        size_t n = strlen(name);
        if (n > 4 && !strcmp(name + n - 4, "_SAT"))
            name[n - 4] = 0, sat = 1;
    }
    for (k = 0; k < (int)(sizeof ops / sizeof ops[0]); k++)
        if (!strcmp(ops[k].name, name))
            break;
    if (k == (int)(sizeof ops / sizeof ops[0]) || !(ops[k].kinds & (p->kind == PIR_VERTEX ? 1 : 2)))
        err(p, "unknown instruction '%s'", p->id);
    next(p);
    if (ops[k].cls == C_KIL) {
        a = src_operand(p, 0);
        emit(p, PIR_KIL, 0, pir_d(PIR_NONE, 0, 0), a, none, none, 0, 0);
        return;
    }
    d = dst_operand(p, &is_addr);
    if (is_addr != (ops[k].cls == C_ARL))
        err(p, is_addr ? "only ARL writes an address register" : "ARL writes an address register");
    if (is_addr && d.mask != 1u)
        err(p, "ARL writes the address register's .x");
    want_ch(p, ',');
    switch (ops[k].cls) {
    case C_V1:
        a = src_operand(p, 0);
        emit(p, ops[k].op, sat, d, a, none, none, 0, 0);
        break;
    case C_S1:
    case C_ARL:
        a = src_operand(p, 1);
        emit(p, ops[k].op, sat, d, a, none, none, 0, 0);
        break;
    case C_S2:
        a = src_operand(p, 1);
        want_ch(p, ',');
        b = src_operand(p, 1);
        emit(p, ops[k].op, sat, d, a, b, none, 0, 0);
        break;
    case C_V2:
        a = src_operand(p, 0);
        want_ch(p, ',');
        b = src_operand(p, 0);
        emit(p, ops[k].op, sat, d, a, b, none, 0, 0);
        break;
    case C_V3:
        a = src_operand(p, 0);
        want_ch(p, ',');
        b = src_operand(p, 0);
        want_ch(p, ',');
        c = src_operand(p, 0);
        emit(p, ops[k].op, sat, d, a, b, c, 0, 0);
        break;
    case C_SWZ: {
        int sel[4], i;
        uint8_t neg = 0;
        a = src_operand(p, 0);
        if (a.swz != PIR_SWZ_XYZW)
            err(p, "SWZ's source takes no swizzle: its own follows");
        for (i = 0; i < 4; i++) {
            want_ch(p, ',');
            if (is_ch(p, '-'))
                neg |= (uint8_t)(1u << i), next(p);
            else if (is_ch(p, '+'))
                next(p);
            if (p->tk == T_NUM && (p->num == 0.0f || p->num == 1.0f))
                sel[i] = p->num == 0.0f ? PIR_ZERO : PIR_ONE;
            else if (p->tk == T_ID && strlen(p->id) == 1)
                sel[i] = comp_of(p, p->id[0]);
            else
                err(p, "0, 1 or a component expected");
            next(p);
        }
        a = pir_sw(a, sel[0], sel[1], sel[2], sel[3]);
        a.neg ^= neg;
        emit(p, PIR_MOV, sat, d, a, none, none, 0, 0);
        break;
    }
    case C_TEX: {
        int unit, target;
        a = src_operand(p, 0);
        want_ch(p, ',');
        want_id(p, "texture");
        unit = opt_index(p, 0, lim_units);
        want_ch(p, ',');
        if (is_id(p, "1D")) target = PIR_TEX_1D;
        else if (is_id(p, "2D")) target = PIR_TEX_2D;
        else if (is_id(p, "3D")) target = PIR_TEX_3D;
        else if (is_id(p, "CUBE")) target = PIR_TEX_CUBE;
        else if (p->rect_ok && is_id(p, "RECT")) target = PIR_TEX_RECT;
        else if (p->o->shadow && is_id(p, "SHADOW1D")) target = PIR_TEX_SHADOW1D;
        else if (p->o->shadow && is_id(p, "SHADOW2D")) target = PIR_TEX_SHADOW2D;
        else if (p->o->shadow && p->rect_ok && is_id(p, "SHADOWRECT")) target = PIR_TEX_SHADOWRECT;
        else { err(p, "a texture target expected"); return; }
        if (unit >= 0 && unit < 16) {           /* (the extension: one target an image unit, a program through) */
            if (p->unit_target[unit] && p->unit_target[unit] != target + 1) {
                err(p, "two texture targets on one texture image unit");
                return;
            }
            p->unit_target[unit] = target + 1;
        }
        next(p);
        p->o->units_used |= 1u << unit;
        emit(p, ops[k].op, sat, d, a, none, none, unit, target);
        break;
    }
    }
}

/* ---- Options and the program ------------------------------------------------------------------------------------ */

static void option(P *p)
{
    if (p->tk != T_ID)
        err(p, "an option name expected");
    if (p->kind == PIR_VERTEX && !strcmp(p->id, "ARB_position_invariant"))
        p->o->position_invariant = 1;
    else if (p->kind == PIR_FRAGMENT && (!strcmp(p->id, "ARB_fog_linear") || !strcmp(p->id, "ARB_fog_exp") ||
                                         !strcmp(p->id, "ARB_fog_exp2"))) {
        if (p->o->fog)
            err(p, "only one ARB_fog option");
        p->o->fog = !strcmp(p->id, "ARB_fog_linear") ? 0x2601 : !strcmp(p->id, "ARB_fog_exp") ? 0x0800 : 0x0801;
    } else if (p->kind == PIR_FRAGMENT && (!strcmp(p->id, "ARB_precision_hint_fastest") ||
                                           !strcmp(p->id, "ARB_precision_hint_nicest"))) {
        /* (hints: no change) */
    } else if (p->kind == PIR_FRAGMENT && !strcmp(p->id, "ARB_fragment_program_shadow") && p->shadow_ok)
        p->o->shadow = 1;
    else
        err(p, "unknown option '%s'", p->id);
    next(p);
}

/* ARB_position_invariant: result.position as the fixed function makes it (the MVP's rows, DP4) */
static void append_position(P *p)
{
    int r;
    for (r = 0; r < 4; r++) {
        int k = dgl_ptable_add(&p->o->tab, DGL_PK_MATRIX, DGL_PM_MVP, 0, r);
        if (k < 0)
            err(p, "too many parameters");
        emit(p, PIR_DP4, 0, pir_d(PIR_OUTPUT, PIR_VO_HPOS, 1u << r), pir_s(PIR_CONST, k), pir_s(PIR_INPUT, PIR_VI_POS),
             pir_s(PIR_NONE, 0), 0, 0);
    }
    p->o->prog.inputs |= 1u << PIR_VI_POS;
    p->o->prog.outputs |= 1u << PIR_VO_HPOS;
}

/* ARB_fog_*: the colour's stand-in blended with the fog colour by the factor from fragment.fogcoord.x */
static void append_fog(P *p)
{
    const pir_src none = pir_s(PIR_NONE, 0), col = pir_s(PIR_TEMP, p->fog_temp);
    const int f = p->ntemps++, prm = dgl_ptable_add(&p->o->tab, DGL_PK_FOG, 1, 0, 0),
              fc = dgl_ptable_add(&p->o->tab, DGL_PK_FOG, 0, 0, 0);
    const pir_src fx = pir_scalar(pir_s(PIR_TEMP, f), PIR_X), c = pir_scalar(pir_s(PIR_INPUT, PIR_FI_FOGC), PIR_X);
    const pir_dst fd = pir_d(PIR_TEMP, f, 1u);
    if (prm < 0 || fc < 0)
        err(p, "too many parameters");
    p->o->prog.inputs |= 1u << PIR_FI_FOGC;
    if (p->o->fog == 0x2601) {          /* LINEAR: (end - c) / (end - start) = end * scale - c * scale */
        const pir_src scale = pir_scalar(pir_s(PIR_CONST, prm), PIR_W), end = pir_scalar(pir_s(PIR_CONST, prm), PIR_Z);
        emit(p, PIR_MUL, 0, fd, end, scale, none, 0, 0);
        emit(p, PIR_MAD, 1, fd, pir_neg(c), scale, fx, 0, 0);
    } else {
        /* EXP: 2^(-density c / ln 2); EXP2: 2^(-(density c)^2 / ln 2) */
        const int l2e = dgl_ptable_literal(&p->o->tab, 1.4426950409f, 1.4426950409f, 1.4426950409f, 1.4426950409f);
        const pir_src dens = pir_scalar(pir_s(PIR_CONST, prm), PIR_X);
        if (l2e < 0)
            err(p, "too many parameters");
        emit(p, PIR_MUL, 0, fd, dens, c, none, 0, 0);
        if (p->o->fog == 0x0801)
            emit(p, PIR_MUL, 0, fd, fx, fx, none, 0, 0);
        emit(p, PIR_MUL, 0, fd, fx, pir_neg(pir_s(PIR_CONST, l2e)), none, 0, 0);
        emit(p, PIR_EX2, 1, fd, fx, none, none, 0, 0);
    }
    /* colour = f * col + (1 - f) * fog colour; alpha as it was */
    emit(p, PIR_LRP, 0, pir_d(PIR_OUTPUT, PIR_FO_COLOR, 7u), fx, col, pir_s(PIR_CONST, fc), 0, 0);
    emit(p, PIR_MOV, 0, pir_d(PIR_OUTPUT, PIR_FO_COLOR, 8u), col, none, none, 0, 0);
    p->o->prog.outputs |= 1u << PIR_FO_COLOR;
}

int dgl_arb_parse(int kind, const char *src, int len, int shadow_ok, dgl_arbprog *out)
{
    static P *ps;                       /* (large: not on DJGPP's stack; allocated at the first parse) */
    P *p;
    const char *head = kind == PIR_VERTEX ? "!!ARBvp1.0" : "!!ARBfp1.0";
    const int hl = (int)strlen(head);
    if (!ps && !(ps = (P *)malloc(sizeof *ps))) {
        memset(out, 0, sizeof *out);
        out->error_pos = 0;
        strcpy(out->error, "out of memory");
        return -1;
    }
    p = ps;
    memset(p, 0, sizeof *p);
    memset(out, 0, sizeof *out);
    p->src = src, p->len = len, p->kind = kind, p->shadow_ok = shadow_ok & 1, p->rect_ok = shadow_ok >> 1 & 1;
    p->o = out;
    p->fog_temp = -1;
    out->error_pos = -1;
    pir_init(&out->prog, kind);
    out->n_indirections = 1;
    if (setjmp(p->fail))
        return -1;
    if (len < hl || memcmp(src, head, (size_t)hl)) {
        p->tpos = 0;
        err(p, "the program must begin with %s", head);
    }
    p->pos = hl;
    next(p);
    while (is_id(p, "OPTION")) {
        next(p);
        option(p);
        want_ch(p, ';');
    }
    if (kind == PIR_FRAGMENT && out->fog)
        p->fog_temp = p->ntemps++;
    if (kind == PIR_VERTEX && out->position_invariant)
        append_position(p);
    while (!is_id(p, "END")) {
        if (p->tk == T_EOF)
            err(p, "END expected");
        if (is_id(p, "ATTRIB")) { next(p); decl_attrib(p); }
        else if (is_id(p, "PARAM")) { next(p); decl_param(p); }
        else if (is_id(p, "TEMP")) { next(p); decl_temp(p); }
        else if (is_id(p, "ADDRESS")) { next(p); decl_address(p); }
        else if (is_id(p, "OUTPUT")) { next(p); decl_output(p); }
        else if (is_id(p, "ALIAS")) { next(p); decl_alias(p); }
        else if (is_id(p, "OPTION")) err(p, "options come first");
        else if (p->tk == T_ID) instruction(p);
        else err(p, "a statement expected");
        want_ch(p, ';');
    }
    next(p);
    if (p->tk != T_EOF)
        err(p, "text after END");
    if (kind == PIR_FRAGMENT && out->fog)
        append_fog(p);
    out->prog.ntemps = p->ntemps;
    out->prog.nconsts = out->tab.n;
    out->n_instructions = out->prog.n;
    out->n_temps = p->ntemps;
    out->n_params = out->tab.n;
    out->n_addr = p->naddr;
    {
        uint32_t m = out->prog.inputs;
        for (out->n_attribs = 0; m; m &= m - 1)
            out->n_attribs++;
    }
    return 0;
}
