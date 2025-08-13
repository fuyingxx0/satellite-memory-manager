// cdrvr.c
#include "cdrvr.h"

dev_t dev_num;
struct myshared shared;
struct mydev dev[DEV_COUNT];

static int cdrvr_open(struct inode *inode, struct file *file){
	pr_info("cdrvr: open called\n");

	file->private_data = &shared;

	return 0;
}

static int cdrvr_release(struct inode *inode, struct file *file){
	pr_info("cdrvr: release called\n");

	return 0;
}

unsigned int cdrvr_poll(struct file *file, poll_table *wait){
	struct myshared *sh = file->private_data;
    unsigned int mask = 0;
	unsigned long flags;

    poll_wait(file, &sh->wq, wait);

	spin_lock_irqsave(&sh->hl, flags);
	// there is something to read from
    if (sh->rh != sh->wch) mask |= POLLIN | POLLRDNORM;
	// there is space to write to
    if ((sh->rh + BUF_LEN - sh->wrh - 1) % BUF_LEN >= 1) mask |= POLLOUT | POLLWRNORM;
	spin_unlock_irqrestore(&sh->hl, flags);

    return mask;
}

static const struct file_operations fops = {
	.owner = THIS_MODULE,
	.open = cdrvr_open,
	.release = cdrvr_release,
	.read = cdrvr_read,
	.write = cdrvr_write,
	.unlocked_ioctl = cdrvr_ioctl,
	.poll = cdrvr_poll,
};

static int __init cdrvr_init(void){
	int ret;
	unsigned int major, first_minor;
	u32 i;
	pr_info("cdrvr: init\n");

	// dynamically register device numbers
	ret = alloc_chrdev_region(&dev_num, 0, DEV_COUNT, DEV_NAME);
	if (ret) {
		pr_err("error: failed to get device numbers!");
		return ret;
	}
	major = MAJOR(dev_num);
	first_minor = MINOR(dev_num);
	pr_warn("device numbers: major=%u, first_minor=%u\n", major, first_minor);	

	// initialize buffer
	shared.rh = 0;
	shared.wrh = 0;
	shared.wch = 0;
	spin_lock_init(&shared.hl);
	init_waitqueue_head(&shared.wq);

	// initialize cdev and register (cdev_init, cdev_add)
	for(i = 0; i < DEV_COUNT; i++){
		cdev_init(&dev[i].cdev, &fops);
		dev[i].cdev.owner = THIS_MODULE;
		cdev_add(&dev[i].cdev, MKDEV(MAJOR(dev_num), MINOR(dev_num) + i), 1);
	}	

	return 0;
}

static void __exit cdrvr_exit(void){
	u32 i;
	pr_info("cdrvr: exit\n");

	// delete cdev
	for(i = 0; i < DEV_COUNT; i++){
		cdev_del(&dev[i].cdev);
	}

	// release device numbers
	unregister_chrdev_region(dev_num, DEV_COUNT);

}

module_init(cdrvr_init);
module_exit(cdrvr_exit);

MODULE_LICENSE("GPL");
MODULE_AUTHOR("gugu");
MODULE_DESCRIPTION("A char driver with circular buffer for practice!");
