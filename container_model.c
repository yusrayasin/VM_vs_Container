#include "container_model.h"

#include <stdio.h>
#include <string.h>

static const char *const CTR_STATES[] = {
    "PULLED", "CREATED", "STARTING", "RUNNING", "STOPPED", "REMOVED"
};

const char *ctr_state_name(ctr_state_t s) { return CTR_STATES[s]; }

void ctr_reset(ctr_table_t *t)
{
    memset(t, 0, sizeof *t);
    t->next_id = 1;
}

ctr_t *ctr_find(ctr_table_t *t, int id)
{
    for (int i = 0; i < MAX_INST; i++)
        if (id > 0 && t->ctr[i].id == id)
            return &t->ctr[i];
    return NULL;
}

static void ctr_move(ctr_t *c, evlog_t *l, ctr_state_t to)
{
    evlog_push(l, "ctr", c->id, CTR_STATES[c->state], CTR_STATES[to]);
    c->state = to;
}

const char *ctr_pull(ctr_table_t *t, evlog_t *l, const char *image, int *id_out)
{
    ctr_t *c = NULL;
    for (int i = 0; i < MAX_INST && !c; i++)
        if (t->ctr[i].id == 0)
            c = &t->ctr[i];
    for (int i = 0; i < MAX_INST && !c; i++)
        if (t->ctr[i].state == CTR_REMOVED)
            c = &t->ctr[i];
    if (!c)
        return "container table full";

    memset(c, 0, sizeof *c);
    c->id = t->next_id++;
    snprintf(c->name, sizeof c->name, "%.31s", image ? image : "alpine");
    c->vcpus = 1;
    c->ram_mb = 256;              /* a cgroup LIMIT, not a reservation */
    c->disk_mb = 80;              /* image layers, shared between containers */
    c->state = CTR_PULLED;
    evlog_push(l, "ctr", c->id, "-", "PULLED");
    if (id_out)
        *id_out = c->id;
    return NULL;
}

const char *ctr_apply(ctr_table_t *t, evlog_t *l, int id, const char *action)
{
    ctr_t *c = ctr_find(t, id);
    if (!c)
        return "no such container";
    ctr_state_t s = c->state;

    if (!strcmp(action, "create")) {
        if (s != CTR_PULLED)
            return "illegal transition: create needs PULLED";
        /* Namespaces give the process its own view of PIDs, mounts and the
         * network. The IDs imitate the inode numbers seen in /proc/<pid>/ns. */
        snprintf(c->pid_ns, sizeof c->pid_ns, "sim:pid:%lld", 4026540000LL + c->id * 3);
        snprintf(c->mnt_ns, sizeof c->mnt_ns, "sim:mnt:%lld", 4026540001LL + c->id * 3);
        snprintf(c->net_ns, sizeof c->net_ns, "sim:net:%lld", 4026540002LL + c->id * 3);
        /* cgroups limit and account CPU and memory for the group. */
        snprintf(c->cgroup_path, sizeof c->cgroup_path, "/system.slice/ctr-%d", c->id);
        ctr_move(c, l, CTR_CREATED);
    } else if (!strcmp(action, "start")) {
        if (s != CTR_CREATED && s != CTR_STOPPED)
            return "illegal transition: start needs CREATED or STOPPED";
        ctr_move(c, l, CTR_STARTING);
        /* No kernel to boot: just set up isolation and exec the process. */
        c->boot_ms = 40.0 + c->ram_mb / 64.0;
        c->rss_kb = 5120;         /* only the application's own pages */
        ctr_move(c, l, CTR_RUNNING);
    } else if (!strcmp(action, "stop")) {
        if (s != CTR_RUNNING)
            return "illegal transition: stop needs RUNNING";
        c->rss_kb = 0;
        ctr_move(c, l, CTR_STOPPED);
    } else if (!strcmp(action, "remove")) {
        if (s != CTR_PULLED && s != CTR_CREATED && s != CTR_STOPPED)
            return "illegal transition: remove needs PULLED, CREATED or STOPPED";
        ctr_move(c, l, CTR_REMOVED);
    } else {
        return "unknown container action";
    }
    return NULL;
}

void ctr_json(json_t *j, const char *key, const ctr_t *c)
{
    j_open(j, key, '{');
    j_int(j, "id", c->id);
    j_str(j, "name", c->name);
    j_int(j, "vcpus", c->vcpus);
    j_int(j, "ram_mb", c->ram_mb);
    j_int(j, "disk_mb", c->disk_mb);
    j_str(j, "state", CTR_STATES[c->state]);
    j_dbl(j, "boot_ms", c->boot_ms);
    j_str(j, "pid_ns", c->pid_ns);
    j_str(j, "mnt_ns", c->mnt_ns);
    j_str(j, "net_ns", c->net_ns);
    j_str(j, "cgroup_path", c->cgroup_path);
    j_int(j, "rss_kb", c->rss_kb);
    j_str(j, "source", "simulated");
    j_close(j, '}');
}
