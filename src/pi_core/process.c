#define _GNU_SOURCE
#include "pi_core/process.h"

#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <string.h>
#include <stdint.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

#define PI_WRITE_BUF_SIZE 65536
#define PI_DEFAULT_MAX_WRITE_QUEUE (1024u * 1024u)

struct PiProcess {
    pid_t pid;
    int in_fd;   /* write end of child's stdin, -1 when closed */
    int out_fd;  /* read end of child's stdout, -1 when EOF */
    int err_fd;  /* read end of child's stderr, -1 when EOF */

    GIOChannel *out_ch;
    GIOChannel *err_ch;
    GIOChannel *in_ch;
    guint out_watch;
    guint err_watch;
    guint in_watch;
    guint child_watch;

    PiProcessCallbacks cbs;
    gpointer user_data;

    char *outq;
    size_t outq_len;
    size_t outq_sent;
    size_t outq_cap;
    gsize max_write_queue;

    gboolean child_exited;
    gboolean reported_exit;
    gboolean normal_exit;
    int exit_code;
    int term_signal;

    guint term_timer;
    guint kill_timer;
    gboolean shutting_down;
    gboolean new_process_group;
};

static void ensure_sigpipe_ignored(void)
{
    static gsize once = 0;
    if (g_once_init_enter(&once)) {
        struct sigaction sa;
        memset(&sa, 0, sizeof(sa));
        sa.sa_handler = SIG_IGN;
        sigemptyset(&sa.sa_mask);
        sigaction(SIGPIPE, &sa, NULL);
        g_once_init_leave(&once, 1);
    }
}

static int set_nonblock_cloexec(int fd)
{
    int flags = fcntl(fd, F_GETFL, 0);
    if (flags < 0)
        return -1;
    if (fcntl(fd, F_SETFL, flags | O_NONBLOCK) < 0)
        return -1;
    int fdflags = fcntl(fd, F_GETFD, 0);
    if (fdflags < 0)
        return -1;
    if (fcntl(fd, F_SETFD, fdflags | FD_CLOEXEC) < 0)
        return -1;
    return 0;
}

static void process_maybe_report_exit(PiProcess *proc)
{
    if (!proc || proc->reported_exit || !proc->child_exited)
        return;
    if (proc->out_fd >= 0 || proc->err_fd >= 0)
        return;
    proc->reported_exit = TRUE;
    if (proc->cbs.on_exit)
        proc->cbs.on_exit(proc->normal_exit, proc->exit_code, proc->term_signal,
                          proc->user_data);
}

static void close_fd_guarded(int *fd)
{
    if (*fd >= 0) {
        close(*fd);
        *fd = -1;
    }
}

static void read_fd_available(PiProcess *proc, int fd, gboolean is_stdout)
{
    char buf[65536];
    for (;;) {
        ssize_t n = read(fd, buf, sizeof(buf));
        if (n > 0) {
            if (is_stdout) {
                if (proc->cbs.on_stdout)
                    proc->cbs.on_stdout(buf, (size_t)n, proc->user_data);
            } else {
                if (proc->cbs.on_stderr)
                    proc->cbs.on_stderr(buf, (size_t)n, proc->user_data);
            }
            continue;
        }
        if (n < 0 && errno == EINTR)
            continue;
        if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK))
            return;
        /* EOF or read error: treat as end of stream. */
        if (is_stdout) {
            close_fd_guarded(&proc->out_fd);
        } else {
            close_fd_guarded(&proc->err_fd);
        }
        return;
    }
}

static gboolean on_out_ready(GIOChannel *ch, GIOCondition cond, gpointer data)
{
    (void)ch;
    PiProcess *proc = data;
    if (proc->out_fd >= 0)
        read_fd_available(proc, proc->out_fd, TRUE);
    if (proc->out_fd < 0) {
        proc->out_watch = 0;
        process_maybe_report_exit(proc);
        return G_SOURCE_REMOVE;
    }
    if (cond & (G_IO_ERR | G_IO_NVAL)) {
        close_fd_guarded(&proc->out_fd);
        proc->out_watch = 0;
        process_maybe_report_exit(proc);
        return G_SOURCE_REMOVE;
    }
    return G_SOURCE_CONTINUE;
}

