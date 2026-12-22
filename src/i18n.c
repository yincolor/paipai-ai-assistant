#include "i18n.h"

#include <string.h>

typedef struct {
    const char *zh;
    const char *en;
} Translation;

static const Translation kTranslations[] = {
    { "无效的附件路径", "Invalid attachment path" },
    { "无法读取附件：%s", "Unable to read attachment: %s" },
    { "图片过大（最大 5 MiB）：%s", "Image is too large (max 5 MiB): %s" },
    { "仅支持 PNG/JPEG/WebP/GIF 图片：%s", "Only PNG/JPEG/WebP/GIF images are supported: %s" },
    { "启动子进程失败", "Failed to start subprocess" },
    { "[图片]", "[Image]" },
    { "(未知会话)", "(Unknown session)" },
    { " 失败", " failed" },
    { " 完成", " done" },
    { " 已取消\n", " cancelled\n" },
    { " 已回复\n", " replied\n" },
    { " …（%d 行）", " … (%d lines)" },
    { "%s\n\n%s\n\n第三方包可能执行扩展代码，请确认来源可信。",
      "%s\n\n%s\n\nThird-party packages can execute extension code. Only install from trusted sources." },
    { "PI 扩展", "PI Extension" },
    { "[上下文压缩完成]\n", "[Context compaction complete]\n" },
    { "[切换会话被扩展取消]\n", "[Session switch cancelled by extension]\n" },
    { "[压缩上下文...]\n", "[Compacting context...]\n" },
    { "[压缩失败] ", "[Compaction failed] " },
    { "[启动 PI 失败] %s\n", "[Failed to start PI] %s\n" },
    { "[图片] ", "[Image] " },
    { "[工具] ", "[Tool] " },
    { "[工具]", "[Tool]" },
    { "[工具结果] ", "[Tool result] " },
    { "[工具结果]", "[Tool result]" },
    { "[思考] ", "[Thinking] " },
    { "[扩展对话框] ", "[Extension dialog] " },
    { "[扩展错误] ", "[Extension error] " },
    { "[补全]", "[Completion]" },
    { "[退出码 %d]\n", "[Exit code %d]\n" },
    { "[通知", "[Notification" },
    { "\n[PI 进程被信号 %d 终止]\n", "\n[PI process terminated by signal %d]\n" },
    { "\n[PI 进程退出，退出码 %d]\n", "\n[PI process exited with code %d]\n" },
    { "npm:@scope/pkg / git:github.com/user/repo / 本地路径",
      "npm:@scope/pkg / git:github.com/user/repo / local path" },
    { "上传图片", "Upload image" },
    { "上传文件", "Upload file" },
    { "中设置 pi_command=<绝对路径>，或设置环境变量 PI_BIN。\n",
      "and set pi_command=<absolute path>, or set the PI_BIN environment variable.\n" },
    { "会话 token / 成本统计", "Session token / cost stats" },
    { "会话名称：", "Session name:" },
    { "你", "You" },
    { "保存", "Save" },
    { "停止当前生成", "Stop generating" },
    { "关闭", "Close" },
    { "切换会话", "Switch session" },
    { "删除", "Delete" },
    { "删除会话", "Delete session" },
    { "删除会话文件失败", "Failed to delete session file" },
    { "刷新会话列表", "Refresh session list" },
    { "刷新列表", "Refresh list" },
    { "剪贴板历史", "Clipboard history" },
    { "卸载", "Uninstall" },
    { "卸载插件", "Uninstall plugin" },
    { "卸载此插件/包", "Uninstall this plugin/package" },
    { "发送 (Enter)", "Send (Enter)" },
    { "输入消息…（Enter 发送，Shift+Enter 换行）",
      "Type a message… (Enter to send, Shift+Enter for newline)" },
    { "发送", "Send" },
    { "发送切换请求失败", "Failed to send switch request" },
    { "发送队列已满或进程不可用", "Send queue is full or PI process is unavailable" },
    { "取消", "Cancel" },
    { "否", "No" },
    { "启动失败: %s\n", "Failed to start: %s\n" },
    { "命令", "Commands" },
    { "命令输出：", "Command output:" },
    { "在选定目录新建会话", "New session in a selected directory" },
    { "在选定目录新建会话 (Ctrl+N)", "New session in a selected directory (Ctrl+N)" },
    { "请选择左侧会话，或点击“在选定目录新建会话”开始",
      "Select a session on the left, or click \"New session in a selected directory\" to start" },
    { "切换工作目录", "Switch working directory" },
    { "切换工作目录…", "Switch working directory..." },
    { "选择新的工作目录", "Choose a new working directory" },
    { "当前已在该工作目录", "Already in this working directory" },
    { "会话文件不存在或为空", "Session file does not exist or is empty" },
    { "[PI 错误输出]\n", "[PI error output]\n" },
    { "当前工作目录：%s（点击切换）", "Working directory: %s (click to switch)" },
    { "复制路径", "Copy path" },
    { "退出当前会话", "Close current session" },
    { "关闭标签页", "Close tab" },
    { "退出会话", "Exit session" },
    { "已复制工作目录", "Working directory copied" },
    { "安装", "Install" },
    { "安装插件", "Install plugin" },
    { "工具", "Tool" },
    { "工具结果", "Tool result" },
    { "已删除当前会话，开始新会话", "Deleted current session; started a new session" },
    { "已安装的插件 / 扩展包", "Installed plugins / extension packages" },
    { "已新建会话", "New session created" },
    { "已有插件命令正在执行，请稍候...\n", "A plugin command is already running, please wait...\n" },
    { "已清空剪贴板历史", "Clipboard history cleared" },
    { "已退出", "Exited" },
    { "当前会话正在运行，请先停止", "The current session is running; please stop it first" },
    { "当前模型支持的思考等级", "Thinking levels supported by the current model" },
    { "当前模型支持的思考等级（加载中）", "Thinking levels supported by the current model (loading)" },
    { "当前正在运行，请先停止", "Currently running; please stop it first" },
    { "思考过程", "Thinking process" },
    { "插件 / 扩展", "Plugins / Extensions" },
    { "插件 / 扩展管理", "Plugin / Extension Manager" },
    { "插件配置已更新，正在重启 PI 以加载…", "Plugin configuration updated; restarting PI to reload..." },
    { "插件配置已更新，请在空闲时重启 PI 以加载", "Plugin configuration updated; restart PI when idle to reload" },
    { "插入 / 斜杠命令（Tab 可补全）", "Insert / slash command (Tab to complete)" },
    { "搜索会话…", "Search sessions..." },
    { "新建会话 (Ctrl+N)", "New session (Ctrl+N)" },
    { "新建会话", "New session" },
    { "新会话", "New session" },
    { "无法打开文件选择器", "Unable to open file chooser" },
    { "无法打开目录选择器", "Unable to open directory chooser" },
    { "无法读取图片", "Unable to read image" },
    { "是", "Yes" },
    { "暂无剪贴板历史", "No clipboard history" },
    { "更新全部已安装扩展 (pi update --extensions)",
      "Update all installed extensions (pi update --extensions)" },
    { "更新扩展", "Update extensions" },
    { "最多一次添加 4 张图片", "Up to 4 images can be attached at a time" },
    { "未发现已安装的插件/扩展包", "No installed plugins/extension packages found" },
    { "未找到会话文件", "Session file not found" },
    { "未知错误", "Unknown error" },
    { "正在切换会话…", "Switching session..." },
    { "正在加载会话…", "Loading session..." },
    { "正在打开会话…", "Opening session..." },
    { "正在重启 PI 进程…", "Restarting PI process..." },
    { "注意：第三方插件可执行代码，安装前请确认来源可信；修改后会自动重启空闲的 PI 会话。",
      "Warning: Third-party plugins can execute code. Only install from trusted sources; idle PI sessions will restart automatically after changes." },
    { "派派AI助手", "Paipai AI Assistant" },
    { "清空", "Clear" },
    { "清空历史", "Clear history" },
    { "清空输入内容和附件", "Clear input text and attachments" },
    { "点击会话即可切换", "Click a session to switch" },
    { "用户", "User" },
    { "确定", "OK" },
    { "确定删除会话文件？\n%s", "Delete this session file?\n%s" },
    { "确定卸载以下插件/包？", "Uninstall the following plugin/package?" },
    { "确定安装以下插件/包？", "Install the following plugin/package?" },
    { "移除附件", "Remove attachment" },
    { "管理 PI 插件与扩展包", "Manage PI plugins and extension packages" },
    { "粘贴", "Paste" },
    { "粘贴剪贴板文本到输入框", "Paste clipboard text into input" },
    { "系统", "System" },
    { "自动压缩", "Auto compact" },
    { "自动重试", "Auto retry" },
    { "请看图片", "Please see the image(s)" },
    { "请确认已安装 pi 并加入 PATH；也可在 ~/.config/paipai-ai-assistant/config.ini ",
      "Please ensure pi is installed and in PATH; alternatively edit ~/.config/paipai-ai-assistant/config.ini " },
    { "请输入 npm: / git: / 本地路径形式的包来源。\n",
      "Enter a package source in npm: / git: / local path form.\n" },
    { "选择图片附件", "Choose image attachments" },
    { "选择图片附件（也可拖拽图片到输入区）",
      "Choose image attachments (or drag images into the input)" },
    { "选择文件并插入 @路径 引用", "Choose files and insert @path references" },
    { "选择新会话的工作目录", "Choose working directory for new session" },
    { "选择要引用的文件", "Choose files to reference" },
    { "重启 PI 进程", "Restart PI process" },
    { "重命名", "Rename" },
    { "重命名会话", "Rename session" },
    { "错误", "Error" },
    { "附件", "Attachment" },
    { "项目 (-l)", "Project (-l)" },
    { "项目", "Project" },
    { "%s\n原工作目录不存在：%s", "%s\nOriginal working directory does not exist: %s" },
    { "删除会话…", "Delete session..." },
    { "删除旧会话", "Delete old session" },
    { "删除旧会话文件失败", "Failed to delete old session file" },
    { "原本工作目录缺失", "Original working directory missing" },
    { "启动 PI 进程失败", "Failed to start PI process" },
    { "在其它目录继续", "Continue in another directory" },
    { "在其它目录继续…", "Continue in another directory..." },
    { "工作目录不存在", "Working directory does not exist" },
    { "左键切换会话，右键重命名/删除", "Left-click to switch session, right-click to rename/delete" },
    { "已显示最近对话，正在切换会话…", "Recent conversation shown, switching session..." },
    { "已显示最近对话，正在同步会话状态…", "Recent conversation shown, syncing session state..." },
    { "所选工作目录不存在", "Selected working directory does not exist" },
    { "打开会话文件所在目录", "Open session file directory" },
    { "打开所在目录", "Open containing directory" },
    { "打开链接", "Open link" },
    { "无法打开链接", "Unable to open link" },
    { "复制", "Copy" },
    { "无法打开目录", "Unable to open directory" },
    { "是否删除旧的会话？", "Delete the old session?" },
    { "正在目标目录创建派生会话…", "Creating derived session in target directory..." },
    { "派生会话未生成，已保留原会话", "Derived session not created; kept original session" },
    { "目录不存在", "Directory does not exist" },
    { "目录缺失", "Directory missing" },
    { "该会话保存的工作目录不存在，无法直接打开。\n\n工作目录：%s\n会话文件：%s", "The session's saved working directory does not exist and cannot be opened directly.\n\nWorking directory: %s\nSession file: %s" },
    { "选择“在其它目录继续”后，将在所选目录创建派生会话；勾选删除时，仅在派生成功后删除原会话。", "After choosing \"Continue in another directory\", a derived session will be created in the selected directory; if deletion is checked, the original session is deleted only after the derived session succeeds." },
    { "选择继续会话的工作目录", "Choose a working directory to continue the session" },
    { "（未知）", "(Unknown)" },
    { "bash 工具", "bash tool" },
    { "excludeFromContext：命令输出存入会话但不加入模型上下文", "excludeFromContext: command output is stored in the session but omitted from model context" },
    { "中止 bash", "Abort bash" },
    { "发送失败（进程不可用或队列已满）", "Send failed (process unavailable or queue full)" },
    { "失败", "Failed" },
    { "完成", "Done" },
    { "已中止", "Aborted" },
    { "排除出上下文", "Exclude from context" },
    { "正在中止…", "Aborting..." },
    { "输入 bash 命令…", "Enter a bash command..." },
    { "输出已截断", "Output truncated" },
    { "运行", "Run" },
    { "运行中…", "Running..." },
    { "退出码", "Exit code" },
};

