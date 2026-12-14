<p align="center">
  <img src="docs/cover.svg" width="100%" alt="PicoStreamingEnhance 3.01 · Windows x64 · MIT">
</p>

<p align="center">
  <strong>PICO 互联增强与修复工具</strong><br>
  H.265 / AV1 码率突破 150 Mbps 上限<br>
  解除插帧时的 45 帧限制 · 修复麦克风延迟
</p>

<p align="center">
  <a href="https://github.com/qshsbbs/PicoStreamingEnhance/releases/download/v3.01/PicoStreamingEnhance-3.01-Setup.exe"><img src="docs/download.svg" width="276" alt="下载 PicoStreamingEnhance 3.01 安装器"></a>
  <br>
  <sub>适配 PICO Connect 10.6.6 · Streaming Service 2.2.4.4</sub>
</p>

<p align="center">
  <a href="#二怎么安装">安装</a> · <a href="#三使用方法">设置</a> · <a href="#五常见问题">常见问题</a> · <a href="CHANGELOG.md">更新记录</a>
</p>

## 一、这是什么

**PicoStreamingEnhance** 是一款针对 **PICO 互联（PICO Connect）** 的第三方增强工具。你照常用原版客户端连接头显，工具负责解除串流限制、补上自适应插帧功能，并修复麦克风延迟累积的问题。