static gboolean on_err_ready(GIOChannel *ch, GIOCondition cond, gpointer data)
{
    (void)ch;
    PiProcess *proc = data;
    if (proc->err_fd >= 0)
        read_fd_available(proc, proc->err_fd, FALSE);
    if (proc->err_fd < 0) {
        proc->err_watch = 0;
        process_maybe_report_exit(proc);
        return G_SOURCE_REMOVE;
    }
    if (cond & (G_IO_ERR | G_IO_NVAL)) {
        close_fd_guarded(&proc->err_fd);
        proc->err_watch = 0;
        process_maybe_report_exit(proc);
        return G_SOURCE_REMOVE;
    }
    return G_SOURCE_CONTINUE;
}

static void cancel_timers(PiProcess *proc)
{
    if (proc->term_timer) {
        g_source_remove(proc->term_timer);
        proc->term_timer = 0;
    }
    if (proc->kill_timer) {
        g_source_remove(proc->kill_timer);
        proc->kill_timer = 0;
    }
}

static void remove_io_watches(PiProcess *proc)
{
    if (proc->out_ch) {
        if (proc->out_watch)
            g_source_remove(proc->out_watch);
        proc->out_watch = 0;
        g_io_channel_unref(proc->out_ch);
        proc->out_ch = NULL;
    }
    if (proc->err_ch) {
        if (proc->err_watch)
            g_source_remove(proc->err_watch);
        proc->err_watch = 0;
        g_io_channel_unref(proc->err_ch);
        proc->err_ch = NULL;
    }
    if (proc->in_ch) {
        if (proc->in_watch)
            g_source_remove(proc->in_watch);
        proc->in_watch = 0;
        g_io_channel_unref(proc->in_ch);
        proc->in_ch = NULL;
    }
}

static void on_child_exit(GPid pid, gint status, gpointer data)
{
    PiProcess *proc = data;
    proc->child_watch = 0;
    proc->child_exited = TRUE;
    if (WIFEXITED(status)) {
        proc->normal_exit = TRUE;
        proc->exit_code = WEXITSTATUS(status);
    } else if (WIFSIGNALED(status)) {
        proc->normal_exit = FALSE;
        proc->term_signal = WTERMSIG(status);
    } else {
        proc->normal_exit = TRUE;
        proc->exit_code = 1;
    }
    (void)pid;
    cancel_timers(proc);
    /* Child is gone: drain whatever remains in the pipes, then close them. */
    if (proc->out_fd >= 0)
        read_fd_available(proc, proc->out_fd, TRUE);
    if (proc->err_fd >= 0)
        read_fd_available(proc, proc->err_fd, FALSE);
    /* If still non-negative, either a descendant holds the pipe or the fd is
     * quiet; stop reading so the exit event can be delivered promptly. */
    remove_io_watches(proc);
    close_fd_guarded(&proc->out_fd);
    close_fd_guarded(&proc->err_fd);
    close_fd_guarded(&proc->in_fd);
    process_maybe_report_exit(proc);
}

static gboolean on_term_timer(gpointer data)
{
    PiProcess *proc = data;
    proc->term_timer = 0;
    if (!proc->child_exited && proc->pid > 0) {
        if (proc->new_process_group)
            kill(-proc->pid, SIGTERM);
        else
            kill(proc->pid, SIGTERM);
    }
    return G_SOURCE_REMOVE;
}

static gboolean on_kill_timer(gpointer data)
{
    PiProcess *proc = data;
    proc->kill_timer = 0;
    if (!proc->child_exited && proc->pid > 0) {
        if (proc->new_process_group)
            kill(-proc->pid, SIGKILL);
        else
            kill(proc->pid, SIGKILL);
    }
    return G_SOURCE_REMOVE;
}

static void write_queue_clear(PiProcess *proc)
{
    proc->outq_len = 0;
    proc->outq_sent = 0;
}

