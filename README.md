# Meeting Audio Normalizer

Windows 视频会议音量均衡 GUI/命令行应用。

当前稳定版本：`1.1.1`。

## 1.1.1 静音门限设置

- 新建设置和缺少静音门限字段的旧设置默认使用 `-60 dBFS`，比旧默认提高 `12 dB`，减少无人说话时底噪触发音量调整。
- 可在“高级设置”→“检测设置…”中调整静音门限，范围为 `-96` 至 `-24 dBFS`；确认后立即生效，点击“保存设置”保留。
- 已明确保存的静音门限值继续保留；升级后可在“检测设置…”中改为 `-60 dBFS` 或其他合适值。

## 1.1.0 稳定版改进

- 修复跨显示器拖动主窗口时被吸回原显示器的问题；拖动时依据鼠标所在显示器应用工作区边界。
- “均衡效果”中的 RMS 使用一个“检测间隔”内的帧加权平均值，每个间隔刷新一次，读数和指示条同步更新。
- 增加手动 GitHub 稳定版检查。发现更新后可在程序内下载；安装前验证 ZIP 的 SHA-256，更新程序备份旧文件、保留 `MeetingAudioNormalizer.settings` 和已编辑的 `使用说明.txt`，替换后重启，并在启动失败时恢复旧文件。
- 首次从 `1.0.1` 升级时，请先从 GitHub Releases 手动下载并解压 `1.1.0`；此后可使用程序内更新。

## 1.0.1 稳定性与默认值更新

- 修复音频会话列表刷新后目标条目错位的问题；周期刷新会保留手动选择，并根据各会话实际音频活动辅助自动选择。
- 默认启用 `150–4000 Hz` 人声频段分析，覆盖男女声常见基频和语音清晰度信息。
- 默认 RMS 检测间隔为 `500 ms`，调整速度为 `3.0 dB/s`；切换到 Momentary LUFS 时检测间隔为 `400 ms`。
- 本版继续采用无 APO 增益的 Windows x64 便携发布方式。

## 1.0.0 首个正式版

- 以提交 `a97ab14` 的无 APO 增益版本为发布基线，并由用户在目标环境确认功能正常。
- 提供会议应用音量均衡、RMS dBFS 与 Momentary LUFS 控制、托盘运行、配置保存与恢复。
- 本版不包含 APO 增益控制器或 APO 驱动包。
- 本版以 Windows x64 便携 ZIP 分发；Release 构建和 CTest 完成后生成发布包与 SHA-256 清单。

## 0.4.4 里程碑说明

- 修复窄布局下目标控制音量标签与操作按钮占用同一行的问题，目标行和操作行明确分离。
- 扩展几何验收：默认窗口 700/640/500 宽度及合成 125%/150% DPI 切换后的完整控件矩形均无重叠、无越界。
- 注意：合成 DPI 与矩形测试不替代真实 150% 显示器、多显示器拖动和人工截图视觉验收；这些仍待可访问的原生桌面会话完成。

## 收录到 1.0.0 的后续稳定性改进

- 高级设置紧凑布局绘制三条独立指示条：目标电平、当前调整、会话音量；普通窗口与最大化布局均保留三条。
- 高级设置新增可保存的界面缩放（80%–150%，10% 步进）。应用会根据当前显示器工作区限制过大的比例，避免缩放后控件或指示条被挤出可用高度。设置写入 `MeetingAudioNormalizer.settings`，旧设置默认 100%。
- 几何验收脚本现覆盖缩放选项、最大化和还原；它检查原生子控件矩形，不等同于自绘图表的像素级截图验收。
- 上述改进已包含在 1.0.0 的发布基线中。

## 0.4.3 发布说明

- 修复 120 DPI 与受限宽度下的控制模式标签、底部选择信息和相邻控件重叠；布局根据实际像素边界为相邻控件保留间距。
- 布局自动化验收器固定使用 Per-Monitor DPI Awareness V2 坐标上下文，避免测试进程坐标虚拟化造成误报。
- Release GUI 几何矩阵覆盖默认、高级/诊断、紧凑尺寸、最大化/还原和合成 125%/150% DPI 尺寸换算，均通过。

