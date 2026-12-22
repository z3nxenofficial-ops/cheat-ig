/* smx_drv.c - SMX kernel transport.
 *
 * One private device serving request types against a target process:
 * memory read/write, PEB and module base, region query, batched reads,
 * remote allocation, thread context, and process masking.
 *
 * Layout
 *   smx.h        wire contract: names, request numbers, structures
 *   smx_drv.c    device lifecycle, dispatch, memory helpers   (this file)
 *
 * Loading
 *   DriverEntry launches a single system thread and returns. Object and
 *   registry work happens on that thread at PASSIVE_LEVEL. This separates
 *   initialization from the mapper-supplied entry context, which differs
 *   from a normal driver load.
 *
 * Compatibility
 *   smx.h must stay byte-compatible with the client transport in
 *   2_src_port/rr_mem.c. Mismatches can cause rejected requests or incorrectly
 *   interpreted fields; a successful call alone does not prove compatibility.
 */
#include <ntifs.h>

NTKERNELAPI
PPEB
PsGetProcessPeb(
    PEPROCESS Process
);

NTKERNELAPI
NTSTATUS
PsLookupProcessByProcessId(
    HANDLE ProcessId,
    PEPROCESS* Process
);

NTKERNELAPI
NTSTATUS
MmCopyVirtualMemory(
    PEPROCESS SourceProcess,
    PVOID SourceAddress,
    PEPROCESS TargetProcess,
    PVOID TargetAddress,
    SIZE_T BufferSize,
    KPROCESSOR_MODE PreviousMode,
    PSIZE_T ReturnSize
);

NTKERNELAPI
NTSTATUS
IoCreateDriver(
    PUNICODE_STRING DriverName,
    PDRIVER_INITIALIZE InitializationFunction
);

/* Not in the minimal wdm/ntddk include set this driver builds against. */
#ifndef PROCESS_VM_OPERATION
#define PROCESS_VM_OPERATION 0x0008
#endif
#ifndef MEM_COMMIT
#define MEM_COMMIT 0x1000
#endif
#ifndef MEM_RESERVE
#define MEM_RESERVE 0x2000
#endif
#ifndef PAGE_READWRITE
#define PAGE_READWRITE 0x04
#endif
#ifndef PAGE_EXECUTE_READ
#define PAGE_EXECUTE_READ 0x20
#endif
#ifndef PAGE_EXECUTE_READWRITE
#define PAGE_EXECUTE_READWRITE 0x40
#endif

NTSYSAPI
NTSTATUS
NTAPI
ZwAllocateVirtualMemory(
    HANDLE ProcessHandle,
    PVOID* BaseAddress,
    ULONG_PTR ZeroBits,
    PSIZE_T RegionSize,
    ULONG AllocationType,
    ULONG Protect
);

/* Thread context access. Both are ordinary ntoskrnl exports; the thread object
 * comes from a thread id, never from a guess. */
NTKERNELAPI NTSTATUS NTAPI PsLookupThreadByThreadId(HANDLE ThreadId, PETHREAD* Thread);
NTKERNELAPI NTSTATUS NTAPI PsGetContextThread(PETHREAD Thread,
    PCONTEXT ThreadContext, KPROCESSOR_MODE PreviousMode);
#define PROCESS_QUERY_INFORMATION 0x0400
#define MEMORY_BASIC_INFORMATION_CLASS_ 0

typedef struct _SMX_MBI {
    PVOID  BaseAddress;
    PVOID  AllocationBase;
    ULONG  AllocationProtect;
    USHORT PartitionId;
    USHORT Reserved0;
    SIZE_T RegionSize;
    ULONG  State;
    ULONG  Protect;
    ULONG  Type;
    ULONG  Reserved1;
} SMX_MBI;

NTKERNELAPI
NTSTATUS
ObOpenObjectByPointer(
    PVOID Object,
    ULONG HandleAttributes,
    PVOID PassedAccessState,
    ACCESS_MASK DesiredAccess,
    POBJECT_TYPE ObjectType,
    KPROCESSOR_MODE AccessMode,
    PHANDLE Handle
);

NTKERNELAPI
NTSTATUS
ZwQueryVirtualMemory(
    HANDLE ProcessHandle,
    PVOID BaseAddress,
    ULONG MemoryInformationClass,
    PVOID MemoryInformation,
    SIZE_T MemoryInformationLength,
    PSIZE_T ReturnLength
);

