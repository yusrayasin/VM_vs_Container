#ifndef CONTAINER_MODEL_H
#define CONTAINER_MODEL_H

#include "vm_model.h"

/* ---- Simulated container: ordinary processes on the HOST kernel, isolated by
 * namespaces (what they can see) and cgroups (what they can use). ---- */
typedef enum {
    CTR_PULLED, CTR_CREATED, CTR_STARTING, CTR_RUNNING, CTR_STOPPED, CTR_REMOVED
} ctr_state_t;

typedef struct {
    int id;                    /* 0 = free slot */
    char name[32];
    int vcpus, ram_mb, disk_mb;
    ctr_state_t state;
    double boot_ms;
    char pid_ns[32], mnt_ns[32], net_ns[32];
    char cgroup_path[64];
    long rss_kb;
} ctr_t;

typedef struct {
    ctr_t ctr[MAX_INST];
    int next_id;
} ctr_table_t;

void ctr_reset(ctr_table_t *t);
const char *ctr_state_name(ctr_state_t s);
ctr_t *ctr_find(ctr_table_t *t, int id);
const char *ctr_pull(ctr_table_t *t, evlog_t *l, const char *image, int *id_out);
const char *ctr_apply(ctr_table_t *t, evlog_t *l, int id, const char *action);
void ctr_json(json_t *j, const char *key, const ctr_t *c);

#endif
