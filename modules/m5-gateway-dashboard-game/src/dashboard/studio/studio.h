/* The browser supplies DOM, canvas and WebGL primitives. All strings passed
 * to the DOM host are NUL-terminated UTF-8 and consumed synchronously. */
#ifndef M5_STUDIO_H
#define M5_STUDIO_H
#include "dash_internal.h"
#include "uc_json.h"

#define EXPORT(name) __attribute__((export_name(#name)))
#define IMPORT(name) __attribute__((import_module("env"), import_name(#name)))
IMPORT(ui_text) void ui_text(const char *id, const char *value);
IMPORT(ui_title) void ui_title(const char *id, const char *value);
IMPORT(ui_class) void ui_class(const char *id, const char *name, int on);
IMPORT(ui_hidden) void ui_hidden(const char *id, int hide);
IMPORT(ui_disabled) void ui_disabled(const char *id, int disable);
IMPORT(ui_pressed) void ui_pressed(const char *id, int on);
void studio_plots(int detailed, int fresh);
static inline int equal(const char *a, const char *b)
{
    while (*a && *a == *b) a++, b++;
    return *a == *b;
}
#endif