#define KEY_SALT 0x8F2A9C4BUL


#include "smx.h"



// ---------------------------------------------------------------- session key

static ULONG Xorshift(ULONG key) {
    key ^= key << 13;
    key ^= key >> 17;
    key ^= key << 5;
    return key;
}

static NTSTATUS ReadBootId(PULONG bootId) {
    UNICODE_STRING keyPath, valueName;
    OBJECT_ATTRIBUTES attributes;
    HANDLE keyHandle = NULL;
    ULONG result = 0;
    NTSTATUS status;

    *bootId = 0;
    RtlInitUnicodeString(&keyPath,
        L"\\Registry\\Machine\\SYSTEM\\CurrentControlSet\\Control\\Session Manager"
        L"\\Memory Management\\PrefetchParameters");
    RtlInitUnicodeString(&valueName, L"BootId");
    InitializeObjectAttributes(&attributes, &keyPath,
        OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, NULL, NULL);

    status = ZwOpenKey(&keyHandle, KEY_READ, &attributes);
    if (!NT_SUCCESS(status))
        return status;

    UCHAR buffer[sizeof(KEY_VALUE_PARTIAL_INFORMATION) + sizeof(ULONG)] = { 0 };
    ULONG length = 0;
    status = ZwQueryValueKey(keyHandle, &valueName, KeyValuePartialInformation,
        buffer, sizeof(buffer), &length);
    if (NT_SUCCESS(status)) {
        PKEY_VALUE_PARTIAL_INFORMATION info = (PKEY_VALUE_PARTIAL_INFORMATION)buffer;
        if (info->Type == REG_DWORD && info->DataLength == sizeof(ULONG))
            result = *(ULONG*)info->Data;
        else
            status = STATUS_OBJECT_TYPE_MISMATCH;
    }

    ZwClose(keyHandle);
    *bootId = result;
    return status;
}

static ULONG ComputeRingToken(VOID) {
    ULONG bootId = 0;
    if (!NT_SUCCESS(ReadBootId(&bootId)) || bootId == 0) {
        LARGE_INTEGER systemTime;
        KeQuerySystemTime(&systemTime);
        bootId = systemTime.LowPart ^ systemTime.HighPart;
    }

    ULONG key = Xorshift(bootId ^ KEY_SALT);
    return (key == 0) ? 0xA5A5A5A5UL : key;
}

// ---------------------------------------------------------------- memory ops

static NTSTATUS CopyCrossProcess(PEPROCESS sourceProcess, ULONG_PTR sourceAddress,
    PEPROCESS targetProcess, ULONG_PTR targetAddress, SIZE_T size, PSIZE_T transferred) {
    return MmCopyVirtualMemory(sourceProcess, (PVOID)sourceAddress,
        targetProcess, (PVOID)targetAddress, size, KernelMode, transferred);
}

static NTSTATUS ReadTargetMemory(ULONG processId, ULONG_PTR address,
    PVOID kernelBuffer, SIZE_T size) {
    PEPROCESS process = NULL;
    NTSTATUS status = PsLookupProcessByProcessId((HANDLE)(ULONG_PTR)processId, &process);
    if (!NT_SUCCESS(status))
        return status;

    SIZE_T transferred = 0;
    status = CopyCrossProcess(process, address, PsGetCurrentProcess(),
        (ULONG_PTR)kernelBuffer, size, &transferred);
    ObDereferenceObject(process);

    if (NT_SUCCESS(status) && transferred != size)
        return STATUS_PARTIAL_COPY;
    return status;
}

static NTSTATUS WriteTargetMemory(ULONG processId, ULONG_PTR address,
    PVOID kernelBuffer, SIZE_T size) {
    PEPROCESS process = NULL;
    NTSTATUS status = PsLookupProcessByProcessId((HANDLE)(ULONG_PTR)processId, &process);
    if (!NT_SUCCESS(status))
        return status;

    SIZE_T transferred = 0;
    status = CopyCrossProcess(PsGetCurrentProcess(), (ULONG_PTR)kernelBuffer,
        process, address, size, &transferred);
    ObDereferenceObject(process);

    if (NT_SUCCESS(status) && transferred != size)
        return STATUS_PARTIAL_COPY;
    return status;
}


