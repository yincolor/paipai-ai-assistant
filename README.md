# Paipai AI Assistant（派派AI助手）

**派派AI助手 — AI 桌面窗口客户端**

纯 C11 + GTK4 编写的 PI Agent RPC 桌面客户端。打开会话时启动 `pi --mode rpc` 子进程，
通过 stdin/stdout 上的 JSONL 协议通信，在原生 GTK4 窗口中呈现对话气泡、可折叠思考过程、
工具事件、会话管理与插件管理。

## 功能概览

### 对话与会话
- **左侧会话栏**：自动扫描 `~/.pi/agent/sessions`（可用配置项 `session_dir` 覆盖），
  按时间倒序展示会话名称/首条消息摘要、工作目录与模型；支持搜索、刷新、点击切换、
  在选定目录新建会话、重命名（`set_session_name`）与删除（二次确认）。
  启动时不自动创建空白会话、也不启动 pi 进程，右侧显示空状态提示；
  打开历史会话或点击“在选定目录新建会话”后才启动 pi 并显示右侧对话区：
  顶层为会话工具栏（模型、思考等级、自动压缩/重试、统计、停止/重启、退出当前会话），
  中层为对话显示区，底层为输入工具栏、输入框与发送按钮。
  当前会话在左侧列表中以高亮 + 左侧竖条突出显示；左键点击当前会话项会退出该会话
  （不删除文件），对话区域顶部栏最右侧的关闭按钮同样用于退出当前会话；删除当前会话后也回到空状态。
  - 会话切换统一使用 RPC `switch_session`（Pi 会按目标会话文件切换运行时 cwd，不再跨目录重启进程）；Pi 未运行时才用 `--session` 重启恢复。切换失败会回滚聊天区与会话高亮，保持 UI 与 Pi 实际状态一致。
  - 打开会话时从会话 JSONL 文件尾部**只读**解析最近 30 条可显示消息，向上滚动到顶部附近再每次加载更早 30 条；按 `id/parentId` 回溯当前分支，避免显示已放弃分支。不再在切换时调用全量 `get_messages`。
  - 会话行默认只显示文本，操作通过**右键菜单**完成：打开所在目录（会话工作目录）、重命名会话、删除会话。右键菜单只在打开时临时创建，避免每行常驻多个按钮。
  - 会话记录的原始工作目录不存在时，列表显示“目录缺失”标记；点击该会话会弹出“原本工作目录缺失”对话框，提供：
    - 打开会话文件所在目录；
    - 删除会话（进入二次确认）；
    - 在其它目录继续…：选择已有目录后由 Pi `--fork <原会话>` 创建派生会话，原会话保留；可勾选“是否删除旧的会话？”（默认勾选，仅在派生成功后删除旧会话）。
  - 会话运行中禁止切换/删除，避免丢失流式响应。
  - 会话列表在后台线程增量扫描，并将会话文件元数据（`path + size + mtime`）缓存在
    `~/.cache/paipai-ai-assistant/session_index.json`；未变更文件直接命中缓存。可用
    `ADA_SESSION_CACHE=<path>` 指定缓存文件，`ADA_NO_SESSION_CACHE=1` 完全关闭缓存。
    缓存只是只读的 UI 加速层，不替代 PI 的会话管理。
- **对话气泡**：按角色区分圆角气泡（用户右侧高亮、PI 左侧、工具等宽、系统提示）；
  文本可选中，`Ctrl+C` 复制完整对话记录。工具气泡区分「运行中」（主题色左竖条）与
  「工具结果」（成功默认、失败红色左竖条），实时事件与历史记录均按此呈现；工具气泡
  **默认折叠为一行**（末尾 `…`），点击展开显示完整内容。
  点击气泡不再触发视口跳动（可选中标签禁用键盘焦点 + 关闭内部 `GtkViewport` 的
  `scroll-to-focus`，彻底避免 GTK 焦点滚动干扰）。
- **可折叠思考**：每条 assistant 消息的 thinking 放在“思考过程”展开框中，默认收起；
  流式生成时只更新当前气泡，不整段重绘，不会出现滚动条反复跳顶部/底部。
