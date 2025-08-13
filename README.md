# `cdrvr` — A Character Device Driver with Circular Buffer

This README explains the usage, some implementation details, and even some Linux built-in functions, with as many details as possible. Readers still need basic Linux device driver knowledge to understand how it works.

## Project Overview

`cdrvr` is a Linux character device driver designed for practice and experimentation with:
- Circular buffer data structures in the kernel  
- Blocking and non-blocking I/O  
- Synchronization with spinlocks & wait queues  
- ioctl command handling  
- poll/select integration for asynchronous I/O readiness  

This project implements a single shared circular buffer between:
- One reader device (minor 0)  
- Multiple writer devices (minor >= 1)

---

## Motivation

This project was created as an exercise of Linux device drivers, with the imagined usecase inspired from my previous internship at Huld. (Please note that other than the general idea of a circular buffer being used on a satellite, none of the programs nor designs took reference from intellectual properties of the company.)

---

## Usecase Settings (Skippable)

**This driver is designed as the memory manager for a satellite.**  

Of course, a circular buffer can be useful in many other scenarios; it doesn’t have to be a satellite. Also, I did not implement lower-level APIs for communication between the kernel and devices via protocols such as PCIe, I2C, etc. This project is therefore by no means truly usable on an actual satellite.  

However, I figured this section could serve as a cool backstory for the project—after all, it sounds more impressive to say this driver is for a space mission.  

In this imaginary scenario, the driver manages data from various onboard instruments such as cameras, thermal sensors alien detectors, and radiation dosimeters. A separate transmitter reads the data from memory and sends it back to Earth. To support this, the device implements a **single-reader / multiple-writers** model.  

The buffer is segmented into fixed-size blocks. Writers can write an arbitrary number of blocks (as long as there is enough space), while the reader retrieves exactly one block at a time, which could later be wrapped into a packet. The source of each block (i.e., which writer produced it) is recorded.  

The reader is constantly polling for new data; if there is nothing to read, the driver returns immediately. Writers, on the other hand, block until space becomes available if the buffer is full. This “non-blocking reader + blocking writer” setup was my original design, but both readers and writers can operate in either blocking or non-blocking mode.

---

## Features

- Circular buffer with configurable size (`BUF_LEN`) and fixed block size (`BLK_LEN`)  
- Single reader / multiple writers model  
- Blocking mode (wait until data/space available)  
- Non-blocking mode (`O_NONBLOCK` returns `-EAGAIN` immediately if not ready)  
- poll/select support for readiness notification  
- ioctl commands:  
  - `CDRVR_IOC_PRINT_BUF` — print buffer content to kernel log  
  - `CDRVR_IOC_CLEAR_BUF` — reset buffer (requires `CAP_SYS_ADMIN`)

---

## Architecture

### File Structure
- **cdrvr.c** — module init/exit, fops table, open/release, poll  
- **cdrvr_read.c** — implementation of `read(2)`  
- **cdrvr_write.c** — implementation of `write(2)`  
- **cdrvr_ioctl.c** — implementation of `ioctl(2)`  
- **cdrvr.h** — kernel-space header, shared data structures  
- **cdrvr_uapi.h** — user/kernel shared constants & ioctl definitions

### Device Layout
- Major number dynamically allocated at init  
- `DEV_COUNT` minors:  
  - Minor 0: Reader  
  - Minor >= 1: Writers  

### Data Structure
```c
struct myshared {
    char buf[BUF_LEN][BLK_LEN];     // buffer
    u32 rh;                         // read head
    u32 wrh;                        // write reservation head
    u32 wch;                        // write commit head

    spinlock_t hl;
    wait_queue_head_t wq;  
};
```
- `rh`: index of the next block to be read  
- `wrh`: index reserved for writers  
- `wch`: index marking committed writes ready for readers  
- buf[][0] is the `minor` of its source writer, while buf[][1..] are the actual data

### Synchronization
- Spinlocks protect head pointers and buffer state  
- Wait queues block readers/writers until conditions are met  
- Memory barriers ensure correct ordering when updating `buf[][0]` as the "valid data" flag  

## Technical Details

This section explains the design of programs in detail. 
Some trivial functions (i.e., `init`, `exit`, `open`, `release`, etc.) are ommited due to their triviality.