static void flush_write_queue(PiProcess *proc, gboolean from_callback)
{
    while (proc->in_fd >= 0 && proc->outq_sent < proc->outq_len) {
        const char *p = proc->outq + proc->outq_sent;
        size_t remaining = proc->outq_len - proc->outq_sent;
        ssize_t n = write(proc->in_fd, p, remaining);
        if (n > 0) {
            proc->outq_sent += (size_t)n;
            continue;
        }
        if (n < 0 && errno == EINTR)
            continue;
        if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK))
            break;
        /* EPIPE or other write error: drop queued data; stdin is unusable. */
        write_queue_clear(proc);
        if (!from_callback && proc->in_ch && proc->in_watch) {
            g_source_remove(proc->in_watch);
            proc->in_watch = 0;
        }
        close_fd_guarded(&proc->in_fd);
        return;
    }
    if (proc->outq_sent == proc->outq_len) {
        write_queue_clear(proc);
        if (!from_callback && proc->in_ch && proc->in_watch) {
            g_source_remove(proc->in_watch);
            proc->in_watch = 0;
        }
    } else if (proc->outq_sent > 0) {
        size_t left = proc->outq_len - proc->outq_sent;
        memmove(proc->outq, proc->outq + proc->outq_sent, left);
        proc->outq_len = left;
        proc->outq_sent = 0;
    }
}

static gboolean on_in_ready(GIOChannel *ch, GIOCondition cond, gpointer data)
{
    (void)ch;
    PiProcess *proc = data;
    if (cond & (G_IO_ERR | G_IO_HUP | G_IO_NVAL)) {
        write_queue_clear(proc);
        proc->in_watch = 0;
        close_fd_guarded(&proc->in_fd);
        return G_SOURCE_REMOVE;
    }
    flush_write_queue(proc, TRUE);
    if (proc->in_fd < 0 || proc->outq_sent >= proc->outq_len) {
        proc->in_watch = 0;
        return G_SOURCE_REMOVE;
    }
    return G_SOURCE_CONTINUE;
}

