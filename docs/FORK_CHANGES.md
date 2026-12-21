# CrossDesk fork 改动记录

本 fork 为 [fortruelove/crossdesk](https://github.com/fortruelove/crossdesk)，维护分支为 `codex/self-hosted-signaling-default`。桌面版 [v1.7.13.4](https://github.com/fortruelove/crossdesk/releases/tag/v1.7.13.4) 基于原作者的 [v1.7.13-4-20261221](https://github.com/kunkundi/crossdesk/releases/tag/v1.7.13-4-20261221)，上游提交为 `0fb3dc99f1ac5d9f665a0e192d2375912cec385a`。更早的 [v1.7.7.2](https://github.com/fortruelove/crossdesk/releases/tag/v1.7.7.2) 基于 `v1.7.7-20261124`。

## 需要随上游版本保留的改动

| 改动 | 行为和主要代码 |
| --- | --- |
| 远控标题栏 | 沿用上游 DisplayTabs，直接点标签切换，点标签内的窗口图标可单独打开显示器。保留连接时长，并在 Windows 标题栏命中测试中给它留出宽度。连接信息支持悬停查看、点击固定、再次点击或点击外部关闭。见 `87e150ce`、`apps/desktop/src/gui/ui/stream_window.slint`、`gui_application.cpp` 和 `slint_stream_render_test.cpp`。 |
| Windows 自定义老板键 | 设置里可录入两个相同或不同的按键，按同一组合隐藏或恢复控制方本机窗口。见 `7f5990e7` 及 `boss_key_gesture_test`、`windows_keyboard_capturer_test`。 |
| Windows 便携版服务兼容 | 可复用已正确注册且仍有效的安装版锁屏控制服务，避免启动时误要求修复服务路径。见 `8574ee4d` 及 `windows_service_lifetime_test`。 |
| Intel 核显窗口兼容 | Windows 启动探测在实际 OpenGL 渲染器为可识别的 Intel 核显时选择软件渲染，修复在实际 UHD 630 操作机验证过的标题栏裁切和点击错位。规则按显卡名称识别系列，并将名称不明确的 Arc 交给默认探测。见 `apps/desktop/src/platform/windows/gui/slint_backend.*`、`slint_renderer_probe.cpp` 和 `slint_stream_render_test.cpp`。 |
| GitHub 更新和一键安装 | 桌面客户端只检查本 fork 的正式 Release。Windows x64 安装版和 Linux amd64 标准 DEB 版验证 Ed25519 签名、安装包大小与 SHA-256，复用上游升级器执行安装和重启。首次需手动安装含发布公钥的版本。见 `version_checker.cpp`、`updater/update_core.cpp`、`.github/scripts/sign_fork_windows_update.py` 和 [更新说明](UPDATER.md)。 |
| 桌面包发布 | 发布标签生成正式安装 EXE、便携 ZIP 和 Ubuntu amd64 标准 DEB。由发布流程为最终安装包生成签名，并把签名附在 GitHub 发布说明末尾。见 `c74f8760`、`.github/workflows/build.yml` 中的 `release-fork-desktop`。 |
| iOS 自托管设置保存 | 保存后立即持久化，并处理旧设置迁移和进入后台时的保存。现与上游代理和分服务器历史记录共用 setNetworkSettings。落盘成功后才替换活动配置，后台保存延迟到回前台才重新连接。见 `bd40cd69` 和 `apps/ios/CrossDeskMobile/RemoteSessionModel.swift`。 |

桌面和移动端的默认信令为上游 `api.crossdesk.cn:9099`。用户自行配置的服务器保存于客户端本地。早期 fork 的私有默认地址已回退，合并时不要把历史默认值带回安装包。

## 后续桌面版本编号

本次同版本替换保留 `1.7.13.4`。已安装首次发布包的用户如需立刻启用下载优化，需手动安装替换包。以后软件显示、GitHub 标签、附件名和签名清单统一使用四段数字。保留上游前三段，第四段为上游补丁号乘以 100 加自己的修订号（0 至 99），上游没带补丁号时按 0 计算。合并新补丁时修订号归零。本规则从下次发布开始，避免旧检查器忽略五段标签。

- `python -B scripts/version.py fork 1.7.14.1` 输出 `1.7.14.100`。也可输入上游的日期标签。
- `python -B scripts/version.py fork 1.7.14.1 --revision 1` 输出 `1.7.14.101`。上游 `1.7.14.2` 对应 `1.7.14.200`。
- 复用已发布标签时，工作流只暂存新包和公开签名。先验收，再单独更换原发布页附件和末行签名。云端同版本替换另需 `--replace-sha256 <原安装包哈希>`。

## 1.7.13.4 重打包的更新下载和云镜像

- Windows 的更新线路与远控线路独立。合并时保留 `GetUpdateProxy()`、`CheckUpdateViaProxy()`、`updater/download_routes.h` 和 `updater/package_download.cpp`。应用内全局代理、环境代理均可固定线路。没有显式代理时，查询优先直连，安装包比较直连、系统代理和签名镜像。
- Windows 的签名载荷保留原 GitHub 地址，并增加可选的 `mirror` 字段。旧版可继续用原地址。镜像不接受重定向。Linux、便携版和移动端不增加镜像。用 `fork_signaling_test`、`update_checker_test`、`fork_windows_update_test` 和 `.github/scripts/test_fork_windows_mirror.py` 回归验证。
- GitHub 正式版发布完成后，在已配置的镜像主机执行 `python3 .github/scripts/sync_fork_windows_mirror.py <四段版本号> <已核对的发布公钥十六进制>`。服务器直连 GitHub 附件慢时，可在末尾加 `--installer <已上传的同一安装包>`。主机需 Python 3.11 以上及 `cryptography`。不要向镜像主机发送签名私钥。
- 发布工具要求 GitHub 当前正式版本号一致，核验签名、平台、文件名、大小及哈希。切换 `/opt/crossdesk-updates/current` 后只清理上一版受管文件。静态路径 `/crossdesk-updates/` 仅提供最新版 EXE 和 `windows.json`。验收时检查 HTTP 206、签名内容和完整包哈希，在 Windows 运行 `fork_signaling_test --live-no-proxy` 及 `fork_signaling_test --live-update` 实测。两个模式都只下载和校验，不执行安装。

## 1.7.13.4 合并要点

- 上游的升级下载器已移到 `updater/package_download.cpp`。版本查询固定用 `api.github.com/repos/fortruelove/crossdesk/releases/latest`，签名内的下载链接须与本仓库、标签和文件名逐字匹配。只有 GitHub 的发布附件存储可以接收一次 HTTPS 跳转。
- 保留旧版能识别的末行 `crossdesk-windows-update` 注释。Windows 签名仍在顶层，另在 `linux-amd64` 字段放标准 DEB 的独立签名。Windows 便携包手动更新。此分支跳过上游的外部版本清单上传。
- Intel 核显检测只影响自动渲染模式。上游新增的手动选择、无首帧和 Windows 10 Radeon 兼容逻辑保留。可用 `slint_stream_render_test` 验证不同标题栏高度的画面起点、按钮命中和连接面板交互。
- 发布流程使用上游 `actions.lock` 固定的依赖版本。调整 Actions 时核对锁文件和版本号，并保留上游 `$/.github/actions/ensure-xmake` 的引用形式。Linux 构建使用已固定摘要的公开镜像，无需原作者的 Docker Hub 账号。构建容器需要能读到当前检出的 Git 提交，发布前比对程序内的提交号。“关于”页的源码链接应指向本 fork 的实际提交。
- Windows 本机构建若将 Xmake 缓存放在 Git 工作区内，可将 `GIT_CEILING_DIRECTORIES` 设置为该缓存的父目录。检查日志中的 `Skipped patch`，确保 libnice 和 websocketpp 的补丁全都应用。切换 MiniRTC 版本时应使用子模块指定的 LF 换行符。

## 合并新版上游时

1. 以要合并的上游正式标签为基准，记录标签和提交，核对上表中已有的上游实现与 fork 差异。
2. 优先检查 `stream_window.slint`、`gui_application.cpp`、Windows 渲染器探测、升级器、发布工作流和 iOS 设置保存这些交叉修改点。
3. 运行标题栏、老板键、Windows 服务、更新检查和签名校验回归测试。Windows 包需分别检查安装版和便携版。在有条件时用 Intel 核显实机确认普通窗口的显示和点击位置。
4. 发布前核对新旧客户端使用的 fork 更新公钥一致，各平台签名分别绑定最终安装 EXE 和 DEB。仓库 Actions 中使用 `CROSSDESK_UPDATE_PUBLIC_KEY` 变量和 `CROSSDESK_UPDATE_PRIVATE_KEY` 密钥。升级器只接受版本号更高的包。
5. 更新本文件的上游基线、功能清单和回归要点。将发布工作流的 `upstream_tag` 与各语言更新说明首条的上游版本同步。GitHub 发布页引用上游对应版本的最新一节，客户端沿用各语言原有更新条目。移动端使用其独立版本号。
