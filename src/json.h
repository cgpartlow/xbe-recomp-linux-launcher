/* Just enough JSON to read GitHub's release lists: a value is a pointer into the text. */
#pragma once
#include <stdbool.h>
#include <stddef.h>
const char *js_get(const char *obj, const char *key);   /* the member's value, or NULL */
const char *js_first(const char *arr);                  /* the first element, or NULL */
const char *js_next(const char *elem);                  /* the one after it, or NULL */
bool js_str(const char *v, char *out, size_t cap);      /* a string (unescaped); false for anything else */
bool js_true(const char *v);
double js_num(const char *v);
