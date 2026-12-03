// proto.h — wire format shared by kmem.sys and the user-mode client.
// Plain C, no CRT dependency: the driver includes this after <ntifs.h>,
// the client includes it after <windows.h>.
#pragma once

#ifdef _KERNEL_MODE
typedef unsigned char      km_u8;
typedef unsigned int       km_u32;
typedef unsigned long long km_u64;
#else
#include <stdint.h>
typedef uint8_t  km_u8;
typedef uint32_t km_u32;
typedef uint64_t km_u64;
#endif

// Device object name. No symbolic link is created — the client opens it via
// \\.\GLOBALROOT\Device\GxKmd, which needs no \DosDevices entry to exist.
// Keeping the link out of the object namespace removes one enumeration target.
#define KM_DEVICE_PATH  L"\\Device\\GxKmd2"
#define KM_DOS_PATH     L"\\\\.\\GLOBALROOT\\Device\\GxKmd2"
#define KM_SERVICE_NAME "GxKmd2"

// IOCTL codes are built by hand so this header stays includable from both
// sides without pulling in winioctl.h / ntddk.h.
//   CTL_CODE(0x22 /*FILE_DEVICE_UNKNOWN*/, fn, 0 /*METHOD_BUFFERED*/, 0)
#define KM_CTL(fn) (0x00220000u | ((km_u32)(fn) << 2))

#define KM_IOCTL_PING      KM_CTL(0x800)
#define KM_IOCTL_READ      KM_CTL(0x801)
#define KM_IOCTL_WRITE     KM_CTL(0x802)
#define KM_IOCTL_MODULE    KM_CTL(0x803)
#define KM_IOCTL_REGIONS   KM_CTL(0x804)
#define KM_IOCTL_HIDE      KM_CTL(0x805)
#define KM_IOCTL_HANDLE    KM_CTL(0x806)
#define KM_IOCTL_PROBE     KM_CTL(0x807)

#define KM_PROTO_VERSION  3u
#define KM_PING_MAGIC     0x47584B4Du   // 'GXKM'
#define KM_MAX_TRANSFER   (8u * 1024u * 1024u)
#define KM_NAME_MAX       96

#pragma pack(push, 8)

// Every IOCTL starts with this block. For WRITE the payload follows the
// struct immediately; for READ the driver writes the result over offset 0 of
// the system buffer after the fields have been copied to locals.
typedef struct _KM_REQ {
    km_u32 pid;
    km_u32 flags;
    km_u64 addr;
    km_u64 size;
    km_u64 aux0;
    km_u64 aux1;
    char   name[KM_NAME_MAX];
} KM_REQ;

typedef struct _KM_MODULE {
    km_u64 base;
    km_u64 size;
} KM_MODULE;

typedef struct _KM_REGION {
    km_u64 base;
    km_u64 size;
    km_u32 protect;
    km_u32 type;
} KM_REGION;

typedef struct _KM_PING {
    km_u32 magic;
    km_u32 version;
    km_u32 build;
    km_u32 reserved;
} KM_PING;

// Diagnostic: result of the CR3 page-table walk for one virtual address.
typedef struct _KM_PROBE {
    km_u64 cr3;
    km_u64 cr3_user;
    km_u64 pml4e;
    km_u64 pml4e2;
    km_u64 pml4e3;
    km_u64 pdpte;
    km_u64 pde;
    km_u64 pte;
    km_u64 pa;
    km_u64 span;
    km_u32 stage;
    km_u32 status;
    km_u32 src1;
    km_u32 src2;
} KM_PROBE;

#pragma pack(pop)

// Region type values mirror MEM_IMAGE / MEM_MAPPED / MEM_PRIVATE.
#define KM_REGION_IMAGE   0x1000000u
#define KM_REGION_MAPPED  0x40000u
#define KM_REGION_PRIVATE 0x20000u
