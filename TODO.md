# TODO（待办事项）

> 所有待办 / 后续方向统一集中在本文件，其他文档不再保留待办清单。
> 状态标记：[-] 未开始 / [*] 进行中 / [+] 已完成 / [x] 已禁用。

## 功能（v2 / 后续）

- [+] 多会话标签页：每标签一个独立 `pi` 子进程，统一 session manager 管理进程与状态。
  （GtkNotebook 标签页，显式关闭标签才退出对应 `pi` 子进程）。
- [+] 完整 Markdown 渲染（MD4C，支持标题/列表/引用/代码块/表格/链接/分隔线）。
- [+] bash 工具面板（`bash` / `abort_bash` 命令与 `bash_execution_update` 事件）。

## 运行中插话（steer）相关

- [x] 运行中插话支持「完成后再说」模式：默认 `steer`，可加修饰键（如 Shift+发送）或开关
  走 `followUp`。
- [x] 状态栏队列拆分：把当前 `queued=N` 拆成 `steer=N` / `followUp=N`
  （`session_state` 已解析 `steering_count` / `follow_up_count`，尚未展示）。

## 已知限制 / 待适配

- 「在其它目录继续」基于 pi `--fork` 语义，需重启 pi 子进程；可评估改为不重启派生。
- 会话历史懒加载按 `id/parentId` 回溯当前分支，依赖 pi 将活跃叶节点作为文件最后写入
  的记录；若 pi 未来调整叶节点持久化方式，需要适配 `session_history` 读取逻辑。
- 非图片附件仅通过 `@路径` 文本引用（RPC 协议本身只提供 `images` 附件字段）。
