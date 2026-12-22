/* vmvc engine: one text command per line in, one JSON object per line out. */
#include "bench.h"
#include "container_model.h"
#include "linux_inspector.h"
#include "vm_model.h"

#include <errno.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define OUT_CAP (128 * 1024)
#define LINE_CAP 512
#define MAX_ARGS 8

static struct {
    int ready;
    vm_table_t vms;
    ctr_table_t ctrs;
    evlog_t log;
    bench_stats_t base, unsh;
    int has_base, has_unsh;
} S;

static void engine_reset(void)
{
    vm_reset(&S.vms);
    ctr_reset(&S.ctrs);
    evlog_reset(&S.log);
    S.has_base = S.has_unsh = 0;
    S.ready = 1;
}

static int parse_int(const char *s, int *out)
{
    char *end;
    if (!s || !*s)
        return -1;
    errno = 0;
    long v = strtol(s, &end, 10);
    if (errno || *end || v < INT_MIN || v > INT_MAX)
        return -1;
    *out = (int)v;
    return 0;
}

static void begin(json_t *j, const char *cmd)
{
    j_open(j, NULL, '{');
    j_bool(j, "ok", 1);
    j_str(j, "cmd", cmd);
}

/* Errors discard anything already written for this reply. */
static void fail(json_t *j, const char *msg)
{
    j_init(j, j->buf, j->cap);
    j_open(j, NULL, '{');
    j_bool(j, "ok", 0);
    j_str(j, "error", msg);
    j_close(j, '}');
}

/* ---------------- shared report sections ---------------- */
static void metric_row(json_t *j, const char *name, double boot_ms, long rss_kb,
                       int procs, int ns, const char *source)
{
    j_open(j, NULL, '{');
    j_str(j, "name", name);
    if (boot_ms >= 0) j_dbl(j, "boot_ms", boot_ms); else j_null(j, "boot_ms");
    if (rss_kb >= 0) j_int(j, "rss_kb", rss_kb); else j_null(j, "rss_kb");
    if (procs >= 0) j_int(j, "process_count", procs); else j_null(j, "process_count");
    if (ns >= 0) j_int(j, "namespace_count", ns); else j_null(j, "namespace_count");
    j_str(j, "source", source);
    j_close(j, '}');
}

static void put_metrics(json_t *j)
{
    proc_info_t self;
    int have = inspect_pid((int)getpid(), &self) == 0;
    double vm_boot = -1, ctr_boot = -1;
    long vm_rss = 0, ctr_rss = 0;
    int vm_run = 0, ctr_run = 0;

    for (int i = 0; i < MAX_INST; i++) {
        const vm_t *v = &S.vms.vm[i];
        if (v->id && (v->state == VM_RUNNING || v->state == VM_PAUSED)) {
            vm_run++;
            vm_rss += v->rss_kb;
            vm_boot = v->boot_ms;
        }
        const ctr_t *c = &S.ctrs.ctr[i];
        if (c->id && c->state == CTR_RUNNING) {
            ctr_run++;
            ctr_rss += c->rss_kb;
            ctr_boot = c->boot_ms;
        }
    }
    j_open(j, "metrics", '[');
    metric_row(j, "Host process (fork+exec)", S.has_base ? S.base.median_ms : -1,
               have ? self.rss_kb : -1, inspect_process_count(),
               have ? self.ns_readable : -1, "measured");
    metric_row(j, "unshare container-like run", S.has_unsh ? S.unsh.median_ms : -1,
               -1, -1, S.has_unsh ? 6 : -1, S.has_unsh ? "measured" : "capability");
    /* A VM adds no host namespaces: its isolation comes from the hypervisor. */
    metric_row(j, "Virtual machines (model)", vm_boot, vm_rss, vm_run, 0, "simulated");
    metric_row(j, "Containers (model)", ctr_boot, ctr_rss, ctr_run,
               ctr_run ? 3 : 0, "simulated");
    j_close(j, ']');
}

