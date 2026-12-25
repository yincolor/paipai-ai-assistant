# Paipai AI Assistant（派派AI助手）

**派派AI助手 — AI 桌面窗口客户端**

使用 **C++17 + Qt6 Widgets** 编写的 PI Agent RPC 桌面客户端。打开会话时启动
`pi --mode rpc` 子进程，通过 stdin/stdout 上的 JSONL 协议通信，在原生 Qt6
窗口中呈现对话气泡、可折叠思考过程、工具事件、会话管理、附件和插件管理。

## 功能概览

### 会话管理与标签页
- 自动扫描 `~/.pi/agent/sessions`（可用配置项 `session_dir` 覆盖），支持搜索、
  刷新、新建会话。
- 左侧会话列表**右键菜单**：打开所在目录、重命名会话、查看分支、置顶、删除会话。
- 每个会话对应一个独立标签页和独立 `pi` 子进程；关闭标签页或退出应用时停止对应进程。
- 打开会话时从 JSONL 文件尾部读取最近 30 条消息，向上滚动加载更早 30 条；
  按 `id/parentId` 回溯当前分支，最多加载 300 条，避免长会话内存膨胀。
- 支持多标签页会话切换、重命名（`set_session_name`）、删除（二次确认）。
- 会话列表不常驻操作按钮，操作通过右键菜单触发。

### 对话显示
- **虚拟列表渲染**：`VirtualChatView` 只创建视口内（含 overscan）的消息气泡，
  其余消息只保留高度缓存和前缀和；长会话不会为每条消息创建 QWidget。
- **窗口缩放优化**：拖拽调整窗口大小时只重新测量当前可见气泡，离开视口的历史行
  延迟 120ms 合并重算一次，避免每次 resize 事件全量重排导致卡顿/拖影。
- **自动滚动**：仅在用户位于底部时跟随新消息；打开历史会话/发送消息后自动滚动到底，
  最后一个气泡可以完整显示。
- **运行中交互**：agent 运行时发送可插入引导消息（steer）或排队后续消息（follow-up）；
  队列变化实时展示，可清空队列或中止并恢复排队文本到输入框；支持手动压缩上下文。
- **Markdown**：使用 md4c 解析为 Qt 富文本 HTML，支持标题、列表、引用、代码块、
  表格、链接、分隔线；链接可点击，文本可选中复制。
- **思考过程 / 工具气泡**：按 `toolCallId` 将工具调用与结果合并为一张卡片，标题显示
  `工具调用 (执行中/已完成/失败) 12ms (N字)`；展开后以“调用:/结果:”合并文本显示。
  折叠时界面不保留正文 QLabel，展开时才创建、收起即销毁。
- **分级渲染**：思考过程、工具调用/结果展开后先渲染前 4 KB，并提供“显示全部”按钮，
  避免超大输出一次性撑开 QLabel；错误工具结果默认自动展开并用红色标记。
- **统一折叠**：对话顶部“压缩”左侧提供“全部折叠”按钮；每个会话的折叠偏好持久化到
  `session_fold_prefs`（默认 `errors`：仅错误结果展开，或 `collapsed`：全部折叠）。
- **懒加载历史**：历史会话从 JSONL 只加载条目元数据、长度和摘要，正文在虚拟列表测量到
  该行或展开时才按 `entry id`/文件偏移从 JSONL 读取；打开会话标签时先显示“正在加载会话…”
  提示页，加载完成后切换到对话区，并批量提交历史消息以减少虚拟列表重复重排。
- **右键菜单**：消息气泡右键菜单支持“复制所选区域”“复制全文”“复制当前会话为 Markdown”“导出当前会话为 Markdown…”。
- **主题与气泡区分**：支持明亮 / 暗黑 / 跟随系统主题，运行时切换并保存到配置 `theme`。
  所有对话气泡统一靠左、取消宽度限制；用户气泡使用绿色系背景与左侧绿色色条（明亮/暗黑分别适配），AI/工具/系统使用左侧角色色条区分，通过 `paintEvent` 自绘，不增加控件。
