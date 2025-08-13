// cdrvr_read.c
#include "cdrvr.h"

ssize_t cdrvr_read(struct file *file, char __user *buf, size_t count, loff_t *ppos){
	int minor = MINOR(file->f_inode->i_rdev);
	struct myshared *sh = file->private_data;
	unsigned long flags, f2;
    bool OK;
	u32 idx;
	u8 local[BLK_LEN];
	pr_info("cdrvr: read called, minor=%d, count=%zu, pos=%lld\n", minor, count, *ppos);
	
	if(minor > 0){
		pr_err("error: writer tried to read!");
		return -EPERM;
	}	
	if(count != BLK_LEN){
		pr_err("error: only reading %u bytes at a time is allowed!", BLK_LEN);
		return -EINVAL;
	}

	spin_lock_irqsave(&sh->hl, flags);
	// empty
	if(sh->rh == sh->wch){
		spin_unlock_irqrestore(&sh->hl, flags);
		// non-block mode: directly return
        if(file->f_flags & O_NONBLOCK) return -EAGAIN;
        // block mode: wait until it can read
        if(wait_event_interruptible(sh->wq, ({
            spin_lock_irqsave(&sh->hl, f2);
            OK = (sh->rh != sh->wch);
            spin_unlock_irqrestore(&sh->hl, f2);
            OK;
        }))) return -ERESTARTSYS;
        spin_lock_irqsave(&sh->hl, flags);
	}
	// push read head and copy data
	idx = sh->rh;
	memcpy(local, sh->buf[idx], BLK_LEN);
	pr_info("read block: %u: src=%u data=%*ph\n", idx, sh->buf[idx][0], BLK_LEN - 1, &sh->buf[idx][1]);
	sh->buf[idx][0] = 0;
	sh->rh = (sh->rh + 1) % BUF_LEN;
	spin_unlock_irqrestore(&sh->hl, flags);
	if(copy_to_user(buf, local, BLK_LEN)) return -EFAULT;

	wake_up_interruptible(&sh->wq);
	return BLK_LEN;
}