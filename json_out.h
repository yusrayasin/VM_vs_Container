#ifndef JSON_OUT_H
#define JSON_OUT_H

#include <stddef.h>

/* Tiny JSON writer into a fixed buffer. overflow is set if it ever fills up. */
typedef struct {
    char *buf;
    size_t cap, len;
    int overflow;
} json_t;

void j_init(json_t *j, char *buf, size_t cap);
/* key is NULL for the root value and for array elements. */
void j_open(json_t *j, const char *key, char bracket);
void j_close(json_t *j, char bracket);
void j_str(json_t *j, const char *key, const char *val);
void j_int(json_t *j, const char *key, long long val);
void j_dbl(json_t *j, const char *key, double val);
void j_bool(json_t *j, const char *key, int val);
void j_null(json_t *j, const char *key);

/* Command dispatcher (defined in main.c): handles one line, writes one JSON
 * object into out. Returns 1 if the line was "quit", otherwise 0. */
int vmvc_handle(const char *line, char *out, size_t cap);

#endif
