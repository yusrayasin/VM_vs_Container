#include "vm_model.h"

#include <stdio.h>
#include <string.h>

/* ---------------- ring buffer ---------------- */
void evlog_reset(evlog_t *l) { memset(l, 0, sizeof *l); }

void evlog_push(evlog_t *l, const char *kind, int id, const char *from, const char *to)
{
    event_t *e = &l->ev[l->total % EVLOG_CAP];
    e->seq = ++l->total;
    e->id = id;
    snprintf(e->kind, sizeof e->kind, "%.3s", kind);
    snprintf(e->from, sizeof e->from, "%.9s", from);
    snprintf(e->to, sizeof e->to, "%.9s", to);
}

int evlog_count(const evlog_t *l)
{
    return l->total < EVLOG_CAP ? (int)l->total : EVLOG_CAP;
}

const event_t *evlog_get(const evlog_t *l, int i)
{
    if (i < 0 || i >= evlog_count(l))
        return NULL;
    unsigned long first = l->total - (unsigned long)evlog_count(l);
    return &l->ev[(first + (unsigned long)i) % EVLOG_CAP];
}

/* ---------------- VM state machine ---------------- */
static const char *const VM_STATES[] = {
    "CREATED", "BOOTING", "RUNNING", "PAUSED", "STOPPED", "DESTROYED"
};

const char *vm_state_name(vm_state_t s) { return VM_STATES[s]; }

void vm_reset(vm_table_t *t)
{
    memset(t, 0, sizeof *t);
    t->next_id = 1;
}

vm_t *vm_find(vm_table_t *t, int id)
{
    for (int i = 0; i < MAX_INST; i++)
        if (id > 0 && t->vm[i].id == id)
            return &t->vm[i];
    return NULL;
}

static void vm_move(vm_t *v, evlog_t *l, vm_state_t to)
{
    evlog_push(l, "vm", v->id, VM_STATES[v->state], VM_STATES[to]);
    v->state = to;
}

const char *vm_create(vm_table_t *t, evlog_t *l, const char *name,
                      int vcpus, int ram_mb, int disk_mb, int *id_out)
{
    if (vcpus < 1 || vcpus > 64 || ram_mb < 64 || ram_mb > 1048576 ||
        disk_mb < 100 || disk_mb > 10485760)
        return "invalid vm size (vcpus 1-64, ram 64-1048576 MB, disk 100-10485760 MB)";

    vm_t *v = NULL;
    for (int i = 0; i < MAX_INST && !v; i++)     /* free slot first */
        if (t->vm[i].id == 0)
            v = &t->vm[i];
    for (int i = 0; i < MAX_INST && !v; i++)     /* else recycle a destroyed one */
        if (t->vm[i].state == VM_DESTROYED)
            v = &t->vm[i];
    if (!v)
        return "vm table full";

    memset(v, 0, sizeof *v);
    v->id = t->next_id++;
    if (name)
        snprintf(v->name, sizeof v->name, "%.31s", name);
    else
        snprintf(v->name, sizeof v->name, "vm%d", v->id);
    v->vcpus = vcpus;
    v->ram_mb = ram_mb;
    v->disk_mb = disk_mb;
    v->state = VM_CREATED;
    /* A VM's namespaces belong to its own GUEST kernel, not to the host. */
    snprintf(v->pid_ns, sizeof v->pid_ns, "guest%d:pid", v->id);
    snprintf(v->mnt_ns, sizeof v->mnt_ns, "guest%d:mnt", v->id);
    snprintf(v->net_ns, sizeof v->net_ns, "guest%d:net", v->id);
    /* On the host, the whole VM is one hypervisor process in one cgroup. */
    snprintf(v->cgroup_path, sizeof v->cgroup_path, "/machine.slice/vm-%d", v->id);
    evlog_push(l, "vm", v->id, "-", "CREATED");
    if (id_out)
        *id_out = v->id;
    return NULL;
}

const char *vm_apply(vm_table_t *t, evlog_t *l, int id, const char *action)
{
    vm_t *v = vm_find(t, id);
    if (!v)
        return "no such vm";
    vm_state_t s = v->state;

    if (!strcmp(action, "boot")) {
        if (s != VM_CREATED && s != VM_STOPPED)
            return "illegal transition: boot needs CREATED or STOPPED";
        vm_move(v, l, VM_BOOTING);
        /* Model: firmware + guest kernel + init, plus memory/disk setup. */
        v->boot_ms = 1800.0 + v->ram_mb / 4.0 + v->disk_mb / 100.0;
        /* Guest RAM plus about 50 MB of hypervisor overhead. */
        v->rss_kb = (long)v->ram_mb * 1024 + 51200;
        vm_move(v, l, VM_RUNNING);
    } else if (!strcmp(action, "pause")) {
        if (s != VM_RUNNING)
            return "illegal transition: pause needs RUNNING";
        vm_move(v, l, VM_PAUSED);       /* hypervisor stops scheduling vCPUs */
    } else if (!strcmp(action, "resume")) {
        if (s != VM_PAUSED)
            return "illegal transition: resume needs PAUSED";
        vm_move(v, l, VM_RUNNING);
    } else if (!strcmp(action, "snapshot")) {
        /* RUNNING: live snapshot. PAUSED: save state to disk and power off. */
        if (s != VM_RUNNING && s != VM_PAUSED)
            return "illegal transition: snapshot needs RUNNING or PAUSED";
        v->snapshots++;
        if (s == VM_PAUSED) {
            v->rss_kb = 0;
            vm_move(v, l, VM_STOPPED);
        } else {
            evlog_push(l, "vm", v->id, "RUNNING", "RUNNING");
        }
    } else if (!strcmp(action, "destroy")) {
        if (s == VM_DESTROYED)
            return "illegal transition: already DESTROYED";
        v->rss_kb = 0;
        vm_move(v, l, VM_DESTROYED);
    } else {
        return "unknown vm action";
    }
    return NULL;
}

void vm_json(json_t *j, const char *key, const vm_t *v)
{
    j_open(j, key, '{');
    j_int(j, "id", v->id);
    j_str(j, "name", v->name);
    j_int(j, "vcpus", v->vcpus);
    j_int(j, "ram_mb", v->ram_mb);
    j_int(j, "disk_mb", v->disk_mb);
    j_str(j, "state", VM_STATES[v->state]);
    j_dbl(j, "boot_ms", v->boot_ms);
    j_str(j, "pid_ns", v->pid_ns);
    j_str(j, "mnt_ns", v->mnt_ns);
    j_str(j, "net_ns", v->net_ns);
    j_str(j, "cgroup_path", v->cgroup_path);
    j_int(j, "rss_kb", v->rss_kb);
    j_int(j, "snapshots", v->snapshots);
    j_str(j, "source", "simulated");
    j_close(j, '}');
}
