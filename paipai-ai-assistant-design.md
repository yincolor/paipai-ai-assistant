# Paipai AI Assistant（派派AI助手）设计文档（v2，按 PI RPC 实际协议校正）

> 校正依据：本机 PI 1.10.0 的 `docs/rpc.md`、`docs/rpc-commands.md`、`docs/json.md`、
> `docs/rpc-extension-ui.md` 以及 `pi --help`。路线与阶段见 `docs/项目路线图.md`。

## 一、项目目标

本项目基于纯 C 语言 + GTK4，实现一个轻量的 PI Agent RPC 桌面客户端。核心目标是把 PI 作为
后台子进程常驻，通过 stdin/stdout 上的 JSONL 协议完成双向通信，在窗口里呈现 AI 对话流、
工具执行事件、扩展交互和会话控制状态。整个程序不依赖 Node.js 运行时作为 UI 层，所有 UI
渲染、协议解析、子进程管理都在原生 C 代码里完成。

v1 范围：单 pi 子进程、单会话。待办 / 后续方向统一见根目录 `TODO.md`。

## 二、整体架构

三层结构，职责分离：

- **UI 层**（`src/ui/`）：GTK4 Application + Window + Widgets，只运行在 GTK 主线程。
- **RPC 协议层**（`src/pi_core/`）：JSONL 分帧、命令序列化、ID 映射、超时、事件分发、
  流式消息重建、会话状态机。不依赖 GTK，可脱离界面单测。
- **子进程管理层**（`src/pi_core/process.*`）：fork/exec 启动 `pi --mode rpc`，非阻塞
  读写、stderr 排空、背压、生命周期与关闭。

数据流：用户发送 → 协议层生成唯一 `id` 写入子进程 stdin → PI 接受后返回 `response`
（仅表示 accepted/queued/handled，不表示完成）→ stdout 持续输出 session 事件 →
分帧 + JSON 解析 → `response` 按 `id` 匹配 pending map，事件交状态机 → UI 更新。

主循环模型（关键约束）：

- stdout 必须**持续消费**（停止读取会阻塞 PI）；stderr 必须**持续排空**（否则管道满会
  死锁），只写入有界日志环，绝不解析为协议。
- stdin 写入非阻塞，维护发送队列与高低水位做背压；发送按钮在队列超阈值时禁用，绝不阻塞
  GTK 主线程。
- 流式 `message_update` 的 delta 在内存中累积，刷新 UI 合并到约 16–33ms 一次。
- 所有 IO 均通过 GLib 主循环的 nonblocking fd watch 进行，不使用阻塞的
  `Gio.DataInputStream.read_line_*`。

## 三、GTK4 窗口布局（v0.2 实现状态）

- 主窗口默认 1200×800，支持缩放；根布局为垂直 `GtkBox`：顶部工具栏 + 主体 `GtkPaned`。
- 顶部工具栏：模型 `GtkDropDown`（来自 `get_available_models`，切换发送 `set_model` 带
  `provider` + `modelId`）、思考等级 `GtkDropDown`（动态来自
  `get_available_thinking_levels`，随模型切换/模型变更事件刷新）、自动压缩/自动重试开关、
  状态标签、token/成本/上下文统计标签、停止（`abort`）与重启进程按钮。原“会话”下拉菜单
  已移除，功能全部由左侧栏承担。
- 主体左侧：**会话栏**。`GtkPaned` start child，包含新建会话、选定目录新建会话、刷新、
  搜索框、会话列表（标题/摘要、工作目录、时间与模型，当前会话高亮，工作目录缺失标记）
  以及底部插件管理入口。会话来源为 `~/.pi/agent/sessions` 扫描结果（`session_dir` 可覆盖）。
  点击切换统一走 RPC `switch_session`（Pi 按目标会话切换运行时 cwd，不跨目录重启）；Pi
  未运行时才以 `cwd + --session <path>` 重启。会话操作放在右键菜单（打开所在目录/重命名/
  删除）。工作目录缺失的会话点击时弹出处理对话框（打开会话文件所在目录/删除/在其它目录
  继续，后者通过 Pi `--fork <source>` 在目标目录创建派生会话，可选在成功后删除旧会话）。