- **智能自动滚动**：只在用户位于底部时跟随最新消息；用户上滚查看历史时不会被拉回底部；
  打开会话后的自动滚动会在布局稳定后重试到底部，确保最后一条消息完整可见。
- **结构化历史**：从会话 JSONL 只读解析文本、thinking、图片标记、`toolCall` 与
  `toolResult`；`toolCall` 渲染为「工具」运行中气泡，`toolResult` 按 `isError` 渲染为
  成功/失败「工具结果」气泡（均折叠为一行，点击展开完整内容）；实时消息仍由 Pi RPC
  事件流更新。

### 输入区与附件
- 多行输入（`GtkTextView`）：`Enter` 发送、`Shift+Enter` 换行、`Ctrl+Up/Down` 输入历史、
  `Tab` slash 命令补全。
- 输入框上方工具栏：
  - **工作目录**：左侧显示当前会话工作目录（家目录缩写为 `~`，tooltip 显示完整路径）；
    点击弹出菜单，提供「切换工作目录…」（基于当前会话用 Pi `--fork` 在目标目录派生新会话，
    保留历史、旧会话不删）、「打开所在目录」、「复制路径」；AI 运行中或切换会话期间禁用。
  - **上传图片**：选择图片附件（最多 4 张，单张 ≤ 5 MiB，PNG/JPEG/WebP/GIF），也支持
    拖拽图片到输入区；缩略图 chip 可单独移除。
  - **上传文件**：图片自动作为附件，其他文件插入 `@路径` 引用。
  - **命令**：插入 `/` 斜杠命令并聚焦输入框。
  - **粘贴**：从剪贴板历史列表选择要粘贴的文本；历史最多保留 20 条并持久化到
    `~/.config/paipai-ai-assistant/clipboard_history.txt`。
  - **清空**：清空输入内容与附件。
- 发送按钮与输入框同高（78×90），带边框与图标/文字；发送时按 PI RPC
  `images: [{type, data(base64), mimeType}]` 协议随 `prompt`/follow-up 发送。

### 模型、思考等级与统计
- 模型下拉来自 `get_available_models`，切换时发送 `set_model`（`provider` + `modelId`）。
- 思考等级不再写死：调用 `get_available_thinking_levels` 获取当前模型支持的等级；
  启动、切换模型及收到模型变更事件后自动刷新，并同步当前 `thinkingLevel`。
- 自动压缩、自动重试开关，token/成本/上下文统计显示（`get_session_stats`），
  在启动、切换会话、`agent_settled` 后自动刷新。

### 插件 / 扩展管理
- 左侧栏底部“插件 / 扩展”打开管理窗口。
- 通过安全的异步子进程（无 shell）调用 PI CLI：
  `pi list`、`pi install <source> [-l]`、`pi remove <source> [-l]`、
  `pi update --extensions`。
- 展示用户/项目作用域的已安装包与路径；支持安装 npm/git/本地路径、卸载、更新全部扩展；
  显示完整命令输出与错误；安装/卸载前二次确认并提示第三方代码风险。
- 变更成功后刷新列表；会话空闲时自动重启 PI 加载新扩展，运行中则提示稍后手动重启。

### 扩展 UI 与稳定性
- 支持 `extension_ui_request` 的 select / confirm / input / editor 对话框并回复
  `extension_ui_response`（含取消）；notify / setStatus / setTitle / setEditorText /
  setWidget 处理；进程退出或窗口销毁时取消挂起对话框。
- 状态/通知显示在输入区上方的临时提示栏（6 秒自动隐藏），不进入对话流；扩展状态文本会
  清理 ANSI 转义序列，避免顶部状态栏乱码。
- 子进程异常退出后显示提示并可用 `--session <file>` 重启恢复；启动失败显示明确错误与配置提示。
- 缺失工作目录、切换失败等场景均由客户端预检查或回滚处理，不自动修改或迁移原会话。
- 有界性：单帧上限、transcript 512 KiB 上限、写队列 1 MiB 上限、工具气泡默认折叠为
  一行（点击展开完整内容）、stderr 日志环 64 KiB。