## 0.4.2 发布说明

- 完成 0.4.x 主界面与操作流程更新：可调整窗口大小，支持折叠高级设置和诊断信息，并优化紧凑窗口布局。
- 修正窄窗口下目标滑块标签与轨道重叠、缩小窗口后底部提示与操作相交的问题；窗口会限制在当前显示器工作区内，空间不足时高级设置会拒绝展开或自动收起。
- 增加系统托盘状态、当前用户可选的 Windows 登录启动，以及登录后隐藏到托盘。
- Debug/Release 自动测试、WASAPI 设备验证，以及 1920×1080（125%）和 1280×720（96%）桌面下的控件几何回归通过；覆盖窄窗口、最大化/还原和工作区边界。
- 注意：本版尚未完成真实 150% DPI、多显示器拖动和截图人工视觉验收；合成 150% DPI 测试仅检查消息处理与尺寸换算。

程序提供以下能力：

- 枚举默认播放设备上的音频会话。
- 读取默认播放设备的 WASAPI Loopback，并显示 RMS/Peak 电平。
- 对捕获 PCM 计算 BS.1770 风格 K 加权的 Momentary/Short-term LUFS，并在 GUI 中显示。
- 按会话索引设置会话级音量。
- 按进程捕获音频，并以会话音量反馈控制逐步接近目标 RMS dBFS 或 Momentary LUFS。
- 自动控制期间检测外部音量变化，短暂让用户操作接管。
- 控制结束时恢复目标进程的原始会话音量。
- Windows 原生控制面板和系统托盘常驻入口。

GUI 版本支持扫描当前音频会话、选择会议应用、用滑块设置系统音量和目标会话音量，并选择 `RMS dBFS（快速）` 或 `Momentary LUFS（听感）` 作为控制模式。彩色图形同时显示当前控制值、RMS、Momentary LUFS、Short-term LUFS、目标参考线、当前调整和会话音量位置。Short-term LUFS 仅用于观察。点击“检测3秒并设置目标”后，程序会用 3 秒平均 RMS 或有效 Momentary LUFS 自动填入目标控制音量。系统音量、目标会话音量、调整速度、最大调整量和检测间隔默认隐藏，点击“显示高级设置”后再调整。高级设置还提供默认关闭的“Windows 启动时运行并隐藏到托盘”；启用后仅为当前 Windows 用户创建登录启动快捷方式。设置通过程序目录下固定的 `MeetingAudioNormalizer.settings` 文件保存、恢复和编辑；程序启动时会自动读取该文件，不存在时会创建默认文件，同时记住上次有效的窗口位置、大小和最大化状态。主窗口支持标准 Windows 调整大小、最大化、还原和最小化；基础响应式布局会让实时可视化区域优先使用新增空间，底部选择信息和状态提示保持可见；关闭窗口仍然只隐藏到系统托盘。程序还支持系统托盘常驻、单实例运行、“使用说明”和“关于”菜单。

## 界面名词对照

下表记录界面旧名称、新名称和预留的英文名称。英文名称用于以后增加多语言界面；设置文件中的技术键名保持兼容，不随界面改名。

| 旧名称 | 当前界面名称 | English name |
|---|---|---|
| 控制指标 | 控制模式 | Control Mode |
| 目标电平 | 目标控制音量 | Target Control Level |
| 修正速度 | 调整速度 | Adjustment Speed |
| 最大修正幅度 | 最大调整量 | Maximum Adjustment |
| 控制周期 | 检测间隔 | Detection Interval |
| 系统主音量 | 系统音量 | System Volume |
| 当前修正 | 当前调整 | Current Adjustment |
| 目标会话音量 | 目标会话音量 | Target Session Volume |