PiProcess *pi_process_start(const PiProcessOptions *opts,
                            const PiProcessCallbacks *callbacks,
                            gpointer user_data, GError **error)
{
    g_return_val_if_fail(opts != NULL && opts->argv != NULL && opts->argv[0] != NULL, NULL);
    ensure_sigpipe_ignored();

    int in_pipe[2] = {-1, -1};
    int out_pipe[2] = {-1, -1};
    int err_pipe[2] = {-1, -1};
    int exec_pipe[2] = {-1, -1};

    if (pipe(in_pipe) < 0 || pipe(out_pipe) < 0 || pipe(err_pipe) < 0 ||
        pipe(exec_pipe) < 0) {
        g_set_error(error, G_SPAWN_ERROR, G_SPAWN_ERROR_FAILED,
                    "pipe failed: %s", g_strerror(errno));
        goto fail_pipes;
    }
    /* exec error pipe write end must close on successful exec. */
    if (fcntl(exec_pipe[1], F_SETFD, FD_CLOEXEC) < 0) {
        g_set_error(error, G_SPAWN_ERROR, G_SPAWN_ERROR_FAILED,
                    "fcntl failed: %s", g_strerror(errno));
        goto fail_pipes;
    }

    pid_t pid = fork();
    if (pid < 0) {
        g_set_error(error, G_SPAWN_ERROR, G_SPAWN_ERROR_FAILED,
                    "fork failed: %s", g_strerror(errno));
        goto fail_pipes;
    }
    if (pid == 0) {
        /* Child */
        close(exec_pipe[0]);
        int child_err = 0;
        if (opts->new_process_group)
            setpgid(0, 0);
        if (dup2(in_pipe[0], STDIN_FILENO) < 0 ||
            dup2(out_pipe[1], STDOUT_FILENO) < 0 ||
            dup2(err_pipe[1], STDERR_FILENO) < 0) {
            child_err = errno;
        } else {
            int fds[] = {in_pipe[0], in_pipe[1], out_pipe[0],
                         out_pipe[1], err_pipe[0], err_pipe[1]};
            for (size_t i = 0; i < G_N_ELEMENTS(fds); i++) {
                if (fds[i] > STDERR_FILENO)
                    close(fds[i]);
            }
            if (opts->cwd && chdir(opts->cwd) < 0)
                child_err = errno;
            else {
                if (opts->envp)
                    execvpe(opts->argv[0], opts->argv, opts->envp);
                else
                    execvp(opts->argv[0], opts->argv);
                child_err = errno;
            }
        }
        if (child_err > 0) {
            ssize_t ignored = write(exec_pipe[1], &child_err, sizeof(child_err));
            (void)ignored;
        }
        _exit(127);
    }

    /* Parent */
    close(in_pipe[0]);
    close(out_pipe[1]);
    close(err_pipe[1]);
    close(exec_pipe[1]);
    if (opts->new_process_group)
        setpgid(pid, pid); /* ignore failure; child also calls setpgid */

    /* Wait for exec to succeed (EOF) or fail (errno int). Bounded by child
     * doing only dup2/chdir/exec before closing the pipe. */
    int child_err = 0;
    ssize_t er_n;
    do {
        er_n = read(exec_pipe[0], &child_err, sizeof(child_err));
    } while (er_n < 0 && errno == EINTR);
    close(exec_pipe[0]);
    if (er_n > 0) {
        g_set_error(error, G_SPAWN_ERROR, G_SPAWN_ERROR_FAILED,
                    "failed to start %s: %s", opts->argv[0],
                    g_strerror(child_err > 0 ? child_err : errno));
        waitpid(pid, NULL, 0);
        close(in_pipe[1]);
        close(out_pipe[0]);
        close(err_pipe[0]);
        return NULL;
    }

    if (set_nonblock_cloexec(in_pipe[1]) < 0 ||
        set_nonblock_cloexec(out_pipe[0]) < 0 ||
        set_nonblock_cloexec(err_pipe[0]) < 0) {
        g_set_error(error, G_SPAWN_ERROR, G_SPAWN_ERROR_FAILED,
                    "fcntl failed: %s", g_strerror(errno));
        kill(pid, SIGKILL);
        waitpid(pid, NULL, 0);
        close(in_pipe[1]);
        close(out_pipe[0]);
        close(err_pipe[0]);
        return NULL;
    }

    PiProcess *proc = g_new0(PiProcess, 1);
    proc->pid = pid;
    proc->in_fd = in_pipe[1];
    proc->out_fd = out_pipe[0];
    proc->err_fd = err_pipe[0];
    if (callbacks)
        proc->cbs = *callbacks;
    proc->user_data = user_data;
    proc->max_write_queue = opts->max_write_queue ? opts->max_write_queue
                                                  : PI_DEFAULT_MAX_WRITE_QUEUE;
    proc->new_process_group = opts->new_process_group;

    proc->out_ch = g_io_channel_unix_new(proc->out_fd);
    g_io_channel_set_encoding(proc->out_ch, NULL, NULL);
    g_io_channel_set_buffered(proc->out_ch, FALSE);
    proc->out_watch = g_io_add_watch(proc->out_ch,
                                     G_IO_IN | G_IO_HUP | G_IO_ERR | G_IO_NVAL,
                                     on_out_ready, proc);

    proc->err_ch = g_io_channel_unix_new(proc->err_fd);
    g_io_channel_set_encoding(proc->err_ch, NULL, NULL);
    g_io_channel_set_buffered(proc->err_ch, FALSE);
    proc->err_watch = g_io_add_watch(proc->err_ch,
                                     G_IO_IN | G_IO_HUP | G_IO_ERR | G_IO_NVAL,
                                     on_err_ready, proc);

    proc->in_ch = g_io_channel_unix_new(proc->in_fd);
    g_io_channel_set_encoding(proc->in_ch, NULL, NULL);
    g_io_channel_set_buffered(proc->in_ch, FALSE);

    proc->child_watch = g_child_watch_add(pid, on_child_exit, proc);
    return proc;

fail_pipes:
    if (in_pipe[0] >= 0) close(in_pipe[0]);
    if (in_pipe[1] >= 0) close(in_pipe[1]);
    if (out_pipe[0] >= 0) close(out_pipe[0]);
    if (out_pipe[1] >= 0) close(out_pipe[1]);
    if (err_pipe[0] >= 0) close(err_pipe[0]);
    if (err_pipe[1] >= 0) close(err_pipe[1]);
    if (exec_pipe[0] >= 0) close(exec_pipe[0]);
    if (exec_pipe[1] >= 0) close(exec_pipe[1]);
    return NULL;
}