static AdaLang g_lang = ADA_LANG_EN;

static gboolean parse_lang_code(const char *code, AdaLang *out)
{
    if (!code || !*code)
        return FALSE;
    while (*code == ' ' || *code == '\t')
        code++;
    if (g_ascii_strncasecmp(code, "zh", 2) == 0) {
        *out = ADA_LANG_ZH;
        return TRUE;
    }
    if (g_ascii_strncasecmp(code, "en", 2) == 0) {
        *out = ADA_LANG_EN;
        return TRUE;
    }
    return FALSE;
}

static void detect_system_lang(void)
{
    static const char *vars[] = { "LC_ALL", "LC_MESSAGES", "LANG", "LANGUAGE" };
    for (size_t i = 0; i < G_N_ELEMENTS(vars); i++) {
        const char *val = g_getenv(vars[i]);
        if (!val || !*val)
            continue;
        /* LANGUAGE may be a colon-separated priority list. */
        char **parts = g_strsplit(val, ":", -1);
        for (guint j = 0; parts[j]; j++) {
            AdaLang lang;
            if (parse_lang_code(parts[j], &lang)) {
                g_lang = lang;
                g_strfreev(parts);
                return;
            }
        }
        g_strfreev(parts);
        if (g_ascii_strncasecmp(val, "C", 1) == 0 &&
            (val[1] == '\0' || val[1] == '.'))
            continue;
        if (g_ascii_strncasecmp(val, "POSIX", 5) == 0)
            continue;
        break;
    }
    g_lang = ADA_LANG_EN;
}

