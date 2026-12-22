#include "json_out.h"

#include <stdio.h>
#include <string.h>

static void put(json_t *j, const char *s, size_t n)
{
    if (j->overflow || j->len + n + 1 > j->cap) {
        j->overflow = 1;
        return;
    }
    memcpy(j->buf + j->len, s, n);
    j->len += n;
    j->buf[j->len] = '\0';
}

static void puts_raw(json_t *j, const char *s) { put(j, s, strlen(s)); }

/* Quote and escape a string as required by RFC 8259. */
static void put_string(json_t *j, const char *s)
{
    put(j, "\"", 1);
    for (const unsigned char *p = (const unsigned char *)s; *p; p++) {
        char esc[8];
        switch (*p) {
        case '"':  put(j, "\\\"", 2); break;
        case '\\': put(j, "\\\\", 2); break;
        case '\n': put(j, "\\n", 2); break;
        case '\r': put(j, "\\r", 2); break;
        case '\t': put(j, "\\t", 2); break;
        default:
            if (*p < 0x20) {
                snprintf(esc, sizeof esc, "\\u%04x", (unsigned)*p);
                puts_raw(j, esc);
            } else {
                put(j, (const char *)p, 1);
            }
        }
    }
    put(j, "\"", 1);
}

/* Emit the separating comma (unless first in a container) and the key. */
static void prefix(json_t *j, const char *key)
{
    if (j->len > 0) {
        char last = j->buf[j->len - 1];
        if (last != '{' && last != '[' && last != ':')
            put(j, ",", 1);
    }
    if (key) {
        put_string(j, key);
        put(j, ":", 1);
    }
}

void j_init(json_t *j, char *buf, size_t cap)
{
    j->buf = buf;
    j->cap = cap;
    j->len = 0;
    j->overflow = 0;
    if (cap)
        buf[0] = '\0';
}

void j_open(json_t *j, const char *key, char bracket)
{
    prefix(j, key);
    put(j, &bracket, 1);
}

void j_close(json_t *j, char bracket) { put(j, &bracket, 1); }

void j_str(json_t *j, const char *key, const char *val)
{
    prefix(j, key);
    put_string(j, val);
}

void j_int(json_t *j, const char *key, long long val)
{
    char tmp[32];
    snprintf(tmp, sizeof tmp, "%lld", val);
    prefix(j, key);
    puts_raw(j, tmp);
}

void j_dbl(json_t *j, const char *key, double val)
{
    char tmp[64];
    snprintf(tmp, sizeof tmp, "%.3f", val);
    prefix(j, key);
    puts_raw(j, tmp);
}

void j_bool(json_t *j, const char *key, int val)
{
    prefix(j, key);
    puts_raw(j, val ? "true" : "false");
}

void j_null(json_t *j, const char *key)
{
    prefix(j, key);
    puts_raw(j, "null");
}
