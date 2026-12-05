// kmem.sys — kernel read/write for the external GI client.
//
// What this exists to defeat:
//   HoYoKProtect installs an ObRegisterCallbacks pre-operation handler that
//   strips PROCESS_VM_READ / PROCESS_VM_WRITE / PROCESS_CREATE_THREAD from
//   every user-mode handle opened on GenshinImpact.exe. Anything that goes
//   through OpenProcess + ReadProcessMemory is dead on arrival, no matter how
//   the caller is signed or elevated.
//
//   A kernel driver never asks for a handle. PsLookupProcessByProcessId hands
//   back the EPROCESS, and MmCopyVirtualMemory copies across address spaces
//   from ring 0. There is no handle open to strip, no NtReadVirtualMemory call
//   to filter, and nothing for the callback to see.
//
// Secondary surfaces this closes:
//   - no symbolic link, so there is no \DosDevices entry to enumerate
//   - device object is opened through \GLOBALROOT\Device\..., not a link
//   - module and region enumeration happen inside the driver through a kernel
//     handle opened with OBJ_KERNEL_HANDLE, which the AC's callback skips
//
// Self-hiding from PsLoadedModuleList was removed: on current Windows builds
// the loader entry layout differs from the old KLDR_DATA_TABLE_ENTRY shape and
// unlinking it corrupts the InLoadOrder list. That produced bugcheck 0x139 (3)
// on every load. Do not restore it without verifying the entry layout first.
//
// Build: driver/build.ps1   Load: driver/sign-load.ps1

#include <ntifs.h>
#include <ntimage.h>
#include "../include/proto.h"

// ── imports not declared by every WDK header set ─────────────────────────────
extern NTSTATUS NTAPI MmCopyVirtualMemory(
    PEPROCESS SourceProcess, PVOID SourceAddress,
    PEPROCESS TargetProcess, PVOID TargetAddress,
    SIZE_T BufferSize, KPROCESSOR_MODE PreviousMode,
    PSIZE_T ReturnSize);

extern NTSTATUS NTAPI ObDuplicateObject(
    PEPROCESS SourceProcess, HANDLE SourceHandle,
    PEPROCESS TargetProcess, PHANDLE TargetHandle,
    ACCESS_MASK DesiredAccess, ULONG HandleAttributes, ULONG Options,
    KPROCESSOR_MODE PreviousMode);

#ifndef DUPLICATE_SAME_ACCESS
#define DUPLICATE_SAME_ACCESS 0x2
#endif

static PDEVICE_OBJECT g_device = NULL;

// Kernel headers do not pull the winnt.h spellings of these; the values are
// fixed by the memory manager ABI.
#ifndef PROCESS_QUERY_INFORMATION
#define PROCESS_QUERY_INFORMATION 0x0400
#endif
#ifndef MEM_IMAGE
#define MEM_IMAGE 0x1000000
#endif
#define KM_MBI       0   // MemoryBasicInformation
#define KM_MAPPEDFN  2   // MemoryMappedFilenameInformation

// ── small helpers ────────────────────────────────────────────────────────────
static BOOLEAN km_in_user_range(ULONG64 addr, ULONG64 len) {
    if (!addr || !len) return FALSE;
    if (len > KM_MAX_TRANSFER) return FALSE;
    if (addr + len < addr) return FALSE;                 // overflow
    if (addr >= (ULONG64)(ULONG_PTR)MmUserProbeAddress) return FALSE;
    return TRUE;
}

static ULONG km_ascii_len(const char* s) {
    ULONG n = 0;
    while (n < KM_NAME_MAX && s[n]) ++n;
    return n;
}

