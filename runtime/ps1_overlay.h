#ifndef PS1_OVERLAY_H
#define PS1_OVERLAY_H

#include "ps1_cpu.h"

#ifdef __cplusplus
extern "C" {
#endif

#ifndef PS1_OVERLAY_ENTRY_DEFINED
#define PS1_OVERLAY_ENTRY_DEFINED
typedef struct {
    const char *name;
    uint32_t load_addr;
    uint32_t size;
    uint32_t crc32;
    uint32_t head_words[4];
    const Ps1FuncEntry *table;
    uint32_t count;
} Ps1OverlayEntry;
#endif /* PS1_OVERLAY_ENTRY_DEFINED */

/* Initialize overlay runtime and register ps1_overlay_dispatch as indirect call handler. */
void ps1_overlay_init(Ps1Cpu *cpu);

/* Override the active overlay registry and default load address (NULL/0 resets to weak default). */
void ps1_overlay_set_registry(const Ps1OverlayEntry *reg, u32 count, u32 load_addr);

/* Indirect call / jump-register dispatcher: checks active overlay first, then main recomp table. */
void ps1_overlay_dispatch(Ps1Cpu *cpu, u32 addr);

/* Inspect overlay RAM at active load address and activate matching lifted overlay. Returns 1 if matched, 0 otherwise. */
int ps1_overlay_detect(Ps1Cpu *cpu);

/* Explicitly activate a lifted overlay by name. Returns 1 if found, 0 otherwise. */
int ps1_overlay_activate_by_name(const char *name);

/* Return the currently active overlay name, or NULL if none is active. */
const char *ps1_overlay_active_name(void);

#ifdef __cplusplus
}
#endif

#endif /* PS1_OVERLAY_H */
