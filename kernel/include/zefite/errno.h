#ifndef ZEFITE_ERRNO_H
#define ZEFITE_ERRNO_H

#include "zefite/types.h"

#if defined(ZEFITE_HOST_TEST)
#include <errno.h>
#endif

/* Standard POSIX / Kernel Error Codes */
#ifndef EOK
#define EOK              0   /* Success */
#endif
#ifndef EPERM
#define EPERM            1   /* Operation not permitted */
#endif
#ifndef ENOENT
#define ENOENT           2   /* No such file or directory */
#endif
#ifndef ESRCH
#define ESRCH            3   /* No such process or thread */
#endif
#ifndef EINTR
#define EINTR            4   /* Interrupted system call */
#endif
#ifndef EIO
#define EIO              5   /* I/O error */
#endif
#ifndef ENXIO
#define ENXIO            6   /* No such device or address */
#endif
#ifndef E2BIG
#define E2BIG            7   /* Argument list too long */
#endif
#ifndef ENOEXEC
#define ENOEXEC          8   /* Exec format error */
#endif
#ifndef EBADF
#define EBADF            9   /* Bad file descriptor / handle */
#endif
#ifndef ECHILD
#define ECHILD          10   /* No child processes */
#endif
#ifndef EAGAIN
#define EAGAIN          11   /* Resource temporarily unavailable / Try again */
#endif
#ifndef ENOMEM
#define ENOMEM          12   /* Out of memory */
#endif
#ifndef EACCES
#define EACCES          13   /* Permission denied */
#endif
#ifndef EFAULT
#define EFAULT          14   /* Bad address */
#endif
#ifndef ENOTBLK
#define ENOTBLK         15   /* Block device required */
#endif
#ifndef EBUSY
#define EBUSY           16   /* Device or resource busy */
#endif
#ifndef EEXIST
#define EEXIST          17   /* File or resource exists */
#endif
#ifndef EXDEV
#define EXDEV           18   /* Cross-device link */
#endif
#ifndef ENODEV
#define ENODEV          19   /* No such device */
#endif
#ifndef ENOTDIR
#define ENOTDIR         20   /* Not a directory */
#endif
#ifndef EISDIR
#define EISDIR          21   /* Is a directory */
#endif
#ifndef EINVAL
#define EINVAL          22   /* Invalid argument */
#endif
#ifndef ENFILE
#define ENFILE          23   /* File table overflow */
#endif
#ifndef EMFILE
#define EMFILE          24   /* Too many open handles */
#endif
#ifndef ENOTTY
#define ENOTTY          25   /* Not a typewriter / Inappropriate ioctl */
#endif
#ifndef ETXTBSY
#define ETXTBSY         26   /* Text file busy */
#endif
#ifndef EFBIG
#define EFBIG           27   /* File too large */
#endif
#ifndef ENOSPC
#define ENOSPC          28   /* No space left on device */
#endif
#ifndef ESPIPE
#define ESPIPE          29   /* Illegal seek */
#endif
#ifndef EROFS
#define EROFS           30   /* Read-only file system */
#endif
#ifndef EMLINK
#define EMLINK          31   /* Too many links */
#endif
#ifndef EPIPE
#define EPIPE           32   /* Broken pipe */
#endif
#ifndef EDOM
#define EDOM            33   /* Math argument out of domain */
#endif
#ifndef ERANGE
#define ERANGE          34   /* Math result not representable */
#endif
#ifndef EDEADLK
#define EDEADLK         35   /* Resource deadlock would occur */
#endif
#ifndef ENAMETOOLONG
#define ENAMETOOLONG    36   /* File name too long */
#endif
#ifndef ENOLCK
#define ENOLCK          37   /* No record locks available */
#endif
#ifndef ENOSYS
#define ENOSYS          38   /* Function not implemented / Invalid system call */
#endif
#ifndef ENOTEMPTY
#define ENOTEMPTY       39   /* Directory not empty */
#endif
#ifndef ELOOP
#define ELOOP           40   /* Too many symbolic links */
#endif
#ifndef EWOULDBLOCK
#define EWOULDBLOCK     EAGAIN
#endif
#ifndef ENOMSG
#define ENOMSG          42   /* No message of desired type */
#endif
#ifndef EIDRM
#define EIDRM           43   /* Identifier removed */
#endif
#ifndef ENODATA
#define ENODATA         61   /* No data available */
#endif
#ifndef EBADMSG
#define EBADMSG         74   /* Not a data message / Bad message */
#endif
#ifndef EOVERFLOW
#define EOVERFLOW       75   /* Value too large for defined data type */
#endif
#ifndef EILSEQ
#define EILSEQ          84   /* Illegal byte sequence */
#endif
#ifndef ENOTSOCK
#define ENOTSOCK        88   /* Socket operation on non-socket */
#endif
#ifndef EDESTADDRREQ
#define EDESTADDRREQ    89   /* Destination address required */
#endif
#ifndef EMSGSIZE
#define EMSGSIZE        90   /* Message too long */
#endif
#ifndef EPROTOTYPE
#define EPROTOTYPE      91   /* Protocol wrong type for socket */
#endif
#ifndef ENOPROTOOPT
#define ENOPROTOOPT     92   /* Protocol not available */
#endif
#ifndef EPROTONOSUPPORT
#define EPROTONOSUPPORT 93   /* Protocol not supported */
#endif
#ifndef EOPNOTSUPP
#define EOPNOTSUPP      95   /* Operation not supported on transport endpoint */
#endif
#ifndef ENOTSUP
#define ENOTSUP         EOPNOTSUPP /* Operation not supported */
#endif
#ifndef EAFNOSUPPORT
#define EAFNOSUPPORT    97   /* Address family not supported by protocol */
#endif
#ifndef EADDRINUSE
#define EADDRINUSE      98   /* Address already in use */
#endif
#ifndef EADDRNOTAVAIL
#define EADDRNOTAVAIL   99   /* Cannot assign requested address */
#endif
#ifndef ENETDOWN
#define ENETDOWN       100   /* Network is down */
#endif
#ifndef ENETUNREACH
#define ENETUNREACH    101   /* Network is unreachable */
#endif
#ifndef ENETRESET
#define ENETRESET      102   /* Network dropped connection because of reset */
#endif
#ifndef ECONNABORTED
#define ECONNABORTED   103   /* Software caused connection abort */
#endif
#ifndef ECONNRESET
#define ECONNRESET     104   /* Connection reset by peer */
#endif
#ifndef ENOBUFS
#define ENOBUFS        105   /* No buffer space available */
#endif
#ifndef EISCONN
#define EISCONN        106   /* Transport endpoint is already connected */
#endif
#ifndef ENOTCONN
#define ENOTCONN       107   /* Transport endpoint is not connected */
#endif
#ifndef ETIMEDOUT
#define ETIMEDOUT      110   /* Connection / Operation timed out */
#endif
#ifndef ECONNREFUSED
#define ECONNREFUSED   111   /* Connection refused */
#endif
#ifndef EHOSTUNREACH
#define EHOSTUNREACH   113   /* No route to host */
#endif
#ifndef EALREADY
#define EALREADY       114   /* Operation already in progress */
#endif
#ifndef EINPROGRESS
#define EINPROGRESS    115   /* Operation now in progress */
#endif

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