- 主体右侧：对话区 + 输入区。
  - 对话区为 `GtkScrolledWindow` 包裹 `GtkBox` 消息气泡列表：用户右侧高亮、PI 左侧、
    工具等宽、系统低对比度；每条 assistant 消息包含可折叠的“思考过程” `GtkExpander`。
    工具气泡按相位区分：运行中（`tool_execution_start` / `toolCall`）用主题色左竖条、
    角色标签“工具”；结果（`tool_execution_end` / `toolResult`）角色标签“工具结果”，
    失败用 `@error_color` 红竖条。工具气泡用 `GtkExpander` 默认折叠为一行摘要
    （“角色 首行…”），点击展开完整内容，替代字节截断。
    打开会话时从会话 JSONL 尾部只读解析最近消息（每次 30 条），上滚自动加载更早批次并
    保持视口位置；流式更新只修改当前气泡标签，避免整段重绘和滚动闪烁；自动滚动由
    `GtkAdjustment::changed` + 跟随底部标志驱动，布局稳定后重试到底部。
    对话区避免 GTK 焦点滚动干扰：可选中气泡标签设为非 focusable（仍可鼠标选择），
    并关闭 `GtkScrolledWindow` 内部 `GtkViewport` 的 `scroll-to-focus`；click 手势
    仅把焦点放到 chat_box 以启用键盘快捷键，并在抢焦点前后保存/恢复滚动位置兜底。
  - 对话区支持 WASD 滚动、中键拖拽平移、Ctrl+滚轮/中键滚轮字体缩放、`Ctrl+C` 复制记录。
  - 输入区上方为临时状态提示栏、附件 chip 栏与工具栏（上传图片 / 上传文件 / 命令 / 粘贴 /
    清空）；粘贴打开剪贴板历史列表（最多 20 条，持久化到配置文件目录）。
  - 底部为多行 `GtkTextView`（外层 ScrolledWindow）+ 等高带边框发送按钮；`Enter` 发送、
    `Shift+Enter` 换行、`Tab` slash 补全、`Ctrl+Up/Down` 输入历史。
- 扩展 UI 对话框（select / confirm / input / editor）使用 `GtkWindow` 模态窗口实现并回复
  `extension_ui_response`（含取消）；notify / setStatus / setTitle / setEditorText /
  setWidget 映射到状态提示、标题与编辑器文本。状态文本会清理 ANSI 转义并做 UTF-8 安全截断。
- 插件 / 扩展管理窗口：`pi list` 展示用户/项目作用域包；支持安装/卸载/更新全部扩展、
  二次确认与输出日志；CLI 通过 `src/pi_cli.*` 异步无 shell 执行。
- 国际化：`src/i18n.*` 支持中/英文（系统语言检测 + `--lang zh|en` 覆盖），覆盖窗口标题、
  按钮、提示、对话框与状态文案；图标按浅色/深色主题从 GResource 选择。

## 四、RPC 协议核心实现要点

- 启动：`pi --mode rpc`（可选 `--session <file>` 恢复、`--session-dir`、`--no-session`、
  `--provider`/`--model` 等）。启动后先发 `get_state` 与 `get_available_models` 握手。
- 帧格式：严格 JSONL，一行一个 JSON 对象，以 `\n` 结尾。客户端维护**有界字节缓冲**，
  只按 LF 切分，剥离行尾可选 `\r`；U+2028 / U+2029 是 JSON 字符串内合法字符，绝不作为
  分帧边界。注意 GLib 的 `GDataInputStream.read_line` 亦只按 LF，但它是阻塞接口，不作为
  主循环读取方案；我们直接在非阻塞 fd watch 中 `read()` 字节喂给分帧器。
- 单帧长度上限可配置（默认如 64 MiB）；超限报错并重置缓冲，避免内存失控。非法 UTF-8
  按帧级错误处理并记录日志，不影响后续帧。
- 命令：`prompt`、`steer`、`follow_up`、`abort`、`clear_queue`、`new_session`、
  `get_state`、`get_messages`、`set_model`（`provider` + `modelId`）、`get_available_models`、
  `set_thinking_level`、`cycle_thinking_level`、`get_available_thinking_levels`、
  `set_auto_compaction`、`set_auto_retry`、`abort_retry`、`compact`、`bash`、`abort_bash`、
  `get_session_stats`、`switch_session`、`get_commands`、`set_session_name` 等。
- 关联：每条命令带唯一字符串 `id`（如 `req-1`），response 原样带回 `id`。异步处理，
  不能假设响应顺序。response 只有 `success:false + error`，**没有数字错误码**；运行期
  失败通过事件流体现（`auto_retry_*`、`message_end` stopReason、`tool_execution_end.isError`、
  `compaction_end.errorMessage`、`extension_error`）。