static NTSTATUS km_open_proc(ULONG pid, ACCESS_MASK access, PHANDLE out) {
    PEPROCESS proc = NULL;
    NTSTATUS st = PsLookupProcessByProcessId((HANDLE)(ULONG_PTR)pid, &proc);
    if (!NT_SUCCESS(st)) return st;
    // OBJ_KERNEL_HANDLE marks this as a kernel open. The AC's callback checks
    // KernelOperation and passes it through; blocking kernel opens would break
    // the memory manager itself.
    st = ObOpenObjectByPointer(proc, OBJ_KERNEL_HANDLE, NULL, access,
                               *PsProcessType, KernelMode, out);
    ObDereferenceObject(proc);
    return st;
}

// ── physical read ────────────────────────────────────────────────────────────
// HoYoKProtect maps the decrypted metadata and the il2cpp class table outside
// the VAD: VirtualQuery reports the range as MEM_FREE, and MmCopyVirtualMemory
// fails on the pages that are not resident. The page tables still describe the
// mapping, so translate through CR3 and copy from the physical frame.

#define KM_PTE_PRESENT 0x1ull
#define KM_PTE_LARGE   0x80ull
#define KM_PFN_MASK    0x000FFFFFFFFFF000ull

// Physical access. MmCopyMemory(MM_COPY_MEMORY_PHYSICAL) walks the PFN and
// copies the frame without the caller having to map it; on current Windows
// builds this is the only primitive that reliably covers page-table pages.
// (MmMapIoSpace fails for them and MmGetVirtualForPhysical can return a VA
// from an unrelated process context.)
static ULONG km_phys_read8(ULONG64 pa, PULONG64 out) {
    MM_COPY_ADDRESS src;
    src.PhysicalAddress.QuadPart = (LONGLONG)pa;
    SIZE_T got = 0;
    NTSTATUS st = MmCopyMemory(out, src, sizeof *out, MM_COPY_MEMORY_PHYSICAL, &got);
    if (NT_SUCCESS(st) && got == sizeof *out) return 1;

    const ULONG64 page = pa & ~0xFFFull;
    const ULONG64 off  = pa & 0xFFFull;
    PHYSICAL_ADDRESS ph;
    ph.QuadPart = (LONGLONG)page;

    PVOID va = MmMapIoSpace(ph, PAGE_SIZE, MmCached);
    if (va) {
        *out = *(PULONG64)((PUCHAR)va + off);
        MmUnmapIoSpace(va, PAGE_SIZE);
        return 2;
    }
    va = MmGetVirtualForPhysical(ph);
    if (!va) return 0;
    *out = *(PULONG64)((PUCHAR)va + off);
    return 3;
}

// Returns the physical address of va and the size of the mapping it lands in
// (4 KB, 2 MB or 1 GB), so the caller copies whole pages.
static NTSTATUS km_walk(ULONG64 cr3, ULONG64 va, PULONG64 pa, PULONG64 span,
                        KM_PROBE* dbg) {
    ULONG64 e = 0;

    if (!km_phys_read8(cr3 + ((va >> 39) & 0x1FF) * 8, &e) || !(e & KM_PTE_PRESENT)) {
        if (dbg) { dbg->stage = 1; dbg->pml4e = e; }
        return STATUS_NOT_FOUND;
    }
    if (dbg) dbg->pml4e = e;
    if (!km_phys_read8((e & KM_PFN_MASK) + ((va >> 30) & 0x1FF) * 8, &e) || !(e & KM_PTE_PRESENT)) {
        if (dbg) { dbg->stage = 2; dbg->pdpte = e; }
        return STATUS_NOT_FOUND;
    }
    if (dbg) dbg->pdpte = e;
    if (e & KM_PTE_LARGE) {
        *pa = (e & 0x000FFFFFC0000000ull) + (va & 0x3FFFFFFFull);
        *span = 0x40000000ull;
        if (dbg) dbg->stage = 5;
        return STATUS_SUCCESS;
    }
    if (!km_phys_read8((e & KM_PFN_MASK) + ((va >> 21) & 0x1FF) * 8, &e) || !(e & KM_PTE_PRESENT)) {
        if (dbg) { dbg->stage = 3; dbg->pde = e; }
        return STATUS_NOT_FOUND;
    }
    if (dbg) dbg->pde = e;
    if (e & KM_PTE_LARGE) {
        *pa = (e & 0x000FFFFFFFE00000ull) + (va & 0x1FFFFFull);
        *span = 0x200000ull;
        if (dbg) dbg->stage = 5;
        return STATUS_SUCCESS;
    }
    if (!km_phys_read8((e & KM_PFN_MASK) + ((va >> 12) & 0x1FF) * 8, &e) || !(e & KM_PTE_PRESENT)) {
        if (dbg) { dbg->stage = 4; dbg->pte = e; }
        return STATUS_NOT_FOUND;
    }
    if (dbg) dbg->pte = e;
    *pa = (e & KM_PFN_MASK) + (va & 0xFFFull);
    *span = 0x1000ull;
    if (dbg) dbg->stage = 5;
    return STATUS_SUCCESS;
}

