/* Made-up bytes only: checks that SS.bin reaches the caller of the drive, not
 * that any title accepts it. */
#include <windows.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "kernel.h"
#include "xbox_memory_layout.h"
#include "../../src/disc_record.h"

extern RECOMP_TLS uint32_t g_eax, g_esp;
extern ptrdiff_t g_xbox_mem_offset;
extern void (*recomp_lookup_kernel(uint32_t))(void);
void *recomp_lookup(ULONG a) { (void)a; abort(); }
void *recomp_lookup_manual(ULONG a) { return (void *)disc_record_lookup(a); }

static uint8_t *mem;
static int failed;
static void check(int ok, const char *what) { printf("%s  %s\n", ok ? "PASS" : "FAIL", what); failed |= !ok; }

static void request(uint8_t op, uint8_t control, uint32_t len)
{
    uint32_t *sp = (uint32_t *)(mem + 0x20000), va = *(uint32_t *)(mem + 0x10004);
    void (*fn)(void) = (void (*)(void))recomp_lookup_manual(va);
    memset(mem + 0x30000, 0, 44);
    *(uint32_t *)(mem + 0x3000C) = len;
    *(uint32_t *)(mem + 0x30014) = 0x31000;
    mem[0x3001C] = op; mem[0x3001C + 11] = control;
    memset(mem + 0x31000, 0xCC, 4096);
    memset(sp, 0, 64);
    sp[1] = 0xDECD0001; sp[5] = 0x32000; sp[6] = 0x4D014; sp[7] = 0x30000; sp[8] = 44;
    g_esp = 0x20000;
    (fn ? fn : recomp_lookup_kernel(va))();
}

static int install(const char *dir, size_t size, int fill)
{
    char path[MAX_PATH];
    FILE *f = NULL;
    size_t i;
    snprintf(path, sizeof path, "%s\\SS.bin", dir);
    remove(path);
    if (size && !fopen_s(&f, path, "wb") && f) {
        for (i = 0; i < size; i++) fputc(fill ? (int)(i * 7 + 1) & 255 : 0, f);
        fclose(f);
    }
    *(uint32_t *)(mem + 0x10000) = 0x80000001;
    *(uint32_t *)(mem + 0x10004) = 0x800000C4;
    xbox_kernel_set_thunk_address(0x10000, 2);
    i = disc_record_install(dir);
    xbox_kernel_bridge_init();
    remove(path);
    return (int)i;
}

int main(int argc, char **argv)
{
    const char *dir = argc > 1 ? argv[1] : ".";
    uint32_t i, bad = 0;
    char path[MAX_PATH];

    /* The test writes and deletes SS.bin: never touch a real one. */
    snprintf(path, sizeof path, "%s\\SS.bin", dir);
    if (GetFileAttributesA(path) != INVALID_FILE_ATTRIBUTES) { puts("SS.bin already exists here"); return 11; }
    mem = VirtualAlloc(NULL, 16 << 20, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
    if (!mem) return 10;
    g_xbox_mem_offset = (ptrdiff_t)mem;

    check(!install(dir, 0, 0), "no SS.bin: nothing installed");
    request(0xAD, 0xC0, 1636);
    for (i = 0; i < 1636; i++) bad |= mem[0x31000 + i];
    check(!bad && g_eax == 0, "no SS.bin: zeros, as before");
    check(!install(dir, 2047, 1) && !install(dir, 2049, 1), "wrong size is ignored");
    check(!install(dir, 2048, 0), "blank file is ignored");
    check(install(dir, 2048, 1), "2048-byte SS.bin is loaded");
    request(0xAD, 0xC0, 1636);
    for (i = bad = 0; i < 1632; i++) bad |= mem[0x31004 + i] != ((i * 7 + 1) & 255);
    check(!bad && mem[0x31000] == 0x06 && mem[0x31001] == 0x62, "the record is returned after its header");
    check(mem[0x31000 + 1636] == 0xCC && g_eax == 0 && g_esp == 0x2002C, "nothing past the buffer, stack balanced");
    request(0xAD, 0x00, 64);
    for (i = bad = 0; i < 64; i++) bad |= mem[0x31000 + i];
    check(!bad, "other disc structures are left alone");
    return failed;
}