- 超时：pending map 的超时只等 **response**，按命令类型设置；`prompt` 的 response 通常
  立即返回 `{"disposition":"started|queued|handled"}`，真实运行时长以 `agent_settled`
  判断，不设 30 秒任务死线。`abort`/`compact`/`bash` 等可能长时间运行，超时策略单独定义；
  无副作用读取命令可有限重试，`prompt` 等有副作用命令不得自动重试。
- 状态机：`agent_start` → running；`agent_end` 只结束一次低层 run（可能因
  retry/compaction/steering/follow-up 继续）；`agent_settled` 才是 agent 无后续自动工作，
  `aborted` 表示被中止。`data.disposition == "handled"` 时不会启动 run，不等待
  `agent_settled`。初始状态取 `get_state`（`isStreaming` 等）。
- 模型/思考等级：`get_available_thinking_levels` 的结果只对**当前模型**有效；切换模型
  （`set_model` 成功）或收到模型变更事件后必须重新请求并替换列表，同时用 `get_state`
  同步新的 `thinkingLevel`。
- 事件覆盖：`message_start`、`message_update`（`assistantMessageEvent`：
  text/thinking/toolcall 的 start/delta/end）、`message_end`（权威最终消息，覆盖流式
  重建结果）、`tool_execution_start/update/end`、`turn_start/end`、`agent_*`、
  `queue_update`、`compaction_*`、`auto_retry_*`、`thinking_level_changed`、
  `session_info_changed`、`entry_appended`、`bash_execution_update`、`extension_error`。
- 扩展 UI 子协议：`extension_ui_request` 的 dialog 方法（select/confirm/input/editor）
  必须回复 `extension_ui_response`（匹配 `id`，含 `cancelled:true`），否则扩展阻塞直到
  自身超时；fire-and-forget 方法（notify/setStatus/setWidget/setTitle/set_editor_text）
  不需要回复。
- 背压：写队列上限（如 1 MiB），超水位禁用发送；stdout 始终排空。

## 五、错误处理与稳定性

- 子进程启动失败：在提示栏显示 stderr/错误原因与配置提示（`pi_command` / `PI_BIN`）；
  `pi` 解析支持配置文件 → PATH → PI_BIN → 常见安装路径，并将所在目录前置子进程 PATH。
- 单实例运行（`GApplication`）；调试可用 `ADA_ALLOW_MULTI=1` 启动多实例。
- 子进程异常退出：UI 提示并提供重启；保存 `get_state` 返回的 `sessionFile`，重启时用
  `pi --mode rpc --session <file>`，并从会话 JSONL 尾部懒加载恢复界面（不调用全量
  `get_messages`）。`--no-session` 模式明确提示无法恢复上下文。
- 切换/派生前预检查会话 `cwd` 是否存在；失败时回滚聊天区、高亮和当前 cwd，不自动创建
  或迁移目录。
- 优雅关闭：关闭子进程 stdin → 等待（如 3s）→ SIGTERM → 再等待（如 2s）→ SIGKILL；
  回收子进程，取消所有 timeout/source，清理 pending 与对话框。
- EPIPE / SIGPIPE / EINTR / 部分读写均按失败或重试处理；stderr 进入有界日志环。
- 有界性：单帧上限、历史/工具输出显示上限、日志环上限、写队列上限、流式缓冲上限。
- 内存安全原则：切片带长度、失败路径统一清理、不保存
  realloc 后指针、回调绑定对象生命周期、先检查再计算长度。
- 插件 CLI 子进程支持取消：窗口销毁时取消进行中的异步任务，回调检查生成标记/存活对象，
  避免访问已释放的 App；剪贴板异步读取同样有取消与存活检查。

## 六、开发顺序与状态（v0.2.0）

1. ✅ 脚手架、构建、sanitizer、协议备忘、`fake_pi.py`。
2. ✅ 协议核心（分帧、pending map、进程管理、状态机）+ 自动化测试。
3. ✅ 最小 GTK4 界面，跑通真实 PI 一轮对话与中止。
4. ✅ 完整事件渲染、扩展 UI、重启恢复、有界性与快捷键。
5. ✅ 会话栏/切换/重命名/删除、模型与动态 thinking 等级、统计、配置持久化、插件管理、
   图片附件、剪贴板历史、气泡视图、国际化、PNG 应用图标。
6. ✅ 打包（tgz/deb/rpm/SHA256SUMS）、README、CI 门禁、工具卡片逐条折叠。
   待办 / 后续方向统一见根目录 `TODO.md`。
