// cdrvr_ioctl.c
#include "cdrvr.h"

long cdrvr_ioctl(struct file *file, unsigned int cmd, unsigned long arg) {
    unsigned long flags;
    u32 i;

    switch (cmd) {
    // print buffer content
    case CDRVR_IOC_PRINT_BUF:
        for (i = 0; i < BUF_LEN; i++)
            pr_info("buf[%02d]: %*ph\n", i, BLK_LEN, shared.buf[i]);
        return 0;

    // clear buffer
    case CDRVR_IOC_CLEAR_BUF:
        // permission check
        if(!capable(CAP_SYS_ADMIN)) return -EPERM;
        spin_lock_irqsave(&shared.hl, flags);
        shared.rh = 0;
        shared.wrh = 0;
        shared.wch = 0;
        for(i = 0; i < BUF_LEN; i++) shared.buf[i][0] = 0;
        spin_unlock_irqrestore(&shared.hl, flags);
        wake_up_interruptible(&shared.wq);
        return 0;

    default:
        return -ENOTTY;
    }
}