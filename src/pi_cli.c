#include "pi_cli.h"
#include "i18n.h"

#include <gio/gio.h>
#include <string.h>

struct AdaPiCliJob {
    AdaPiCliDoneCb cb;
    gpointer user_data;
    GSubprocess *proc;
    GCancellable *cancellable;
    gboolean cancelled;
};

static char *prepend_path_env(const char *exe)
{
    if (!exe || !strchr(exe, '/'))
        return NULL;
    char *dir = g_path_get_dirname(exe);
    const char *old = g_getenv("PATH");
    char *res = old && *old ? g_strdup_printf("%s:%s", dir, old)
                            : g_strdup(dir);
    g_free(dir);
    return res;
}

static void on_communicate(GObject *source, GAsyncResult *res,
                           gpointer user_data)
{
    AdaPiCliJob *ctx = user_data;
    GError *err = NULL;
    char *out = NULL;
    char *errout = NULL;
    gboolean ok = g_subprocess_communicate_utf8_finish(
        G_SUBPROCESS(source), res, &out, &errout, &err);
    int exit_status = -1;
    if (ok) {
        if (g_subprocess_get_if_exited(G_SUBPROCESS(source)))
            exit_status = g_subprocess_get_exit_status(G_SUBPROCESS(source));
        else if (g_subprocess_get_if_signaled(G_SUBPROCESS(source)))
            exit_status = -g_subprocess_get_term_sig(G_SUBPROCESS(source));
    }
    if (ctx->cb && !ctx->cancelled)
        ctx->cb(ok && exit_status == 0, exit_status,
                out ? out : "", errout ? errout : "",
                err ? err->message : NULL, ctx->user_data);
    g_clear_error(&err);
    g_free(out);
    g_free(errout);
    if (ctx->cancellable)
        g_object_unref(ctx->cancellable);
    if (ctx->proc)
        g_object_unref(ctx->proc);
    g_free(ctx);
}

AdaPiCliJob *ada_pi_cli_run(const char *cwd, const char *const *argv,
                            AdaPiCliDoneCb cb, gpointer user_data)
{
    if (!argv || !argv[0] || !*argv[0])
        return NULL;
    GSubprocessLauncher *launcher = g_subprocess_launcher_new(
        G_SUBPROCESS_FLAGS_STDOUT_PIPE | G_SUBPROCESS_FLAGS_STDERR_PIPE);
    if (cwd && *cwd)
        g_subprocess_launcher_set_cwd(launcher, cwd);
    char *path_env = prepend_path_env(argv[0]);
    if (path_env)
        g_subprocess_launcher_setenv(launcher, "PATH", path_env, TRUE);
    g_free(path_env);
    GError *err = NULL;
    GSubprocess *proc = g_subprocess_launcher_spawnv(launcher, argv, &err);
    g_object_unref(launcher);
    if (!proc) {
        if (cb)
            cb(FALSE, -1, "", "", err ? err->message : tr("启动子进程失败"),
               user_data);
        g_clear_error(&err);
        return NULL;
    }
    AdaPiCliJob *ctx = g_new0(AdaPiCliJob, 1);
    ctx->cb = cb;
    ctx->user_data = user_data;
    ctx->proc = proc;
    ctx->cancellable = g_cancellable_new();
    g_subprocess_communicate_utf8_async(proc, NULL, ctx->cancellable,
                                        on_communicate, ctx);
    return ctx;
}

void ada_pi_cli_cancel(AdaPiCliJob *job)
{
    if (!job)
        return;
    job->cancelled = TRUE;
    if (job->cancellable)
        g_cancellable_cancel(job->cancellable);
}
