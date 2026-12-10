#ifndef KERNEL_IPC_H
#define KERNEL_IPC_H
#include "pcb.h"

/* Must stay identical to section 3 of mm_module.c */
#define TASK_KERNEL  (-1)
#define MSG_SYS      100   /* shell -> kernel, command in text */
#define TASK_SHELL   1
#define TASK_MM      2
#define IPC_TEXT_LEN 160
#define MBOX_CAP     256

typedef enum {
    MSG_NONE = 0, MSG_MM_ALLOC, MSG_MM_FREE, MSG_MM_COMPACT, MSG_MM_MAP,
    MSG_MM_STATS, MSG_MM_SETMODE, MSG_MM_SETALGO, MSG_MM_RESET, MSG_MM_DEMO,
    MSG_MM_TOPLINE, MSG_MM_REPLY_LINE, MSG_MM_REPLY_DONE
} MsgType;

typedef struct {
    int type, src, dst, tick, status;
    int arg[3];
    char text[IPC_TEXT_LEN];
} IpcMsg;

void ipc_init(scheduler_t *s);
bool ipc_send(const IpcMsg *msg);
bool ipc_recv(int pid, IpcMsg *out);
void ipc_wait(int pid);      /* block pid if its mailbox is empty */
void ipc_cleanup(int pid);   /* drop a killed process's mailbox */
#endif