void ada_i18n_init(int *argc, char ***argv)
{
    g_lang = ADA_LANG_EN;
    gboolean forced = FALSE;
    if (argc && argv && *argv) {
        int out = 1;
        for (int i = 1; i < *argc; i++) {
            const char *arg = (*argv)[i];
            if (g_strcmp0(arg, "--lang") == 0) {
                if (i + 1 < *argc) {
                    AdaLang lang;
                    if (parse_lang_code((*argv)[i + 1], &lang)) {
                        g_lang = lang;
                        forced = TRUE;
                    } else {
                        g_printerr("Invalid --lang value: %s (expected zh or en)\n",
                                   (*argv)[i + 1]);
                    }
                    i++;
                } else {
                    g_printerr("Missing value for --lang (expected zh or en)\n");
                }
                continue;
            }
            if (g_str_has_prefix(arg, "--lang=")) {
                AdaLang lang;
                const char *code = arg + strlen("--lang=");
                if (parse_lang_code(code, &lang)) {
                    g_lang = lang;
                    forced = TRUE;
                } else {
                    g_printerr("Invalid --lang value: %s (expected zh or en)\n", code);
                }
                continue;
            }
            (*argv)[out++] = (*argv)[i];
        }
        (*argv)[out] = NULL;
        *argc = out;
    }
    if (!forced)
        detect_system_lang();
}

gboolean ada_i18n_set_lang(const char *code)
{
    AdaLang lang;
    if (!parse_lang_code(code, &lang))
        return FALSE;
    g_lang = lang;
    return TRUE;
}

AdaLang ada_i18n_lang(void)
{
    return g_lang;
}

const char *ada_i18n_lang_code(void)
{
    return g_lang == ADA_LANG_ZH ? "zh" : "en";
}

static GHashTable *g_en_map;

static void ensure_en_map(void)
{
    if (g_en_map)
        return;
    g_en_map = g_hash_table_new(g_str_hash, g_str_equal);
    for (size_t i = 0; i < G_N_ELEMENTS(kTranslations); i++)
        g_hash_table_insert(g_en_map, (gpointer)kTranslations[i].zh,
                            (gpointer)kTranslations[i].en);
}

const char *ada_tr(const char *zh)
{
    if (!zh || g_lang == ADA_LANG_ZH)
        return zh ? zh : "";
    ensure_en_map();
    const char *en = g_hash_table_lookup(g_en_map, zh);
    return en ? en : zh;
}