/* Allocate `size` bytes inside `processId` with `protect`, through a kernel
 * handle. No foreign memory is read; the size and protection are validated here
 * rather than trusted, since a huge size would drain the target. */
static NTSTATUS AllocateInTarget(ULONG processId, SIZE_T size, ULONG protect,
    PULONG_PTR outAddress) {
    PEPROCESS process = NULL;
    HANDLE hProc = NULL;
    NTSTATUS status;
    PVOID base = NULL;
    SIZE_T region;

    *outAddress = 0;
    if (size == 0 || size > 0x2000000) return STATUS_INVALID_PARAMETER;
    if (protect != PAGE_READWRITE && protect != PAGE_EXECUTE_READ &&
        protect != PAGE_EXECUTE_READWRITE) return STATUS_INVALID_PARAMETER;

    status = PsLookupProcessByProcessId((HANDLE)(ULONG_PTR)processId, &process);
    if (!NT_SUCCESS(status)) return status;

    status = ObOpenObjectByPointer(process, OBJ_KERNEL_HANDLE, NULL,
                                   PROCESS_VM_OPERATION, *PsProcessType,
                                   KernelMode, &hProc);
    if (NT_SUCCESS(status)) {
        region = size;
        status = ZwAllocateVirtualMemory(hProc, &base, 0, &region,
                                         MEM_COMMIT | MEM_RESERVE, protect);
        ZwClose(hProc);
    }
    ObDereferenceObject(process);

    if (!NT_SUCCESS(status)) return status;
    if (!base) return STATUS_UNSUCCESSFUL;
    *outAddress = (ULONG_PTR)base;
    return STATUS_SUCCESS;
}

/* Read a thread context and return errors through the request status.
 * This operation requests no suspension or register changes.
 */
static NTSTATUS GetThreadContextInfo(ULONG threadId, PSMX_CTX out) {
    PETHREAD thread = NULL;
    CONTEXT ctx;
    NTSTATUS status;

    RtlZeroMemory(out, sizeof(*out));
    out->tid = threadId;

    status = PsLookupThreadByThreadId((HANDLE)(ULONG_PTR)threadId, &thread);
    if (!NT_SUCCESS(status)) return status;

    RtlZeroMemory(&ctx, sizeof(ctx));
    ctx.ContextFlags = CONTEXT_CONTROL | CONTEXT_INTEGER;

    status = PsGetContextThread(thread, &ctx, KernelMode);
    if (NT_SUCCESS(status)) {
        out->rip = (ULONGLONG)ctx.Rip;
        out->rsp = (ULONGLONG)ctx.Rsp;
        out->rbp = (ULONGLONG)ctx.Rbp;
        out->rflags = (ULONGLONG)ctx.EFlags;
        out->ok = 1;
    }
    ObDereferenceObject(thread);
    return status;
}

static NTSTATUS GetTargetImageBase(ULONG processId, PULONG_PTR imageBase) {
    *imageBase = 0;

    PEPROCESS process = NULL;
    NTSTATUS status = PsLookupProcessByProcessId((HANDLE)(ULONG_PTR)processId, &process);
    if (!NT_SUCCESS(status))
        return status;

    PPEB peb = PsGetProcessPeb(process);
    if (!peb) {
        ObDereferenceObject(process);
        return STATUS_UNSUCCESSFUL;
    }

    SIZE_T transferred = 0;
    status = CopyCrossProcess(process, (ULONG_PTR)peb + 0x10,
        PsGetCurrentProcess(), (ULONG_PTR)imageBase, sizeof(ULONG_PTR), &transferred);
    ObDereferenceObject(process);

    if (NT_SUCCESS(status) && transferred != sizeof(ULONG_PTR))
        return STATUS_PARTIAL_COPY;
    return status;
}

// ---------------------------------------------------------------- process hide

typedef struct _SMX_HIDDEN {
    ULONG       pid;
    LIST_ENTRY* entry;   /* address of this process's ActiveProcessLinks       */
    LIST_ENTRY* flink;   /* its neighbours before the unlink, for a restore    */
    LIST_ENTRY* blink;
    BOOLEAN     used;
} SMX_HIDDEN;

static SMX_HIDDEN g_hidden[SMX_HIDE_MAX];

