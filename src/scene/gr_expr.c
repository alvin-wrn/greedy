#include "scene/gr_expr.h"
#include <math.h>
#include <stdio.h>
#include <string.h>
#include <wchar.h>
#include <wctype.h>
#include <windows.h>

/* A value: a number, or text (which reads as a number when it is one) */
#define TXT 256
typedef struct Val { bool num; double n; wchar_t s[TXT]; } Val;

typedef struct Ctx {
    const wchar_t* p;           /* where the parse is */
    GrExprLookup   look;
    void*          ctx;
    int            depth;
    bool           bad;
    wchar_t        err[64];
} Ctx;

static void fail(Ctx* c, const wchar_t* what) { if (!c->bad) { c->bad = true; swprintf(c->err, 64, L"%ls", what); } }
static void ws(Ctx* c) { while (*c->p == L' ' || *c->p == L'\t') c->p++; }
static bool eat(Ctx* c, const wchar_t* tok) {
    ws(c);
    const size_t n = wcslen(tok);
    if (wcsncmp(c->p, tok, n)) return false;
    c->p += n;
    return true;
}

static void num_text(double n, wchar_t* out, int cap) {
    if (n == floor(n) && fabs(n) < 1e15) swprintf(out, (size_t)cap, L"%.0f", n);
    else swprintf(out, (size_t)cap, L"%.6g", n);
}
static Val vnum(double n) { Val v; v.num = true; v.n = n; num_text(n, v.s, TXT); return v; }
static Val vtext(const wchar_t* s, int len) {
    Val v;
    v.num = false;
    v.n = 0.0;
    if (len < 0) len = (int)wcslen(s);
    if (len >= TXT) len = TXT - 1;
    wmemcpy(v.s, s, (size_t)len);
    v.s[len] = 0;
    return v;
}
/* As a number: a number, or text that is entirely one */
static bool as_num(const Val* v, double* out) {
    if (v->num) { *out = v->n; return true; }
    const wchar_t* s = v->s;
    while (*s == L' ') s++;
    if (!*s) return false;
    wchar_t* end;
    const double d = wcstod(s, &end);
    while (*end == L' ') end++;
    if (*end) return false;
    *out = d;
    return true;
}
static bool truthy(const Val* v) {
    double d;
    if (as_num(v, &d)) return d != 0.0;
    return v->s[0] && _wcsicmp(v->s, L"false") && _wcsicmp(v->s, L"off") && _wcsicmp(v->s, L"no");
}

static Val expr(Ctx* c);

static bool ident_start(wchar_t ch) { return iswalpha(ch) || ch == L'_' || ch > 0x7F; }
static bool ident_char(wchar_t ch)  { return iswalnum(ch) || ch == L'_' || ch == L'.' || ch > 0x7F; }

static Val call(Ctx* c, const wchar_t* name, int len) {
    Val a[3];
    int n = 0;
    ws(c);
    if (!eat(c, L")")) {
        for (;;) {
            if (n < 3) a[n] = expr(c); else (void)expr(c);
            n++;
            if (c->bad) return vnum(0);
            if (eat(c, L")")) break;
            if (!eat(c, L",")) { fail(c, L"a ',' or ')' is missing"); return vnum(0); }
        }
    }
    double x = 0.0, y = 0.0;
#define IS(s) (len == (int)wcslen(s) && !wcsncmp(name, s, (size_t)len))
    if (IS(L"upper") || IS(L"lower")) {
        if (n != 1) { fail(c, L"upper/lower take one value"); return vnum(0); }
        Val r = vtext(a[0].s, -1);
        /* every script's letters, not only the C locale's */
        if (IS(L"upper")) CharUpperBuffW(r.s, (DWORD)wcslen(r.s)); else CharLowerBuffW(r.s, (DWORD)wcslen(r.s));
        return r;
    }
    if (IS(L"len")) { if (n != 1) { fail(c, L"len takes one value"); return vnum(0); } return vnum((double)wcslen(a[0].s)); }
    if (IS(L"if")) { if (n != 3) { fail(c, L"if takes three values"); return vnum(0); } return truthy(&a[0]) ? a[1] : a[2]; }
    if (IS(L"pad")) {
        if (n != 2 || !as_num(&a[1], &y)) { fail(c, L"pad(value, width)"); return vnum(0); }
        const int w = (int)fmin(fmax(y, 0.0), 32.0), have = (int)wcslen(a[0].s);
        if (have >= w) return vtext(a[0].s, -1);
        wchar_t b[TXT];
        int k = 0;
        for (; k < w - have; ++k) b[k] = L'0';
        wcscpy(b + k, a[0].s);
        return vtext(b, -1);
    }
    if (IS(L"fixed")) {
        if (n != 2 || !as_num(&a[0], &x) || !as_num(&a[1], &y)) { fail(c, L"fixed(number, decimals)"); return vnum(0); }
        Val r;
        r.num = false;
        swprintf(r.s, TXT, L"%.*f", (int)fmin(fmax(y, 0.0), 9.0), x);
        r.n = x;
        return r;
    }
    if (IS(L"min") || IS(L"max")) {
        if (n != 2 || !as_num(&a[0], &x) || !as_num(&a[1], &y)) { fail(c, L"min/max take two numbers"); return vnum(0); }
        return vnum(IS(L"min") ? fmin(x, y) : fmax(x, y));
    }
    if (n < 1 || !as_num(&a[0], &x)) { fail(c, L"a number is needed"); return vnum(0); }
    if (IS(L"round")) {
        const double k = n > 1 && as_num(&a[1], &y) ? pow(10.0, fmin(fmax(y, 0.0), 9.0)) : 1.0;
        return vnum(round(x * k) / k);
    }
    if (IS(L"floor")) return vnum(floor(x));
    if (IS(L"ceil"))  return vnum(ceil(x));
    if (IS(L"abs"))   return vnum(fabs(x));
#undef IS
    fail(c, L"no such function");
    return vnum(0);
}