static NTSTATUS km_va_to_pa(PEPROCESS proc, ULONG64 va, PULONG64 pa, PULONG64 span,
                            KM_PROBE* dbg) {
    // EPROCESS.DirectoryTableBase is 0x28, UserDirectoryTableBase 0x158. The
    // low 12 bits of a saved CR3 carry the PCID and must be dropped before the
    // value is used as a page-table physical address.
    const ULONG64 cr3_k = *(PULONG64)((PUCHAR)proc + 0x28) & ~0xFFFull;
    const ULONG64 cr3_u = *(PULONG64)((PUCHAR)proc + 0x158) & ~0xFFFull;
    if (dbg) { dbg->cr3 = cr3_k; dbg->cr3_user = cr3_u; }

    // KVA shadow keeps a separate user-mode page table. A mapping created only
    // for the game's user-mode code (as HoYoKProtect does) exists there and not
    // in the kernel table, so walk the user table first.
    if (cr3_u) {
        NTSTATUS st = km_walk(cr3_u, va, pa, span, dbg);
        if (NT_SUCCESS(st)) return st;
    }
    return km_walk(cr3_k, va, pa, span, dbg);
}

// Read a run of bytes straight from the target's physical frames, bypassing
// the VAD and the memory manager's fault path entirely.
static NTSTATUS km_read_phys(ULONG pid, ULONG64 addr, PVOID dst, SIZE_T len) {
    PEPROCESS proc = NULL;
    NTSTATUS st = PsLookupProcessByProcessId((HANDLE)(ULONG_PTR)pid, &proc);
    if (!NT_SUCCESS(st)) return st;

    PUCHAR out = (PUCHAR)dst;
    SIZE_T done = 0;
    st = STATUS_SUCCESS;

    while (done < len) {
        const ULONG64 va = addr + done;
        ULONG64 pa = 0, span = 0;
        st = km_va_to_pa(proc, va, &pa, &span, NULL);
        if (!NT_SUCCESS(st)) break;

        const ULONG64 page_left = span - (va & (span - 1));
        SIZE_T chunk = (SIZE_T)((len - done) < page_left ? (len - done) : page_left);

        MM_COPY_ADDRESS src;
        src.PhysicalAddress.QuadPart = (LONGLONG)pa;
        SIZE_T got = 0;
        NTSTATUS cst = MmCopyMemory(out + done, src, chunk,
                                    MM_COPY_MEMORY_PHYSICAL, &got);
        if (!NT_SUCCESS(cst) || got != chunk) {
            st = NT_SUCCESS(cst) ? STATUS_PARTIAL_COPY : cst;
            break;
        }
        done += chunk;
    }

    ObDereferenceObject(proc);
    return (done == len) ? STATUS_SUCCESS : (NT_SUCCESS(st) ? STATUS_PARTIAL_COPY : st);
}