- **主题图标**：内置 `assets/icons/light` 与 `assets/icons/dark` 两套 SVG（通过 Qt 资源打包），按钮、菜单、会话右键菜单与对话气泡控件随主题自动切换图标。
- **实时流式更新**：合并 25–160ms 内的事件刷新当前助手气泡，不重复创建气泡；
  Markdown 按顶层块增量解析，仅重渲染发生变化的尾部块。
- **打开终端**：输入框上方“打开终端”按钮，在当前会话工作目录打开系统默认终端（支持 `TERMINAL`、x-terminal-emulator、qterminal、konsole、gnome-terminal、xfce4-terminal、kitty、alacritty、foot、wezterm、xterm）。

### 输入区与附件
- 多行输入：`Enter` 发送，`Shift+Enter` 换行。
- 图片附件：支持选择或拖拽 PNG/JPEG/WebP/GIF，最多 4 张、单张 ≤ 5 MiB，
  以 base64 随 `prompt` 的 `images: [{type, data, mimeType}]` 发送。
- 其它文件可通过“文件”按钮或拖拽插入 `@路径` 引用。
- 清空按钮清空输入内容和附件。

### 插件 / 扩展管理
- 侧栏“插件 / 扩展”图标按钮打开管理窗口。
- 通过无 shell 异步 `QProcess` 调用 PI CLI：
  `pi list`、`pi install <source> [-l]`、`pi remove <source> [-l]`、
  `pi update --extensions`。
- 展示用户/项目作用域已安装包与路径，支持安装、卸载、更新全部扩展。
- 安装/卸载前确认并提示第三方代码风险；修改成功后自动重启空闲的 PI 会话，
  运行中的会话提示稍后手动重启。

### 中英文界面
- 默认根据系统语言自动选择中文或英文，也可使用 `--lang zh` / `--lang en`（支持 `--lang=en`）。
- 可通过侧栏“设置”图标按钮，在设置弹窗的“常规”页切换界面语言，并保存到配置项 `language`。

### 会话效率与桌面体验
- **会话内查找**：`Ctrl+F` 按文本/思考/工具内容查找并跳转到对应消息；支持上一个/下一个。
- **复制 / 导出 Markdown**：对话气泡右键菜单提供“复制所选区域 / 复制全文 / 复制当前会话为 Markdown / 导出当前会话为 Markdown…”。
- **分支查看**：按 `parentId` 解析会话 JSONL 树，列出当前/其它分支并只读预览、复制分支 Markdown。
- **会话排序**：支持最近活动/最近打开/按名称排序，支持右键置顶（★ 标记）。
- **设置对话框**：配置 `pi_command`、默认工作目录、会话目录、字体大小、界面语言、主题。
- **设置与主题切换**：支持明亮 / 暗黑 / 跟随系统，运行时立即生效并持久化。
- **持久化**：窗口尺寸、分栏比例、会话排序与置顶列表。
- **字体缩放与快捷键**：侧栏“字体”图标按钮或 `Ctrl+=` / `Ctrl+-` / `Ctrl+0` 调整字体；在设置弹窗的“快捷键”页查看全部快捷键。
- **应用内通知**：保存设置、导出/复制会话、插件更新、后台等待交互及错误提示等临时消息，以主窗口右上角可关闭的 Toast 显示，按固定时间自动消失，支持多条纵向堆叠与悬停暂停。

### 配置
- 当前版本：**v2.3.1**。
- 配置文件：`~/.config/paipai-ai-assistant/config.ini`（兼容旧 GTK 格式 `[general]`/`[General]`）。
- 支持 `font_size`、`window_width`、`window_height`、`pi_command`、`cwd`、`language`、
  `splitter_sizes`、`model_provider`、`model_id`、`thinking_level`、
  `last_session_file`、`session_dir`、`session_sort`、`pinned_sessions`、`recent_session_files`、
  `session_fold_prefs`。另有 `[%General]` 中的 `theme`（`system`/`light`/`dark`）、`language`、`font_size` 等。
- 若配置的会话目录不存在且默认 `~/.pi/agent/sessions` 存在，会自动回退到默认目录。

## 构建

依赖：

- CMake ≥ 3.16
- 支持 C++17 的编译器
- Qt 6.4+（Widgets、Svg；打包 AppImage 需要 `qmake6` 与 `qt6-wayland`）
- Python 3（仅测试用 fake pi）
- Linux 桌面环境（X11/Wayland）