static Val primary(Ctx* c) {
    ws(c);
    const wchar_t ch = *c->p;
    if (ch == L'(') {
        c->p++;
        Val v = expr(c);
        if (!eat(c, L")")) fail(c, L"a ')' is missing");
        return v;
    }
    if (ch == L'\'' || ch == L'"') {
        const wchar_t* s = ++c->p;
        while (*c->p && *c->p != ch) c->p++;
        if (!*c->p) { fail(c, L"a quote is not closed"); return vnum(0); }
        Val v = vtext(s, (int)(c->p - s));
        c->p++;
        return v;
    }
    if (ch == L'#') {                               /* a colour, as written */
        const wchar_t* s = c->p++;
        while (iswxdigit(*c->p)) c->p++;
        return vtext(s, (int)(c->p - s));
    }
    if (iswdigit(ch) || (ch == L'.' && iswdigit(c->p[1]))) {
        wchar_t* end;
        const double d = wcstod(c->p, &end);
        c->p = end;
        return vnum(d);
    }
    if (ident_start(ch)) {
        const wchar_t* s = c->p;
        while (ident_char(*c->p)) c->p++;
        const int len = (int)(c->p - s);
        ws(c);
        if (*c->p == L'(') { c->p++; return call(c, s, len); }
        if (len == 4 && !wcsncmp(s, L"true", 4)) return vnum(1);
        if (len == 5 && !wcsncmp(s, L"false", 5)) return vnum(0);
        wchar_t got[TXT];
        if (c->look && c->look(c->ctx, s, len, got, TXT)) {
            Val v = vtext(got, -1);
            double d;
            if (as_num(&v, &d)) { v.num = true; v.n = d; }
            return v;
        }
        return vtext(s, len);                       /* unknown: itself, so a slip shows */
    }
    fail(c, *c->p ? L"something unexpected" : L"the expression ends too soon");
    return vnum(0);
}

static Val unary(Ctx* c) {
    if (++c->depth > 32) { fail(c, L"nested too deeply"); return vnum(0); }
    Val v;
    if (eat(c, L"-")) { Val a = unary(c); double d; if (!as_num(&a, &d)) { fail(c, L"'-' needs a number"); d = 0.0; } v = vnum(-d); }
    else if (eat(c, L"!")) { Val a = unary(c); v = vnum(truthy(&a) ? 0.0 : 1.0); }
    else v = primary(c);
    c->depth--;
    return v;
}

static Val mul(Ctx* c) {
    Val a = unary(c);
    for (;;) {
        ws(c);
        const wchar_t op = *c->p;
        if (op != L'*' && op != L'/' && op != L'%') return a;
        c->p++;
        Val b = unary(c);
        double x, y;
        if (!as_num(&a, &x) || !as_num(&b, &y)) { fail(c, L"* / % need numbers"); return vnum(0); }
        a = vnum(op == L'*' ? x * y : y == 0.0 ? 0.0 : op == L'/' ? x / y : fmod(x, y));
    }
}

static Val add(Ctx* c) {
    Val a = mul(c);
    for (;;) {
        ws(c);
        const wchar_t op = *c->p;
        if (op != L'+' && op != L'-') return a;
        c->p++;
        Val b = mul(c);
        double x, y;
        if (as_num(&a, &x) && as_num(&b, &y)) a = vnum(op == L'+' ? x + y : x - y);
        else if (op == L'+') { wchar_t j[TXT]; swprintf(j, TXT, L"%ls%ls", a.s, b.s); a = vtext(j, -1); }
        else { fail(c, L"'-' needs numbers"); return vnum(0); }
    }
}

