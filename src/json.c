/* json.c — محلّل JSON بالنزول التكراري. يكفي لملفات الغش (OnionHEN) وامتداداتنا. */
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include "json.h"

typedef struct { const char *p; char *err; int errlen; int line; } P;

static void ws(P *x) {
    for (;;) {
        while (*x->p && isspace((unsigned char)*x->p)) { if (*x->p == '\n') x->line++; x->p++; }
        if (x->p[0] == '/' && x->p[1] == '/') { while (*x->p && *x->p != '\n') x->p++; continue; }
        break;
    }
}

static JNode *mk(JType t) { JNode *n = calloc(1, sizeof *n); if (n) n->t = t; return n; }

static int add(JNode *par, JNode *k) {
    if (par->nk == par->cap) {
        int c = par->cap ? par->cap * 2 : 8;
        JNode **nk = realloc(par->kids, c * sizeof *nk);
        if (!nk) return -1;
        par->kids = nk; par->cap = c;
    }
    par->kids[par->nk++] = k;
    return 0;
}

static JNode *fail(P *x, const char *m) {
    if (x->err && !x->err[0]) snprintf(x->err, x->errlen, "JSON line %d: %s", x->line, m);
    return NULL;
}

static void put_utf8(char **o, unsigned cp) {
    unsigned char *q = (unsigned char*)*o;
    if (cp < 0x80) *q++ = cp;
    else if (cp < 0x800) { *q++ = 0xC0 | (cp >> 6); *q++ = 0x80 | (cp & 0x3F); }
    else if (cp < 0x10000) { *q++ = 0xE0 | (cp >> 12); *q++ = 0x80 | ((cp >> 6) & 0x3F); *q++ = 0x80 | (cp & 0x3F); }
    else { *q++ = 0xF0 | (cp >> 18); *q++ = 0x80 | ((cp >> 12) & 0x3F); *q++ = 0x80 | ((cp >> 6) & 0x3F); *q++ = 0x80 | (cp & 0x3F); }
    *o = (char*)q;
}

static char *pstr(P *x) {
    if (*x->p != '"') return NULL;
    x->p++;
    const char *s = x->p; size_t cap = 0;
    while (*s && *s != '"') { if (*s == '\\' && s[1]) s++; s++; cap++; }
    char *out = malloc(cap * 4 + 1), *o = out;
    if (!out) return NULL;
    while (*x->p && *x->p != '"') {
        char c = *x->p++;
        if (c != '\\') { *o++ = c; continue; }
        c = *x->p++;
        switch (c) {
        case 'n': *o++ = '\n'; break; case 't': *o++ = '\t'; break;
        case 'r': *o++ = '\r'; break; case 'b': *o++ = '\b'; break;
        case 'f': *o++ = '\f'; break;
        case 'u': {
            unsigned cp = (unsigned)strtoul((char[]){x->p[0],x->p[1],x->p[2],x->p[3],0}, NULL, 16);
            x->p += 4;
            if (cp >= 0xD800 && cp < 0xDC00 && x->p[0] == '\\' && x->p[1] == 'u') {
                unsigned lo = (unsigned)strtoul((char[]){x->p[2],x->p[3],x->p[4],x->p[5],0}, NULL, 16);
                x->p += 6;
                cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00);
            }
            put_utf8(&o, cp); break;
        }
        default: *o++ = c;
        }
    }
    if (*x->p != '"') { free(out); return NULL; }
    x->p++;
    *o = 0;
    return out;
}

static JNode *pval(P *x);

static JNode *pobj(P *x) {
    JNode *n = mk(J_OBJ); x->p++;
    ws(x);
    if (*x->p == '}') { x->p++; return n; }
    for (;;) {
        ws(x);
        char *k = pstr(x);
        if (!k) { json_free(n); return fail(x, "expected key"); }
        ws(x);
        if (*x->p != ':') { free(k); json_free(n); return fail(x, "expected ':'"); }
        x->p++;
        JNode *v = pval(x);
        if (!v) { free(k); json_free(n); return NULL; }
        v->key = k; add(n, v);
        ws(x);
        if (*x->p == ',') { x->p++; continue; }
        if (*x->p == '}') { x->p++; return n; }
        json_free(n); return fail(x, "expected ',' or '}'");
    }
}

