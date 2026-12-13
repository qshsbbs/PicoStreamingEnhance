<div align="center">
  <img src="logo.png" width="100" alt="PicoStreamingEnhance">
  <h1>PicoStreamingEnhance 3.0</h1>
  <p>在 Windows 上调整 PICO 互联的 PCVR 串流码率、插帧与麦克风延迟。</p>
  <p><strong>保存设置后就能关闭面板。下次连接时，无需再打开设置程序。</strong></p>
  <p><a href="https://github.com/qshsbbs/PicoStreamingEnhance/releases/download/v3.0/PicoStreamingEnhance-Setup.exe">下载 3.0 安装器</a> · <a href="https://github.com/qshsbbs/PicoStreamingEnhance/releases/tag/v3.0">更新记录</a> · <a href="#从源码构建">从源码构建</a></p>
</div>

![PicoStreamingEnhance 三个设置分区，图中使用演示数据](docs/panel.png)

## 安装前请确认

原 PicoStreamingSet 从本版本开始更名为 **PicoStreamingEnhance**。这是独立开发的第三方工具。3.0 面向 **Windows x64、PICO Connect 10.6.6、Streaming Service 2.2.4.4**。安装器会核对串流服务程序和本机原始组件的 SHA-256。即使版本名相同，文件不匹配时也会停止安装。

安装需要管理员权限，会重启串流服务。设置界面需要 Microsoft Edge WebView2 运行时。要使用自适应插帧，还需要 SteamVR 和 Windows 文字识别支持。建议使用简体中文的 PICO 互联界面。

1. 确认原版 PICO 互联能正常串流。结束串流，退出 SteamVR 和已打开的设置面板。
2. 从 [Releases](https://github.com/qshsbbs/PicoStreamingEnhance/releases) 下载 **PicoStreamingEnhance-Setup.exe**，核对发布说明中的 SHA-256。安装包未做数字签名。
3. 打开安装器，确认检测到的串流服务目录和设置面板目录。建议使用默认的新面板目录。旧版本的设置保留在串流服务目录中。
4. 选择「安装」，完成后点击「立即打开」。点击「确定」可退出安装器，稍后再从桌面打开面板。

### 再次打开时的提示

同一 Windows 会话中，设置面板和安装器分别只能打开一个。再次启动会提示已有窗口，关闭原窗口后可以正常重开。安装器和设置面板允许同时查看，开始安装或卸载前请先关闭设置面板。SteamVR 使用的自动插帧控制进程独立运行，不占用面板的名额。

## 如何调节

| 分区 | 使用建议 | 何时生效 |
| --- | --- | --- |
| 串流码率 | 只调当前编码格式，左右眼合计。H.264、H.265 和 AV1 可分别设置。 | 点击「保存配置」，重新连接串流 |
| 自适应插帧 | 先打开「解除插帧时的 45 帧限制」，再启用自动切换。 | 单独自动保存。首次更改解锁开关后，请应用并重启服务，再连接头显 |
| 麦克风延迟守卫 | 切换世界后语音有延迟时，可从 100 至 300 ms 开始调节。填 0 会每轮清理积压。 | 打开守卫并保存。状态区显示设备和处理情况 |

### 游戏 40 帧，头显显示 80 帧，应该看哪个数？

自动切换依据的是游戏提交给 SteamVR 的帧率。这个例子采用 **40 FPS**。选择默认 45 帧档，把持续时间设为 10 秒，连续低于 45 FPS 达 10 秒会请求开启插帧，连续高于 45 FPS 达 10 秒会请求关闭。等于 45 FPS 时保持当前状态。新安装默认持续时间为 4 秒。

45 / 90 档在低于 45 FPS 时开启，高于 90 FPS 时关闭。也可选 68 / 72、85 / 90，或手动设置阈值和持续时间。「切换到原生模式」会停止自动切换并尝试关闭 PICO 插帧。游戏实际帧率取决于场景和硬件负载。

升级后请核对原来的档位。没有规则版本标记的旧版 45 / 90 默认配置会按 45 / 45 读取，手动重新选择 45 / 90 即可保留该档。

### 为什么设了 300 Mbps，显示的数值更低？

设置值是双眼视频编码预算。工具为编码突发留出余量，300 Mbps 对应约 250 Mbps 的编码目标。帧率较低或画面变化小时，实测码率可能更低。总码率上限约束视频编码配置，USB 或网络传输还包含其他数据，重连瞬间的流量可能波动。

编码格式填 0 时沿用 PICO 设置，仍受总码率上限约束。上限填 0 时不额外限制。目前只处理已识别的方形单眼 PCVR 画面，桌面预览不参与该覆盖。

## 关闭面板后哪些组件在运行？

串流服务加载代理组件，读取同目录下的 `pico_bitrate.ini`。开启麦克风守卫时，该组件会在本机读取虚拟麦克风缓冲区并丢弃积压音频。可在面板关闭守卫。

帧率解锁是实验功能。启用后，程序会在匹配的串流服务进程内调整运行时行为，保留磁盘上的 `ps_server.exe`。SteamVR 通过应用清单启动控制组件，并借助当前用户的计划任务切换 PICO 原生插帧。控制组件在本机识别 PICO 互联的设置窗口。若自动切换失败，请恢复 PICO 互联窗口，确认 SteamVR 正在运行，再重新打开面板查看状态。

## 升级、卸载和恢复

- 从旧版升级时，请使用新的 PicoStreamingEnhance 入口。旧版面板、快捷方式和部分内部标识可能保留，请勿再用旧版安装器卸载新版本。
- 3.0 使用本机的原厂 DLL 建立 `ps_common_orig.dll` 备份。升级时保留已有 INI，建议先另存一份作为个人备份。
- 卸载时结束串流并退出面板，使用相同版本的安装器，核对原安装目录并选择「卸载」。工具会从经过校验的备份恢复原始 DLL，保留备份和 INI。
- 若备份缺失、文件不匹配或 PICO 互联已更新，请使用官方安装程序修复 PICO 互联。不要混用不同版本的 DLL。
- 如果提示自动启动注册未确认，请在 SteamVR 中检查启动项。部分环境可能残留辅助文件或注册项。

## 从源码构建

需要 Visual Studio 的 x64 C++ 桌面开发工具、支持 C++20 的 MSVC、Windows SDK（含 C++/WinRT）和 Windows PowerShell。在项目根目录依次运行以下命令。

```bat
build_all.bat
tests\verify.bat
```

首次构建会从 NuGet 下载 `Microsoft.Web.WebView2 1.0.4370.26`，校验包和所需文件的 SHA-256。已有匹配的本地依赖时可离线构建。

| 产物 | 本地路径 |
| --- | --- |
| 串流组件 | `build\ps_common.dll` |
| 设置面板 | `config\build\PicoStreamingEnhance.exe` |
| 完整安装包 | `setup\build\PicoStreamingEnhance-Setup.exe` |

验证脚本对比安装包内嵌文件和构建输入。发现兼容的本机原始组件时，还会在单独目录测试备份、升级和恢复，不停止服务或修改实际安装。缺少匹配原件时该项会标记为跳过。单实例测试会在当前桌面短暂打开并自动关闭两个测试提示框，检查重复启动、快速连点和退出后重开的行为。

## 许可

项目代码沿用 [MIT 许可](LICENSE)，原作者署名保留。OpenVR 头文件附有 [Valve 的许可声明](config/sdk/LICENSE-OpenVR.txt)。WebView2 使用 Microsoft NuGet 包内的许可与声明，随程序资源一同分发。PICO 原厂 DLL 不包含在源代码或 3.0 安装器中。