### Input Parameters of write() and read()
- **`struct file *file`**  
  Represents the **open file instance** in the kernel.  
  - Contains file-specific state (e.g., current file position, flags like `O_NONBLOCK`, pointer to `private_data` registered in `cdrvr_open()`).  
  - This is **not** the same as `struct inode`, which represents the file on disk (or device node in `/dev`).

- **`const char __user *buf`** (for `.write`) / **`char __user *buf`** (for `.read`)  
  Pointer to the user-space buffer.
  - For `.write`: contains data to copy **from user space to the kernel**.  
  - For `.read`: location to copy **from kernel to user space**.  
  - The `__user` annotation is a hint for static analysis and indicates the pointer is in **user space**, not directly dereferenceable in kernel space — `copy_from_user()` or `copy_to_user()` are needed, as what this project does.

- **`size_t count`**  
  Number of **bytes** the user requested to read or write.  
  - This is **not guaranteed** to match the device’s block size
  - `read()` rejects if count is not equal to the block size
  - `write()` automatically fills `'\0'` to the block in buffer

- **`loff_t *ppos`**  
  This parameter can be ignored here.

### `write()`
This part contains the explanation for `cdrvr_write(struct file *file, char __user *buf, size_t count, loff_t *ppos)` in `cdrvr_write.c`.

- Calculating `k`, the number of blocks to write
    ```c
    k = DIV_ROUND_UP(count, BLK_LEN - 1);
    if(k == 0) return 0;
    if(k > BUF_LEN - 1){
        pr_err("error: buffer size is not enough for this write!");
        return -EINVAL;
    }
    ```
    If the number of bytes to write is greater than the number of bytes in the entire buffer, the write request gets rejected.
- Reserving space to write: updating `wrh` pointer
    ```c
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
    ```
    - `struct myshared *sh = file->private_data;` gets the pointer to myshared.

    - Protection of heads

        `sh->hl` is a spin lock to protect `rh`, `wrh`, `wch`.

        `spin_lock_irqsave(&sh->hl, flags);` locks `hl`, while `spin_unlock_irqrestore(&sh->hl, flags);` unlocks it.

    - Calculation of free blocks

        `free = (sh->rh + BUF_LEN - sh->wrh - 1) % BUF_LEN;`

        The number of blocks that can be written is `((read_head + number_of_blocks) - (reserved_write_head)) mod (number_of_blocks)`. 
        
        The reason for `- 1` is that under current design, we cannot let all the block in the buffer to be fully occupied. Otherwise, there is no way to tell full and empty states apart. You can maintain a counter for occupied blocks to avoid this.

    - Moving `wrh`

        `start = sh->wrh;`

        `sh->wrh = (sh->wrh + k) % BUF_LEN;`
        
        If there is indeed enough space, move `wrh` forward for `k` blocks for later to write

    - What if there is not enough space?
        - Blocking mode

            `file->f_flags & O_NONBLOCK` returns `true` for non-blocking mode. Under such mode, the function just returns.
        - Non-blocking mode

            `wait_event_interruptible()` puts the process in waiting queue `wq`, and other processes wake it up later with `wake_up_interruptible(&sh->wq)`.

- Writing data
    ```c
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
    ```
    For each block, 
    - `bytes_write` is the number of bytes that have been written in this round of writing
    - `idx = (start + i) % BUF_LEN` calculates the position of the block to write in kernel destination buffer.
    - `blk = sh->buf[idx];` gets the **pointer** to the destination (block to write)
    - `blk[0] = 0;` sets the source to invalid
    - `chunk = min_t(size_t, count - bytes_write, BLK_LEN - 1)` the number of bytes to copy from user source buffer to kernel destination buffer is the minimum between
        - `count - bytes_write`: if it is the last block to copy and the source does not occupy an enire block
        - `BLK_LEN - 1` if the source occupies an entire block
    - `copy_from_user(&blk[1], buf + bytes_write, chunk)` copies `chunk` bytes from user source buffer (with its pointer `buf + bytes_write`) to kernel destination buffer (with its pointer `&blk[1]`); this function returns nonzero if it fails, so the code was `if(copy_from_user(&blk[1], buf + bytes_write, chunk)) return -EFAULT;`
    - `if(chunk < BLK_LEN - 1) memset(&blk[1 + chunk], 0, (BLK_LEN - 1) - chunk)`: if the source does not occupy an enire block, set all the remaining bytes of the block to 0 (i.e., '\0')
    - `bytes_write += chunk` updates `bytes_write`
    - `smp_wmb()` make sure the writing is complete before we mark the block as written; this function is needed because there could be reordering or cache incoherence
    - `blk[0] = (u8)minor` marks the source of the block (which also means that the writing of this block is finished)

