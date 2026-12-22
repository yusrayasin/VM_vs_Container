#ifndef LINUX_INSPECTOR_H
#define LINUX_INSPECTOR_H

#include "json_out.h"

#define NS_COUNT 7

typedef struct {
    int pid;
    long rss_kb;                 /* -1 if not reported (kernel threads) */
    int threads;
    char ns[NS_COUNT][48];       /* "" if unreadable */
    int ns_readable;             /* how many links could be read */
    char cgroup[256];
} proc_info_t;

typedef struct {
    int docker, kvm, in_container, wsl;
} caps_t;

extern const char *const NS_NAMES[NS_COUNT];

int inspect_pid(int pid, proc_info_t *out);   /* -1 if the PID does not exist */
int inspect_process_count(void);
void inspect_caps(caps_t *out);
void inspect_json(json_t *j, const char *key, const proc_info_t *p);

#endif