“目标控制音量”的英文采用 `Target Control Level`，因为它表示 dBFS 或 LUFS 电平，不是 Windows 的百分比音量。

详细的概念解释、参数建议、双 Zoom 进程选择方法、自动均衡生效验证、系统音量与程序会话音量的区别，以及当前版本限制，请阅读[使用说明](使用说明.md)。发布包中也包含同名说明文件。

程序图标使用 `assets/meeting_audio_normalizer_source.png` 设计稿生成的多尺寸 Windows 图标，窗口、任务栏和系统托盘使用同一图标资源。

当前 GUI 一次跟踪一个选定程序及其子进程树，自动均衡调节的是该程序的 Windows 音频会话音量；系统音量由用户手动控制，自动均衡线程不会持续改变它。拖动系统音量或目标会话音量滑块时会立即写入 Windows；目标会话音量设置会应用到选定进程树中的所有可读会话。

## 构建

在 Visual Studio Developer Command Prompt 或已加载 MSVC 环境的 PowerShell 中执行：

```powershell
cmake -S . -B build-vs -G "Visual Studio 18 2026" -A x64 -DBUILD_TESTING=ON
cmake --build build-vs --config Debug --parallel
ctest --test-dir build-vs -C Debug --output-on-failure

cmake --build build-vs --config Release --parallel
ctest --test-dir build-vs -C Release --output-on-failure
```

在本机 CMake 4.3 / 简体中文 MSVC 环境中，Ninja 生成器会把本地化的 `/showIncludes` 前缀写错，导致 Ninja 依赖数据库不记录头文件依赖；这可能让头文件变更后仍链接旧目标文件。因此建议使用 Visual Studio 生成器。若使用其他 Visual Studio 版本，请替换为本机 CMake 支持且已安装的生成器名称。

连接默认播放设备后，可把设备级验证明确指向 Visual Studio Release 产物，避免误测其他构建目录：

```powershell
powershell -ExecutionPolicy Bypass -File .\tools\validate_phase1.ps1 `
  -NormalizerPath .\build-vs\Release\meeting_normalizer.exe `
  -ToneSourcePath .\build-vs\Release\meeting_tone_source.exe
```

生成可运行的 Release GUI 和命令行程序：

```powershell
cmake -S . -B build-release-manual -G "Visual Studio 18 2026" -A x64 -DBUILD_TESTING=ON
cmake --build build-release-manual --config Release --parallel
ctest --test-dir build-release-manual -C Release --output-on-failure
.\build-release-manual\Release\meeting_normalizer.exe self-test
```

如果已有本项目的 Visual Studio 构建目录，也可以直接编译 GUI：

```powershell
& "C:\Program Files (x86)\Microsoft Visual Studio\18\BuildTools\MSBuild\Current\Bin\MSBuild.exe" `
  .\build-release-o2-current\meeting_normalizer_gui.vcxproj /m `
  /p:Configuration=Release /p:Platform=x64 /v:minimal
```

## 运行

Visual Studio 生成器的可执行文件位于对应配置子目录（例如 `build-vs\Release`）：

```powershell
.\build-vs\Release\meeting_normalizer.exe sessions
.\build-vs\Release\meeting_normalizer.exe sessions-all
.\build-vs\Release\meeting_normalizer.exe monitor 10
.\build-vs\Release\meeting_normalizer.exe monitor-process 1234 10
.\build-vs\Release\meeting_normalizer.exe set-session-volume 0 60
.\build-vs\Release\meeting_normalizer.exe set-process-volume 1234 60
.\build-vs\Release\meeting_normalizer.exe normalize-process 1234 60 -20
.\build-vs\Release\meeting_normalizer.exe self-test
```

GUI 版本：

```powershell
.\build-vs\Release\meeting_normalizer_gui.exe
```

