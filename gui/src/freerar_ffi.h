/* FreeRAR FFI — C header for the Qt/QML shell
 * SPDX-License-Identifier: GPL-3.0-or-later
 * ABI version 1: JSON request in, JSON result out; callbacks are invoked on
 * the worker thread except as noted. All strings are UTF-8.
 */
#ifndef FREERAR_FFI_H
#define FREERAR_FFI_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct FrEngine FrEngine;
typedef struct FrTask FrTask;

typedef struct FrProgress {
    uint64_t bytes_done;
    uint64_t bytes_total;
    uint32_t entry_index;
    uint32_t entry_count;
    const char *current_utf8; /* valid only for the duration of the callback */
} FrProgress;

/* Ask callback: returns 0 = overwrite, 1 = skip, 2 = rename. */
typedef int32_t (*FrAskOverwriteCb)(void *user, const char *path_utf8, uint64_t size);
typedef void (*FrProgressCb)(void *user, const FrProgress *p);
/* Done callback: `code` is 0 on success; result_json is always valid JSON. */
typedef void (*FrDoneCb)(void *user, int32_t code, const char *result_json, const char *error_utf8);

const char *fr_version(void);
const char *fr_formats_json(void);
const char *fr_capabilities_json(const char *format_id);
const char *fr_last_error(void);

FrEngine *fr_engine_new(void);
void fr_engine_free(FrEngine *engine);

/* Starts an operation on a worker thread. The returned handle must be freed
 * with fr_task_free() from a thread other than the worker (e.g. the GUI
 * thread after the done callback fires). */
FrTask *fr_task_start(FrEngine *engine, const char *request_json,
                      FrAskOverwriteCb ask, FrProgressCb progress, FrDoneCb done, void *user);
void fr_task_cancel(FrTask *task);
void fr_task_free(FrTask *task); /* joins the worker thread */

#ifdef __cplusplus
}
#endif
#endif /* FREERAR_FFI_H */
