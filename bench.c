#include "bench.h"

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

static int cmp_double(const void *a, const void *b)
{
    double x = *(const double *)a, y = *(const double *)b;
    return (x > y) - (x < y);
}

int bench_compute(double *s, int n, bench_stats_t *out)
{
    if (!s || n <= 0)
        return -1;
    qsort(s, (size_t)n, sizeof *s, cmp_double);
    out->reps = n;
    out->min_ms = s[0];
    out->max_ms = s[n - 1];
    out->median_ms = n % 2 ? s[n / 2] : (s[n / 2 - 1] + s[n / 2]) / 2.0;
    return 0;
}

/* Time one fork + exec + exit + wait cycle in milliseconds; -1 on failure. */
static double time_once(char *const argv[])
{
    struct timespec a, b;
    fflush(NULL);                       /* don't duplicate buffered output */
    clock_gettime(CLOCK_MONOTONIC, &a); /* unaffected by wall-clock changes */
    pid_t pid = fork();
    if (pid < 0)
        return -1;
    if (pid == 0) {
        /* stdout is our JSON pipe, so the child must not write into it. */
        int nul = open("/dev/null", O_RDWR);
        if (nul >= 0) {
            dup2(nul, 0);
            dup2(nul, 1);
            dup2(nul, 2);
        }
        execvp(argv[0], argv);
        _exit(127);
    }
    int st;
    while (waitpid(pid, &st, 0) < 0)
        if (errno != EINTR)
            return -1;
    clock_gettime(CLOCK_MONOTONIC, &b);
    if (!WIFEXITED(st) || WEXITSTATUS(st) != 0)
        return -1;
    return (double)(b.tv_sec - a.tv_sec) * 1e3 + (double)(b.tv_nsec - a.tv_nsec) / 1e6;
}

static int run(char *const argv[], int reps, bench_stats_t *out)
{
    double s[BENCH_MAX_REPS];
    if (reps < 1 || reps > BENCH_MAX_REPS)
        return -1;
    for (int i = 0; i < reps; i++) {
        s[i] = time_once(argv);
        if (s[i] < 0)
            return -1;
    }
    return bench_compute(s, reps, out);
}

int bench_forkexec(int reps, bench_stats_t *out)
{
    char *argv[] = { "true", NULL };
    return run(argv, reps, out);
}

int bench_unshare(int reps, bench_stats_t *out)
{
    /* New user, PID, mount, network, IPC and UTS namespaces, the same kernel
     * features a container runtime uses. -r maps us to root inside the user
     * namespace. -f forks so that "true" really runs inside the new PID
     * namespace (unshare itself stays in the old one). */
    char *argv[] = { "unshare", "-Ur", "-p", "-f", "-m", "-n", "-i", "-u",
                     "true", NULL };
    return run(argv, reps, out);
}

void bench_json(json_t *j, const char *key, const bench_stats_t *s)
{
    j_open(j, key, '{');
    j_int(j, "reps", s->reps);
    j_dbl(j, "min_ms", s->min_ms);
    j_dbl(j, "median_ms", s->median_ms);
    j_dbl(j, "max_ms", s->max_ms);
    j_str(j, "source", "measured");
    j_close(j, '}');
}
