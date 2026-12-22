#include "linux_inspector.h"

#include <ctype.h>
#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

const char *const NS_NAMES[NS_COUNT] = {
    "cgroup", "ipc", "mnt", "net", "pid", "user", "uts"
};

/* Read a small text file (/proc files report size 0, so just read). */
static int slurp(const char *path, char *buf, size_t cap)
{
    FILE *f = fopen(path, "r");
    if (!f)
        return -1;
    size_t n = fread(buf, 1, cap - 1, f);
    buf[n] = '\0';
    fclose(f);
    return 0;
}

/* /proc is a virtual filesystem: the kernel generates these on each read. */
int inspect_pid(int pid, proc_info_t *p)
{
    char path[64], line[256];
    if (pid <= 0)
        return -1;
    memset(p, 0, sizeof *p);
    p->pid = pid;
    p->rss_kb = -1;

    snprintf(path, sizeof path, "/proc/%d/status", pid);
    FILE *f = fopen(path, "r");
    if (!f)
        return -1;
    while (fgets(line, sizeof line, f)) {
        /* VmRSS = physical memory the process is using right now. */
        if (!strncmp(line, "VmRSS:", 6))
            p->rss_kb = strtol(line + 6, NULL, 10);
        else if (!strncmp(line, "Threads:", 8))
            p->threads = (int)strtol(line + 8, NULL, 10);
    }
    fclose(f);

    /* Each /proc/<pid>/ns/X is a symlink like "pid:[4026531836]". Two
     * processes with the same inode number share that namespace. Reading
     * another user's links needs ptrace permission. */
    for (int i = 0; i < NS_COUNT; i++) {
        snprintf(path, sizeof path, "/proc/%d/ns/%s", pid, NS_NAMES[i]);
        ssize_t n = readlink(path, p->ns[i], sizeof p->ns[i] - 1);
        if (n > 0) {
            p->ns[i][n] = '\0';
            p->ns_readable++;
        } else {
            p->ns[i][0] = '\0';
        }
    }

    /* /proc/<pid>/cgroup: the resource-control group(s) of the process. */
    snprintf(path, sizeof path, "/proc/%d/cgroup", pid);
    if (slurp(path, p->cgroup, sizeof p->cgroup) != 0)
        p->cgroup[0] = '\0';
    size_t len = strlen(p->cgroup);
    while (len && p->cgroup[len - 1] == '\n')
        p->cgroup[--len] = '\0';
    return 0;
}

int inspect_process_count(void)
{
    DIR *d = opendir("/proc");
    if (!d)
        return -1;
    int n = 0;
    struct dirent *e;
    while ((e = readdir(d)) != NULL)
        if (isdigit((unsigned char)e->d_name[0]))
            n++;
    closedir(d);
    return n;
}

static int in_path(const char *name)
{
    const char *p = getenv("PATH");
    char full[512];
    while (p && *p) {
        size_t n = strcspn(p, ":");
        int len = snprintf(full, sizeof full, "%.*s/%s", (int)n, p, name);
        if (len > 0 && (size_t)len < sizeof full && access(full, X_OK) == 0)
            return 1;
        p += n + (p[n] == ':');
    }
    return 0;
}

void inspect_caps(caps_t *c)
{
    char buf[2048];
    struct stat st;
    memset(c, 0, sizeof *c);
    c->docker = in_path("docker");
    /* /dev/kvm = the kernel's hardware virtualisation (hypervisor) interface.
     * It exists only if the CPU supports VT-x/AMD-V and KVM is loaded. */
    c->kvm = stat("/dev/kvm", &st) == 0;
    /* Heuristics only: on cgroup v2, /proc/1/cgroup may show just "0::/". */
    c->in_container = stat("/.dockerenv", &st) == 0;
    if (slurp("/proc/1/cgroup", buf, sizeof buf) == 0 &&
        (strstr(buf, "docker") || strstr(buf, "kubepods") ||
         strstr(buf, "containerd") || strstr(buf, "lxc")))
        c->in_container = 1;
    /* WSL2 itself is a lightweight VM with a Microsoft-built kernel. */
    if (slurp("/proc/version", buf, sizeof buf) == 0)
        c->wsl = strstr(buf, "microsoft") || strstr(buf, "Microsoft");
}

void inspect_json(json_t *j, const char *key, const proc_info_t *p)
{
    j_open(j, key, '{');
    j_int(j, "pid", p->pid);
    if (p->rss_kb >= 0)
        j_int(j, "rss_kb", p->rss_kb);
    else
        j_null(j, "rss_kb");
    j_int(j, "threads", p->threads);
    j_int(j, "namespace_count", p->ns_readable);
    j_open(j, "namespaces", '{');
    for (int i = 0; i < NS_COUNT; i++) {
        if (p->ns[i][0])
            j_str(j, NS_NAMES[i], p->ns[i]);
        else
            j_null(j, NS_NAMES[i]);
    }
    j_close(j, '}');
    j_str(j, "cgroup", p->cgroup);
    j_str(j, "source", "measured");
    j_close(j, '}');
}