// ── read / write ─────────────────────────────────────────────────────────────
static NTSTATUS km_probe(ULONG pid, ULONG64 va, KM_PROBE* out) {
    RtlZeroMemory(out, sizeof *out);
    PEPROCESS proc = NULL;
    NTSTATUS st = PsLookupProcessByProcessId((HANDLE)(ULONG_PTR)pid, &proc);
    if (!NT_SUCCESS(st)) return st;

    ULONG64 pa = 0, span = 0;
    st = km_va_to_pa(proc, va, &pa, &span, out);
    ObDereferenceObject(proc);

    out->pa = pa;
    out->span = span;
    out->status = (ULONG)st;

    // Read the same PML4 slot twice more, immediately, to separate a broken
    // physical accessor from a page table that is genuinely changing.
    const ULONG64 slot = out->cr3 + ((va >> 39) & 0x1FF) * 8;
    out->src1 = km_phys_read8(slot, &out->pml4e2);
    out->src2 = km_phys_read8(slot, &out->pml4e3);
    return st;
}

static NTSTATUS km_read(ULONG pid, ULONG64 addr, PVOID dst, SIZE_T len) {
    if (!km_in_user_range(addr, len)) return STATUS_INVALID_PARAMETER;
    PEPROCESS proc = NULL;
    NTSTATUS st = PsLookupProcessByProcessId((HANDLE)(ULONG_PTR)pid, &proc);
    if (!NT_SUCCESS(st)) return st;

    SIZE_T got = 0;
    __try {
        st = MmCopyVirtualMemory(proc, (PVOID)(ULONG_PTR)addr,
                                 PsGetCurrentProcess(), dst, len,
                                 KernelMode, &got);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        st = STATUS_ACCESS_VIOLATION;
    }
    ObDereferenceObject(proc);
    if (NT_SUCCESS(st) && got == len) return st;

    // Hidden mapping or non-resident page: the copy above cannot see it.
    st = km_read_phys(pid, addr, dst, len);
    return st;
}

static NTSTATUS km_write(ULONG pid, ULONG64 addr, const VOID* src, SIZE_T len) {
    if (!km_in_user_range(addr, len)) return STATUS_INVALID_PARAMETER;
    PEPROCESS proc = NULL;
    NTSTATUS st = PsLookupProcessByProcessId((HANDLE)(ULONG_PTR)pid, &proc);
    if (!NT_SUCCESS(st)) return st;

    SIZE_T put = 0;
    __try {
        st = MmCopyVirtualMemory(PsGetCurrentProcess(), (PVOID)src,
                                 proc, (PVOID)(ULONG_PTR)addr, len,
                                 KernelMode, &put);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        st = STATUS_ACCESS_VIOLATION;
    }
    ObDereferenceObject(proc);
    if (NT_SUCCESS(st) && put != len) st = STATUS_PARTIAL_COPY;
    return st;
}

// ── region walk ──────────────────────────────────────────────────────────────
// Fills out[] with up to max entries starting at `start`. Returns the number
// written through *count. Used by the metadata scan so the client never needs
// VirtualQueryEx on a protected process.
static NTSTATUS km_regions(ULONG pid, ULONG64 start, ULONG max,
                           KM_REGION* out, ULONG* count) {
    *count = 0;
    HANDLE h = NULL;
    NTSTATUS st = km_open_proc(pid, PROCESS_QUERY_INFORMATION, &h);
    if (!NT_SUCCESS(st)) return st;

    const ULONG64 kStop = 0x00007FFFFFFEFFFFull;
    ULONG64 addr = start ? start : 0x10000;
    ULONG n = 0;
    NTSTATUS last = STATUS_SUCCESS;

    while (addr < kStop && n < max) {
        MEMORY_BASIC_INFORMATION mbi;
        SIZE_T ret = 0;
        last = ZwQueryVirtualMemory(h, (PVOID)(ULONG_PTR)addr,
                                    KM_MBI, &mbi,
                                    sizeof mbi, &ret);
        if (!NT_SUCCESS(last)) break;

        ULONG64 base = (ULONG64)(ULONG_PTR)mbi.BaseAddress;
        ULONG64 size = (ULONG64)mbi.RegionSize;
        if (!size) break;

        out[n].base    = base;
        out[n].size    = size;
        out[n].protect = mbi.Protect;
        out[n].type    = mbi.Type;
        ++n;

        ULONG64 next = base + size;
        if (next <= addr) break;
        addr = next;
    }

    ZwClose(h);
    *count = n;
    return (n || NT_SUCCESS(last)) ? STATUS_SUCCESS : last;
}

