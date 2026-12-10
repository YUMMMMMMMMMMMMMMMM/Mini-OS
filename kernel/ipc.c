#include "ipc.h"
#include "trace.h"
#include <string.h>

typedef struct {
    int owner;               /* PID, 0 = unused */
    IpcMsg q[MBOX_CAP];
    int head, count;
} Mailbox;

static Mailbox boxes[MAX_PROCS];
static scheduler_t *sched;

void ipc_init(scheduler_t *s) {
    sched = s;
    memset(boxes, 0, sizeof boxes);
}

static Mailbox *find_box(int pid, bool create) {
    Mailbox *unused = NULL;
    for (int i = 0; i < MAX_PROCS; i++) {
        if (boxes[i].owner == pid) return &boxes[i];
        if (!unused && boxes[i].owner == 0) unused = &boxes[i];
    }
    if (create && unused) {
        unused->owner = pid;
        unused->head = unused->count = 0;
        return unused;
    }
    return NULL;
}

bool ipc_send(const IpcMsg *msg) {
    if (!msg) return false;
    bool kern = (msg->dst == TASK_KERNEL);
    const pcb_t *p = kern ? NULL : sched_get_pcb(sched, msg->dst);
    Mailbox *mb = (kern || (p && p->state != PROC_EXIT)) ? find_box(msg->dst, true) : NULL;
    if (!mb || mb->count >= MBOX_CAP) {
        trace_log("IPC send FAIL %d->%d type=%d", msg->src, msg->dst, msg->type);
        return false;
    }
    mb->q[(mb->head + mb->count) % MBOX_CAP] = *msg;
    mb->count++;
    sched_set_mailbox_depth(sched, msg->dst, mb->count);
    /* reply lines are not traced: they would flood the buffer */
    if (msg->type != MSG_MM_REPLY_LINE)
        trace_log("IPC send %d->%d type=%d", msg->src, msg->dst, msg->type);
    if (p && p->state == PROC_BLOCKED && strcmp(p->wait_reason, "IPC_RECV") == 0)
        sched_set_ready(sched, msg->dst);
    return true;
}

bool ipc_recv(int pid, IpcMsg *out) {
    Mailbox *mb = ((pid > 0 || pid == TASK_KERNEL) && out) ? find_box(pid, false) : NULL;
    if (!mb || mb->count == 0) return false;
    *out = mb->q[mb->head];
    mb->head = (mb->head + 1) % MBOX_CAP;
    mb->count--;
    sched_set_mailbox_depth(sched, pid, mb->count);
    return true;
}

void ipc_wait(int pid) {
    Mailbox *mb = find_box(pid, false);
    if (!mb || mb->count == 0) sched_set_blocked(sched, pid, "IPC_RECV");
}

void ipc_cleanup(int pid) {
    Mailbox *mb = (pid > 0) ? find_box(pid, false) : NULL;
    if (mb) mb->owner = mb->head = mb->count = 0;
}
