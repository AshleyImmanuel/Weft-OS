#ifndef ZEFITE_ERRNO_H
#define ZEFITE_ERRNO_H

#include "zefite/types.h"

/* Standard POSIX / Kernel Error Codes */
#define EOK              0   /* Success */
#define EPERM            1   /* Operation not permitted */
#define ENOENT           2   /* No such file or directory */
#define ESRCH            3   /* No such process or thread */
#define EINTR            4   /* Interrupted system call */
#define EIO              5   /* I/O error */
#define ENXIO            6   /* No such device or address */
#define E2BIG            7   /* Argument list too long */
#define ENOEXEC          8   /* Exec format error */
#define EBADF            9   /* Bad file descriptor / handle */
#define ECHILD          10   /* No child processes */
#define EAGAIN          11   /* Resource temporarily unavailable / Try again */
#define ENOMEM          12   /* Out of memory */
#define EACCES          13   /* Permission denied */
#define EFAULT          14   /* Bad address */
#define ENOTBLK         15   /* Block device required */
#define EBUSY           16   /* Device or resource busy */
#define EEXIST          17   /* File or resource exists */
#define EXDEV           18   /* Cross-device link */
#define ENODEV          19   /* No such device */
#define ENOTDIR         20   /* Not a directory */
#define EISDIR          21   /* Is a directory */
#define EINVAL          22   /* Invalid argument */
#define ENFILE          23   /* File table overflow */
#define EMFILE          24   /* Too many open handles */
#define ENOTTY          25   /* Not a typewriter / Inappropriate ioctl */
#define ETXTBSY         26   /* Text file busy */
#define EFBIG           27   /* File too large */
#define ENOSPC          28   /* No space left on device */
#define ESPIPE          29   /* Illegal seek */
#define EROFS           30   /* Read-only file system */
#define EMLINK          31   /* Too many links */
#define EPIPE           32   /* Broken pipe */
#define EDOM            33   /* Math argument out of domain */
#define ERANGE          34   /* Math result not representable */
#define EDEADLK         35   /* Resource deadlock would occur */
#define ENAMETOOLONG    36   /* File name too long */
#define ENOLCK          37   /* No record locks available */
#define ENOSYS          38   /* Function not implemented / Invalid system call */
#define ENOTEMPTY       39   /* Directory not empty */
#define ELOOP           40   /* Too many symbolic links */
#define EWOULDBLOCK     EAGAIN
#define ENOMSG          42   /* No message of desired type */
#define EIDRM           43   /* Identifier removed */
#define EOVERFLOW       75   /* Value too large for defined data type */
#define EILSEQ          84   /* Illegal byte sequence */
#define ENOTSOCK        88   /* Socket operation on non-socket */
#define EDESTADDRREQ    89   /* Destination address required */
#define EMSGSIZE        90   /* Message too long */
#define EPROTOTYPE      91   /* Protocol wrong type for socket */
#define ENOPROTOOPT     92   /* Protocol not available */
#define EPROTONOSUPPORT 93   /* Protocol not supported */
#define EOPNOTSUPP      95   /* Operation not supported on transport endpoint */
#define EAFNOSUPPORT    97   /* Address family not supported by protocol */
#define EADDRINUSE      98   /* Address already in use */
#define EADDRNOTAVAIL   99   /* Cannot assign requested address */
#define ENETDOWN       100   /* Network is down */
#define ENETUNREACH    101   /* Network is unreachable */
#define ENETRESET      102   /* Network dropped connection because of reset */
#define ECONNABORTED   103   /* Software caused connection abort */
#define ECONNRESET     104   /* Connection reset by peer */
#define ENOBUFS        105   /* No buffer space available */
#define EISCONN        106   /* Transport endpoint is already connected */
#define ENOTCONN       107   /* Transport endpoint is not connected */
#define ETIMEDOUT      110   /* Connection / Operation timed out */
#define ECONNREFUSED   111   /* Connection refused */
#define EHOSTUNREACH   113   /* No route to host */
#define EALREADY       114   /* Operation already in progress */
#define EINPROGRESS    115   /* Operation now in progress */

/* Pointer-Error Conversion Idioms (Linux/Production Kernel Standard) */
#define MAX_ERRNO 4095

#define IS_ERR_VALUE(x) ((uint64_t)(void *)(x) >= (uint64_t)-MAX_ERRNO)

static inline bool IS_ERR(const void *ptr) {
    return IS_ERR_VALUE((uintptr_t)ptr);
}

static inline int64_t PTR_ERR(const void *ptr) {
    return (int64_t)(intptr_t)ptr;
}

static inline void *ERR_PTR(int64_t error) {
    return (void *)(intptr_t)error;
}

#endif /* ZEFITE_ERRNO_H */