// ── mapped-file name helper ──────────────────────────────────────────────────
static BOOLEAN km_leaf_equals(const UNICODE_STRING* full, const char* ascii) {
    if (!full || !full->Buffer || full->Length < sizeof(WCHAR)) return FALSE;
    USHORT n = (USHORT)(full->Length / sizeof(WCHAR));
    USHORT i = n;
    while (i > 0 && full->Buffer[i - 1] != L'\\') --i;

    ULONG want = km_ascii_len(ascii);
    if ((ULONG)(n - i) != want) return FALSE;

    for (ULONG k = 0; k < want; ++k) {
        WCHAR a = full->Buffer[i + k];
        char  b = ascii[k];
        if (a >= L'A' && a <= L'Z') a = (WCHAR)(a + 32);
        if (b >= 'A' && b <= 'Z') b = (char)(b + 32);
        if (a != (WCHAR)b) return FALSE;
    }
    return TRUE;
}

// ── module lookup ────────────────────────────────────────────────────────────
// Walks the target's committed regions, asks the memory manager for the mapped
// file name behind every image section, and matches the leaf. This never
// touches the PEB loader list, so a client that hides GameAssembly.dll from
// Ldr still shows up here — the section object is what the mapping is.
static NTSTATUS km_find_module(ULONG pid, const char* name, KM_MODULE* out) {
    if (!km_ascii_len(name)) return STATUS_INVALID_PARAMETER;
    out->base = 0;
    out->size = 0;

    HANDLE h = NULL;
    NTSTATUS st = km_open_proc(pid, PROCESS_QUERY_INFORMATION, &h);
    if (!NT_SUCCESS(st)) return st;

    const ULONG64 kStop = 0x00007FFFFFFEFFFFull;
    ULONG64 addr = 0x10000;
    NTSTATUS last = STATUS_SUCCESS;
    BOOLEAN found = FALSE;

    while (addr < kStop) {
        MEMORY_BASIC_INFORMATION mbi;
        SIZE_T ret = 0;
        last = ZwQueryVirtualMemory(h, (PVOID)(ULONG_PTR)addr,
                                    KM_MBI, &mbi,
                                    sizeof mbi, &ret);
        if (!NT_SUCCESS(last)) break;

        ULONG64 base = (ULONG64)(ULONG_PTR)mbi.BaseAddress;
        ULONG64 size = (ULONG64)mbi.RegionSize;
        if (!size) break;

        if (mbi.Type == (ULONG)MEM_IMAGE && mbi.State == MEM_COMMIT) {
            // 0x800 covers the longest NT path we care about. The query wants
            // room for a UNICODE_STRING header plus the string itself.
            UCHAR fbuf[0x800];
            SIZE_T fret = 0;
            NTSTATUS fst = ZwQueryVirtualMemory(h, (PVOID)(ULONG_PTR)base,
                                                KM_MAPPEDFN,
                                                fbuf, sizeof fbuf, &fret);
            if (NT_SUCCESS(fst)) {
                const UNICODE_STRING* us = (const UNICODE_STRING*)fbuf;
                if (km_leaf_equals(us, name)) {
                    out->base = base;

                    // SizeOfImage from the PE header, not the first section.
                    IMAGE_DOS_HEADER dos;
                    if (NT_SUCCESS(km_read(pid, base, &dos, sizeof dos)) &&
                        dos.e_magic == IMAGE_DOS_SIGNATURE &&
                        dos.e_lfanew > 0 && dos.e_lfanew < 0x1000) {
                        IMAGE_NT_HEADERS64 nt;
                        if (NT_SUCCESS(km_read(pid, base + dos.e_lfanew,
                                               &nt, sizeof nt)) &&
                            nt.Signature == IMAGE_NT_SIGNATURE) {
                            out->size = nt.OptionalHeader.SizeOfImage;
                        }
                    }
                    if (!out->size) out->size = size;
                    found = TRUE;
                    break;
                }
            }
        }

        ULONG64 next = base + size;
        if (next <= addr) break;
        addr = next;
    }

    ZwClose(h);
    if (found) return STATUS_SUCCESS;
    return NT_SUCCESS(last) ? STATUS_NOT_FOUND : last;
}

