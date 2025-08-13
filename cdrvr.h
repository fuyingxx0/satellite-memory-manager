// cdrvr.h
#ifndef CDRVR_H
#define CDRVR_H
#include <linux/module.h>
#include <linux/init.h>
#include <linux/fs.h>
#include <linux/cdev.h>
#include <linux/uaccess.h>	// copy_to_user, copy_from_user
#include <linux/mutex.h>
#include <linux/spinlock.h>
#include <linux/wait.h>
#include <linux/errno.h>
#include <linux/sched/signal.h>
#include <linux/types.h>
#include <linux/poll.h>
#include <linux/capability.h>
#include "cdrvr_uapi.h"

#define DEV_NAME "cdrvr"
#define BUF_LEN 20
#define DEV_COUNT 3         // 0 for reader, >=1 for writers

struct myshared {
    char buf[BUF_LEN][BLK_LEN];
    u32 rh;                 // read head
    u32 wrh;                // write reservation head
    u32 wch;                // write commitment head

    spinlock_t hl;          // protection of heads
    wait_queue_head_t wq;   // waiting queue for both read/write blocked processes
};

struct mydev {
    struct cdev cdev;
};

extern dev_t dev_num;
extern struct myshared shared;
extern struct mydev dev[DEV_COUNT];

ssize_t cdrvr_read(struct file *file, char __user *buf, size_t count, loff_t *ppos);
ssize_t cdrvr_write(struct file *file, const char __user *buf, size_t count, loff_t *ppos);
long cdrvr_ioctl(struct file *file, unsigned int cmd, unsigned long arg);

#endif