static void put_isolation(json_t *j)
{
    static const char *const rows[][3] = {
        { "Kernel shared with host?", "No, own guest kernel", "Yes, host kernel" },
        { "Host PIDs visible?", "No", "No (PID namespace)" },
        { "Network isolated?", "Yes, virtual NIC", "Yes (net namespace)" },
        { "Filesystem isolated?", "Yes, virtual disk", "Yes (mount namespace)" },
        { "User namespace?", "Not needed, own users", "Optional, often off" },
    };
    j_open(j, "isolation", '[');
    for (size_t i = 0; i < sizeof rows / sizeof rows[0]; i++) {
        j_open(j, NULL, '{');
        j_str(j, "property", rows[i][0]);
        j_str(j, "vm", rows[i][1]);
        j_str(j, "container", rows[i][2]);
        j_str(j, "source", "simulated");
        j_close(j, '}');
    }
    j_close(j, ']');
}

static void put_state(json_t *j)
{
    j_open(j, "vms", '[');
    for (int i = 0; i < MAX_INST; i++)
        if (S.vms.vm[i].id)
            vm_json(j, NULL, &S.vms.vm[i]);
    j_close(j, ']');
    j_open(j, "containers", '[');
    for (int i = 0; i < MAX_INST; i++)
        if (S.ctrs.ctr[i].id)
            ctr_json(j, NULL, &S.ctrs.ctr[i]);
    j_close(j, ']');
    j_open(j, "events", '[');
    for (int i = 0; i < evlog_count(&S.log); i++) {
        const event_t *e = evlog_get(&S.log, i);
        j_open(j, NULL, '{');
        j_int(j, "seq", (long long)e->seq);
        j_str(j, "kind", e->kind);
        j_int(j, "id", e->id);
        j_str(j, "from", e->from);
        j_str(j, "to", e->to);
        j_str(j, "source", "simulated");
        j_close(j, '}');
    }
    j_close(j, ']');
    put_metrics(j);
    put_isolation(j);
}

/* ---------------- command handlers ---------------- */
static void do_vm(json_t *j, int argc, char **argv)
{
    const char *action = argv[0] + 3;           /* skip "vm_" */
    const char *err;
    int id = 0;

    if (!strcmp(action, "create")) {
        int size[3] = { 2, 2048, 10240 };       /* vcpus, ram, disk */
        for (int i = 0; i < 3; i++)
            if (argc > i + 2 && parse_int(argv[i + 2], &size[i])) {
                fail(j, "vm_create sizes must be integers");
                return;
            }
        err = vm_create(&S.vms, &S.log, argc > 1 ? argv[1] : NULL,
                        size[0], size[1], size[2], &id);
    } else if (argc < 2 || parse_int(argv[1], &id)) {
        err = "usage: vm_<action> <id>";
    } else {
        err = vm_apply(&S.vms, &S.log, id, action);
    }
    if (err) {
        fail(j, err);
        return;
    }
    begin(j, argv[0]);
    vm_json(j, "vm", vm_find(&S.vms, id));
    j_close(j, '}');
}

static void do_ctr(json_t *j, int argc, char **argv)
{
    const char *action = argv[0] + 4;           /* skip "ctr_" */
    const char *err;
    int id = 0;

    if (!strcmp(action, "pull"))
        err = ctr_pull(&S.ctrs, &S.log, argc > 1 ? argv[1] : NULL, &id);
    else if (argc < 2 || parse_int(argv[1], &id))
        err = "usage: ctr_<action> <id>";
    else
        err = ctr_apply(&S.ctrs, &S.log, id, action);
    if (err) {
        fail(j, err);
        return;
    }
    begin(j, argv[0]);
    ctr_json(j, "container", ctr_find(&S.ctrs, id));
    j_close(j, '}');
}

/* Boot time the model predicts for a default VM and container. */
static void model_boot_times(double *vm_ms, double *ctr_ms)
{
    static vm_table_t v;
    static ctr_table_t c;
    static evlog_t l;
    int vid = 0, cid = 0;
    vm_reset(&v);
    ctr_reset(&c);
    evlog_reset(&l);
    vm_create(&v, &l, NULL, 2, 2048, 10240, &vid);
    vm_apply(&v, &l, vid, "boot");
    ctr_pull(&c, &l, NULL, &cid);
    ctr_apply(&c, &l, cid, "create");
    ctr_apply(&c, &l, cid, "start");
    *vm_ms = vm_find(&v, vid)->boot_ms;
    *ctr_ms = ctr_find(&c, cid)->boot_ms;
}

