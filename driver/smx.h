#ifndef SMX_H
#define SMX_H

#include <ntddk.h>

/*
 * Wire contract for the SMX transport.
 *
 * There is no device object and no IOCTL path. A single named section carries
 * one request at a time; two synchronisation events bracket the exchange:
 *
 *     client: fill channel, state = 1, set request event
 *     driver: wait request, execute, status, state = 2, set reply event
 *     client: wait reply, read status and payload, state = 0
 *
 * Object names are derived from the boot id so both sides agree without a
 * registry value, a device link, or any file on disk. Keep SmxToken() here and
 * the copy in 2_src_port/rr_mem.c in step - a mismatch means the client opens
 * nothing and reports "driver not ready".
 */

#define SMX_MAX_TRANSFER   0x10000
#define SMX_BATCH_MAX      64
#define SMX_HIDE_MAX       16
#define SMX_NAME_SALT      0x8F2A9C4BUL
#define SMX_CHANNEL_SIZE   0x11000

enum {
    SMX_OP_NONE = 0,
    SMX_OP_READ,      /* read target memory into data                     */
    SMX_OP_WRITE,     /* write data into target memory                    */
    SMX_OP_BASE,      /* target image base into result                    */
    SMX_OP_PEB,       /* target PEB address into result                   */
    SMX_OP_REGION,    /* region descriptor into data                      */
    SMX_OP_BATCH,     /* items[] in, data[] + flags[] out                 */
    SMX_OP_HIDE,      /* mask / unmask a process; aux != 0 hides          */
    SMX_OP_ALLOC,     /* allocate in target; result = address             */
    SMX_OP_CONTEXT    /* thread register snapshot into data               */
};

#pragma pack(push, 1)
typedef struct _SMX_BITEM {
    ULONGLONG address;
    ULONG     size;
    ULONG     offset;
} SMX_BITEM, *PSMX_BITEM;

typedef struct _SMX_CTX {
    ULONGLONG rip, rsp, rbp, rflags;
    ULONG     tid;
    ULONG     ok;
} SMX_CTX, *PSMX_CTX;

typedef struct _SMX_REGION {
    ULONG_PTR base;
    ULONG_PTR size;
    ULONG     state;
    ULONG     protect;
    ULONG     type;
    ULONG     pad;
} SMX_REGION, *PSMX_REGION;

typedef struct _SMX_CHANNEL {
    volatile LONG state;              /* 0 idle, 1 request, 2 reply        */
    volatile LONG op;                 /* SMX_OP_*                          */
    LONG          status;             /* NTSTATUS of the whole request     */
    ULONG         pid;                /* target process                    */
    ULONG         size;               /* transfer length                   */
    ULONG         count;              /* batch item count                  */
    ULONG         total;              /* batch payload length              */
    ULONG_PTR     address;            /* target address / alloc protect    */
    ULONG_PTR     aux;                /* hide flag / thread id             */
    ULONG_PTR     result;             /* base / PEB / allocation           */
    SMX_BITEM     items[SMX_BATCH_MAX];
    UCHAR         data[SMX_MAX_TRANSFER];
    UCHAR         flags[SMX_BATCH_MAX];
} SMX_CHANNEL, *PSMX_CHANNEL;
#pragma pack(pop)

static __inline ULONG SmxToken(ULONG bootId) {
    ULONG key = bootId ^ SMX_NAME_SALT;
    key ^= key << 13;
    key ^= key >> 17;
    key ^= key << 5;
    return key ? key : 0xA5A5A5A5UL;
}

#endif /* SMX_H */
