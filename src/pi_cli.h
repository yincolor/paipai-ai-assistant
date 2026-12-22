#ifndef ADA_PI_CLI_H
#define ADA_PI_CLI_H

#include <glib.h>

typedef struct AdaPiCliJob AdaPiCliJob;

typedef void (*AdaPiCliDoneCb)(gboolean success, int exit_status,
                               const char *stdout_text,
                               const char *stderr_text,
                               const char *spawn_error,
                               gpointer user_data);

/* Runs a command asynchronously without a shell. `argv` must be
 * NULL-terminated and start with the executable path. Returns a job handle
 * on success; the callback runs later. Returns NULL if spawning failed (the
 * callback is still invoked synchronously with spawn_error). */
AdaPiCliJob *ada_pi_cli_run(const char *cwd, const char *const *argv,
                            AdaPiCliDoneCb cb, gpointer user_data);

/* Marks job cancelled; when the async operation completes its user callback
 * is skipped and the job is freed. */
void ada_pi_cli_cancel(AdaPiCliJob *job);

#endif