// Duplicate a full-access handle on the target into the caller's handle table.
// The game's ObRegisterCallbacks handler strips user-mode opens, so this gives
// the injector a usable handle without ever calling OpenProcess on the target.
static NTSTATUS km_grant(ULONG pid, PHANDLE out) {
    PEPROCESS target = NULL;
    NTSTATUS st = PsLookupProcessByProcessId((HANDLE)(ULONG_PTR)pid, &target);
    if (!NT_SUCCESS(st)) return st;

    HANDLE kh = NULL;
    st = ObOpenObjectByPointer(target, OBJ_KERNEL_HANDLE, NULL, PROCESS_ALL_ACCESS,
                               *PsProcessType, KernelMode, &kh);
    ObDereferenceObject(target);
    if (!NT_SUCCESS(st)) return st;

    HANDLE uh = NULL;
    PEPROCESS self = PsGetCurrentProcess();
    st = ObDuplicateObject(self, kh, self, &uh, 0, 0, DUPLICATE_SAME_ACCESS, KernelMode);
    ZwClose(kh);
    if (!NT_SUCCESS(st)) return st;
    *out = uh;
    return STATUS_SUCCESS;
}

// ── IRP handlers ─────────────────────────────────────────────────────────────
static NTSTATUS km_complete(PIRP irp, NTSTATUS status, ULONG_PTR info) {
    irp->IoStatus.Status = status;
    irp->IoStatus.Information = info;
    IoCompleteRequest(irp, IO_NO_INCREMENT);
    return status;
}

static NTSTATUS km_create(PDEVICE_OBJECT dev, PIRP irp) {
    UNREFERENCED_PARAMETER(dev);
    return km_complete(irp, STATUS_SUCCESS, 0);
}

static NTSTATUS km_close(PDEVICE_OBJECT dev, PIRP irp) {
    UNREFERENCED_PARAMETER(dev);
    return km_complete(irp, STATUS_SUCCESS, 0);
}

