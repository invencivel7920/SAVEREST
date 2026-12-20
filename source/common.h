// Utilitarios pequenos compartilhados entre main.c e userbin.c
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdio.h>
#include <string.h>

static inline bool is_hex(const char* s, size_t n)
{
    for (size_t i = 0; i < n; i++) {
        char c = s[i];
        if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F'))) return false;
    }
    return true;
}

static inline void lower(char* s) { for (; *s; s++) if (*s >= 'A' && *s <= 'Z') *s += 32; }

static inline bool join(char* out, size_t n, const char* a, const char* b)
{
    size_t la = strlen(a);
    int r = (la > 0 && a[la - 1] == '/') ? snprintf(out, n, "%s%s", a, b)
                                         : snprintf(out, n, "%s/%s", a, b);
    return r >= 0 && (size_t)r < n;
}

static inline bool is_dot(const char* name)
{
    return name[0] == '.' && (name[1] == 0 || (name[1] == '.' && name[2] == 0));
}