/* Check a candidate active-process list node using reciprocal links and
 * a bounded walk that must reach the System process (PID 4). pidDelta is
 * the signed offset from the list entry to the owning process ID. These
 * checks reduce false matches; they do not make concurrent mutation atomic.
 */
static BOOLEAN SmxIsProcessList(PLIST_ENTRY entry, LONG pidDelta) {
    PLIST_ENTRY node = entry;

    /* Cheap rejection first: a real list node is linked to itself by its
     * neighbours. This keeps the expensive walk below off garbage candidates. */
    __try {
        if (!entry->Flink || !entry->Blink)
            return FALSE;
        if (entry->Flink->Blink != entry || entry->Blink->Flink != entry)
            return FALSE;
    }
    __except (EXCEPTION_EXECUTE_HANDLER) {
        return FALSE;
    }

    for (ULONG i = 0; i < 8192; i++) {
        __try {
            ULONG_PTR pid;

            node = node->Flink;
            if (!node || node == entry)
                return FALSE;

            pid = *(ULONG_PTR*)((PUCHAR)node + pidDelta);
            if (pid == 4)              /* System */
                return TRUE;

            if (!node->Flink)
                return FALSE;
        }
        __except (EXCEPTION_EXECUTE_HANDLER) {
            return FALSE;
        }
    }
    return FALSE;
}

/* Probe nearby aligned fields for a candidate ActiveProcessLinks entry.
 * Use the process ID as an anchor and require list checks that include PID 4.
 * This relies on Windows-internal layout assumptions that may change.
 */
static ULONG_PTR SmxLinkOffset(PEPROCESS process) {
    PUCHAR base = (PUCHAR)process;
    ULONG_PTR pid = (ULONG_PTR)PsGetProcessId(process);
    ULONG_PTR pidOffset;
    LONG delta;

    for (pidOffset = 0x80; pidOffset < 0xA40; pidOffset += sizeof(ULONG_PTR)) {
        ULONG_PTR value;

        __try {
            value = *(ULONG_PTR*)(base + pidOffset);
        }
        __except (EXCEPTION_EXECUTE_HANDLER) {
            return 0;
        }
        if (value != pid)
            continue;

        for (delta = -0x40; delta <= 0x40; delta += (LONG)sizeof(ULONG_PTR)) {
            LONG_PTR linkOffset;
            PLIST_ENTRY entry;
            LONG pidDelta;

            if (delta == 0)
                continue;

            linkOffset = (LONG_PTR)pidOffset + delta;
            if (linkOffset < 0x80 || linkOffset >= 0xA40)
                continue;

            entry = (PLIST_ENTRY)(base + linkOffset);
            pidDelta = (LONG)((LONG_PTR)pidOffset - linkOffset);
            if (SmxIsProcessList(entry, pidDelta))
                return (ULONG_PTR)linkOffset;
        }
    }
    return 0;
}

static SMX_HIDDEN* SmxHiddenSlot(ULONG pid) {
    for (int i = 0; i < SMX_HIDE_MAX; i++) {
        if (g_hidden[i].used && g_hidden[i].pid == pid)
            return &g_hidden[i];
    }
    return NULL;
}

/* hide != 0 detaches the process list entry; hide == 0 attempts restoration.
 * A detached entry is self-linked to avoid retaining its former neighbors in
 * the entry itself. Saved neighbor pointers are still used for restoration,
 * so concurrent process exit and PID reuse require careful validation.
 */