- Updating commitment: : updating `wch` pointer
    ```c
    spin_lock_irqsave(&sh->hl, flags);
	while(sh->buf[sh->wch][0] != 0){
		sh->wch = (sh->wch + 1) % BUF_LEN;
	}
	spin_unlock_irqrestore(&sh->hl, flags);
    ```
    For all the blocks after `wch`, `sh->buf[sh->wch][0] != 0` detects that they have been written, so `wch` should be put forward for 1 block. Once `sh->buf[sh->wch][0] == 0` happens, it means that a block with no data has been reached.

    Replacing the above logic with a simple line, `sh->wch = sh->wrh;`, would not have worked due to the concurrent writers: 

    Suppose writers A and B wrote at the same time, with A writing from buf[i] to buf[j-1], and B from buf[j] to buf[k-1]. (This could happen because writing data is not locked!) (i < j < k, of course) (Say there is no wraparound for simpler explanation)
    - If A finished before B, the correct update of `wch` should be
        1. A finished -> `wch` from `i` to `j`
        2. B finished -> `wch` from `j` to `k`
    - If B finished before A, the correct update of `wch` should be
        1. B finished -> no update for `wch`
        2. A finished -> `wch` from `i` to `k`
    It is obvious that `sh->wch = sh->wrh;` does not work and less obvious that my code works, but it does.

- Waking up sleeping processes

    `wake_up_interruptible(&sh->wq)` wakes up a process in the waiting queue `wq`

### `read()`
This part contains the explanation for `cdrvr_read(struct file *file, char __user *buf, size_t count, loff_t *ppos)` in `cdrvr_read.c`.

- Seeing if the buffer is empty
    ```c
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
    ```
    The buffer is empty if `sh->rh == sh->wch`.
    - For non-blocking mode, directly return.
    - For blocking mode, the process goes into waiting queue

- Pushing read head and copy data
    - `idx = sh->rh` gets the index of the block to read
    - `memcpy(local, sh->buf[idx], BLK_LEN)` temperarily saves the kernel source block in local[]
    - `sh->buf[idx][0] = 0` sets the source to invalid
    - `sh->rh = (sh->rh + 1) % BUF_LEN` pushes the read head forward
    - `spin_unlock_irqrestore(&sh->hl, flags)` unlocks `hl`, meaning that now `rh` is accessible by other processes
    - `if(copy_to_user(buf, local, BLK_LEN)) return -EFAULT` copies from local[] to user destination buffer
    
    Directly running `copy_to_user(buf, local, BLK_LEN)` could be problematic:
    1. If it is run after unlocker `hl`, there could be a race condition between the reader and a writer. (When a writer wants to write to this block, the read head is already pushed forward the data may not have been read)
    2. If it is run before unlocking `hl`, there will be no race condition, but the process has to busy wait for `copy_to_user()`, which could potentially be slow.

- Waking up sleeping processes

    `wake_up_interruptible(&sh->wq)` wakes up a process in the waiting queue `wq`

---

## Building

### Prerequisites
- Linux kernel headers installed (`/usr/src/linux-headers-$(uname -r)/`)  
- `make` and a GCC toolchain  

### Compilation
```bash
make
```
This produces:
```
cdrvr.ko
```

---

## Installation

### Insert Module
```bash
sudo insmod cdrvr.ko
```
Check dmesg for kernel logs:
```bash
dmesg | tail
```
You should see:
```
device numbers: major=..., first_minor=0
```

### Create Device Nodes
Replace `<major>` with the value from dmesg:
```bash
sudo mknod /dev/cdrvr0 c <major> 0      // reader
sudo mknod /dev/cdrvr1 c <major> 1      // writer
sudo mknod /dev/cdrvr2 c <major> 2      // writer
...
```

---

## Usage
You can use it directly with bash or with a script; examples below could be either one.

### Reading & Writing
#### Reader
```bash
dd if=/dev/cdrvr0 bs=<BLK_LEN> count=1
```
Replace `<BLK_LEN>` with the value in `cdrvr_uapi.h`:
```c
#define BLK_LEN <value>
```
This reads exactly one block (BLK_LEN bytes) from the driver.

---