gboolean pi_process_write(PiProcess *proc, const char *data, size_t len)
{
    g_return_val_if_fail(proc != NULL, FALSE);
    if (!data || len == 0)
        return TRUE;
    if (proc->in_fd < 0 || proc->shutting_down || proc->child_exited)
        return FALSE;

    size_t queued = proc->outq_len - proc->outq_sent;
    if (len > proc->max_write_queue || queued > proc->max_write_queue - len)
        return FALSE;

    size_t need = proc->outq_len + len;
    if (need > proc->outq_cap) {
        size_t cap = proc->outq_cap ? proc->outq_cap : 4096;
        while (cap < need) {
            if (cap > SIZE_MAX / 2) {
                cap = need;
                break;
            }
            cap *= 2;
        }
        char *nb = g_try_realloc(proc->outq, cap);
        if (!nb)
            return FALSE;
        proc->outq = nb;
        proc->outq_cap = cap;
    }
    memcpy(proc->outq + proc->outq_len, data, len);
    proc->outq_len += len;

    flush_write_queue(proc, FALSE);
    if (proc->outq_sent < proc->outq_len && proc->in_fd >= 0 && proc->in_ch &&
        proc->in_watch == 0) {
        proc->in_watch = g_io_add_watch(proc->in_ch,
                                        G_IO_OUT | G_IO_HUP | G_IO_ERR | G_IO_NVAL,
                                        on_in_ready, proc);
    }
    return TRUE;
}

gsize pi_process_pending_write(PiProcess *proc)
{
    if (!proc)
        return 0;
    return proc->outq_len - proc->outq_sent;
}

gsize pi_process_max_write_queue(PiProcess *proc)
{
    return proc ? proc->max_write_queue : 0;
}

gboolean pi_process_is_running(PiProcess *proc)
{
    return proc && !proc->child_exited;
}

pid_t pi_process_pid(PiProcess *proc)
{
    return proc ? proc->pid : -1;
}

void pi_process_shutdown(PiProcess *proc, guint grace_ms)
{
    if (!proc)
        return;
    proc->shutting_down = TRUE;
    write_queue_clear(proc);
    if (proc->in_ch && proc->in_watch) {
        g_source_remove(proc->in_watch);
        proc->in_watch = 0;
    }
    close_fd_guarded(&proc->in_fd);
    if (proc->child_exited || proc->reported_exit)
        return;
    if (!proc->term_timer && !proc->kill_timer) {
        proc->term_timer = g_timeout_add(grace_ms ? grace_ms : 1, on_term_timer, proc);
        proc->kill_timer = g_timeout_add((grace_ms ? grace_ms : 1) + 2000,
                                         on_kill_timer, proc);
    }
}

void pi_process_kill(PiProcess *proc)
{
    if (!proc || proc->child_exited || proc->pid <= 0)
        return;
    if (proc->new_process_group)
        kill(-proc->pid, SIGKILL);
    else
        kill(proc->pid, SIGKILL);
}

void pi_process_free(PiProcess *proc)
{
    if (!proc)
        return;
    /* Make sure no callback can fire after this point. */
    proc->cbs.on_stdout = NULL;
    proc->cbs.on_stderr = NULL;
    proc->cbs.on_exit = NULL;
    cancel_timers(proc);
    remove_io_watches(proc);
    if (proc->child_watch) {
        g_source_remove(proc->child_watch);
        proc->child_watch = 0;
    }
    close_fd_guarded(&proc->in_fd);
    close_fd_guarded(&proc->out_fd);
    close_fd_guarded(&proc->err_fd);
    if (!proc->child_exited && proc->pid > 0) {
        if (proc->new_process_group)
            kill(-proc->pid, SIGKILL);
        else
            kill(proc->pid, SIGKILL);
        int status = 0;
        while (waitpid(proc->pid, &status, 0) < 0 && errno == EINTR) {
        }
    }
    g_free(proc->outq);
    g_free(proc);
}