static NTSTATUS km_control(PDEVICE_OBJECT dev, PIRP irp) {
    UNREFERENCED_PARAMETER(dev);
    PIO_STACK_LOCATION sp = IoGetCurrentIrpStackLocation(irp);
    const ULONG code   = sp->Parameters.DeviceIoControl.IoControlCode;
    const ULONG inlen  = sp->Parameters.DeviceIoControl.InputBufferLength;
    const ULONG outlen = sp->Parameters.DeviceIoControl.OutputBufferLength;
    PVOID buf = irp->AssociatedIrp.SystemBuffer;

    if (!buf || inlen < sizeof(KM_REQ))
        return km_complete(irp, STATUS_INVALID_PARAMETER, 0);

    // Copy the header out before any handler writes the result over offset 0.
    KM_REQ req;
    RtlCopyMemory(&req, buf, sizeof req);

    NTSTATUS st = STATUS_INVALID_DEVICE_REQUEST;
    ULONG_PTR info = 0;

    switch (code) {
    case KM_IOCTL_PING: {
        if (outlen >= sizeof(KM_PING)) {
            KM_PING p;
            p.magic    = KM_PING_MAGIC;
            p.version  = KM_PROTO_VERSION;
            p.build    = 26200;
            p.reserved = 0;
            RtlCopyMemory(buf, &p, sizeof p);
            info = sizeof p;
            st = STATUS_SUCCESS;
        }
        break;
    }
    case KM_IOCTL_READ: {
        if (req.size && outlen >= req.size) {
            st = km_read(req.pid, req.addr, buf, (SIZE_T)req.size);
            if (NT_SUCCESS(st)) info = (ULONG_PTR)req.size;
        }
        break;
    }
    case KM_IOCTL_WRITE: {
        if (req.size && req.size <= KM_MAX_TRANSFER &&
            inlen >= sizeof(KM_REQ) + req.size) {
            st = km_write(req.pid, req.addr,
                          (PUCHAR)buf + sizeof(KM_REQ), (SIZE_T)req.size);
            if (NT_SUCCESS(st)) info = (ULONG_PTR)req.size;
        }
        break;
    }
    case KM_IOCTL_HANDLE: {
        if (outlen >= sizeof(HANDLE)) {
            HANDLE uh = NULL;
            st = km_grant(req.pid, &uh);
            if (NT_SUCCESS(st)) {
                RtlCopyMemory(buf, &uh, sizeof uh);
                info = sizeof uh;
            }
        }
        break;
    }
    case KM_IOCTL_MODULE: {
        if (outlen >= sizeof(KM_MODULE)) {
            KM_MODULE m;
            st = km_find_module(req.pid, req.name, &m);
            if (NT_SUCCESS(st)) {
                RtlCopyMemory(buf, &m, sizeof m);
                info = sizeof m;
            }
        }
        break;
    }
    case KM_IOCTL_REGIONS: {
        ULONG max = (ULONG)req.size;
        ULONG fit = outlen / (ULONG)sizeof(KM_REGION);
        if (max > fit) max = fit;
        if (max) {
            ULONG n = 0;
            st = km_regions(req.pid, req.addr, max, (KM_REGION*)buf, &n);
            if (NT_SUCCESS(st)) info = (ULONG_PTR)n * sizeof(KM_REGION);
        }
        break;
    }
    case KM_IOCTL_PROBE: {
        if (outlen >= sizeof(KM_PROBE)) {
            KM_PROBE p;
            km_probe(req.pid, req.addr, &p);
            RtlCopyMemory(buf, &p, sizeof p);
            info = sizeof p;
            st = STATUS_SUCCESS;
        }
        break;
    }
    default:
        break;
    }

    return km_complete(irp, st, info);
}

// ── unload ───────────────────────────────────────────────────────────────────
static VOID km_unload(PDRIVER_OBJECT drv) {
    if (g_device) {
        IoDeleteDevice(g_device);
        g_device = NULL;
    }
    UNREFERENCED_PARAMETER(drv);
}

// ── entry ────────────────────────────────────────────────────────────────────
NTSTATUS DriverEntry(PDRIVER_OBJECT drv, PUNICODE_STRING registry) {
    UNREFERENCED_PARAMETER(registry);

    UNICODE_STRING name;
    RtlInitUnicodeString(&name, KM_DEVICE_PATH);

    NTSTATUS st = IoCreateDevice(drv, 0, &name, FILE_DEVICE_UNKNOWN,
                                 FILE_DEVICE_SECURE_OPEN, FALSE, &g_device);
    if (!NT_SUCCESS(st)) return st;

    g_device->Flags |= DO_BUFFERED_IO;

    drv->MajorFunction[IRP_MJ_CREATE]         = km_create;
    drv->MajorFunction[IRP_MJ_CLOSE]          = km_close;
    drv->MajorFunction[IRP_MJ_DEVICE_CONTROL] = km_control;
    drv->DriverUnload                         = km_unload;

    return STATUS_SUCCESS;
}
