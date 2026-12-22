#ifndef PI_PROCESS_H
#define PI_PROCESS_H

#include <glib.h>
#include <sys/types.h>

typedef struct PiProcess PiProcess;

typedef struct {
    const char *cwd;        /* optional working directory */
    char **argv;            /* NULL-terminated, not owned; argv[0] looked up in PATH */
    char **envp;            /* optional NULL-terminated environment, else environ */
    gsize max_write_queue;  /* 0 => 1 MiB default */
    gboolean new_process_group;
} PiProcessOptions;

typedef struct {
    void (*on_stdout)(const char *data, size_t len, gpointer user_data);
    void (*on_stderr)(const char *data, size_t len, gpointer user_data);
    void (*on_exit)(gboolean normal, int exit_code, int signal_num, gpointer user_data);
} PiProcessCallbacks;

/* Start child process with non-blocking pipes integrated into the default
 * GLib main context. On failure returns NULL and sets error. */
PiProcess *pi_process_start(const PiProcessOptions *opts,
                            const PiProcessCallbacks *callbacks,
                            gpointer user_data, GError **error);

/* Queue bytes for stdin. Copies data. Returns FALSE when closed, queue would
 * exceed the configured bound, or allocation fails. Never blocks. */
gboolean pi_process_write(PiProcess *proc, const char *data, size_t len);

/* Bytes queued but not yet written to the pipe. */
gsize pi_process_pending_write(PiProcess *proc);
gsize pi_process_max_write_queue(PiProcess *proc);

/* TRUE until child exit has been reported. */
gboolean pi_process_is_running(PiProcess *proc);
pid_t pi_process_pid(PiProcess *proc);

/* Close stdin, then SIGTERM after grace_ms, then SIGKILL after +2000ms. */
void pi_process_shutdown(PiProcess *proc, guint grace_ms);
void pi_process_kill(PiProcess *proc);

/* Stop watches, close fds, kill/reap if still alive, free. No callbacks after. */
void pi_process_free(PiProcess *proc);

#endif