### 界面与主题
- 图标：`assets/icons/light` 与 `assets/icons/dark` 两套 SVG 通过
  `assets/ada.gresource.xml` 编译进程序，按浅色/深色主题自动选择；应用图标为
  `packaging/paipai-ai-assistant.png`（512×512 RGBA 圆角透明 PNG），同时嵌入资源并在
  安装后放入 hicolor 图标主题。
- 字体缩放：`Ctrl+滚轮` / 鼠标中键滚轮调整对话字号并持久化。
- 快捷键：`Ctrl+N` 在选定目录新建会话、`Ctrl+L` 聚焦输入、`Esc` 停止、`Tab` 补全命令；
  对话区支持 WASD 滚动、中键拖拽平移。
- 单实例运行；调试时可用 `ADA_ALLOW_MULTI=1` 启动多个实例。

### 国际化（i18n）
支持中文 / 英文界面，默认根据系统语言自动选择（`LC_ALL` → `LC_MESSAGES` → `LANG` →
`LANGUAGE`，`zh*` 为中文，其他为英文）：

```bash
./build/paipai-ai-assistant --lang zh   # 强制中文
./build/paipai-ai-assistant --lang en   # 强制英文
./build/paipai-ai-assistant --lang=en   # 等号形式也支持
```

覆盖窗口标题、按钮、提示/通知、菜单、对话框、文件选择器标题、状态文案等。

## 依赖

- GTK4（本机 4.18）、GLib/GIO（2.84）、json-glib（1.10）
- 内置 cJSON 1.7.19（源码位于 `third_party/cJSON/`，用于会话元数据缓存与会话历史解析）
- CMake >= 3.16、C11 编译器
- Python 3（仅测试用 `tests/fake_pi.py`，只用标准库）

Debian/Ubuntu 可安装：

```bash
sudo apt install build-essential cmake pkg-config libgtk-4-dev libjson-glib-dev python3
```

## 构建与测试

仅构建主程序（默认不编译测试）：

```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Debug
cmake --build build -j
```

需要跑测试时再加 `-DADA_BUILD_TESTS=ON`：

```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Debug -DADA_BUILD_TESTS=ON
cmake --build build -j
ctest --test-dir build --output-on-failure

# ASan + UBSan + LSan
cmake -S . -B build-asan -DCMAKE_BUILD_TYPE=Debug -DADA_ASAN=ON \
  -DADA_BUILD_TESTS=ON
cmake --build build-asan -j
ASAN_OPTIONS=detect_leaks=1:halt_on_error=1 \
UBSAN_OPTIONS=print_stacktrace=1:halt_on_error=1 \
ctest --test-dir build-asan --output-on-failure
```

## 运行

```bash
./build/paipai-ai-assistant
```

打开会话或新建会话时启动 `pi --mode rpc`。查找顺序：配置文件 `pi_command` → `PATH` → 环境变量
`PI_BIN` → 常见安装位置（`~/.app/node/bin/pi`、`~/.local/bin/pi`、`~/.npm-global/bin/pi`、
`/usr/local/bin/pi` 等）。找到 pi 后会把其所在目录前置到子进程 `PATH`，保证
`#!/usr/bin/env node` 形式的 pi 启动脚本也能找到 node。

工作目录、pi 可执行文件路径、会话目录等可在
`~/.config/paipai-ai-assistant/config.ini` 中配置（`cwd`、`pi_command`、`session_dir`、
字体、窗口尺寸等）。调试启动问题可设置 `ADA_DEBUG=1` 查看解析后的启动路径与退出信息；
设置 `ADA_PERF=1` 可在终端输出会话历史加载、切换、状态刷新等性能计时日志。

## 打包（tgz / deb / rpm）

```bash
packaging/build-packages.sh
# 或 CMake 目标：cmake --build build --target packages
```

产物输出到 `dist/`：

- `paipai-ai-assistant-<version>-linux-<arch>.tar.gz`
- `paipai-ai-assistant_<version>-<release>_<deb-arch>.deb`
- `paipai-ai-assistant-<version>-<release>.<rpm-arch>.rpm`
- `SHA256SUMS`