GUI 启动后会显示默认播放设备上的音频会话，Zoom、Teams、Webex 等会议应用会优先显示。列表保留 PID 和会话信息，支持时还会读取每个应用会话的峰值电平；最近多次测到声音的外部应用会优先自动选择，本程序自身只会保留在列表供手动选择。音频会话“活动”只表示音频流仍在运行，界面会把它和实际测到声音区分显示。列表会自动检查会话变化，也可以点击“刷新”立即更新。主窗口可以拖动边框或四角调整大小，也可以使用标题栏的最大化、还原和最小化按钮；拖动窗口时会依据鼠标所在显示器调整工作区边界，因此可以移到外接显示器。窗口缩小时会保持最小可用尺寸，窗口放大时实时可视化区域会优先扩展，底部状态信息仍保持在窗口内。

同一个会议软件出现两个或多个进程是正常的。选择方法是：先播放会议远端声音或共享视频声音，选中一个 PID，点击“检测3秒并设置目标”；检测成功后状态会显示 3 秒平均值，目标滑块会被自动写入该结果。能持续检测到明显电平的 PID 才是优先目标；另一个进程可能只是界面、更新器或辅助进程，通常检测不到有效声音。确认后点击“开始均衡”。

下拉列表中的“活动会话”仅表示 Windows 音频流仍打开，不保证此刻有可听声音。若播放时 RMS 仍为 -96 dBFS、调整量一直为 0，可在播放期间运行 `sessions-all` 检查各播放端点的会话 PID 和峰值，再用 `monitor-process <PID> 5` 确认该进程是否有可捕获音频。

窗口较小时三条紧凑轨道分别表示当前电平与目标、相对开始均衡时的音量调整、Windows 会话音量；空间允许时数值显示在对应轨道上方。第二条为负值表示音量仍低于启动时，即使当前状态显示“正在提高音量”（正在回升）也可能成立。若会话音量已达 100%，程序无法继续通过 Windows 会话音量放大。

开始均衡后，程序保存所选进程的完整可执行文件路径、PID 和进程创建时间，并记录启动时已存在的同路径进程实例。它会跟踪所选 PID 的子进程树；原实例退出时暂停控制，等待同一路径的新实例出现，并优先选择有活动音频会话的新实例。均衡开始前就存在的其他同名进程不会被接管；即使 Windows 随后重复使用原 PID，也会通过创建时间识别为新的进程实例。

关闭窗口会隐藏到系统托盘，右键托盘图标可以打开窗口、开始/停止均衡、手动“检查更新”、查看“使用说明”和“关于”信息或退出；托盘提示会显示当前目标应用和均衡状态。主窗口也有“检查更新”按钮，检查只在用户点击后运行。发现更新并确认后，程序下载 GitHub Release 包、验证 SHA-256、备份文件并保留 `MeetingAudioNormalizer.settings` 和已编辑的 `使用说明.txt`，随后替换并重启；若新版本启动失败，会恢复旧文件。简明说明保存在程序目录下的 `使用说明.txt`，可以直接编辑；托盘菜单每次点击“使用说明”都会重新读取该文件。启动后和停止均衡 30 秒后，底部信息框会显示该文件内容；均衡期间继续显示实时状态。目标应用信息下方的“显示诊断”按钮可展开 PID、会话、捕获和分析指标，普通操作不需要展开。停止均衡和退出程序都会尝试恢复启动前的会话音量。

数值参数使用滑块：目标控制音量随控制模式切换，RMS 为 `-96.0` 到 `0.0 dBFS`，LUFS 为 `-60.0` 到 `0.0 LUFS`；系统音量和目标会话音量为 `0%` 到 `100%`；调整速度为 `0.5–20.0 dB/s`，最大调整量为 `±1–36 dB`，检测间隔为 `50–500 ms`。新设置默认为 RMS dBFS、系统音量 `100%`、目标会话音量 `50%`、调整速度 `3.0 dB/s`、最大调整量 `±36 dB`、检测间隔 `500 ms`，并启用 `150–4000 Hz` 人声频段检测。切换到 LUFS 时检测间隔自动改为 `400 ms`，切回 RMS 时自动改为 `500 ms`。所有滑块在开始均衡后仍可移动；拖动目标控制音量、调整速度、最大调整量或检测间隔会即时更新运行中的均衡器。系统音量、目标会话音量和三个反馈参数默认折叠隐藏，点击“显示高级设置”后显示。版本 `0.3.0` 增加了可编辑的托盘“使用说明”和启动/停止后的操作提示，并保留了 `0.2.0` 的标签布局改进；第二次启动程序时不会创建第二个窗口，而会尝试激活已经运行的窗口。