static JNode *parr(P *x) {
    JNode *n = mk(J_ARR); x->p++;
    ws(x);
    if (*x->p == ']') { x->p++; return n; }
    for (;;) {
        JNode *v = pval(x);
        if (!v) { json_free(n); return NULL; }
        add(n, v);
        ws(x);
        if (*x->p == ',') { x->p++; ws(x); if (*x->p == ']') { x->p++; return n; } continue; }
        if (*x->p == ']') { x->p++; return n; }
        json_free(n); return fail(x, "expected ',' or ']'");
    }
}

static JNode *pval(P *x) {
    ws(x);
    char c = *x->p;
    if (c == '{') return pobj(x);
    if (c == '[') return parr(x);
    if (c == '"') { JNode *n = mk(J_STR); n->s = pstr(x); if (!n->s) { free(n); return fail(x, "bad string"); } return n; }
    if (!strncmp(x->p, "true", 4))  { x->p += 4; JNode *n = mk(J_BOOL); n->b = 1; return n; }
    if (!strncmp(x->p, "false", 5)) { x->p += 5; JNode *n = mk(J_BOOL); return n; }
    if (!strncmp(x->p, "null", 4))  { x->p += 4; return mk(J_NULL); }
    if (c == '-' || isdigit((unsigned char)c)) {
        char *e; double d = strtod(x->p, &e);
        if (e == x->p) return fail(x, "bad number");
        x->p = e; JNode *n = mk(J_NUM); n->n = d; return n;
    }
    return fail(x, "unexpected character");
}

JNode *json_parse(const char *text, char *err, int errlen) {
    P x = { text, err, errlen, 1 };
    if (err && errlen) err[0] = 0;
    if ((unsigned char)x.p[0] == 0xEF && (unsigned char)x.p[1] == 0xBB && (unsigned char)x.p[2] == 0xBF) x.p += 3;
    JNode *n = pval(&x);
    if (!n) return NULL;
    ws(&x);
    if (*x.p) { json_free(n); return fail(&x, "trailing data"); }
    return n;
}

void json_free(JNode *n) {
    if (!n) return;
    for (int i = 0; i < n->nk; i++) json_free(n->kids[i]);
    free(n->kids); free(n->key); free(n->s); free(n);
}

JNode *json_get(const JNode *o, const char *key) {
    if (!o || o->t != J_OBJ) return NULL;
    for (int i = 0; i < o->nk; i++) if (o->kids[i]->key && !strcmp(o->kids[i]->key, key)) return o->kids[i];
    return NULL;
}

const char *json_str(const JNode *o, const char *key, const char *def) {
    JNode *n = json_get(o, key);
    return n && n->t == J_STR ? n->s : def;
}

double json_num(const JNode *o, const char *key, double def) {
    JNode *n = json_get(o, key);
    return n && n->t == J_NUM ? n->n : def;
}

void json_write_str(FILE *f, const char *s) {
    fputc('"', f);
    for (; *s; s++) {
        unsigned char c = (unsigned char)*s;
        if (c == '"' || c == '\\') { fputc('\\', f); fputc(c, f); }
        else if (c == '\n') fputs("\\n", f);
        else if (c == '\r') fputs("\\r", f);
        else if (c == '\t') fputs("\\t", f);
        else if (c < 0x20) fprintf(f, "\\u%04x", c);
        else fputc(c, f);
    }
    fputc('"', f);
}

static void ind(FILE *f, int n) { while (n-- > 0) fputs("  ", f); }

void json_write(FILE *f, const JNode *n, int d) {
    switch (n->t) {
    case J_NULL: fputs("null", f); break;
    case J_BOOL: fputs(n->b ? "true" : "false", f); break;
    case J_NUM:  if (n->n == (long long)n->n) fprintf(f, "%lld", (long long)n->n); else fprintf(f, "%.9g", n->n); break;
    case J_STR:  json_write_str(f, n->s); break;
    case J_ARR: case J_OBJ: {
        int o = n->t == J_OBJ;
        fputc(o ? '{' : '[', f);
        if (!n->nk) { fputc(o ? '}' : ']', f); break; }
        fputc('\n', f);
        for (int i = 0; i < n->nk; i++) {
            ind(f, d + 1);
            if (o) { json_write_str(f, n->kids[i]->key); fputs(": ", f); }
            json_write(f, n->kids[i], d + 1);
            fputs(i + 1 < n->nk ? ",\n" : "\n", f);
        }
        ind(f, d); fputc(o ? '}' : ']', f);
    }
    }
}
