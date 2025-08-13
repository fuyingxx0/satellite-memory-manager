// cdrvr_uapi.h
#ifndef CDRVR_UAPI_H
#define CDRVR_UAPI_H

#ifdef __KERNEL__
  #include <linux/ioctl.h>
#else
  #include <sys/ioctl.h>
#endif

#define BLK_LEN 5
#define CDRVR_IOC_MAGIC 'c'
#define CDRVR_IOC_PRINT_BUF _IO(CDRVR_IOC_MAGIC, 1)
#define CDRVR_IOC_CLEAR_BUF _IO(CDRVR_IOC_MAGIC, 2)

#endif
