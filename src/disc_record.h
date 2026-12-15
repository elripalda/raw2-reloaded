#pragma once
/* Serves the disc's real security record, ripped from an original disc as
 * game_files\SS.bin, to the title's own disc check. Without that file nothing
 * changes: the toolkit answers with zeros and the title refuses to start.
 *
 * RAW2_DRIVE_LOG=1 also prints every device request the title makes.
 *
 * Call after xbox_MemoryLayoutInit and before xbox_kernel_bridge_init.
 * Returns 1 when a record was loaded. */
#include <stdint.h>

int disc_record_install(const char *game_dir);

/* For recomp_lookup_manual: the replacement for this call target, or NULL. */
void (*disc_record_lookup(uint32_t xbox_va))(void);