static NTSTATUS SmxSetHidden(ULONG pid, BOOLEAN hide) {
    PEPROCESS process = NULL;
    NTSTATUS status;
    SMX_HIDDEN* slot;
    ULONG_PTR linkOffset;
    PLIST_ENTRY entry;

    if (pid == 0)
        return STATUS_INVALID_PARAMETER;

    status = PsLookupProcessByProcessId((HANDLE)(ULONG_PTR)pid, &process);
    if (!NT_SUCCESS(status))
        return status;

    if (!hide) {
        SMX_HIDDEN* found = SmxHiddenSlot(pid);
        if (found) {
            __try {
                found->entry->Flink = found->flink;
                found->entry->Blink = found->blink;
                found->flink->Blink = found->entry;
                found->blink->Flink = found->entry;
            }
            __except (EXCEPTION_EXECUTE_HANDLER) {
                status = GetExceptionCode();
            }
            found->used = FALSE;
            found->pid = 0;
            found->entry = NULL;
            found->flink = NULL;
            found->blink = NULL;
        }
        ObDereferenceObject(process);
        return NT_SUCCESS(status) ? STATUS_SUCCESS : status;
    }

    /* Already hidden by us: success, nothing to do. Validate the remembered
     * entry first - the EPROCESS may have been freed and the PID reused, in
     * which case the slot is stale and must not short-circuit a real hide. */
    slot = SmxHiddenSlot(pid);
    if (slot) {
        BOOLEAN stillDetached = FALSE;
        __try {
            stillDetached = (slot->entry != NULL && slot->entry->Flink == slot->entry);
        }
        __except (EXCEPTION_EXECUTE_HANDLER) {
            stillDetached = FALSE;
        }
        if (stillDetached) {
            ObDereferenceObject(process);
            return STATUS_SUCCESS;
        }
        slot->used = FALSE;
        slot->pid = 0;
        slot->entry = NULL;
        slot->flink = NULL;
        slot->blink = NULL;
    }

    linkOffset = SmxLinkOffset(process);
    if (!linkOffset) {
        ObDereferenceObject(process);
        return STATUS_NOT_FOUND;
    }

    slot = NULL;
    for (int i = 0; i < SMX_HIDE_MAX; i++) {
        if (!g_hidden[i].used) {
            slot = &g_hidden[i];
            break;
        }
    }
    if (!slot) {
        ObDereferenceObject(process);
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    entry = (PLIST_ENTRY)((PUCHAR)process + linkOffset);

    /* Never unlink System, and never touch an entry that is already detached. */
    if (pid == 4) {
        ObDereferenceObject(process);
        return STATUS_INVALID_PARAMETER;
    }
    if (entry->Flink == entry) {
        ObDereferenceObject(process);
        return STATUS_SUCCESS;
    }

    __try {
        slot->flink = entry->Flink;
        slot->blink = entry->Blink;
        entry->Flink->Blink = entry->Blink;
        entry->Blink->Flink = entry->Flink;
        entry->Flink = entry;
        entry->Blink = entry;
        slot->entry = entry;
        slot->pid = pid;
        slot->used = TRUE;
    }
    __except (EXCEPTION_EXECUTE_HANDLER) {
        status = GetExceptionCode();
    }

    ObDereferenceObject(process);
    return NT_SUCCESS(status) ? STATUS_SUCCESS : status;
}

// ---------------------------------------------------------------- channel
//
// No device object, no DOS link, no registry value. The payload owns one named
// section plus a request and a reply event, all created inside
// \BaseNamedObjects so a user process can reach them through "Global\...".
// Names come from the boot id, so a stale instance from an earlier mapping is
// found by collision instead of being stacked on top of.

NTKERNELAPI
NTSTATUS
MmMapViewInSystemSpace(
    PVOID Section,
    PVOID* MappedBase,
    PSIZE_T ViewSize
);

static PKEVENT       g_reqEvent = NULL;
static PKEVENT       g_repEvent = NULL;
static PVOID         g_chanView = NULL;
static PSMX_CHANNEL  g_chan     = NULL;
static PUCHAR        g_xfer     = NULL;

/* The names live only while a handle is open. Closing the last handle makes the
 * object manager unlink the name from \BaseNamedObjects, even if the object
 * itself is still referenced by pointer. Keep these until unload. */
static HANDLE        g_sectionHandle = NULL;
static HANDLE        g_reqHandle     = NULL;
static HANDLE        g_repHandle     = NULL;

static SECURITY_DESCRIPTOR g_chanSd;
static ACL                 g_chanAcl[8];
static SID                 g_everyoneSid = { 1, 1, { 0, 0, 0, 0, 0, 1 }, { 0 } };

static NTSTATUS SmxBuildSd(VOID) {
    NTSTATUS status = RtlCreateSecurityDescriptor(&g_chanSd,
                                                  SECURITY_DESCRIPTOR_REVISION);
    if (!NT_SUCCESS(status)) return status;
    status = RtlCreateAcl((PACL)g_chanAcl, sizeof(g_chanAcl), ACL_REVISION);
    if (!NT_SUCCESS(status)) return status;
    /* One ACE covers both object kinds; the unused bits are ignored per type. */
    status = RtlAddAccessAllowedAce((PACL)g_chanAcl, ACL_REVISION,
                                    SECTION_ALL_ACCESS | EVENT_ALL_ACCESS,
                                    &g_everyoneSid);
    if (!NT_SUCCESS(status)) return status;
    return RtlSetDaclSecurityDescriptor(&g_chanSd, TRUE, (PACL)g_chanAcl, FALSE);
}

/* "\BaseNamedObjects\" + 8 uppercase hex digits. No readable prefix: the
 * name itself is a fingerprint if it says what it is. */
static VOID SmxBuildName(WCHAR* out, USHORT capacity, ULONG token) {
    static const WCHAR hex[] = L"0123456789ABCDEF";
    static const WCHAR root[] = L"\\BaseNamedObjects\\";
    USHORT at = 0;
    for (USHORT i = 0; root[i] && at + 1 < capacity; i++) out[at++] = root[i];
    for (int shift = 28; shift >= 0 && at + 1 < capacity; shift -= 4)
        out[at++] = hex[(token >> shift) & 0xFu];
    out[at] = L'\0';
}

static NTSTATUS SmxOpenOrCreateEvent(UNICODE_STRING* name, PKEVENT* out,
                                     PHANDLE outHandle) {
    OBJECT_ATTRIBUTES attributes;
    HANDLE handle = NULL;
    NTSTATUS status;

    *outHandle = NULL;
    InitializeObjectAttributes(&attributes, name,
        OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, NULL, &g_chanSd);

    status = ZwCreateEvent(&handle, EVENT_ALL_ACCESS, &attributes,
                           SynchronizationEvent, FALSE);
    if (status == STATUS_OBJECT_NAME_COLLISION)
        status = ZwOpenEvent(&handle, EVENT_ALL_ACCESS, &attributes);
    if (!NT_SUCCESS(status)) return status;

    /* NULL object type is legal for a kernel handle: the handle table entry
     * already carries the type. */
    status = ObReferenceObjectByHandle(handle, EVENT_ALL_ACCESS, NULL,
                                       KernelMode, (PVOID*)out, NULL);
    if (!NT_SUCCESS(status)) {
        ZwClose(handle);
        return status;
    }

    /* Deliberately not closed: the open handle is what keeps the name alive. */
    *outHandle = handle;
    return STATUS_SUCCESS;
}

// ---------------------------------------------------------------- request

static VOID SmxExecute(PSMX_CHANNEL c) {
    NTSTATUS status = STATUS_INVALID_PARAMETER;

    __try {
        switch (c->op) {
        case SMX_OP_READ:
            if (c->size == 0 || c->size > SMX_MAX_TRANSFER) break;
            status = ReadTargetMemory(c->pid, c->address, g_xfer, (SIZE_T)c->size);
            if (NT_SUCCESS(status))
                RtlCopyMemory(c->data, g_xfer, c->size);
            break;

        case SMX_OP_WRITE:
            if (c->size == 0 || c->size > SMX_MAX_TRANSFER) break;
            RtlCopyMemory(g_xfer, c->data, c->size);
            status = WriteTargetMemory(c->pid, c->address, g_xfer, (SIZE_T)c->size);
            break;

        case SMX_OP_BASE: {
            ULONG_PTR base = 0;
            status = GetTargetImageBase(c->pid, &base);
            if (NT_SUCCESS(status)) c->result = base;
            break;
        }

        case SMX_OP_PEB: {
            PEPROCESS process = NULL;
            status = PsLookupProcessByProcessId((HANDLE)(ULONG_PTR)c->pid, &process);
            if (NT_SUCCESS(status)) {
                PPEB peb = PsGetProcessPeb(process);
                ObDereferenceObject(process);
                if (!peb) status = STATUS_UNSUCCESSFUL;
                else c->result = (ULONG_PTR)peb;
            }
            break;
        }

        case SMX_OP_REGION: {
            PEPROCESS process = NULL;
            status = PsLookupProcessByProcessId((HANDLE)(ULONG_PTR)c->pid, &process);
            if (NT_SUCCESS(status)) {
                HANDLE h = NULL;
                status = ObOpenObjectByPointer(process, OBJ_KERNEL_HANDLE, NULL,
                    PROCESS_QUERY_INFORMATION, *PsProcessType, KernelMode, &h);
                if (NT_SUCCESS(status)) {
                    SMX_MBI mbi;
                    SIZE_T ret = 0;
                    PSMX_REGION out = (PSMX_REGION)c->data;
                    RtlZeroMemory(&mbi, sizeof(mbi));
                    status = ZwQueryVirtualMemory(h, (PVOID)c->address,
                        MEMORY_BASIC_INFORMATION_CLASS_, &mbi, sizeof(mbi), &ret);
                    if (NT_SUCCESS(status)) {
                        out->base = (ULONG_PTR)mbi.BaseAddress;
                        out->size = mbi.RegionSize;
                        out->state = mbi.State;
                        out->protect = mbi.Protect;
                        out->type = mbi.Type;
                        out->pad = 0;
                    }
                    ZwClose(h);
                }
                ObDereferenceObject(process);
            }
            break;
        }

        case SMX_OP_BATCH: {
            /* Every bound is proven before use: count <= output budget and
             * total + count <= the transfer cap, so no offset can wrap. */
            if (c->count == 0 || c->count > SMX_BATCH_MAX ||
                c->total > SMX_MAX_TRANSFER ||
                c->count > SMX_MAX_TRANSFER - c->total) break;

            PEPROCESS process = NULL;
            status = PsLookupProcessByProcessId((HANDLE)(ULONG_PTR)c->pid, &process);
            if (NT_SUCCESS(status)) {
                RtlZeroMemory(c->data, c->total);
                RtlZeroMemory(c->flags, c->count);
                for (ULONG i = 0; i < c->count; i++) {
                    PSMX_BITEM it = &c->items[i];
                    if (it->size == 0 || it->offset > c->total ||
                        it->size > c->total - it->offset) continue;
                    SIZE_T transferred = 0;
                    NTSTATUS one = CopyCrossProcess(process, it->address,
                        PsGetCurrentProcess(), (ULONG_PTR)(g_xfer + it->offset),
                        (SIZE_T)it->size, &transferred);
                    if (NT_SUCCESS(one) && transferred == it->size) {
                        c->flags[i] = 1;
                        RtlCopyMemory(c->data + it->offset,
                                      g_xfer + it->offset, it->size);
                    }
                }
                ObDereferenceObject(process);
                status = STATUS_SUCCESS;
            }
            break;
        }

        case SMX_OP_HIDE:
            status = SmxSetHidden(c->pid, c->aux != 0);
            break;

        case SMX_OP_ALLOC: {
            ULONG_PTR allocated = 0;
            if (c->size == 0) break;
            status = AllocateInTarget(c->pid, (SIZE_T)c->size,
                                      (ULONG)c->address, &allocated);
            if (NT_SUCCESS(status)) c->result = allocated;
            break;
        }

        case SMX_OP_CONTEXT:
            if (c->aux == 0) break;
            status = GetThreadContextInfo((ULONG)c->aux, (PSMX_CTX)c->data);
            break;

        default:
            break;
        }
    }
    __except (EXCEPTION_EXECUTE_HANDLER) {
        status = GetExceptionCode();
    }

    c->status = status;
}

static VOID SmxServe(PVOID context) {
    UNREFERENCED_PARAMETER(context);

    for (;;) {
        KeWaitForSingleObject(g_reqEvent, Executive, KernelMode, FALSE, NULL);

        /* A request that was never published (state != 1) is a stale wakeup. */
        if (InterlockedCompareExchange(&g_chan->state, 1, 1) != 1)
            continue;

        SmxExecute(g_chan);

        InterlockedExchange(&g_chan->state, 2);
        KeSetEvent(g_repEvent, IO_NO_INCREMENT, FALSE);
    }
}

// ---------------------------------------------------------------- init

static VOID SmxChannelClose(VOID) {
    if (g_repEvent) { ObDereferenceObject(g_repEvent); g_repEvent = NULL; }
    if (g_reqEvent) { ObDereferenceObject(g_reqEvent); g_reqEvent = NULL; }
    if (g_repHandle) { ZwClose(g_repHandle); g_repHandle = NULL; }
    if (g_reqHandle) { ZwClose(g_reqHandle); g_reqHandle = NULL; }
    if (g_sectionHandle) { ZwClose(g_sectionHandle); g_sectionHandle = NULL; }
    g_chanView = NULL;
    g_chan = NULL;
    if (g_xfer) { ExFreePoolWithTag(g_xfer, 'sFtN'); g_xfer = NULL; }
}

static NTSTATUS SmxChannelCreate(VOID) {
    WCHAR nameBuf[64];
    UNICODE_STRING sectionName, requestName, replyName;
    OBJECT_ATTRIBUTES attributes;
    LARGE_INTEGER maxSize;
    PVOID section = NULL;
    SIZE_T viewSize = 0;
    ULONG bootId = 0;
    NTSTATUS status;

    status = ReadBootId(&bootId);
    if (!NT_SUCCESS(status) || bootId == 0)
        return STATUS_UNSUCCESSFUL;

    const ULONG token = SmxToken(bootId);
    status = SmxBuildSd();
    if (!NT_SUCCESS(status)) return status;

    g_xfer = (PUCHAR)ExAllocatePoolWithTag(NonPagedPool, SMX_MAX_TRANSFER, 'sFtN');
    if (!g_xfer) return STATUS_INSUFFICIENT_RESOURCES;

    SmxBuildName(nameBuf, 64, token);
    RtlInitUnicodeString(&sectionName, nameBuf);
    InitializeObjectAttributes(&attributes, &sectionName,
        OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, NULL, &g_chanSd);

    maxSize.QuadPart = SMX_CHANNEL_SIZE;
    status = ZwCreateSection(&g_sectionHandle, SECTION_ALL_ACCESS, &attributes,
                             &maxSize, PAGE_READWRITE, SEC_COMMIT, NULL);
    if (status == STATUS_OBJECT_NAME_COLLISION) {
        /* Another instance this boot already owns the channel. Refuse to
         * serve: two writers on one request event would interleave replies. */
        return STATUS_ALREADY_REGISTERED;
    }
    if (!NT_SUCCESS(status)) return status;

    status = ObReferenceObjectByHandle(g_sectionHandle, SECTION_ALL_ACCESS,
                                       NULL, KernelMode, (PVOID*)&section, NULL);
    if (!NT_SUCCESS(status)) { SmxChannelClose(); return status; }

    status = MmMapViewInSystemSpace(section, &g_chanView, &viewSize);
    ObDereferenceObject(section);
    if (!NT_SUCCESS(status)) { SmxChannelClose(); return status; }
    if (viewSize < SMX_CHANNEL_SIZE) {
        SmxChannelClose();
        return STATUS_BUFFER_TOO_SMALL;
    }

    g_chan = (PSMX_CHANNEL)g_chanView;
    RtlZeroMemory(g_chan, SMX_CHANNEL_SIZE);

    SmxBuildName(nameBuf, 64, token ^ 0x5A5A5A5AUL);
    RtlInitUnicodeString(&requestName, nameBuf);
    status = SmxOpenOrCreateEvent(&requestName, &g_reqEvent, &g_reqHandle);
    if (!NT_SUCCESS(status)) { SmxChannelClose(); return status; }

    SmxBuildName(nameBuf, 64, token ^ 0xA5A5A5A5UL);
    RtlInitUnicodeString(&replyName, nameBuf);
    status = SmxOpenOrCreateEvent(&replyName, &g_repEvent, &g_repHandle);
    if (!NT_SUCCESS(status)) SmxChannelClose();
    return status;
}

static VOID SmxBootstrap(PVOID context) {
    UNREFERENCED_PARAMETER(context);

    NTSTATUS status = SmxChannelCreate();
    if (NT_SUCCESS(status))
        SmxServe(NULL);

    PsTerminateSystemThread(STATUS_SUCCESS);
}

// ---------------------------------------------------------------- entry

NTSTATUS DriverEntry(PVOID parameterOne, PVOID parameterTwo) {
    UNREFERENCED_PARAMETER(parameterOne);
    UNREFERENCED_PARAMETER(parameterTwo);

    HANDLE thread = NULL;
    NTSTATUS status = PsCreateSystemThread(&thread, THREAD_ALL_ACCESS,
        NULL, NULL, NULL, SmxBootstrap, NULL);
    if (!NT_SUCCESS(status))
        return status;

    ZwClose(thread);
    return STATUS_SUCCESS;
}