static int compare(const Val* a, const Val* b) {
    double x, y;
    if (as_num(a, &x) && as_num(b, &y)) return x < y ? -1 : x > y ? 1 : 0;
    return wcscmp(a->s, b->s);
}

static Val cmp(Ctx* c) {
    Val a = add(c);
    static const wchar_t* const ops[] = { L"==", L"!=", L"<=", L">=", L"<", L">" };
    for (int i = 0; i < 6; ++i)
        if (eat(c, ops[i])) {
            Val b = add(c);
            const int r = compare(&a, &b);
            const bool t = i == 0 ? r == 0 : i == 1 ? r != 0 : i == 2 ? r <= 0 : i == 3 ? r >= 0 : i == 4 ? r < 0 : r > 0;
            return vnum(t ? 1.0 : 0.0);
        }
    return a;
}

static Val and_(Ctx* c) { Val a = cmp(c); while (eat(c, L"&&")) { Val b = cmp(c); a = vnum(truthy(&a) && truthy(&b) ? 1.0 : 0.0); } return a; }
static Val or_(Ctx* c)  {
    Val a = and_(c);
    for (;;) {
        ws(c);
        if (c->p[0] != L'|' || c->p[1] != L'|') return a;
        c->p += 2;
        Val b = and_(c);
        a = vnum(truthy(&a) || truthy(&b) ? 1.0 : 0.0);
    }
}

static Val cond(Ctx* c) {
    Val a = or_(c);
    if (!eat(c, L"?")) return a;
    Val t = cond(c);
    if (!eat(c, L":")) { fail(c, L"a ':' is missing after '?'"); return vnum(0); }
    Val f = cond(c);
    return truthy(&a) ? t : f;
}

/* value | key: result, key: result, else: result */
static Val expr(Ctx* c) {
    Val v = cond(c);
    ws(c);
    if (*c->p != L'|' || c->p[1] == L'|') return v;
    c->p++;
    Val chosen;
    bool have = false, have_else = false;
    Val other = vtext(L"", 0);
    for (;;) {
        ws(c);
        const wchar_t* k = c->p;
        while (*c->p && *c->p != L':' && *c->p != L'}' && *c->p != L',') c->p++;
        const wchar_t* ke = c->p;
        while (ke > k && (ke[-1] == L' ' || ke[-1] == L'\t')) ke--;
        if (*c->p != L':') { fail(c, L"a mapping needs key: result"); return vnum(0); }
        c->p++;
        Val r = cond(c);
        if (c->bad) return vnum(0);
        Val key = vtext(k, (int)(ke - k));
        if ((key.s[0] == L'\'' || key.s[0] == L'"') && wcslen(key.s) >= 2) key = vtext(key.s + 1, (int)wcslen(key.s) - 2);
        if (!wcscmp(key.s, L"else") || !wcscmp(key.s, L"_")) { other = r; have_else = true; }
        else if (!have && !compare(&v, &key)) { chosen = r; have = true; }
        if (!eat(c, L",")) break;
    }
    return have ? chosen : have_else ? other : v;
}

bool gr_expr_has(const wchar_t* s) {
    for (; s && *s; ++s) {
        if (*s != L'{') continue;
        if (s[1] == L'{') { ++s; continue; }
        return true;
    }
    return false;
}

bool gr_expr_eval(const wchar_t* in, GrExprLookup look, void* ctx, wchar_t* out, int cap, wchar_t* err) {
    int o = 0;
    bool ok = true;
    if (err) err[0] = 0;
    if (cap <= 0) return false;
    while (*in && o + 1 < cap) {
        if (*in == L'{' && in[1] == L'{') { out[o++] = L'{'; in += 2; continue; }
        if (*in == L'}' && in[1] == L'}') { out[o++] = L'}'; in += 2; continue; }
        if (*in != L'{') { out[o++] = *in++; continue; }
        Ctx c;
        memset(&c, 0, sizeof c);
        c.p = in + 1;
        c.look = look;
        c.ctx = ctx;
        Val v = expr(&c);
        ws(&c);
        if (!c.bad && *c.p != L'}') fail(&c, *c.p ? L"something unexpected" : L"a '}' is missing");
        const wchar_t* put = c.bad ? L"?" : v.s;
        if (c.bad) { ok = false; if (err && !err[0]) swprintf(err, 64, L"%ls", c.err); }
        for (; *put && o + 1 < cap; ++put) out[o++] = *put;
        /* past the closing brace (or the end, when it is missing) */
        while (*c.p && *c.p != L'}') c.p++;
        in = *c.p ? c.p + 1 : c.p;
    }
    out[o] = 0;
    return ok;
}
