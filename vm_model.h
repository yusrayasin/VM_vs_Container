#ifndef VM_MODEL_H
#define VM_MODEL_H

#include "json_out.h"

#define MAX_INST 32
#define EVLOG_CAP 64

/* ---- Event log: fixed-size ring buffer, oldest entries are overwritten. ---- */
typedef struct {
    unsigned long seq;
    char kind[4];              /* "vm" or "ctr" */
    int id;
    char from[10], to[10];
} event_t;

typedef struct {
    event_t ev[EVLOG_CAP];
    unsigned long total;       /* events ever pushed */
} evlog_t;

void evlog_reset(evlog_t *l);
void evlog_push(evlog_t *l, const char *kind, int id, const char *from, const char *to);
int evlog_count(const evlog_t *l);
const event_t *evlog_get(const evlog_t *l, int i);   /* i = 0 is the oldest */

/* ---- Simulated VM: a hypervisor runs a full guest kernel on virtual hardware. */
typedef enum {
    VM_CREATED, VM_BOOTING, VM_RUNNING, VM_PAUSED, VM_STOPPED, VM_DESTROYED
} vm_state_t;

typedef struct {
    int id;                    /* 0 = free slot */
    char name[32];
    int vcpus, ram_mb, disk_mb;
    vm_state_t state;
    double boot_ms;
    char pid_ns[32], mnt_ns[32], net_ns[32];
    char cgroup_path[64];
    long rss_kb;
    int snapshots;
} vm_t;

typedef struct {
    vm_t vm[MAX_INST];
    int next_id;
} vm_table_t;

void vm_reset(vm_table_t *t);
const char *vm_state_name(vm_state_t s);
vm_t *vm_find(vm_table_t *t, int id);
/* All operations return NULL on success, or a static error message. */
const char *vm_create(vm_table_t *t, evlog_t *l, const char *name,
                      int vcpus, int ram_mb, int disk_mb, int *id_out);
const char *vm_apply(vm_table_t *t, evlog_t *l, int id, const char *action);
void vm_json(json_t *j, const char *key, const vm_t *v);

#endif