Visual Studio 生成器的 Debug 可执行文件位于 `build\Debug` 目录：

```powershell
.\build\Debug\meeting_normalizer.exe sessions
```

`set-session-volume` 会改变选定音频会话的实际音量。执行前先使用 `sessions` 确认索引。

`normalize-process` 的参数依次为目标 PID、运行秒数和目标 RMS 电平（dBFS，默认值为 `30` 秒和 `-20 dBFS`）。命令行模式保持 RMS 控制；GUI 可选择 RMS dBFS 或 Momentary LUFS。它优先使用进程级 Loopback，控制该 PID 的可控会话，并在正常结束或捕获失败后尝试恢复启动时读取的会话音量。

`self-test` 不访问音频设备，使用合成电平验证控制器的收敛、死区、静音冻结、变化速率和外部音量接管，适合在没有播放设备的机器上做快速验收。`meeting_tone_source.exe` 是真实 WASAPI 测试音源，可配合 `normalize-process` 做设备级闭环验收。

静音门限默认 `-60 dBFS`，比原默认 `-72 dBFS` 提高 `12 dB`。可在高级设置的“检测设置…”窗口调整，范围为 `-96` 至 `-24 dBFS`（整数）；低于门限时控制器会保持当前音量。门限越接近 `0 dBFS`，更多低电平背景声会被视为静音，也更可能忽略轻声讲话。点击“保存设置”可保留调整值。

有可用默认播放设备时，可运行完整验收脚本：

```powershell
powershell -ExecutionPolicy Bypass -File .\tools\validate_phase1.ps1
```

脚本会启动测试音源、设置 40% 初始会话音量、运行自动均衡，并检查结束时各会话是否恢复到 40%。

若脚本报告 `GetDefaultAudioEndpoint failed: HRESULT 0x80070490`，请先连接或启用扬声器/耳机，并在 Windows 声音设置中将其设为默认输出设备。

也可以直接使用 VLC 测试：播放一个持续音频，刷新会话列表，选择 `vlc.exe` 的实际发声 PID，点击“检测3秒并设置目标”，确认目标滑块已更新后再开始均衡。停止后应看到 VLC 会话音量恢复到开始均衡前的值。

程序目录下的 `MeetingAudioNormalizer.settings` 是固定设置文件。启动时如果文件存在，程序会把其中的设置读入界面；如果文件不存在，会自动创建默认文件：控制模式 RMS dBFS、系统音量 `100%`、目标会话音量 `50%`、调整速度 `3.0 dB/s`、最大调整量 `±36 dB`、检测间隔 `500 ms`、人声频段检测开启且范围为 `150–4000 Hz`。文件中已保存的设置继续生效；缺少的字段使用当前默认值。点击“保存设置”会覆盖该文件，点击“恢复设置”会重新读取该文件。滑块拖动会立即应用到 Windows 音量或运行中的均衡器；如果要把当前值持久化到设置文件，仍需点击“保存设置”。

GUI 主窗口标题和托盘菜单中的“关于”均显示当前版本号。版本号和开发者信息位于 `include/meeting_audio/version.h`；修改后重新编译 Release 版本即可。发布新版本时，先执行 Release 构建和 CTest，再把新的 EXE、`README.md`、使用说明和 `tools\update_and_restart.ps1` 复制到 `dist\MeetingAudioNormalizer-v{版本号}-windows-x64`，生成带版本号的 ZIP 和 SHA-256 清单并附加到 GitHub Release。当前发布版本为 `1.1.1`。
