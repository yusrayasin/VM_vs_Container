#include "bench.h"
#include "container_model.h"
#include "linux_inspector.h"
#include "vm_model.h"

#include <stdio.h>
#include <string.h>
#include <unistd.h>

static int checks, failures;
#define CHECK(x) do { checks++; if (!(x)) { failures++; \
    printf("  FAIL %s:%d: %s\n", __FILE__, __LINE__, #x); } } while (0)

static char out[128 * 1024];
static const char *cmd(const char *c)
{
    vmvc_handle(c, out, sizeof out);
    return out;
}
static int has(const char *c, const char *needle) { return strstr(cmd(c), needle) != NULL; }

static vm_table_t vms;
static ctr_table_t ctrs;
static evlog_t lg;

static void fresh(void) { vm_reset(&vms); ctr_reset(&ctrs); evlog_reset(&lg); }

static void test_vm_lifecycle(void)
{
    int id;
    fresh();
    CHECK(!vm_create(&vms, &lg, "a", 2, 1024, 4096, &id));
    CHECK(!vm_apply(&vms, &lg, id, "boot"));
    CHECK(!vm_apply(&vms, &lg, id, "pause"));
    CHECK(!vm_apply(&vms, &lg, id, "resume"));
    CHECK(vm_find(&vms, id)->state == VM_RUNNING);
}

static void test_vm_illegal(void)
{
    int id;
    fresh();
    vm_create(&vms, &lg, "a", 2, 1024, 4096, &id);
    CHECK(vm_apply(&vms, &lg, id, "pause") != NULL);
    CHECK(vm_apply(&vms, &lg, id, "resume") != NULL);
    CHECK(vm_find(&vms, id)->state == VM_CREATED);
    CHECK(!vm_apply(&vms, &lg, id, "destroy"));
    CHECK(vm_apply(&vms, &lg, id, "boot") != NULL);
}

static void test_snapshot_stops_paused_vm(void)
{
    int id;
    fresh();
    vm_create(&vms, &lg, "a", 1, 512, 1000, &id);
    vm_apply(&vms, &lg, id, "boot");
    vm_apply(&vms, &lg, id, "pause");
    CHECK(!vm_apply(&vms, &lg, id, "snapshot"));
    CHECK(vm_find(&vms, id)->state == VM_STOPPED);
    CHECK(!vm_apply(&vms, &lg, id, "boot"));
}

static void test_ctr_illegal(void)
{
    int id;
    fresh();
    ctr_pull(&ctrs, &lg, "img", &id);
    CHECK(ctr_apply(&ctrs, &lg, id, "start") != NULL);
    CHECK(!ctr_apply(&ctrs, &lg, id, "create"));
    CHECK(!ctr_apply(&ctrs, &lg, id, "start"));
    CHECK(ctr_apply(&ctrs, &lg, id, "remove") != NULL);
    CHECK(!ctr_apply(&ctrs, &lg, id, "stop"));
    CHECK(!ctr_apply(&ctrs, &lg, id, "remove"));
    CHECK(ctr_apply(&ctrs, &lg, id, "start") != NULL);
}

static void test_ring_bounded(void)
{
    evlog_reset(&lg);
    for (int i = 0; i < 200; i++)
        evlog_push(&lg, "vm", i, "A", "B");
    CHECK(evlog_count(&lg) == EVLOG_CAP);
    CHECK(evlog_get(&lg, 0)->seq == 137);
    CHECK(evlog_get(&lg, EVLOG_CAP - 1)->seq == 200);
    CHECK(evlog_get(&lg, EVLOG_CAP) == NULL);
}

static void test_table_full(void)
{
    fresh();
    for (int i = 0; i < MAX_INST; i++)
        CHECK(!vm_create(&vms, &lg, NULL, 1, 64, 100, NULL));
    CHECK(vm_create(&vms, &lg, NULL, 1, 64, 100, NULL) != NULL);
}

static void test_json_escaping(void)
{
    char buf[128];
    json_t j;
    j_init(&j, buf, sizeof buf);
    j_str(&j, NULL, "a\"b\\c\n\t\x01");
    CHECK(!strcmp(buf, "\"a\\\"b\\\\c\\n\\t\\u0001\""));
}

static void test_json_overflow(void)
{
    char buf[8];
    json_t j;
    j_init(&j, buf, sizeof buf);
    j_str(&j, NULL, "much too long for this");
    CHECK(j.overflow);
    CHECK(strlen(buf) < sizeof buf);
}

static void test_bench_math(void)
{
    double odd[] = { 5, 1, 3 }, even[] = { 4, 1, 3, 2 };
    bench_stats_t s;
    CHECK(!bench_compute(odd, 3, &s));
    CHECK(s.min_ms == 1 && s.median_ms == 3 && s.max_ms == 5);
    CHECK(!bench_compute(even, 4, &s));
    CHECK(s.min_ms == 1 && s.median_ms == 2.5 && s.max_ms == 4);
    CHECK(bench_compute(even, 0, &s) == -1);
}

static void test_bad_reps(void)
{
    bench_stats_t s;
    CHECK(bench_forkexec(0, &s) == -1);
    CHECK(has("bench run 0", "\"ok\":false"));
    CHECK(has("bench run -3", "\"ok\":false"));
    CHECK(has("bench run abc", "\"ok\":false"));
}

static void test_measured_baseline(void)
{
    bench_stats_t s;
    CHECK(!bench_forkexec(3, &s));
    CHECK(s.min_ms > 0 && s.min_ms <= s.median_ms && s.median_ms <= s.max_ms);
}

static void test_inspect(void)
{
    proc_info_t p;
    CHECK(!inspect_pid((int)getpid(), &p));
    CHECK(p.rss_kb > 0);
    CHECK(inspect_pid(99999999, &p) == -1);
    CHECK(inspect_pid(-1, &p) == -1);
    CHECK(has("inspect pid 99999999", "no such process"));
}

static void test_bad_commands(void)
{
    CHECK(has("frobnicate", "unknown command"));
    CHECK(has("", "\"ok\":false"));
    CHECK(has("vm_explode 1", "\"ok\":false"));
    CHECK(has("vm_boot 999", "no such vm"));
    CHECK(has("scenario nope", "unknown scenario"));
    char big[2000];
    memset(big, 'x', sizeof big - 1);
    big[sizeof big - 1] = '\0';
    CHECK(has(big, "too long"));
    CHECK(has("reset", "\"ok\":true"));
}

static void test_sources_and_scenarios(void)
{
    cmd("reset");
    CHECK(has("scenario lifecycle_full", "\"accepted\":false"));
    CHECK(has("scenario density", "\"containers_started\":24"));
    CHECK(has("scenario cold_boot_race", "\"winner\":\"container\""));
    CHECK(has("scenario isolation_probe", "\"source\":\"measured\""));
    CHECK(has("snapshot", "\"source\":\"simulated\""));
    CHECK(has("detect capabilities", "\"source\":\"capability\""));
}

int main(void)
{
    void (*tests[])(void) = {
        test_vm_lifecycle, test_vm_illegal, test_snapshot_stops_paused_vm,
        test_ctr_illegal, test_ring_bounded, test_table_full, test_json_escaping,
        test_json_overflow, test_bench_math, test_bad_reps, test_measured_baseline,
        test_inspect, test_bad_commands, test_sources_and_scenarios
    };
    int n = (int)(sizeof tests / sizeof *tests);
    for (int i = 0; i < n; i++)
        tests[i]();
    printf("C tests: %d functions, %d checks, %d failures\n", n, checks, failures);
    return failures != 0;
}
