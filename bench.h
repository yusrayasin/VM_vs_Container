#ifndef BENCH_H
#define BENCH_H

#include "json_out.h"

#define BENCH_MAX_REPS 1000

typedef struct {
    int reps;
    double min_ms, median_ms, max_ms;
} bench_stats_t;

/* Sorts samples in place. Returns 0, or -1 if n <= 0. */
int bench_compute(double *samples, int n, bench_stats_t *out);
/* Real measurements. Return 0 on success, -1 on bad reps or failure. */
int bench_forkexec(int reps, bench_stats_t *out);
int bench_unshare(int reps, bench_stats_t *out);
void bench_json(json_t *j, const char *key, const bench_stats_t *s);

#endif
