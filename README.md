# Paipai AI Assistant（派派AI助手）

**派派AI助手 — AI 桌面窗口客户端**

使用 **C++17 + Qt6 Widgets** 编写的 PI Agent RPC 桌面客户端。打开会话时启动
`pi --mode rpc` 子进程，通过 stdin/stdout 上的 JSONL 协议通信，在原生 Qt6
窗口中呈现对话气泡、可折叠思考过程、工具事件、会话管理、附件和插件管理。

> 旧版 GTK4/C11 实现已归档到 `tmp/legacy/`。

## 功能概览

### 会话管理与标签页
- 自动扫描 `~/.pi/agent/sessions`（可用配置项 `session_dir` 覆盖），支持搜索、
  刷新、新建会话。
- 左侧会话列表**右键菜单**：打开所在目录、重命名会话、删除会话。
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
- **Markdown**：使用 md4c 解析为 Qt 富文本 HTML，支持标题、列表、引用、代码块、
  表格、链接、分隔线；链接可点击，文本可选中复制。
- **思考过程 / 工具气泡**：默认折叠，展开时才创建完整内容，收起时释放大文本布局。
- **实时流式更新**：合并 25ms 内的事件刷新当前助手气泡，不重复创建气泡。
- **bash 面板**：每会话底部可折叠面板，支持执行/中止 bash 命令并查看输出。

### 输入区与附件
- 多行输入：`Enter` 发送，`Shift+Enter` 换行。
- 图片附件：支持选择或拖拽 PNG/JPEG/WebP/GIF，最多 4 张、单张 ≤ 5 MiB，
  以 base64 随 `prompt` 的 `images: [{type, data, mimeType}]` 发送。
- 其它文件可通过“文件”按钮或拖拽插入 `@路径` 引用。
- 清空按钮清空输入内容和附件。

### 插件 / 扩展管理
- 左侧栏底部“插件 / 扩展”打开管理窗口。
- 通过无 shell 异步 `QProcess` 调用 PI CLI：
  `pi list`、`pi install <source> [-l]`、`pi remove <source> [-l]`、
  `pi update --extensions`。
- 展示用户/项目作用域已安装包与路径，支持安装、卸载、更新全部扩展。
- 安装/卸载前确认并提示第三方代码风险；修改成功后自动重启空闲的 PI 会话，
  运行中的会话提示稍后手动重启。

### 配置
- 配置文件：`~/.config/paipai-ai-assistant/config.ini`（兼容旧格式）。
- 支持 `font_size`、`window_width`、`window_height`、`pi_command`、`cwd`、
  `model_provider`、`model_id`、`thinking_level`、`last_session_file`、`session_dir`。

## 构建

依赖：

- CMake ≥ 3.16
- 支持 C++17 的编译器
- Qt 6.4+（Widgets）
- Python 3（仅测试用 fake pi）
- Linux 桌面环境（X11/Wayland）

Debian/Ubuntu 示例：

```bash
sudo apt install build-essential cmake pkg-config \
  qt6-base-dev qt6-base-dev-tools qt6-qpa-plugins python3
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

## 项目结构

```text
src/
  main.cpp
  core/
    config.*            配置读写
    markdown.*          md4c → HTML
    pi_rpc.*            QProcess JSONL RPC 客户端
    session_state.*     pi 会话状态 / 流式消息块
    session_store.*     会话列表扫描、解析、删除
    session_history.*   JSONL 历史游标（按分支回溯）
    chat_model.*        ChatList / ChatMessage 数据模型
    attachments.*       图片附件校验与 base64 编码
    util.h
  ui/
    main_window.*       主窗口、侧栏、标签页、右键菜单、插件入口
    chat_tab.*          单个会话标签页（工具栏、输入区、事件处理）
    virtual_chat_view.* 虚拟化聊天列表（可见气泡池 + 高度缓存）
    message_bubble.*    消息气泡（Markdown/工具/思考折叠）
    bash_panel.*        底部 bash 面板
    plugin_dialog.*     插件/扩展管理窗口
tests/
  test_core.cpp         配置/Markdown/会话存储/历史/附件等核心测试
  test_ui.cpp           虚拟列表、滚动、缩放的 UI 测试
  test_chat.cpp         基于 fake pi 的端到端聊天/历史滚动测试
  fake_pi.py            测试用模拟 pi RPC 进程
packaging/              桌面文件、图标、deb/rpm/tgz 打包脚本
.github/workflows/      CI 与 Release 工作流
third_party/            md4c、cJSON
```

## 已知限制

- 历史会话消息最多在界面中加载 300 条；更早消息仍在会话 JSONL 文件中保留，
  可在会话文件或旧工具中查看。
- 实时对话气泡总数上限 350，超出后丢弃最旧的界面气泡（会话文件仍由 pi 持久化）。
- 非图片附件通过 `@路径` 文本引用，RPC 协议图片附件字段仅支持图片。
- 插件命令依赖系统 PATH 中的 `pi` CLI（或配置的 `pi_command`）。
