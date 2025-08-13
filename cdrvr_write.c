// cdrvr_write.c
#include "cdrvr.h"

ssize_t cdrvr_write(struct file *file, const char __user *buf, size_t count, loff_t *ppos){
	size_t bytes_write, chunk, k;
	int minor = MINOR(file->f_inode->i_rdev);
	struct myshared *sh = file->private_data;
	u32 start, free, idx, i;
	unsigned long flags;
	u8 *blk;
	bool OK;
	pr_info("cdrvr: write called, minor=%d, count=%zu, pos=%lld\n", minor, count, *ppos);

	if(minor == 0){
		pr_err("error: reader tried to write!");
		return -EPERM;
	}
	
	// calculate the number of blocks to write
	k = DIV_ROUND_UP(count, BLK_LEN - 1);
	if(k == 0) return 0;
	if(k > BUF_LEN - 1){
		pr_err("error: buffer size is not enough for this write!");
		return -EINVAL;
	}

    // non-block mode: directly return if there is not enough space
    if((file->f_flags & O_NONBLOCK)){
        spin_lock_irqsave(&sh->hl, flags);
        free = (sh->rh + BUF_LEN - sh->wrh - 1) % BUF_LEN;
        if(free < k) {
            spin_unlock_irqrestore(&sh->hl, flags);
            return -EAGAIN;
        }
        start = sh->wrh;
        sh->wrh = (sh->wrh + k) % BUF_LEN;
        spin_unlock_irqrestore(&sh->hl, flags);
    }
	// block mode: wait for a space if there is not enough space
    else {
        wait_event_interruptible(sh->wq, ({
            spin_lock_irqsave(&sh->hl, flags);
            free = (sh->rh + BUF_LEN - sh->wrh - 1) % BUF_LEN;
            OK = free >= k;
            if(OK){
	            // reserve for continuous blocks [start, start+k)
                start = sh->wrh;
                sh->wrh = (sh->wrh + k) % BUF_LEN;
            }
            spin_unlock_irqrestore(&sh->hl, flags);
            OK;
        }));
        if(signal_pending(current)) return -ERESTARTSYS;
    }	

	// write data
	bytes_write = 0;
	for(i = 0; i < k; i++){
		idx = (start + i) % BUF_LEN;
		blk = sh->buf[idx];
		blk[0] = 0;
		
		chunk = min_t(size_t, count - bytes_write, BLK_LEN - 1);
		if(copy_from_user(&blk[1], buf + bytes_write, chunk)) return -EFAULT;
		if(chunk < BLK_LEN - 1) memset(&blk[1 + chunk], 0, (BLK_LEN - 1) - chunk);
		bytes_write += chunk;
	
		smp_wmb();
		blk[0] = (u8)minor;

		pr_info("wrote block: %u: src=%u data=%*ph\n", idx, blk[0], BLK_LEN - 1, &blk[1]);
	}

	// push wch
	spin_lock_irqsave(&sh->hl, flags);
	while(sh->buf[sh->wch][0] != 0){
		sh->wch = (sh->wch + 1) % BUF_LEN;
	}
	spin_unlock_irqrestore(&sh->hl, flags);

    wake_up_interruptible(&sh->wq);
	return bytes_write;
}