static void do_bench(json_t *j, int argc, char **argv)
{
    int reps = 20;
    int full = argc > 1 && !strcmp(argv[1], "run");
    if (!full && !(argc > 1 && !strcmp(argv[1], "baseline"))) {
        fail(j, "usage: bench run <reps> | bench baseline [reps]");
        return;
    }
    if ((full && argc < 3) || (argc > 2 && parse_int(argv[2], &reps)) ||
        reps < 1 || reps > BENCH_MAX_REPS) {
        fail(j, "reps must be an integer from 1 to 1000");
        return;
    }
    if (bench_forkexec(reps, &S.base)) {
        S.has_base = 0;
        fail(j, "fork+exec benchmark failed");
        return;
    }
    S.has_base = 1;
    begin(j, full ? "bench run" : "bench baseline");
    bench_json(j, "baseline", &S.base);
    if (full) {
        double vm_ms, ctr_ms;
        S.has_unsh = bench_unshare(reps, &S.unsh) == 0;
        if (S.has_unsh) {
            bench_json(j, "container_like", &S.unsh);
        } else {
            j_open(j, "container_like", '{');
            j_bool(j, "available", 0);
            j_str(j, "reason", "unshare failed (user namespaces restricted?)");
            j_str(j, "source", "capability");
            j_close(j, '}');
        }
        model_boot_times(&vm_ms, &ctr_ms);
        j_open(j, "model", '{');
        j_dbl(j, "vm_boot_ms", vm_ms);
        j_dbl(j, "container_start_ms", ctr_ms);
        j_str(j, "source", "simulated");
        j_close(j, '}');
    }
    j_close(j, '}');
}

static void ns_compare(json_t *j, const char *key, const proc_info_t *a,
                       const proc_info_t *b)
{
    j_open(j, key, '{');
    j_int(j, "pid1", a->pid);
    j_int(j, "pid2", b->pid);
    j_open(j, "namespaces", '[');
    for (int i = 0; i < NS_COUNT; i++) {
        j_open(j, NULL, '{');
        j_str(j, "type", NS_NAMES[i]);
        if (a->ns[i][0]) j_str(j, "a", a->ns[i]); else j_null(j, "a");
        if (b->ns[i][0]) j_str(j, "b", b->ns[i]); else j_null(j, "b");
        if (a->ns[i][0] && b->ns[i][0])
            j_bool(j, "shared", !strcmp(a->ns[i], b->ns[i]));
        else
            j_null(j, "shared");                /* unreadable: unknown */
        j_close(j, '}');
    }
    j_close(j, ']');
    j_str(j, "source", "measured");
    j_close(j, '}');
}

static void do_inspect(json_t *j, int argc, char **argv)
{
    proc_info_t a, b;
    int p1, p2;

    if (argc == 2 && !strcmp(argv[1], "self")) {
        p1 = (int)getpid();
    } else if (argc == 3 && !strcmp(argv[1], "pid")) {
        if (parse_int(argv[2], &p1)) {
            fail(j, "pid must be a positive integer");
            return;
        }
    } else if (argc == 4 && !strcmp(argv[1], "namespaces")) {
        if (parse_int(argv[2], &p1) || parse_int(argv[3], &p2) ||
            inspect_pid(p1, &a) || inspect_pid(p2, &b)) {
            fail(j, "no such process");
            return;
        }
        begin(j, "inspect namespaces");
        ns_compare(j, "comparison", &a, &b);
        j_close(j, '}');
        return;
    } else {
        fail(j, "usage: inspect self | pid <pid> | namespaces <pid1> <pid2>");
        return;
    }
    if (inspect_pid(p1, &a)) {
        fail(j, "no such process");
        return;
    }
    begin(j, "inspect");
    inspect_json(j, "process", &a);
    j_close(j, '}');
}

static void do_detect(json_t *j)
{
    caps_t c;
    inspect_caps(&c);
    S.has_unsh = bench_unshare(1, &S.unsh) == 0;
    begin(j, "detect capabilities");
    j_bool(j, "docker", c.docker);
    j_bool(j, "kvm", c.kvm);
    j_bool(j, "in_container", c.in_container);
    j_bool(j, "wsl", c.wsl);
    j_bool(j, "unshare", S.has_unsh);
    j_str(j, "source", "capability");
    if (S.has_unsh)
        bench_json(j, "container_like", &S.unsh);
    j_close(j, '}');
}

/* ---------------- scenarios ---------------- */
static void step(json_t *j, const char *op, const char *err)
{
    j_open(j, NULL, '{');
    j_str(j, "op", op);
    j_bool(j, "accepted", err == NULL);
    if (err)
        j_str(j, "error", err);
    j_str(j, "source", "simulated");
    j_close(j, '}');
}