| 原版的限制与问题 | 功能增强与修复 |
| --- | --- |
| H.265 和 AV1 的码率上限为 **150&nbsp;Mbps**。 | [解锁码率上限](#串流码率)，两种编码可分别设置。默认值为 H.265 **400&nbsp;Mbps**、AV1 **300&nbsp;Mbps**。 |
| 插帧只能手动开关。**90&nbsp;Hz** 下开启后，游戏帧率锁在 **45&nbsp;FPS**，无法调节。 | [解除 45 帧限制](#自适应插帧)后仍可保留原生插帧。也可启用**自适应插帧**，自定义开关阈值和等待时间。 |
| VRChat 换了几个世界后，语音可能越来越慢，声音跟不上口型。 | [修复麦克风延迟累积](#麦克风延迟守卫)。换世界时，守卫会自动清理虚拟麦克风里积压的音频。 |

> **保存后就能关掉设置面板，无需后台常驻。**<br>
> 重启电脑后，照常连接 PICO 互联，打开 SteamVR 和游戏即可。串流服务和 SteamVR 会按保存的设置工作。

[![PicoStreamingEnhance 设置面板，依次为串流码率、自适应插帧和麦克风延迟守卫。图中为演示数据。](docs/panel.png)](docs/panel.png)

## 二、怎么安装

先确认原版 PICO 互联可以正常串流，并核对[适配版本](#四适配版本)。**安装会重启串流服务，当前连接会断开。**

1. **下载**　只需 [PicoStreamingEnhance-3.01-Setup.exe](https://github.com/qshsbbs/PicoStreamingEnhance/releases/download/v3.01/PicoStreamingEnhance-3.01-Setup.exe)。安装包未签名，运行前可按[安全说明](#八安全说明)校验。
2. **准备**　结束串流，退出 SteamVR，关闭新旧版本的设置面板。升级用户建议先另存一份 `pico_bitrate.ini`。
3. **安装**　双击安装器并允许管理员权限。核对检测到的 PICO 串流服务目录，设置面板建议保留默认目录，需要排查问题时勾选「安装调试版本」，然后点击「安装」。
4. **打开**　安装完成后点「立即打开」进入设置。点「确定」会退出安装器，之后可用桌面快捷方式打开。

<details>
<summary><strong>从 2.9 或 3.0 升级、卸载或恢复原版</strong></summary>

- **升级**　安装器会保留已有配置。升级后请使用新的 PicoStreamingEnhance 入口。旧版面板和快捷方式可能仍在，请勿用旧版安装器卸载 3.01。
- **卸载**　结束串流，退出 SteamVR 和面板。重新打开 3.01 安装器，确认目录与安装时一致，选择「卸载」。它会用校验过的备份恢复原厂 DLL，保留备份和 INI。
- **恢复**　如果原始备份丢失、校验失败或 PICO 互联已更新，请使用官方安装程序修复 PICO 互联。避免混用不同版本的 DLL。

</details>

## 三、使用方法

### 串流码率

**H.265 和 AV1 都可以突破原版的 150 Mbps 上限。** 例如，使用 AV1 时，可以把双眼合计的视频码率设为 300 Mbps。实际传输量会随游戏帧率和画面复杂度变化。

先在 PICO 互联里确认当前的编码格式，在「串流码率」里修改对应的一项，点「保存配置」，再断开并重新连接串流。下表单位为 Mbps。

| 编码 | 默认 | 调节建议 |
| --- | ---: | --- |
| H.264 | 0 | 沿用 PICO 设置 |
| H.265 | 400 | 建议低于 500 |
| AV1 | 300 | 建议不超过 400 |

单项填 `0` 会沿用 PICO 的设置，仍受「总码率上限」约束。总上限填 `0` 则不另设上限。

**总上限设为 300 后无法保存？** 检查另外两项。即使你用的是 AV1，也要把默认的 H.265 从 400 调到 300 或更低。

### 自适应插帧

原版 PICO 互联只提供插帧开关。以 **90 Hz** 为例，打开插帧后，游戏按 **45 FPS** 渲染，再由 PICO 补到 90 帧。即使电脑还有余力，也无法在原版里调高这个渲染上限。

1. **保留插帧，解除 45 帧限制。** 在 PICO 互联中开启插帧，再在本工具中打开「解除插帧时的 45 帧限制」。首次更改后点「应用并重启服务」，重新连接头显。只想解锁，到这里即可。该功能仍在实验阶段，实际游戏帧率取决于电脑负载。
2. **让插帧随游戏帧率自动开关。** 解锁后打开「自动切换插帧」，选档位和持续时间。你可以决定低于多少帧时开、高于多少帧时关，以及等多久再切换。插帧设置会自动保存，关闭解锁也会停用自动切换。

| 切换档位 | 开启 | 关闭 |
| --- | ---: | ---: |
| 默认 45 FPS | 低于 45 | 高于 45 |
| 45 / 90 FPS | 低于 45 | 高于 90 |
| 90 Hz | 低于 85 | 高于 90 |
| 72 Hz | 低于 68 | 高于 72 |

选「自定义」可分别设置两个阈值，范围为 10–240 FPS。关闭阈值要大于或等于开启阈值。

判断依据是 **SteamVR 收到的游戏帧率**。比如游戏渲染 40 FPS，头显插帧后显示 80 FPS，程序用 **40** 做判断。等于阈值或处在两个阈值之间时，保持当前状态。

**为什么已经跑到 48 FPS，还没关插帧？** 在默认 45 FPS 档里，把等待时间从默认的 4 秒改成 10 秒。假设游戏以 48 FPS 跑了 3 秒，又回落到 45 FPS，计时就会清零。只有连续高于 45 FPS 满 10 秒，程序才会请求关闭插帧。

![插帧切换示例。第一次高于 45 FPS 仅 3 秒，回到 45 后计时清零。第二次连续满足 10 秒，程序请求关闭插帧。](docs/frame-timing.svg)

持续时间可以设为 **1–60 秒**。如果帧率经常在阈值附近波动，可以延长等待时间。想恢复原生渲染时，点「切换到原生模式」，程序会停止自动切换并尝试关闭 PICO 插帧。

### 麦克风延迟守卫

**修复连续换世界后语音越来越慢的问题。** VRChat 切换世界时会重建麦克风采集流。这段时间里，PICO 虚拟麦克风可能积压音频，恢复通话后，朋友就会先听到之前的声音。

全新安装默认开启守卫。比如把「清理阈值」设为 **200 ms**，点「保存配置」，守卫就会在积压达到 0.2 秒时清理旧音频。

- **怎么选阈值？** 可设 0–1000 ms，建议从 100–300 ms 试起。默认值 `0` 会每轮清理，遇到语音断续可适当调高。
- **怎么看有没有工作？** 看面板中的运行时间和已处理音频时长是否持续增加。「已清理 0 次积压」也可能只是还没达到阈值。
- **有什么局限？** VRChat 换世界时重建采集流，仍可能短暂停顿。守卫主要处理换世界后持续积累的语音延迟。

### 调试日志

如果遇到插帧迟迟不切换、重连后码率异常或麦克风延迟，可以用日志记录问题发生的时刻。

1. 运行安装器，勾选「安装调试版本」并完成安装。新装默认关闭，升级时会显示已有选择。
2. 复现问题时，在面板顶部点「标记问题时刻」。日志会写入 `USER_MARK`、已保存的设置和当前运行状态。窄窗口中，旗帜图标用于标记，文件夹图标用于打开日志。
3. 点「打开日志」，资源管理器会选中桌面的 `PicoStreamingEnhance.log`。文件最多保留 **512 KiB**，写满后会清理最早的记录。请及时复制，分享前先检查内容。

关闭面板后，串流组件仍会记录运行状态。日志保存在本机，不自动上传，也不包含麦克风音频。要停用日志，请重新运行安装器，取消勾选并完成安装。停用或卸载后已有日志会保留。

## 四、适配版本

| 组件 | 3.01 适配范围 |
| --- | --- |
| PICO Connect（PICO 互联） | **10.6.6** |
| Streaming Service（串流服务） | **2.2.4.4** |
| 原始组件 | 安装器核对 `ps_server.exe` 和原厂 `ps_common.dll` 的 SHA-256 |

即使版本号相同，文件也可能不同。如果提示不支持当前构建，安装器会在替换组件前停止。PICO 互联更新后，请重新确认兼容性。

## 五、常见问题

<details>
<summary><strong>设了 300 Mbps，为什么读数忽高忽低？</strong></summary>

解除 150 Mbps 上限后，设置值控制双眼视频编码预算。为了给突发帧留出余量，设为 300 Mbps 时，编码目标约为 250 Mbps。游戏帧率低、画面变化少时，实际码率还可能更低。

先确认调整的是当前编码格式，保存后已重新连接，并在 PCVR 游戏中观察。桌面预览沿用 PICO 的设置。USB 或网络读数还包含音频和协议开销，重连时的瞬时总流量也可能超过设置值。

</details>

<details>
<summary><strong>超过 45 FPS 十几秒了，为什么还在插帧？</strong></summary>

先看「切换档位」。**45 / 90 档要高于 90 FPS 才会请求关闭**。希望超过 45 FPS 就开始计时，请选「默认 · 45 FPS」。

再看面板里的游戏帧率和计时。如果提示「未能确认 PICO 插帧切换」，请恢复 PICO 互联窗口，确认 SteamVR 正在运行，并检查简体中文文字识别支持。

</details>

<details>
<summary><strong>升级后，自动切换或原来的档位失效了？</strong></summary>

检查解锁和自动切换两个开关。若提示启动注册失败，先启动 SteamVR，再重新开关解锁，检查 SteamVR 启动项。

没有新版规则标记的旧配置中，45 / 90 会按新版默认 45 / 45 读取。想保留原档位，手动重新选择「45 / 90 FPS」即可。

</details>

<details>
<summary><strong>麦克风突然没声音，或守卫找不到设备？</strong></summary>

确认 PICO 互联已连接，在 Windows 输入设备里找到实际使用的虚拟麦克风，核对面板的设备名。如果面板提示多个 `ps_server` 同时运行，请先结束串流，再点「应用并重启服务」。

</details>

<details>
<summary><strong>重复启动被拦截，或打开后白屏怎么办？</strong></summary>

同一 Windows 会话里，设置面板和安装器各允许打开一个。重复启动会提示使用已有窗口。开始安装或卸载前请关闭设置面板。

如果已打开的面板一直白屏，先检查 Microsoft Edge WebView2 运行时是否可用。

</details>

## 六、软件原理

关闭设置面板后，各功能跟着对应的程序工作。

- **码率解锁**　串流组件读取各编码格式的配置，用设定值计算编码目标，使 H.265 和 AV1 游戏流能超过原版的 150 Mbps 上限。此调整仅适用于识别为方形单眼画面的 PCVR 游戏流。
- **帧率解锁与自适应插帧**　开启实验性解锁后，游戏渲染帧率可以超过头显刷新率的一半。启用自动切换后，SteamVR 启动的控制组件会根据游戏提交帧率、阈值和持续时间请求切换 PICO 原生插帧。
- **麦克风延迟修复**　即使游戏暂时停止采集，守卫仍通过 WASAPI 共享模式读取虚拟麦克风，按阈值清理积压的音频。

<details>
<summary>查看安装器、代理 DLL 和自动启动的实现</summary>

- [安装器](setup/Installer.cpp)先校验本机文件，将原厂库备份为 `ps_common_orig.dll`，再部署同名代理库 `ps_common.dll`。3.01 安装包不包含 PICO 原厂 DLL。
- [串流组件](src/dllmain.cpp)保留 483 个导出项，按需处理编码配置。开启实验性解锁后，它会调整匹配版本服务进程中的运行时行为，磁盘上的 `ps_server.exe` 保持原样。
- [插帧控制组件](config/adaptive_asw.cpp)通过 SteamVR 应用清单启动，借助当前用户的计划任务和本机文字识别操作 PICO 互联设置窗口。退出 SteamVR 后控制组件随之退出。
- [麦克风守卫](src/mic_guard.cpp)在串流服务内运行，状态写入 `pico_micguard_status.txt`。状态按周期刷新，设备和计数变化可能稍后才显示。

</details>

## 七、环境要求

- **运行**　Windows x64，已安装并能正常使用的 PICO 互联和串流服务。
- **安装与设置**　需要管理员权限。设置面板使用 Microsoft Edge WebView2 运行时。
- **自适应插帧**　需要 SteamVR 和 Windows 文字识别支持，建议使用简体中文的 PICO 互联界面。

## 八、安全说明

安装器未做数字签名。请从[本项目发布页](https://github.com/qshsbbs/PicoStreamingEnhance/releases/tag/v3.01)下载，在下载目录打开 PowerShell，核对结果与发布页上的 SHA-256 是否一致。

```powershell
'PicoStreamingEnhance-3.01-Setup.exe' |
  Get-FileHash -Algorithm SHA256
```

开启麦克风守卫后，Windows 可能持续显示麦克风正在使用。守卫读取并丢弃缓冲中的音频，可在面板中关闭。启用帧率解锁会注册控制组件，卸载后部分环境可能保留辅助文件或注册项。

## 九、免责声明

PicoStreamingEnhance 是独立开发的第三方工具，与 PICO 官方无关联。串流效果取决于游戏负载、连接质量和头显解码能力。调高码率后如果出现卡顿或断连，请先恢复到上一次稳定的设置。

## 附录

<details>
<summary><strong>更新内容 · 从 PicoMicGuard 到 3.01</strong></summary>

| 版本 | 主要变化 |
| --- | --- |
| [3.01](CHANGELOG.md) | 新增可选桌面日志、问题标记和日志定位，修复管理员权限下日志无法写入或打开的问题 |
| [3.0](https://github.com/qshsbbs/PicoStreamingEnhance/releases/tag/v3.0) | 更名 PicoStreamingEnhance，重做横向自适应面板和安装器，加入单实例提示，改用本机原厂库备份 |
| 2.9 | 引入插帧时解除 45 帧限制的实验功能，后续加入按游戏帧率自动切换 |
| 2.4–2.8 | 增加清理阈值和窗口缩放，统一面板与安装器的圆角外观 |
| 2.0–2.3 | 合并码率调节与 PicoMicGuard 麦克风守卫，使用 PicoStreamingSet 名称，引入 WebView2 面板 |

</details>

<details>
<summary><strong>配置文件 · 全新安装的默认值</strong></summary>

配置保存在串流服务目录的 [pico_bitrate.ini](pico_bitrate.ini)。以下摘录常用项。升级安装会保留原有文件，文中截图使用演示数据。

```ini
[Bitrate]
EnableOverride=1
H264_Mbps=0
H265_Mbps=400
AV1_Mbps=300
MaxCap_Mbps=0

[Fps]
ExperimentalDriverUnlock=0

[AdaptiveASW]
Enabled=0
EnterFPS=45
ExitFPS=45
HoldSeconds=4
RulesVersion=2

[MicGuard]
Enable=1
FlushThresholdMs=0
```

守卫默认匹配 `PicoStreamingMicrophone`。建议用面板调整插帧规则，便于同步更新 SteamVR 启动项。旧版 `EnableUnlock` 和 `TargetFps` 是兼容字段，3.01 面板使用 `ExperimentalDriverUnlock`。

</details>

<details>
<summary><strong>从源码构建 · 环境、命令与测试</strong></summary>

准备 Visual Studio x64 C++ 桌面开发工具、支持 C++20 的 MSVC、Windows SDK（含 C++/WinRT）和 Windows PowerShell。在项目根目录的命令提示符中执行以下命令。

```bat
build_all.bat
tests\verify.bat
```

首次构建会从 NuGet 下载 `Microsoft.Web.WebView2 1.0.4370.26`，校验包及所需文件的 SHA-256。已有匹配的本地依赖时可离线构建。

构建后，串流组件位于 `build`，设置面板位于 `config\build`，完整安装器 `PicoStreamingEnhance-3.01-Setup.exe` 位于 `setup\build`。

[验证脚本](tests/verify.bat)对比安装包内嵌文件和构建输入，并在独立目录测试备份、升级和恢复。缺少匹配原件时会跳过对应测试。单实例测试会短暂打开并自动关闭两个提示框。测试不会停止串流服务或覆盖实际安装。

</details>

---

<p align="center">
  <a href="LICENSE">MIT 许可</a> · <a href="config/sdk/LICENSE-OpenVR.txt">OpenVR 许可</a> · <a href="#一这是什么">返回介绍</a><br>
  <sub>保留原作者署名。WebView2 的许可与声明随程序资源一同分发。</sub>
</p>