#### Writer
```bash
printf "<string>" | dd of=/dev/cdrvr<minor> bs=<BLK_LEN - 1> count=<n>
```
- `<string>`: the text to write.  
- `<minor>`: the device's minor number.
- `bs` (block size in `dd`): should be `BLK_LEN - 1` because the first byte of each block is reserved for the writer ID.  
- `count`: number of `dd` write calls.  
  - You need enough `dd` blocks to cover the entire string.  
  - Formula:  
    ```
    count >= ceil( strlen(<string>) / (BLK_LEN - 1) )
    ```

Example:  
```bash
printf "Hello" | dd of=/dev/cdrvr1 bs=4 count=2
```
If `BLK_LEN` is `5`, then `bs = 4` (because 1 byte is reserved).  
`"Hello"` has length 5 → `ceil(5/4) = 2` write calls are required.

### Blocking vs Non-Blocking I/O

The driver supports both blocking and non-blocking I/O for **both** readers and writers.

- **Blocking mode** (default) 

    If the requested operation cannot be completed immediately (e.g., reader tries to read when the buffer is empty, or writer tries to write when the buffer is full), the process will be put to sleep until the condition is met.  
    Example (blocking read):
    ```bash
    dd if=/dev/cdrvr0 bs=<blklen> count=1
    ```
    This will wait until there is data in the buffer before returning.

- **Non-blocking mode** (O_NONBLOCK)

    If the requested operation cannot be completed immediately, the call will fail with -EAGAIN instead of waiting.
    Example (non-blocking read in C):
    ```c
    #include <fcntl.h>
    int fd = open("/dev/cdrvr0", O_RDONLY | O_NONBLOCK);
    char buf[BLK_LEN];
    ssize_t ret = read(fd, buf, sizeof(buf));
    if (ret == -1 && errno == EAGAIN) {
        // No data available right now
    }
    ```
    You can set `O_NONBLOCK` when opening the device, or use `fcntl()` to change it later.


### Poll/Select

This driver implements the `.poll` file operation, which means you can use the `poll()` or `select()` system calls in user space to check if the device is ready for reading or writing **without blocking**.

- **Readable**:  
  `.poll` returns `POLLIN | POLLRDNORM` if there is at least one block of data available to read (i.e., `rh != wch`).
  
- **Writable**:  
  `.poll` returns `POLLOUT | POLLWRNORM` if there is at least one free block available for writing (i.e., `(rh + BUF_LEN - wrh - 1) % BUF_LEN >= 1`).

---

**Example (Reader)**:
```c
struct pollfd pfd;
pfd.fd = open("/dev/cdrvr0", O_RDONLY | O_NONBLOCK);
pfd.events = POLLIN;

if (poll(&pfd, 1, 5000) > 0) { // 5-second timeout
    if (pfd.revents & POLLIN) {
        // Device has data ready to read
        read(pfd.fd, buf, BLK_LEN);
    }
} else {
    // Timeout or error
}
```

**Example (Writer)**:
```c
struct pollfd pfd;
pfd.fd = open("/dev/cdrvr1", O_WRONLY | O_NONBLOCK);
pfd.events = POLLOUT;

if (poll(&pfd, 1, 5000) > 0) {
    if (pfd.revents & POLLOUT) {
        // Device has space for writing
        write(pfd.fd, data, data_len);
    }
}
```

This avoids blocking in `read()` or `write()` calls if the device is not ready yet.

### **`ioctl`** Functions

The driver defines two `ioctl` commands (declared in `cdrvr_uapi.h`):

1. `CDRVR_IOC_PRINT_BUF`
    Prints the current buffer contents (raw bytes) to the kernel log.
    Usage (in C):
    ```c
    #include "cdrvr_uapi.h"
    ioctl(fd, CDRVR_IOC_PRINT_BUF);
    ```
    Then check the output with:
    ```bash
    dmesg | tail -n 20
    ```

2. `CDRVR_IOC_CLEAR_BUF`
    Clears the buffer and resets all head pointers to zero.
    Requires `CAP_SYS_ADMIN` privilege (i.e., must run as root).
    Usage (in C):
    ```c
    #include "cdrvr_uapi.h"
    ioctl(fd, CDRVR_IOC_CLEAR_BUF);
    ```
    After clearing, all readers will see the buffer as empty, and writers can start writing from a fresh state.

---

## License
GPL-2.0 (as declared in `MODULE_LICENSE("GPL")`)