说明：

- `.deb` 使用系统 `dpkg-deb` 生成，需安装 `dpkg-dev`（Debian/Ubuntu）。
- `.rpm` 由 `packaging/build_rpm.py` 直接生成（纯 Python 标准库，不依赖 `rpmbuild`），
  包含 RPM lead、签名 header（MD5/SHA1/SHA256）、主 header 与 gzip cpio 负载。
- 可通过环境变量覆盖：`VERSION` 来自仓库根目录 `VERSION` 文件，`RELEASE=1`、
  `BUILD_DIR=build-release`、`DIST_DIR=dist`。
- 发布：推送形如 `v1.0.0` 的版本标签（`git tag v1.0.0 && git push origin v1.0.0`）
  会触发 `.github/workflows/release.yml`，自动编译、测试、打包 tgz/deb/rpm，
  并把产物与 `SHA256SUMS` 上传到该标签对应的 GitHub Release。
- 安装后提供 `/usr/bin/paipai-ai-assistant`、desktop 文件与
  `/usr/share/icons/hicolor/512x512/apps/paipai-ai-assistant.png`。
  - Debian/Ubuntu：`sudo apt install ./dist/paipai-ai-assistant_*_amd64.deb`
  - Fedora/RHEL：`sudo dnf install ./dist/paipai-ai-assistant-*.x86_64.rpm`
  - tgz：解压后运行 `usr/bin/paipai-ai-assistant`。

## 测试

- `test_framing`：LF/CRLF、U+2028、跨读边界、超长帧。
- `test_protocol`：命令构造、pending 超时、响应/事件分发。
- `test_session_state`：流式重建、message_end 覆盖、事件状态机。
- `test_client`：与 `tests/fake_pi.py` 的集成测试（工具、中止、崩溃、扩展对话框、
  超时、关闭、exec 失败、会话命令等）。
- `test_config`：配置读写与默认值。
- `test_session_store`：会话扫描、过滤、删除、元数据缓存命中与失效。
- `test_session_history`：会话 JSONL 尾部懒加载、分支过滤、EOF 与超长行处理。
- `test_attachments`：图片校验与 base64 编码。
- `test_pi_cli`：异步 CLI 子进程封装。
- `test_i18n`：中英文切换与 `--lang` 参数解析。
- `test_fuzz_smoke`：分帧/JSON 冒烟 fuzz。

## 目录结构

```
src/pi_core/          纯 C 核心库（不依赖 GTK，可单测）
  framing.*           有界 JSONL 分帧（只按 LF 切分）
  json_util.*         JSON 安全取值辅助
  protocol.*          命令序列化、id 映射、超时、事件分发
  process.*           非阻塞子进程、stdin 写队列、stderr 排空、关闭/强杀
  session_state.*     事件状态机与流式消息重建
  client.*            上述模块的整合封装
src/
  main.c              GTK4 界面与控制器（窗口、侧栏、气泡、插件、剪贴板等）
  config.*            配置文件读写
  session_store.*     会话目录扫描、元数据缓存与解析
  session_history.*   会话 JSONL 只读尾部懒加载（cJSON）
  attachments.*       图片附件校验与 base64 编码
  pi_cli.*            PI CLI 异步子进程封装（插件管理）
  i18n.*              中英文国际化与 --lang 解析
  ui/extension_ui.*   扩展 UI 对话框
  ui/icons.*          图标资源加载与主题选择
assets/
  icons/{light,dark}/ symbolic 图标 SVG
  icon-theme/         嵌入的应用 PNG 图标
  ada.gresource.xml   GResource 清单
packaging/            desktop 文件、应用图标、deb/rpm/tgz 打包脚本
tests/                C 单测/集成测试 + fake_pi.py
third_party/cJSON/    内置 cJSON 1.7.19 源码与 LICENSE
docs/                 路线图、协议备忘、会话/性能说明、内存安全审计总结
```

## 待办事项

所有待办 / 后续方向统一见根目录 `TODO.md`。

## 许可

AGPL-3.0-or-later License，见 `LICENSE`。
