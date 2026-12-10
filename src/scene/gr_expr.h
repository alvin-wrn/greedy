#ifndef GR_EXPR_H
#define GR_EXPR_H

/* Expressions in property values, apart from any interface: what lets one lower third show any name,
   a colour follow a team, a row repeat once per entry (docs/design.md, Parameters).

   A value holds text with expressions in braces: "Goal for {team}!", "{i * 120}". Inside the braces:
     numbers, 'text' or "text", colours (#E33, #FF8A69F8), names (parameters, looked up by the caller;
     a name nobody knows stands for itself, so a slip shows on screen), ( ),
     + - * / %   (+ joins texts), == != < > <= >=  (as numbers when both are, as text otherwise),
     && || !, c ? a : b,
     a mapping:  value | key: result, key: result, else: result   (keys are plain words or literals)
     functions:  upper lower len round floor ceil abs min max pad fixed if
   Bounded: no loops in the language, nesting at most 32 deep, texts at most 255 characters each. */

#include "base/gr_base.h"

/* A name's value as text, or false if the caller doesn't know it */
typedef bool (*GrExprLookup)(void* ctx, const wchar_t* name, int len, wchar_t* out, int cap);

/* in, with every {expression} replaced by its value ("{{" writes a brace). False: something was malformed;
   its place shows "?" and err (may be NULL, 64 characters) says what. */
bool gr_expr_eval(const wchar_t* in, GrExprLookup look, void* ctx, wchar_t* out, int cap, wchar_t* err);
/* Does the text hold an expression at all (a "{" that isn't doubled)? */
bool gr_expr_has(const wchar_t* s);

#endif
