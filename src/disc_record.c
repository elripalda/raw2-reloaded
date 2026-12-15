#include "disc_record.h"

#include <stddef.h>
#include <stdio.h>
#include <string.h>
#include "kernel.h"
#include "xbox_memory_layout.h"

#define SS_SIZE            2048u
#define CDROM_HANDLE       0xDECD0001u   /* the toolkit's synthetic DVD drive */
#define IOCTL_SCSI_DIRECT  0x0004D014u
#define KERNEL_VA_BASE     0xFE000000u   /* where the toolkit puts thunk slots */
#define ORD_NtDeviceIoControlFile 196u

extern RECOMP_TLS uint32_t g_eax, g_esp;
extern ptrdiff_t g_xbox_mem_offset;
typedef void (*guest_fn)(void);
extern guest_fn recomp_lookup_kernel(uint32_t xbox_va);

static uint8_t  s_record[SS_SIZE];
static uint32_t s_thunk_va;

#define MEM(va) ((uint8_t *)((uintptr_t)(va) + g_xbox_mem_offset))
static uint32_t mem32(uint32_t va) { uint32_t v; memcpy(&v, MEM(va), 4); return v; }

/* NtDeviceIoControlFile: let the toolkit answer, then fill in the one reply it
 * has no data for. */
static void device_io_control(void)
{
    uint32_t handle = mem32(g_esp + 4), ioctl = mem32(g_esp + 24);
    uint32_t in_va = mem32(g_esp + 28), in_len = mem32(g_esp + 32);
    uint8_t cdb[16];
    uint32_t len, buf, n;

    recomp_lookup_kernel(s_thunk_va)();
    if (handle != CDROM_HANDLE || ioctl != IOCTL_SCSI_DIRECT || !in_va || in_len < 44 || g_eax != 0)
        return;
    memcpy(cdb, MEM(in_va + 28), sizeof cdb);
    len = mem32(in_va + 12);
    buf = mem32(in_va + 20);
    /* READ DVD STRUCTURE, Xbox security record. */
    if (cdb[0] != 0xAD || cdb[11] != 0xC0 || !buf || len < 4)
        return;
    n = len - 4 < SS_SIZE ? len - 4 : SS_SIZE;
    MEM(buf)[0] = (uint8_t)((n + 2) >> 8);       /* standard 4-byte reply header */
    MEM(buf)[1] = (uint8_t)(n + 2);
    MEM(buf)[2] = MEM(buf)[3] = 0;
    memcpy(MEM(buf + 4), s_record, n);
    fprintf(stderr, "  [DISC] security record: %u bytes from SS.bin\n", n);
}

void (*disc_record_lookup(uint32_t xbox_va))(void)
{
    return s_thunk_va && xbox_va == s_thunk_va ? device_io_control : NULL;
}

int disc_record_install(const char *game_dir)
{
    char path[MAX_PATH];
    uint32_t table, count, i, any = 0;
    size_t got;
    FILE *f = NULL;

    s_thunk_va = 0;
    snprintf(path, sizeof path, "%s\\SS.bin", game_dir);
    if (fopen_s(&f, path, "rb") || !f)
        return 0;
    got = fread(s_record, 1, SS_SIZE, f);
    if (got == SS_SIZE && fgetc(f) != EOF)
        got++;
    fclose(f);
    for (i = 0; i < SS_SIZE; i++)
        any |= s_record[i];
    if (got != SS_SIZE || !any) {
        fprintf(stderr, "  [DISC] SS.bin ignored: it should be %u bytes and not blank\n", SS_SIZE);
        return 0;
    }
    xbox_kernel_get_thunk_address(&table, &count);
    for (i = 0; table && i < count; i++)
        if (mem32(table + i * 4) == (0x80000000u | ORD_NtDeviceIoControlFile))
            s_thunk_va = KERNEL_VA_BASE + i * 4;
    if (!s_thunk_va)
        fprintf(stderr, "  [DISC] SS.bin ignored: the title never talks to the drive\n");
    return s_thunk_va != 0;
}