static void scenario_cold_boot(json_t *j)
{
    int v = 0, c = 0;
    const char *err = vm_create(&S.vms, &S.log, "race-vm", 2, 2048, 10240, &v);
    if (!err) err = vm_apply(&S.vms, &S.log, v, "boot");
    if (!err) err = ctr_pull(&S.ctrs, &S.log, "race-ctr", &c);
    if (!err) err = ctr_apply(&S.ctrs, &S.log, c, "create");
    if (!err) err = ctr_apply(&S.ctrs, &S.log, c, "start");
    if (err) {
        fail(j, err);
        return;
    }
    double vms = vm_find(&S.vms, v)->boot_ms, cts = ctr_find(&S.ctrs, c)->boot_ms;
    begin(j, "scenario");
    j_str(j, "name", "cold_boot_race");
    j_open(j, "result", '{');
    j_dbl(j, "vm_boot_ms", vms);
    j_dbl(j, "container_start_ms", cts);
    j_str(j, "winner", cts < vms ? "container" : "vm");
    j_dbl(j, "speedup", vms / cts);
    j_str(j, "source", "simulated");
    j_close(j, '}');
    S.has_base = bench_forkexec(10, &S.base) == 0;
    if (S.has_base)
        bench_json(j, "baseline", &S.base);
    j_close(j, '}');
}

static void scenario_density(json_t *j)
{
    const int host_mb = 8192, vm_mb = 512, vm_over_mb = 50, ctr_mb = 5;
    int id = 0, nv = 0, nc = 0;

    vm_reset(&S.vms);                           /* start from an empty host */
    ctr_reset(&S.ctrs);
    evlog_reset(&S.log);
    for (int i = 0; i < 8; i++)
        if (!vm_create(&S.vms, &S.log, NULL, 1, vm_mb, 2048, &id) &&
            !vm_apply(&S.vms, &S.log, id, "boot"))
            nv++;
    for (int i = 0; i < 24; i++)
        if (!ctr_pull(&S.ctrs, &S.log, "nginx", &id) &&
            !ctr_apply(&S.ctrs, &S.log, id, "create") &&
            !ctr_apply(&S.ctrs, &S.log, id, "start"))
            nc++;
    begin(j, "scenario");
    j_str(j, "name", "density");
    j_open(j, "result", '{');
    j_int(j, "host_ram_mb", host_mb);
    j_int(j, "vms_started", nv);
    j_int(j, "containers_started", nc);
    j_int(j, "max_vms", host_mb / (vm_mb + vm_over_mb));
    j_int(j, "max_containers", host_mb / ctr_mb);
    j_str(j, "source", "simulated");
    j_close(j, '}');
    j_close(j, '}');
}

static void scenario_isolation(json_t *j)
{
    proc_info_t self, parent, init;
    if (inspect_pid((int)getpid(), &self) || inspect_pid((int)getppid(), &parent) ||
        inspect_pid(1, &init)) {
        fail(j, "cannot read /proc");
        return;
    }
    begin(j, "scenario");
    j_str(j, "name", "isolation_probe");
    /* Child and parent normally share everything: fork() alone isolates nothing. */
    ns_compare(j, "vs_parent", &self, &parent);
    /* PID 1 links are usually unreadable without root; that is reported as null. */
    ns_compare(j, "vs_init", &self, &init);
    put_isolation(j);
    j_close(j, '}');
}

static void scenario_lifecycle(json_t *j)
{
    static const char *const vm_ops[] = {
        "boot", "pause", "resume", "snapshot", "pause", "snapshot",
        "boot", "destroy", "pause" /* last one is illegal on purpose */
    };
    static const char *const ctr_ops[] = {
        "create", "start", "stop", "start", "stop", "remove",
        "start" /* illegal on purpose */
    };
    int v = 0, c = 0;
    const char *err = vm_create(&S.vms, &S.log, "life-vm", 2, 1024, 8192, &v);
    if (!err)
        err = ctr_pull(&S.ctrs, &S.log, "life-ctr", &c);
    if (err) {
        fail(j, err);
        return;
    }
    begin(j, "scenario");
    j_str(j, "name", "lifecycle_full");
    j_open(j, "steps", '[');
    for (size_t i = 0; i < sizeof vm_ops / sizeof *vm_ops; i++) {
        char label[24];
        snprintf(label, sizeof label, "vm_%s", vm_ops[i]);
        step(j, label, vm_apply(&S.vms, &S.log, v, vm_ops[i]));
    }
    for (size_t i = 0; i < sizeof ctr_ops / sizeof *ctr_ops; i++) {
        char label[24];
        snprintf(label, sizeof label, "ctr_%s", ctr_ops[i]);
        step(j, label, ctr_apply(&S.ctrs, &S.log, c, ctr_ops[i]));
    }
    j_close(j, ']');
    j_close(j, '}');
}