Debian/Ubuntu 示例：

```bash
sudo apt install build-essential cmake pkg-config \
  qt6-base-dev qt6-base-dev-tools qt6-svg-dev qt6-qpa-plugins python3
```

构建与测试：

```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Debug -DADA_BUILD_TESTS=ON
cmake --build build -j
ctest --test-dir build --output-on-failure
./build/paipai-ai-assistant
```

Sanitizer 构建：

```bash
cmake -S . -B build-asan -DCMAKE_BUILD_TYPE=Debug -DADA_ASAN=ON
cmake --build build-asan -j
ASAN_OPTIONS=detect_leaks=0:halt_on_error=1 UBSAN_OPTIONS=print_stacktrace=1:halt_on_error=1 \
  ctest --test-dir build-asan --output-on-failure
```

## 打包与发布

发布产物包含 `.tar.gz`、`.deb`、`.rpm` 与自包含 `.AppImage`：

- CI / Release 在 **Debian 12** 容器中构建（Qt 6.4、glibc 2.36），生成的二进制兼容 Debian 12，以及 Debian 13 等更新发行版。
- `.AppImage` 内嵌 Qt 6.4 运行库与 XCB / Wayland / SVG 插件，通过 `qt.conf` 与 AppRun hook 隔离宿主 Qt；在 Debian 13（系统 Qt 6.8）上运行时不会加载系统 Qt 6.8。仍依赖桌面系统基础库（glibc、fontconfig/freetype/harfbuzz、OpenGL/EGL、X11/Wayland 基础库，以及 libgpg-error 等桌面常见库）。
- AppImage 首次构建会下载 `linuxdeploy` 与 `linuxdeploy-plugin-qt`，需要系统提供 `qmake6`、`qt6-wayland`、`qt6-svg-dev`。
- 若目标系统未安装 FUSE2，可执行 `./paipai-ai-assistant-*.AppImage --appimage-extract-and-run`。

本地构建：

```bash
packaging/build-packages.sh
packaging/build-appimage.sh
```

输出位于 `dist/`，并生成 `SHA256SUMS`。

## 项目结构

```text
src/
  main.cpp
  core/
    config.*            配置读写
    i18n.*              中英文翻译 / --lang 解析 / 系统语言检测
    markdown.*          md4c → HTML（含按块增量解析）
    pi_rpc.*            QProcess JSONL RPC 客户端
    session_state.*     pi 会话状态 / 流式消息块
    session_store.*     会话列表扫描、解析、删除
    session_history.*   JSONL 历史游标（按分支回溯）
    chat_model.*        ChatList / ChatMessage 数据模型
    attachments.*       图片附件校验与 base64 编码
    util.h
  ui/
    main_window.*       主窗口、侧栏、标签页、菜单、右键菜单、插件入口
    chat_tab.*          单个会话标签页（工具栏、输入区、队列/查找/事件处理）
    virtual_chat_view.* 虚拟化聊天列表（可见气泡池 + 高度缓存）
    message_bubble.*    消息气泡（Markdown/工具/思考折叠）
    settings_dialog.*   设置对话框
    branch_dialog.*     会话分支查看窗口
    plugin_dialog.*     插件/扩展管理窗口
tests/
  test_core.cpp         配置/Markdown/会话存储/历史/附件等核心测试
  test_ui.cpp           虚拟列表、滚动、缩放的 UI 测试
  test_chat.cpp         基于 fake pi 的端到端聊天/历史滚动测试
  fake_pi.py            测试用模拟 pi RPC 进程
packaging/              桌面文件、图标、deb/rpm/tgz/AppImage 打包脚本
.github/workflows/      CI 与 Release 工作流
third_party/            md4c、simdjson
```

## 已知限制

- 历史会话消息最多在界面中加载 300 条；更早消息仍在会话 JSONL 文件中保留，
  可在会话文件或旧工具中查看。
- 实时对话气泡总数上限 350，超出后丢弃最旧的界面气泡（会话文件仍由 pi 持久化）。
- 非图片附件通过 `@路径` 文本引用，RPC 协议图片附件字段仅支持图片。
- 插件命令依赖系统 PATH 中的 `pi` CLI（或配置的 `pi_command`）。
