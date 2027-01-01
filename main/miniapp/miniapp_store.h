#pragma once

#include "miniapp.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    miniapp_package_t package;
    uint32_t sequence;
} miniapp_store_entry_t;

#ifdef CONFIG_MINIAPP
bool miniapp_store_supported(void);
bool miniapp_store_has_app(void);
/* Save only validated candidates. A failed write preserves the previous slot.
 * Boards without a source partition keep their existing RAM-only installation. */
const char *miniapp_store_save(const miniapp_package_t *package, const char *source);
/* Returns a PSRAM snapshot owned by the caller (free), including after exit/reboot. */
const char *miniapp_store_load(miniapp_package_t *package, char **source);
/* Multi-application helpers used by the non-voice handheld mode. */
const char *miniapp_store_load_id(const char *id, miniapp_package_t *package, char **source);
int miniapp_store_list(miniapp_store_entry_t *entries, int max_entries);
bool miniapp_store_remove(const char *id);
/* Blocks further writes until reboot, including in-flight installation attempts. */
bool miniapp_store_clear(void);
#else
static inline bool miniapp_store_supported(void) { return false; }
static inline bool miniapp_store_has_app(void) { return false; }
static inline const char *miniapp_store_save(const miniapp_package_t *, const char *) { return nullptr; }
static inline const char *miniapp_store_load(miniapp_package_t *, char **) { return "unavailable"; }
static inline const char *miniapp_store_load_id(const char *, miniapp_package_t *, char **) { return "unavailable"; }
static inline int miniapp_store_list(miniapp_store_entry_t *, int) { return 0; }
static inline bool miniapp_store_remove(const char *) { return false; }
static inline bool miniapp_store_clear(void) { return true; }
#endif

#ifdef __cplusplus
}
#endif