/* ---------------- dispatcher ---------------- */
static int is_one_of(const char *s, const char *list)
{
    char pat[32];
    int n = snprintf(pat, sizeof pat, " %s ", s);
    return n > 0 && (size_t)n < sizeof pat && strstr(list, pat) != NULL;
}

int vmvc_handle(const char *line, char *out, size_t cap)
{
    char copy[LINE_CAP];
    char *argv[MAX_ARGS], *save = NULL;
    int argc = 0, quit = 0;
    json_t j;

    if (!S.ready)
        engine_reset();
    j_init(&j, out, cap);
    if (strlen(line) >= sizeof copy) {
        fail(&j, "command too long");
        return 0;
    }
    strcpy(copy, line);
    for (char *t = strtok_r(copy, " \t\r\n", &save); t && argc < MAX_ARGS;
         t = strtok_r(NULL, " \t\r\n", &save))
        argv[argc++] = t;
    const char *cmd = argc ? argv[0] : "";

    if (is_one_of(cmd, " vm_create vm_boot vm_pause vm_resume vm_snapshot vm_destroy ")) {
        do_vm(&j, argc, argv);
    } else if (is_one_of(cmd, " ctr_pull ctr_create ctr_start ctr_stop ctr_remove ")) {
        do_ctr(&j, argc, argv);
    } else if (!strcmp(cmd, "bench")) {
        do_bench(&j, argc, argv);
    } else if (!strcmp(cmd, "inspect")) {
        do_inspect(&j, argc, argv);
    } else if (!strcmp(cmd, "detect") && argc == 2 && !strcmp(argv[1], "capabilities")) {
        do_detect(&j);
    } else if (!strcmp(cmd, "snapshot") || !strcmp(cmd, "compare")) {
        begin(&j, cmd);
        if (cmd[0] == 's') {
            put_state(&j);
        } else {
            put_metrics(&j);
            put_isolation(&j);
        }
        j_close(&j, '}');
    } else if (!strcmp(cmd, "reset")) {
        engine_reset();
        begin(&j, "reset");
        j_close(&j, '}');
    } else if (!strcmp(cmd, "scenario") && argc == 2) {
        if (!strcmp(argv[1], "cold_boot_race")) scenario_cold_boot(&j);
        else if (!strcmp(argv[1], "density")) scenario_density(&j);
        else if (!strcmp(argv[1], "isolation_probe")) scenario_isolation(&j);
        else if (!strcmp(argv[1], "lifecycle_full")) scenario_lifecycle(&j);
        else fail(&j, "unknown scenario");
    } else if (!strcmp(cmd, "quit")) {
        begin(&j, "quit");
        j_close(&j, '}');
        quit = 1;
    } else {
        fail(&j, "unknown command");
    }
    if (j.overflow)
        fail(&j, "reply too large");
    return quit;
}

#ifndef VMVC_NO_MAIN
int main(int argc, char **argv)
{
    static char out[OUT_CAP];
    char line[LINE_CAP];

    if (argc != 2 || strcmp(argv[1], "--serve")) {
        fprintf(stderr, "usage: %s --serve\n", argv[0]);
        return 2;
    }
    while (fgets(line, sizeof line, stdin)) {
        int quit = 0;
        if (!strchr(line, '\n') && !feof(stdin)) {
            int c;                      /* discard the rest of a long line */
            while ((c = getchar()) != '\n' && c != EOF)
                ;
            snprintf(out, sizeof out, "{\"ok\":false,\"error\":\"command too long\"}");
        } else {
            quit = vmvc_handle(line, out, sizeof out);
        }
        puts(out);
        fflush(stdout);                 /* the web server waits for each line */
        if (quit)
            break;
    }
    return 0;
}
#endif
