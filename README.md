# MicBar · 麦克风输入条

**[下载桌面版](https://github.com/Andyzyj/MicBar/releases/latest)**　·　[在线试麦](https://andyzyj.github.io/MicBar/)　·　[看一分钟演示](https://www.bilibili.com/video/BV1xmUrzwEFB/)

有一次我录了很久，才发现自己一直没开麦。于是我做了 MicBar，让麦克风输入条常驻屏幕。录制时瞥一眼，就能看到音量有没有跟着说话的节奏起伏。

MicBar 只在本机计算音量，不保存也不上传音频。桌面版使用系统原生接口，读数不变时跳过重复绘制。

![MicBar 麦克风输入条预览](assets/preview.png)

## 一分钟上手

打开 [网页版](https://andyzyj.github.io/MicBar/)，点 **开启麦克风**，允许访问后说句话就能试用。需要常驻时，推荐下载桌面版。

| 系统 | 下载 | 首次运行 |
| --- | --- | --- |
| Windows 10（1703 及以上）或 11 | [x64，适用于 Intel 和 AMD](https://github.com/Andyzyj/MicBar/releases/latest/download/MicBar-Windows-x64.exe) · [ARM64](https://github.com/Andyzyj/MicBar/releases/latest/download/MicBar-Windows-arm64.exe) | 把 `.exe` 放到固定位置，双击运行。 |
| macOS 13 及以上 | [通用版，支持 Apple 芯片和 Intel](https://github.com/Andyzyj/MicBar/releases/latest/download/MicBar-macOS-universal.zip) | 解压，把 `MicBar.app` 拖进「应用程序」，打开并允许访问麦克风。 |
| Linux | [x86_64](https://github.com/Andyzyj/MicBar/releases/latest/download/MicBar-Linux-x86_64.tar.gz) · [aarch64](https://github.com/Andyzyj/MicBar/releases/latest/download/MicBar-Linux-aarch64.tar.gz) | 解压后在该目录运行 `./MicBar`。 |
| 浏览器 | [单文件 HTML](https://github.com/Andyzyj/MicBar/releases/latest/download/MicBar-Web.html) | 用浏览器打开。如果本地文件无法访问麦克风，使用上面的网页版。 |

Linux 需要 GTK 3、`libpulse` 和 `libpulse-mainloop-glib`，以及 PulseAudio 或启用了 `pipewire-pulse` 的 PipeWire。

Windows 版没有代码签名。macOS 版仅有临时签名，未经 Apple 公证。系统可能提示无法验证开发者。可下载 [SHA256SUMS.txt](https://github.com/Andyzyj/MicBar/releases/latest/download/SHA256SUMS.txt) 核对文件。

## 开录前说句话

1. 桌面版跟随系统默认输入。要换麦克风，去系统声音设置里切换。网页版可以在授权后直接选择 **输入设备**。
2. 用平常的音量说一句话，停一下，再说一句。如果格子在说话时亮起、停顿时回落，说明 MicBar 收到了声音。
3. 在录制软件里试录几秒，回放确认能听见自己。**即使 MicBar 显示「有输入」，录制软件也可能单独静音、选错麦克风或漏录音轨。**

安静时显示 **无输入** 很正常。如果说话时格子仍然不动，先检查麦克风上的静音键，再看系统输入音量、默认设备和麦克风权限。

## 看橙点，点麦克风静音

桌面输入条左侧的橙点亮起，表示系统检测到其他应用正在使用麦克风。MicBar 自己的检测不会点亮它。即使房间很安静，或系统已静音，只要另一个应用仍保持采集，橙点就可能亮着。右侧的电平格只反映默认输入的音量。

点一下麦克风图标，**将系统默认输入设备静音**，再点恢复。正在用这支麦克风的其他应用也会受影响。请看输入条是否显示「已静音」。关闭输入条或退出 MicBar 会保留系统的静音状态。要换麦克风，先在系统设置里切换默认输入。

| 平台 | 检测和控制范围 |
| --- | --- |
| Windows | 检测系统可见的录音会话。启用鼠标穿透时仍能点麦克风，也能从托盘菜单切换静音。独占设备的应用可能不受软件静音控制。 |
| macOS | macOS 14.2 起支持橙点。麦克风需支持系统静音，不支持时输入条会提示。 |
| Linux | 检测 PulseAudio 或 PipeWire 的 PulseAudio 兼容服务可见的录音流，排除播放监听。 |
| 浏览器 | 橙点和静音按钮只对应本页的麦克风。主页面和悬浮窗同步，无法查看其他应用或修改系统静音。 |

极短的用麦操作和系统未公开的会话可能不会亮灯。橙点不能确认某个应用是否把声音录进了文件。

## 让输入条常驻

把桌面输入条拖到不挡画面的位置。检测时，系统可能提示麦克风正在使用。点右侧 **×** 会暂停检测并释放麦克风。程序仍在运行，麦克风的静音设置不会改变。

| 系统 | 暂停与恢复 | 登录启动与退出 |
| --- | --- | --- |
| Windows | 单击托盘图标。菜单中显示快捷键时，也可按 `Ctrl+Alt+Shift+M`。 | 右键托盘图标，勾选 **开机自启**，或选 **退出程序**。 |
| macOS | 点菜单栏的麦克风图标，切换 **显示音量条**。 | 在同一菜单勾选 **登录时启动**，或选 **退出 MicBar**。 |
| Linux | 单击托盘图标。没有托盘时，点 **×** 暂停，点 **▶** 恢复。 | 右键输入条，勾选 **登录时启动**，或选 **退出 MicBar**。 |

### 空闲时让输入条变淡

Windows 和 Linux 右键输入条或托盘图标，macOS 点菜单栏里的麦克风图标，打开 **透明度**。选择会保存在本机，重启后仍然生效。

- **自动（空闲 3 秒后变淡）** 适合录屏。橙点熄灭且连续 3 秒显示「无输入」时，输入条变为 65% 透明。检测到其他应用用麦、微弱声音、静音或设备异常时会立刻恢复清晰。鼠标移到输入条上时也会暂时恢复。
- **0%、25%、50%、75%** 是玻璃外观之上的固定透明度。数值越大，越能看清下方的内容。默认是 0%。

Windows 的 **鼠标穿透** 会让麦克风按钮以外的区域透传点击。要重新拖动输入条，先在托盘菜单关闭穿透。Windows 上较高的透明度会关闭背景模糊，方便看清下方内容。Linux 的置顶和半透明效果取决于桌面环境及合成器。

### 其他操作

网页版在支持的浏览器中提供 **悬浮窗**。切到后台或锁屏时，浏览器可能暂停检测。收起悬浮窗后主页面仍在检测，点 **停止检测** 或关闭主页面即可结束。

**卸载** 前先取消登录启动，再退出程序，删除可执行文件或 `MicBar.app`。网页版无需安装。

## 从源码构建

在仓库根目录运行对应命令，桌面版的构建结果位于 `dist/`。

- Windows 安装 MSVC 和 Windows SDK，在 x64 开发者 PowerShell 中运行 `.\windows\build.ps1 -Arch x64`。编译 ARM64 版时切换到 ARM64 目标环境，改用 `-Arch arm64`。
- macOS 安装 Xcode 命令行工具，运行 `bash macos/build.sh`。
- Linux 安装 `g++`、`pkg-config`、GTK 3 和 PulseAudio 开发包，运行 `bash linux/build.sh`。
- 网页版无需构建。用 HTTPS 或 localhost 打开 [web/index.html](web/index.html)。

采用 [MIT 许可证](LICENSE)。
