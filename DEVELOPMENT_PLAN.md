# Meeting Audio Normalizer Development Plan

## 1. 文档信息

| 项目 | 内容 |
|---|---|
| 项目名称 | Meeting Audio Normalizer |
| 中文名称 | 视频会议音量均衡辅助应用 |
| 当前发布版本 | 0.4.4 |
| 当前开发阶段 | 0.4.x UI/UX 产品化 |
| 目标平台 | Windows 10 22H2、Windows 11 x64 |
| 核心语言 | C++20 |
| UI 技术 | 原生 Win32 |
| 构建系统 | CMake |

本文档用于记录 Meeting Audio Normalizer 后续已经确定的开发方向、任务顺序、验收标准和阶段边界。

本文档与 `ARCHITECTURE.md` 的职责不同：

```text
ARCHITECTURE.md
=
已经形成结论的长期架构和产品原则

DEVELOPMENT_PLAN.md
=
接下来准备如何实施、按什么顺序实施、如何验收
```

开发过程中如果某项工作形成新的长期架构结论，应同步更新 `ARCHITECTURE.md`。

---

# 2. 当前开发基线

上一稳定基线：

```text
Meeting Audio Normalizer 0.3.1

当前发布版本为 `0.4.4`；本轮发布的人工高 DPI/多显示器验收状态见第 73 节。
```

当前已经具备的主要功能包括：

- Windows 音频会话枚举。
- 默认播放设备 WASAPI Loopback。
- 进程级 Loopback Capture。
- RMS / Peak 分析。
- BS.1770 风格 K-weighting。
- Momentary LUFS。
- Short-term LUFS。
- RMS dBFS 控制模式。
- Momentary LUFS 控制模式。
- 会话音量反馈控制。
- 用户音量基线。
- 调整速度限制。
- 最大调整量。
- 死区。
- 静音门限。
- 静音期间冻结控制。
- 外部会话音量变化检测。
- 用户手动调整后重新建立基线。
- 目标进程退出和重启跟踪。
- 停止均衡后恢复会话音量。
- 设置文件保存和恢复。
- Win32 GUI。
- 系统托盘。
- 单实例运行。
- 使用说明。
- 自动化测试。
- `self-test`。
- Release 发布流程。

因此，当前阶段不再以验证基础 Windows Audio API 可行性为主要目标。

---

# 3. 当前阶段目标

0.4.x 的主要开发目标是：

```text
把当前已经可以工作的音频均衡原型
        ↓
变成更容易理解和使用的 Windows 桌面产品
```

重点包括：

- 窗口可调整大小。
- 最大化和恢复。
- 响应式布局。
- DPI 适配。
- 窗口位置和尺寸记忆。
- 主界面信息层级重新组织。
- 简化日常操作流程。
- 降低 PID、Session 等技术概念对普通用户的干扰。
- 更清楚地显示当前自动均衡状态。
- 更明确地显示控制边界和错误。
- 保留高级参数和诊断能力。

---

# 4. 0.4.x 开发原则

0.4.x 采用：

```text
UI / UX First
```

原则。

除非发现明确 Bug，否则：

```text
Audio Engine
=
Behavior Frozen
```

即当前 UI 改造期间原则上不同时修改：

- RMS 算法。
- LUFS 算法。
- Feedback Controller 算法。
- Silence Gate 逻辑。
- Session Volume 基线逻辑。
- Process Restart Tracking。
- Session Restore 行为。

这样可以保证 UI 改造出现问题时能够明确判断问题来自：

```text
UI
```

还是：

```text
Audio Engine
```

---

# 5. 当前阶段明确不做

以下内容不进入 0.4.0 首轮 UI 改造：

- 多程序同时独立均衡。
- 虚拟音频设备。
- APO。
- Digital Gain。
- Compressor。
- Limiter。
- AI VAD。
- Speaker Identification。
- Transcription。
- 新的 DSP 架构。
- 首次运行多页 Wizard。
- 历史响度曲线。
- 自动进入会议后立即开始均衡。
- 大规模 Tray UI 重构。

这些项目以后分别评估。

---

# 6. 版本规划

当前计划：

```text
0.3.1
当前稳定基线
    |
    v
0.4.0
窗口和主界面基础重构
    |
    v
0.4.1
操作流程简化
    |
    v
0.4.2
后台运行和辅助体验完善
    |
    v
0.4.x
真实会议 UI/UX 验证
```

版本号可以根据实际开发情况调整，但开发顺序原则保持不变。

---

# 7. 0.4.0 总目标

0.4.0 建立后续 UI 产品化所需的基础。

核心目标：

1. 主窗口支持自由调整大小。
2. 支持最大化和恢复。
3. 定义合理最小窗口尺寸。
4. 控件随窗口尺寸重新布局。
5. 支持常见 Windows DPI Scaling。
6. 保存和恢复窗口位置及尺寸。
7. 重新整理主界面信息层级。
8. 保留高级设置。
9. 增加或整理诊断区域。
10. 不破坏 0.3.1 已有音频行为。

---

# 8. Task UI-01：主窗口可调整大小（Completed）

## 8.1 目标

将当前固定大小 Win32 主窗口修改为标准可调整大小窗口。

## 8.2 要求

必须支持：

- 拖动左边框调整宽度。
- 拖动右边框调整宽度。
- 拖动上边框调整高度。
- 拖动下边框调整高度。
- 四角调整大小。
- 最大化。
- 恢复。
- 最小化。
- 关闭到托盘。

必须显示标准 Windows：

```text
Minimize
Maximize / Restore
Close
```

按钮。

## 8.3 暂时不做

本 Task 只建立窗口基础能力。

如果现有控件布局暂时仍然按固定位置显示，可以在下一 Task 单独重构。

不要在 UI-01 中同时大规模重排全部控件。

## 8.4 验收

手工验证：

```text
Resize Left
Resize Right
Resize Top
Resize Bottom
Resize 4 Corners
Maximize
Restore
Minimize
Close To Tray
Restore From Tray
```

确认窗口不会崩溃。

实现结果：

- `CreateWindowExW` 启用标准可调整边框和最大化按钮。
- 保留最小化按钮、关闭到托盘和托盘恢复行为。
- 通过 `WM_GETMINMAXINFO` 保留当前固定控件布局所需的最小窗口尺寸。
- 未修改 Audio Engine 和运行中的音频控制逻辑。

本机验证：Debug 构建、CTest（6/6）和 `meeting_normalizer.exe self-test` 均通过。GUI 进程可以正常启动并保持响应；原生窗口的逐项拖拽验收仍需在具备可用 Computer Use 原生窗口绑定的桌面会话中补做。

---

# 9. Task UI-02：最小窗口尺寸（Completed）

## 9.1 目标

防止用户把窗口缩小到控件无法正常使用。

## 9.2 实现原则

使用 Win32 的窗口尺寸限制机制，例如：

```text
WM_GETMINMAXINFO
```

定义最小 Tracking Size。

最小尺寸必须根据实际布局确定。

不能简单继续缩小直到：

- 控件重叠。
- 按钮消失。
- ComboBox 无法使用。
- 标签严重截断。

## 9.3 验收

把窗口不断缩小。

达到最低尺寸以后：

```text
Windows Stops Further Shrinking
```

主操作区域仍然完整可用。

实现结果：UI-01 已通过 `WM_GETMINMAXINFO` 将最小外部窗口尺寸限制为当前默认布局的 `780 x 660`；UI-03 已完成基础响应式重新排布。

---

# 10. Task UI-03：Responsive Layout 基础（Completed）

## 10.1 目标

取消主界面对唯一固定尺寸的依赖。

窗口收到尺寸变化以后：

```text
WM_SIZE
    |
    v
Get Client Rect
    |
    v
Calculate Layout
    |
    v
Move / Resize Child Controls
```

## 10.2 建议布局模型

主界面按区域组织：

```text
+--------------------------------------+
| Status                               |
+--------------------------------------+
| Target Application                   |
+--------------------------------------+
|                                      |
| Normalization Visualization          |
|                                      |
|                                      |
+--------------------------------------+
| Calibration / Primary Action         |
+--------------------------------------+
| Advanced Settings                    |
+--------------------------------------+
| Diagnostics                          |
+--------------------------------------+
| Status / Help                        |
+--------------------------------------+
```

## 10.3 空间分配原则

固定高度区域：

- 顶部状态。
- 应用选择。
- 主操作按钮。

弹性区域：

- 实时均衡效果图。
- 诊断内容。
- 可扩展信息区。

窗口增大时，优先扩大：

```text
Visualization
```

而不是无意义扩大按钮。

## 10.4 验收

至少测试：

```text
Minimum Size
Default Size
125% Default Size
150% Default Size
Maximized
```

确认：

- 无明显控件重叠。
- 无不可访问按钮。
- ComboBox 宽度合理。
- 图形可以正确重绘。
- 状态信息仍然可见。

实现结果：新增统一 `LayoutControls()`，在 `WM_SIZE` 中根据客户区宽高重新布局；顶部应用选择和主要操作区保持固定高度，实时可视化区域弹性伸缩，选择信息和状态提示贴近底部；打开高级设置时只在空间不足时扩展窗口，不会压缩已最大化窗口。音频引擎和控制线程未修改。

本机验证：Debug 构建、CTest（6/6）、`meeting_normalizer.exe self-test` 和 GUI 启动响应检查均通过。不同尺寸下的原生窗口视觉矩阵仍需在具备可用 Computer Use 原生窗口绑定的桌面会话中补做。

---

# 11. Task UI-04：Window Placement 保存（Completed）

## 11.1 目标

记住用户上次使用时的窗口大小和位置。

## 11.2 新增配置

在现有设置格式中增加等价字段：

```text
window_x=
window_y=
window_width=
window_height=
window_maximized=
```

最终字段名遵循现有项目命名规范。

## 11.3 退出保存

退出时：

```text
GetWindowPlacement
        |
        v
Read Normal Position
        |
        v
Store X / Y / Width / Height
        |
        v
Store Maximized State
```

如果当前窗口已经最小化：

不得把 Minimized 作为下一次正常启动状态。

## 11.4 启动恢复

启动时：

```text
Load Saved Placement
        |
        v
Validate Against Current Monitors
        |
        +---- Valid ----> Restore
        |
        +---- Invalid --> Safe Default
```

## 11.5 多显示器情况

必须考虑：

```text
上次运行：
Monitor 2

下次运行：
Monitor 2 已拔掉
```

此时窗口不能恢复到屏幕外。

## 11.6 向后兼容

旧版：

```text
MeetingAudioNormalizer.settings
```

没有窗口字段时：

```text
Use Default Window Placement
```

设置文件仍然必须正常加载。

## 11.7 实现结果

已在现有设置格式中加入 `window_x`、`window_y`、`window_width`、`window_height` 和 `window_maximized`。退出或保存设置时读取 `GetWindowPlacement` 的正常窗口矩形；最小化状态不会覆盖下一次启动所需的正常位置。启动时只恢复与当前显示器工作区有足够可见交集的矩形，否则保留安全默认位置。缺少窗口字段的旧设置会继续正常加载，并在下次保存时补齐窗口信息。

本机验证：Debug 构建、CTest（6/6）和 `meeting_normalizer.exe self-test` 均通过。原生窗口绑定当前不可用，因此多显示器拔插和实际拖动窗口后的视觉矩阵仍需在可用桌面会话中补做。

---

# 12. Task UI-05：DPI Awareness（Completed）

## 12.1 目标

确保可调整窗口在 Windows 显示缩放环境下正常工作。

至少测试：

```text
100%
125%
150%
```

## 12.2 需要验证

- 字体。
- Button。
- ComboBox。
- Slider。
- 图形。
- 状态文本。
- 高级设置。
- 最小窗口尺寸。

## 12.3 多显示器 DPI

如果窗口从：

```text
Monitor A
100%
```

移动到：

```text
Monitor B
150%
```

程序应该正确响应 DPI 变化。

不能出现：

- 控件重叠。
- 字体被截断。
- 窗口尺寸明显异常。
- Slider 与标签错位。

## 12.4 实现结果

已在创建窗口前启用 Per-Monitor DPI Awareness V2，并保留旧系统的 `SetProcessDPIAware` 回退。控件创建、布局、最小窗口尺寸、高级设置扩展和实时图形使用统一 DPI 缩放；窗口跨显示器时处理 `WM_DPICHANGED` 建议矩形。Debug 构建、CTest（6/6）、CLI 自测和 GUI 启动响应检查通过。当前桌面会话无法提供原生窗口绑定，因此 100%/125%/150% 的实际视觉矩阵仍需在可操作的多 DPI 桌面会话中补做。

---

# 13. Task UI-06：主界面信息层级重构

## 13.1 目标

让主界面围绕正常用户操作组织，而不是围绕内部实现组织。

## 13.2 Primary UI

默认显示：

```text
当前状态
目标应用
当前控制值
目标控制音量
当前调整
当前会话音量
实时图形
校准
开始 / 停止
```

## 13.3 Secondary Information

以下信息继续显示，但视觉优先级降低：

```text
RMS
Momentary LUFS
Short-term LUFS
Peak
```

当前实际控制使用的指标：

```text
Current Control Value
```

应该获得更明显的视觉强调。

## 13.4 不在默认主界面突出

以下信息移向 Diagnostics：

```text
PID
Executable Path
Process Creation Time
Session Count
Capture Technical State
```

---

# 14. Task UI-07：Advanced Settings 重构

## 14.1 目标

继续保留完整控制能力，同时减少默认界面复杂度。

## 14.2 默认状态

```text
Advanced Settings
=
Collapsed
```

## 14.3 包含项目

继续包含当前设置：

- 控制模式。
- 目标控制音量。
- 系统音量。
- 目标会话音量。
- 调整速度。
- 最大调整量。
- 检测间隔。

静音门限当前仍主要通过设置文件控制。

是否未来放入高级设置，单独决定。

## 14.4 运行中操作

现有以下行为继续保留：

- 运行中改变目标控制音量。
- 运行中改变调整速度。
- 运行中改变最大调整量。
- 运行中改变检测间隔。
- 运行中改变系统音量。
- 运行中改变目标会话音量。

不得因为 UI 重构把这些功能意外禁用。

---

# 15. Task UI-08：Diagnostics 区域

## 15.1 目标

将开发和排错信息与普通使用界面分离。

增加或重新组织：

```text
Diagnostics
```

折叠区域。

## 15.2 可以显示

在现有 Engine 已提供数据的前提下，可显示：

```text
Executable Path
PID
Process Creation Time
Session Count
Active Session Count
Capture State
RMS
Peak
Momentary LUFS
Short-term LUFS
Selected Metric
Silence State
Current Correction
Session Volume
Last Error
Last Stop Reason
```

## 15.3 原则

不要为了 Diagnostics 重构音频引擎。

如果信息当前不存在：

优先延后。

只有非常小、无风险的状态暴露才可增加。

---

# 16. Task UI-09：目标应用显示优化

## 16.1 目标

普通用户不再首先面对：

```text
zoom.exe PID 12345
```

这种技术表示方式。

优先显示：

```text
Zoom
Teams
Webex
Chrome
Edge
VLC
```

## 16.2 活动状态

可以增加：

```text
Zoom - 有活动声音
```

或者其他等价状态。

## 16.3 多个同名实例

当存在多个 Zoom：

```text
Zoom
Zoom
```

且确实需要区分时：

允许使用：

```text
Zoom · PID 1234
Zoom · PID 5678
```

PID 作为次级信息存在。

## 16.4 排序原则

优先：

```text
有活动音频的会议应用
        ↓
有活动音频的其他应用
        ↓
会议候选
        ↓
其他程序
```

继续沿用当前已有候选优先规则。

---

# 17. Task UI-10：自动更新目标应用列表

## 17.1 目标

降低用户每次必须点击：

```text
刷新
```

的频率。

## 17.2 正常行为

应用启动时：

```text
Auto Scan
```

以后在能够安全实现的情况下，在以下事件后更新：

- 新音频会话出现。
- 音频会话消失。
- 目标程序退出。
- 目标程序重启。

## 17.3 Refresh 按钮

继续保留：

```text
Refresh
```

作为：

- 手动刷新。
- 故障恢复。
- 测试。
- 调试。

但正常流程不再依赖它。

---

# 18. Task UI-11：校准功能产品化

## 18.1 当前能力

现有：

```text
检测3秒并设置目标
```

已经能够：

- 捕获目标进程声音。
- 根据当前控制模式分析。
- RMS 模式计算平均 RMS。
- LUFS 模式计算有效 Momentary LUFS。
- 更新目标控制音量。

该功能继续保留。

## 18.2 产品定位

将其明确视为：

```text
Calibration
```

而不是开始均衡的必经步骤。

## 18.3 推荐名称

可以使用：

```text
校准3秒
```

或者：

```text
检测3秒并设置目标
```

最终根据 UI 空间和用户测试确定。

## 18.4 校准必须保持

校准：

- 不改变系统音量。
- 不改变目标会话基线。
- 不自动开始均衡。
- 失败时不覆盖已有目标。

---

# 19. 不采用“每次开始自动校准”

当前阶段明确不采用：

```text
点击开始
    ↓
自动检测3秒
    ↓
自动覆盖目标
    ↓
开始均衡
```

原因：

用户可能已经设置了满意的固定目标：

```text
RMS -20 dBFS
```

例如当前开始时播放的是：

```text
一个特别安静的发言人
```

如果自动校准：

```text
Quiet Speaker
    ↓
Target becomes very low
    ↓
Previous preference overwritten
```

将导致软件行为不可预测。

因此：

```text
Calibration
=
Explicit User Action

Start
=
Use Current Configured Target
```

---

# 20. Task UI-12：Start / Stop 主操作

## 20.1 目标

用户应立即知道：

```text
现在应该点击什么
```

## 20.2 停止状态

显示：

```text
[ 开始均衡 ]
```

## 20.3 运行状态

显示：

```text
[ 停止并恢复 ]
```

## 20.4 Start Disabled 条件

如果：

```text
No Valid Target
```

则：

```text
Start Disabled
```

而不是允许点击以后才报错。

## 20.5 Stop

停止必须保持：

```text
Stop Control
+
Restore Original Session Volume
```

现有行为。

---

# 21. Task UI-13：状态信息重构

## 21.1 目标

把内部状态翻译成普通用户容易理解的文字。

## 21.2 推荐状态

例如：

```text
已停止
```

```text
等待目标应用
```

```text
等待声音
```

```text
正在均衡 Zoom
```

```text
正在提高音量
```

```text
正在降低音量
```

```text
已接近目标，保持音量
```

```text
检测到静音，保持当前音量
```

```text
检测到手动音量调整
```

```text
等待手动操作结束
```

```text
Zoom 已退出，等待重新启动
```

```text
Zoom 已重新启动，正在重新连接
```

## 21.3 技术错误

主界面：

```text
无法初始化音频捕获
```

Diagnostics：

```text
HRESULT
API
Detailed Error
```

技术细节不直接污染正常用户信息。

---

# 22. Task UI-14：音量边界提示

## 22.1 目标

明确告诉用户什么时候程序已经达到 Windows 会话音量控制边界。

例如：

```text
Session Volume = 100%
```

而：

```text
Measured Level < Target
```

显示：

```text
会话音量已达到100%。
当前声音仍低于目标，无法继续通过
Windows会话音量提高。
```

## 22.2 分类

这种情况属于：

```text
Control Limit
```

不是：

```text
Error
```

同理，如果已经达到最低可用会话音量：

应明确显示当前无法继续降低。

---

# 23. Task UI-15：实时图形适应窗口大小

## 23.1 目标

保留现有均衡效果图，并使它适应新的可调整窗口。

继续表达：

```text
Current Control Value
Target
Current Correction
Session Volume
```

## 23.2 扩展行为

窗口扩大：

```text
Visualization Area
    ↓
Grow
```

窗口缩小：

```text
Visualization Area
    ↓
Shrink Until Minimum
```

保持文字和图形可读。

## 23.3 不做

0.4.0 暂不要求：

```text
30-second History Graph
```

避免增加新的数据历史和绘图复杂度。

---

# 24. 0.4.0 推荐实施顺序

建议 Codex 按以下顺序开发：

```text
UI-01
Resizable Window
    |
    v
UI-02
Minimum Size
    |
    v
UI-03
Responsive Layout
    |
    v
UI-04
Window Placement
    |
    v
UI-05
DPI
    |
    v
UI-06
Main UI Hierarchy
    |
    v
UI-07
Advanced Settings
    |
    v
UI-08
Diagnostics
    |
    v
UI-09
Application Presentation
    |
    v
UI-11
Calibration UX
    |
    v
UI-12
Start / Stop
    |
    v
UI-13
Status Text
    |
    v
UI-14
Limit Feedback
    |
    v
UI-15
Visualization Adaptation
```

`UI-10 Auto Refresh` 可以根据当前 SessionManager 的事件能力插入适合的位置。

---

# 25. 为什么先做窗口基础

如果先重新设计所有界面，然后再实现：

```text
Resizable Window
```

可能需要再次大规模调整布局。

因此正确顺序是：

```text
Window Behavior
    ↓
Layout Engine
    ↓
Content Organization
```

而不是：

```text
Content Redesign
    ↓
后来再改 Responsive Layout
```

---

# 26. 0.4.0 完成标准

0.4.0 可以认为完成，当：

- 主窗口可以自由调整大小。
- 支持最大化。
- 支持恢复。
- 支持最小化。
- Close-to-Tray 正常。
- 定义最小窗口尺寸。
- 控件不会因为窗口变化明显重叠。
- 图形区域可以随窗口变化。
- 窗口大小和位置可以恢复。
- 多显示器变化不会把窗口恢复到屏幕外。
- 常见 DPI Scaling 正常。
- Primary UI 信息层级清楚。
- Advanced Settings 正常。
- Diagnostics 正常。
- Calibration 正常。
- Start / Stop 正常。
- 0.3.1 音频行为没有明显回归。
- 旧 Settings 文件仍然可用。
- Release Build 成功。
- CTest 全部通过。
- `self-test` 通过。

---

# 27. 0.4.1 开发目标

0.4.0 UI 基础稳定以后：

```text
0.4.1
=
Operation Simplification
```

重点进一步减少用户操作步骤。

---

# 28. 0.4.1 Task：自动目标发现（Completed）

目标：

```text
启动程序
    ↓
自动扫描
    ↓
优先选择最合理目标应用
```

如果设置文件中保存：

```text
process_path
```

继续优先寻找相同程序。

同时结合：

```text
Active Audio
```

选择实际发声候选。

---

# 29. 0.4.1 Task：减少 PID 操作（Completed）

普通用户原则上不需要：

```text
手工理解多个 PID
```

程序应该首先：

```text
Application Identity
+
Active Audio
```

帮助用户判断。

只有存在歧义时才显示 PID。

---

# 30. 0.4.1 Task：正常使用流程（Completed）

对于已经完成设置的用户：

目标日常操作：

```text
Launch
    ↓
Target Found
    ↓
Start
```

尽量减少为：

**一次主要点击。**

---

# 31. 0.4.1 Task：首次/重新校准流程（Completed）

需要重新校准时：

```text
Launch
    ↓
Select Target
    ↓
Play Representative Audio
    ↓
Calibrate 3 Seconds
    ↓
Start
```

Refresh 不应成为固定必需步骤。

---

# 32. 0.4.1 Task：上下文帮助（Completed）

底部提示不再长期显示大量静态说明。

根据状态显示短提示：

例如：

```text
播放会议声音后点击“校准3秒”，可以自动设置目标。
```

或者：

```text
当前没有检测到目标应用声音。
```

或者：

```text
自动均衡运行中，可以继续调整目标控制音量。
```

完整说明仍然通过：

```text
使用说明
```

## 32.1 实现结果

启动时自动扫描音频会话，并按保存的程序路径、活动音频和会议应用候选顺序选择目标；运行期间定时检查会话变化，刷新按钮仅作为手动恢复入口。目标列表使用友好应用名，只有同名实例存在歧义时才显示 PID。校准仍是显式三秒操作，不会被“开始均衡”隐式触发；目标进程退出后后台线程会等待并尝试重绑定新实例。状态栏根据当前阶段显示短提示，完整说明仍通过“使用说明”访问。

提供。

---

# 33. 0.4.2 开发目标（已实现；首次运行向导暂缓）

0.4.2 重点优化：

```text
Background Use
```

因为 Meeting Audio Normalizer 最终应该长期运行于：

```text
System Tray
```

而不是需要一直打开主窗口。

---

# 34. 0.4.2 候选功能：Tray 状态增强（Completed）

可以增加：

```text
Meeting Audio Normalizer

Zoom

正在均衡
当前调整：-2.3 dB
```

Tray 菜单继续提供：

- 打开窗口。
- 开始均衡。
- 停止并恢复。
- 使用说明。
- 关于。
- 退出。

具体 Tray Layout 根据 Win32 能力决定。

当前实现：托盘提示会随目标应用、运行状态和当前均衡状态更新；托盘菜单继续提供打开、开始、停止、使用说明、关于和退出。

---

# 35. 0.4.2 候选功能：Windows 自动启动（Completed）

可以增加：

```text
[ ] Windows 启动时运行
```

正常实现应优先使用当前用户级：

```text
Startup
```

机制。

不应因为自动启动要求管理员权限。

实现结果：高级设置提供默认关闭的“Windows 启动时运行并隐藏到托盘”。启用时在当前用户 Startup 文件夹创建快捷方式，启动参数 `--startup` 使登录启动实例直接进入托盘；关闭时只移除该应用命名的快捷方式，不需要管理员权限。

---

# 36. 0.4.2 候选功能：启动后最小化到托盘（Completed）

可以增加：

```text
[ ] 启动后隐藏到系统托盘
```

但需要确保：

第一次使用的用户不会启动以后误以为程序没有运行。

首次使用流程以后再决定最终默认值。

实现结果：隐藏启动只跟随用户主动启用的 Windows 自动启动选项；普通手动启动仍显示窗口，避免初次使用时误以为程序未运行。

---

# 37. 0.4.2 候选功能：首次运行引导（Deferred）

主界面稳定以后，再考虑首次运行 Wizard。

可能流程：

```text
Welcome
    ↓
Playback Device
    ↓
Target Application
    ↓
Play Meeting Audio
    ↓
Calibration
    ↓
Ready
```

首次运行引导不应该在主 UI 仍持续改变时开发。

当前暂缓完整多步骤向导：现有启动自动扫描、快速使用提示、目标选择和显式校准已覆盖核心引导；计划中的 Playback Device 步骤也没有对应的设备选择功能。可在有明确用户流程和设备选择需求后再定义向导。

---

# 38. 暂缓：多程序独立均衡

长期有价值的功能：

```text
Zoom       ON
Teams      ON
Chrome     ON
VLC        OFF
```

但当前架构一次控制一个目标进程树。

多程序版本需要每个目标独立维护：

```text
Target Identity
Capture
Audio Stats
Baseline
Correction
Session Set
Restore Snapshot
Restart State
Error State
```

因此：

```text
Multi-target
=
New Architecture Work
```

不放进当前 UI 改造。

---

# 39. 暂缓：均衡强度预设

未来可以加入：

```text
温和
标准
强力
```

让普通用户不用理解：

- 调整速度。
- 最大调整量。
- 死区。
- 其他参数。

但是实际参数映射必须经过测试。

当前不提前固定。

---

# 40. 暂缓：历史响度曲线

未来可研究：

```text
Last 30 Seconds
```

图形：

```text
RMS
LUFS
Target
Correction
```

用途：

- 用户观察效果。
- 调试控制器。
- 比较发言人切换。

但这会增加：

- 数据历史存储。
- 绘图复杂度。
- UI 性能开销。

因此放到 UI 基础稳定之后。

---

# 41. 暂缓：自动开始均衡

未来可能：

```text
Detect Zoom Audio
    ↓
Automatically Start
```

但当前不实现。

原因：

程序不一定知道：

- 用户是否真的进入会议。
- 当前是否播放普通媒体。
- 多个候选中应该控制哪个。
- 用户是否想自动改变会话音量。

因此当前采用：

```text
Automatic Discovery
+
Explicit Start
```

模式。

---

# 42. 测试原则

0.4.x UI 开发仍然必须同时进行：

```text
Functional Regression
+
GUI Testing
```

不能只确认窗口“看起来正常”。

---

# 43. GUI 测试矩阵

每个 UI Release Candidate 至少测试：

## Window

```text
Resize Smaller
Resize Larger
Resize Every Edge
Resize Every Corner
Maximize
Restore
Minimize
Close To Tray
Restore From Tray
Exit
Restart
```

## DPI

```text
100%
125%
150%
```

## Window Persistence

```text
Normal Position
Maximized
Restart
Different Resolution
Monitor Removed
```

---

# 44. 音频功能回归测试

UI 修改后重新验证：

```text
Session Enumeration
Process Selection
3-second Calibration
RMS Control
LUFS Control
Silence Hold
Volume Increase
Volume Decrease
Dead Zone
External Manual Change
Stop and Restore
Process Exit
Process Restart
```

---

# 45. 应用兼容性测试

有条件时至少验证：

```text
Zoom
Microsoft Teams
Webex
Chrome
Edge
VLC
meeting_tone_source.exe
```

重点验证：

```text
Application Discovery
Selection
Capture
Control
Restore
Restart
```

---

# 46. 音量边界测试

必须测试：

## 上限

```text
Session Volume = 100%
Measured < Target
```

期望：

- 不崩溃。
- 不无限尝试超过100%。
- UI 明确显示达到上限。

## 下限

```text
Session Volume near minimum
Measured > Target
```

期望：

- 不出现异常计算。
- UI 可以说明当前控制范围不足。

---

# 47. 静音测试

测试：

```text
Normal Audio
    ↓
Silence <= -72 dBFS
    ↓
Wait
    ↓
Audio Resume
```

期望：

```text
Silence:
Volume HOLD
Correction HOLD

Resume:
Control Continues
```

UI 重构不得破坏该行为。

---

# 48. 用户手动调整测试

测试：

```text
Start Normalization
    ↓
User Moves Session Volume
    ↓
External Change Detected
    ↓
Temporary Hold
    ↓
New Baseline
    ↓
Resume
```

UI 必须清楚显示：

```text
检测到手动音量调整
```

或等价状态。

---

# 49. Process Restart 测试

测试：

```text
Start Zoom
    ↓
Start Normalization
    ↓
Close Zoom
    ↓
Start Zoom Again
```

检查：

- 原实例退出后停止写入。
- 等待目标重新出现。
- 不因 PID 重用控制错误程序。
- 新实例出现后正确重新绑定。
- UI 显示等待 / 重连状态。

---

# 50. Settings 兼容测试

至少准备：

```text
0.3.1 settings
```

和：

```text
0.4.x settings
```

验证：

旧设置：

- 可以正常加载。
- 新窗口字段使用默认值。
- 不被无故覆盖。

新设置：

- 窗口状态正确保存。
- 现有音频参数正确保存。
- 手动编辑仍可读取。

---

# 51. 自动化测试

每次重要修改后至少运行：

```powershell
cmake --build <build-directory>
ctest --test-dir <build-directory> --output-on-failure
```

Release Candidate 还应运行：

```powershell
meeting_normalizer.exe self-test
```

如果使用项目现有完整验证脚本：

```powershell
powershell -ExecutionPolicy Bypass -File .\tools\validate_phase1.ps1
```

在具有正常播放设备的测试环境下执行。

---

# 52. Build 原则

开发中可以使用：

```text
Debug
```

快速验证。

Release 前必须：

```text
Release Build
```

成功。

不能因为：

```text
Debug works
```

就认定发布版本完成。

---

# 53. 每个 Codex Task 的基本要求

每个 Codex Task 原则上只解决一个明确目标。

例如：

```text
Task:
Make the Win32 main window resizable.

Requirements:
1. Add normal resize borders.
2. Enable maximize and restore.
3. Preserve minimize behavior.
4. Preserve close-to-tray behavior.
5. Add minimum window size.
6. Do not redesign child-control layout yet.
7. Do not modify audio engine behavior.

Verification:
1. Build.
2. Run CTest.
3. Run relevant self-test.
4. Report manual GUI verification.
5. Show git diff.
6. Do not commit.
```

---

# 54. 不推荐的 Codex Task

不要一次要求：

```text
重新设计整个UI，
加入多程序，
重写设置，
优化音频算法，
加历史曲线，
加入自动启动，
顺便修Bug。
```

这种 Task：

- Review 困难。
- 测试困难。
- 回滚困难。
- Bug 定位困难。
- Codex 探索范围过大。

---

# 55. 推荐的 Codex 开发循环

每个功能使用：

```text
Chat
    ↓
明确需求
    ↓
形成 Task
    ↓
Codex
    ↓
Inspect Repository
    ↓
Implement
    ↓
Build
    ↓
Test
    ↓
Diff
    ↓
Chat Review
    ↓
Next Task
```

如果出现复杂 Bug：

```text
Codex
    ↓
Collect Facts
    ↓
Chat
    ↓
Root Cause
    ↓
Fix Plan
    ↓
Codex
```

避免无目标：

```text
Guess
Fix
Build
Guess
Fix
Build
```

循环。

---

# 56. Codex 结果报告模板

每次 Codex Task 完成后建议报告：

```text
1. Files Changed

2. Implementation Summary

3. Build Result

4. CTest Result

5. Self-test Result

6. Manual Verification

7. Known Limitations

8. git diff Summary
```

不要自动 Commit。

---

# 57. Git 原则

重要功能修改完成后：

```text
git diff
```

必须 Review。

重点检查：

- 是否误改 Audio Engine。
- 是否增加重复代码。
- 是否破坏设置兼容性。
- 是否修改无关文件。
- 是否留下 Debug Code。
- 是否遗漏错误处理。

---

# 58. 文档更新原则

功能确认完成后，根据实际影响更新：

```text
README.md
使用说明.md
最终开发方案.md
ARCHITECTURE.md
DEVELOPMENT_PLAN.md
```

---

# 59. README.md 更新条件

如果发生：

- 用户可见功能变化。
- 构建方式变化。
- 运行方式变化。
- 新设置字段。
- 新版本发布。

更新：

```text
README.md
```

---

# 60. 使用说明.md 更新条件

如果普通用户操作方式变化，例如：

```text
Refresh 不再是必需步骤
```

```text
PID 不再作为主要选择信息
```

```text
窗口可以最大化
```

```text
新增 Diagnostics
```

应同步更新：

```text
使用说明.md
```

---

# 61. 最终开发方案.md 更新条件

如果发生：

- 开发阶段调整。
- 产品功能范围变化。
- 新的长期验收标准。
- UI 产品策略变化。
- 多目标架构正式启动。
- 虚拟音频阶段正式启动。

更新：

```text
最终开发方案.md
```

---

# 62. ARCHITECTURE.md 更新条件

只有当：

```text
Architecture Decision
```

真正变化时更新。

例如：

- 控制对象变化。
- Session Control 改为真正 PCM DSP。
- 单目标改为多目标。
- UI/Engine 进程模型变化。
- 配置架构变化。
- 虚拟音频设备成为正式路线。

普通：

```text
Button Position
```

或：

```text
Bug Fix
```

不应造成 ARCHITECTURE.md 频繁变化。

---

# 63. DEVELOPMENT_PLAN.md 更新方式

每完成一个主要任务，可以把状态标记为：

```text
Planned
In Progress
Completed
Deferred
```

例如：

```markdown
| Task | Status |
|---|---|
| UI-01 Resizable Window | Completed |
| UI-02 Minimum Size | Completed |
| UI-03 Responsive Layout | Completed |
| UI-04 Window Placement | Completed |
| UI-05 DPI Awareness | Completed |
| UI-06 Information Hierarchy | Completed |
| UI-07 Advanced Settings | Completed |
| UI-08 Diagnostics | Completed |
| UI-09 Target Display | Completed |
| UI-10 Auto Refresh | Completed |
| UI-11 Calibration UX | Completed |
| UI-12 Start / Stop UX | Completed |
| UI-13 Status Messaging | Completed |
| UI-14 Volume Limits | Completed |
| UI-15 Visualization Adaptation | Completed |
```

这样 `DEVELOPMENT_PLAN.md` 可以作为当前执行路线。

---

# 64. 推荐任务状态表

当前执行状态：

| Task | 内容 | 当前状态 |
|---|---|---|
| UI-01 | 主窗口可调整大小 | Completed |
| UI-02 | 最小窗口尺寸 | Completed |
| UI-03 | Responsive Layout | Completed |
| UI-04 | Window Placement 保存 | Completed |
| UI-05 | DPI Awareness | Completed |
| UI-06 | 主界面信息层级 | Completed |
| UI-07 | Advanced Settings | Completed |
| UI-08 | Diagnostics | Completed |
| UI-09 | 目标应用显示优化 | Completed |
| UI-10 | 自动更新目标列表 | Completed |
| UI-11 | 校准 UX | Completed |
| UI-12 | Start / Stop UX | Completed |
| UI-13 | 状态信息 | Completed |
| UI-14 | 音量边界提示 | Completed |
| UI-15 | 图形适配 | Completed |

UI-01 至 UI-15 已完成实现并完成本机 Debug/Release 回归；设备级 WASAPI 验证已通过。窗口几何已在 1920×1080/125% 与 1280×720/96% 环境回归；真实 150% DPI、多显示器拖动和截图人工视觉检查仍需可操作的原生桌面会话。

---

# 65. 0.4.x 主观 UX 验收

除了技术测试，还需要实际观察：

普通用户能否在打开程序后快速回答：

```text
现在控制的是哪个程序？
```

```text
均衡有没有启动？
```

```text
程序现在是在调大还是调小？
```

```text
为什么没有继续调大？
```

```text
我要停止应该点哪里？
```

如果用户必须阅读大量说明才能回答这些问题：

说明 UI 仍然需要优化。

---

# 66. 日常操作验收目标

已经完成设置的用户应该能够：

```text
Open
    ↓
Confirm Target
    ↓
Start
```

完成日常使用。

理想情况下：

```text
Open
    ↓
Start
```

即可。

---

# 67. 首次配置验收目标

第一次使用时：

```text
Open
    ↓
Select Target
    ↓
Play Meeting Audio
    ↓
Calibrate 3 Seconds
    ↓
Start
```

用户不应该必须理解：

- WASAPI。
- COM。
- Audio Session。
- Process Tree。
- LUFS 实现细节。

---

# 68. 当前阶段成功标准

当前 UI/UX 产品化阶段不是以：

```text
增加最多的新功能
```

作为成功标准。

而是：

```text
现有能力更容易被正常用户使用
```

具体表现为：

- 日常操作步骤减少。
- 界面可以正常缩放和最大化。
- 主要状态一眼可见。
- 高级参数不干扰普通使用。
- 技术信息仍可供排错。
- 用户知道程序为什么在改变音量。
- 用户知道什么时候程序已经达到控制边界。
- 用户可以随时停止和恢复。
- 原有音频行为保持稳定。

---

# 69. 进入多应用阶段的条件

只有当前单应用产品体验稳定以后，再正式评估多应用模式。

进入条件包括：

- 单目标自动均衡稳定。
- 用户能够轻松选择目标。
- Process Restart Tracking 稳定。
- Session Restore 稳定。
- UI/Engine 状态模型清晰。
- 真实 Zoom / Teams / Webex 测试具有明显用户价值。

然后再设计：

```text
Multi Target Controller
```

而不是直接在现有单目标 UI 上堆多个 ComboBox。

---

# 70. 进入虚拟音频阶段的条件

只有当真实使用证明：

```text
Session Volume Feedback
```

存在无法接受的根本限制时，再进入真正 PCM DSP 架构研究。

典型触发条件：

- 小声来源经常在 Session Volume 100% 时仍不足。
- 第一个突然大声瞬态无法接受。
- 用户明确需要真实 Compressor / Limiter。
- 需要数字增益。
- 需要更精确的多源控制。
- 当前 Session Volume API 无法满足产品目标。

此时才进入：

```text
Virtual Audio Endpoint / APO Research
```

---

# 71. 不提前开发虚拟音频驱动

虚拟音频阶段复杂度明显高于当前产品。

涉及：

- Windows Driver。
- 驱动签名。
- Secure Boot。
- 安装。
- 卸载。
- 默认播放设备。
- 音频路由。
- Crash Recovery。
- Windows Update。
- Zoom / Teams / Webex 兼容性。

因此当前不因为“未来可能需要”而提前增加驱动依赖。

---

# 72. 当前长期开发路径

当前建议路线：

```text
0.3.1
Audio Prototype Stable
        |
        v
0.4.0
Resizable / Responsive UI
        |
        v
0.4.1
Simplified Workflow
        |
        v
0.4.2
Tray / Background UX
        |
        v
Real Meeting Validation
        |
        v
Multi-target Evaluation
        |
        v
Evaluate Session-volume Limitations
        |
        v
Decide Whether Virtual Audio DSP Is Needed
```

---

# 73. 当前阶段验收与下一步

0.4.4 的矩形审计扩展至默认窄窗口 700/640/500 宽度及模拟 `WM_DPICHANGED` 后的 125%/150% DPI 布局；窄布局操作区下移，避免目标控制音量标签与按钮共用同一行。

0.4.3 修复了 120 DPI 几何验收发现的模式标签/指标下拉框及底部选择信息/诊断按钮边界相交。布局在放置相邻标签后按窗口实际像素矩形收缩标签宽度并保留间距；验收脚本把自身线程切换到 Per-Monitor DPI Awareness V2，确保与被测应用在相同屏幕坐标空间内比较。

0.4.0 的 UI-01 至 UI-15 和 0.4.1 操作简化任务已完成；0.4.2 托盘状态、用户级自动启动和登录后隐藏启动已实现；0.4.3 修正实际像素边界相交，0.4.4 修正窄布局目标标签与操作按钮同排相交。窗口位置/尺寸变化后重新约束到显示器工作区；空间不足时高级设置拒绝展开或自动收起。完整首次运行向导 Deferred。真实 150% DPI、多显示器拖动和截图人工视觉验收仍未完成，属于后续验收风险：

```text
GUI Visual Acceptance
窗口尺寸、最大化、诊断/高级组合、100% / 125% / 150% DPI
```

范围严格限制为：

```text
1. 后续可补做截图人工视觉检查、真实 150% DPI 和多显示器矩阵。本机 GUI 布局脚本已在当前 1920×1080/125% 与临时切换的 1280×720/96% 桌面环境运行；覆盖默认、高级/诊断组合、受限尺寸、最大化/还原、窄宽布局及工作区边界，所有可见子控件均未相交或越出客户区，窗口未越出工作区。真实 150% 显示缩放仍未做视觉验收。
2. 使用默认播放设备执行 `tools/validate_phase1.ps1`（本轮已通过；此前一次复测因默认端点暂不可用返回 HRESULT `0x80070490`，后续重试成功）。
3. 完成 Debug/Release 构建、CTest 和 CLI self-test（最近一次均通过）。
4. 检查文档、仓库和发布状态；项目已首次提交并发布到 `git@192.168.10.10:/srv/git/meeting-audio-normalizer.git` 的 `main` 分支。当前本地 `main` 与 `origin/main` 一致，发布包在远端可读；构建目录、日志和旧版包已由 `.gitignore` 排除。
```

本机 0.4.4 验证结果：Debug/Release 构建通过，两套 CTest 均 6/6，Release CLI `self-test` 通过。GUI 几何矩阵在统一 Per-Monitor DPI V2 坐标上下文下通过，覆盖默认窄宽度 700/640/500、高级、诊断、受限尺寸、最大化/还原，以及模拟 125%/150% `WM_DPICHANGED` 后的实际控件矩形；所有可见子控件无矩形相交或客户区越界，窗口留在工作区。合成 DPI 不等于真实 DPI 视觉验收。设备级 `tools/validate_phase1.ps1` 此前已通过：WASAPI 会话音量闭环及原音量（40%）恢复成功。当前桌面自动化接口不能提供原生截图，因此截图人工检查、真实 150% DPI 和多显示器拖动仍未完成。

2026-10-03 复核：本机 Debug/Release 构建均无待构建目标，两套 CTest 各 6/6 通过，Release CLI `self-test` 通过；`tools/validate_phase1.ps1` 再次通过，测试 tone session 从 40% 自动调整后恢复为 40%。GUI 布局矩阵在当前真实 125% DPI 桌面再次通过，包含默认、700/640/500 宽度、高级/诊断、受限尺寸、最大化/还原及合成 125%/150% DPI 切换，未发现可见控件矩形相交或越界。当前检测到单显示器（逻辑工作区 880×947）；原生窗口截图捕获连续两次返回 `FrameArrived timed out`，故本轮仍无法完成人工截图检查。真实 150% DPI 和多显示器拖动仍待具备相应显示器/会话后验收。

根据用户提供的两张 GUI 截图追加修复：第 3 条会话音量图原先只在均衡运行时读取运行快照，停止状态把已存在会话错误画成 0%/`--`；现在闲置时显示所选目标在 Windows 混音器中的实际会话音量（包括非活动但仍存在的会话）。高级设置紧凑布局的绘图区起点改为根据操作按钮底部计算，留出 12 px 间距；同时统一自绘区域上下边界为 DPI 缩放后的设备像素坐标，修正原先控件已缩放但图表 Y 原点未缩放导致的遮盖。最大化布局的指标卡改为响应式列数/宽度，三条图表随可用宽度扩展，并按剩余高度拉开纵向间距。改后 Release/Debug 构建、两套 CTest（各 6/6）、CLI `self-test` 和 GUI 几何矩阵通过；矩阵确认可见子控件之间无重叠或越界，但不覆盖父窗口自绘区域的像素级断言。新构建版原生截图捕获仍两次返回 `FrameArrived timed out`，故改后画面未完成人工目视复验；现有 `dist/` 0.4.4 发布包尚未包含本次未发布修改。

2026-10-03 补充验收：改后 GUI 几何矩阵再次通过，覆盖真实桌面 125% DPI 下的高级/诊断、多个窄窗口、最大化及还原；最大化客户区为 1920×1001，36 个可见控件矩形无相交/越界，恢复后同样通过。合成 125%/150% DPI 消息矩阵也通过。尝试在当前 125% 桌面用直接发送 `WM_DPICHANGED(96)` 代替真实 100% 显示缩放时，Windows 的 `GetDpiForWindow` 仍报告 120 DPI，且模拟状态出现虚拟化坐标假重叠；该注入不能作为 100% 验收证据，已撤销该无效用例。真实 100% 桌面设置下的验证仍待执行；原生视觉截图工具两次超时，本轮不能声称完成像素级目视确认。为用户测试已生成独立临时包 `dist/MeetingAudioNormalizer-0.4.4-ui-test-x64.zip`（GUI SHA-256 `84FF3B8B928F70EC3D210788BCD57F962D683C4AC1083351F86A57A951F072C8`；ZIP SHA-256 `94618DB9A97DD97C705ACD204E4B7FCD8C3016D0A8AE99078C4054A765E07516`）；原正式 0.4.4 包未覆盖，改动未提交/推送。

根据用户新提供的三张截图继续修正：紧凑图表此前把“当前/目标/调整”摘要画在图表标题同一纵向区域，并且仍画长说明句；现在紧凑分支只保留标题，摘要单独放到下一行，窄高度下只在留有空间时绘制刻度条。启动提示此前把完整 `使用说明.txt`（含版本说明和多段操作步骤）放进固定高度状态框，导致文本被裁切；现在状态框显示短版快速提示，完整说明仍保留在程序目录的 `使用说明.txt`。新版 Release/Debug 均已构建，两套 CTest 各 6/6、CLI `self-test` 和 GUI 几何矩阵通过。已生成第二个独立测试包 `dist/MeetingAudioNormalizer-0.4.4-ui-test-2-x64.zip`，GUI SHA-256 `2D99266ED5914E36229D3093666AC820C4B83BFABF6593EBA13E6AFA5E851351`，ZIP SHA-256 `FAAE3FC93D28B26C37023634337F1B9BAE14F8AC861E30074D6F90F8BE3D0253`；尚待用户对新构建实际画面目视确认，真实 100% DPI 仍未实测。前一个测试包和正式 0.4.4 发布包均保持不变。

针对用户反馈的“最大化/正常尺寸打开高级设置后只显示第一条指示条”继续修复：根因是紧凑图表分支在绘制第一条 RMS 条后立即返回，原有调整量及会话音量条只在完整图表分支内。现将紧凑分支也绘制三条独立轨道（RMS/LUFS 与目标、当前调整、目标会话音量），在可用图表高度内按行分配；会话百分比读取逻辑移到分支前，确保停止状态仍显示已存在会话的真实滑块值。Release/Debug 重建、两套 CTest 各 6/6、CLI 自检通过；125% 桌面高级设置、最大化/还原几何矩阵通过。生成第三版独立测试包 `dist/MeetingAudioNormalizer-0.4.4-ui-test-3-x64.zip`（GUI SHA-256 `48A672037679AAA0BC2A289548F41E00C41374A073B13C489E77FEA8C0F9A95B`；ZIP SHA-256 `17E30A3105AB89E586A45102B0A7CD92FACB2CCF2F35E7984FF1A21E70B07C19`）。自动几何检查不读取父窗口绘制像素，故三条指示条仍需用户实机目视确认；正式 0.4.4 包保持不变。

0.4.4 发布包已生成并验证；包内 GUI、解压目录 GUI 与 Release 构建产物 SHA-256 一致（GUI `B157F489C2587DB131A22C439D4DF00137D1D32149874CFBF57DA578270EA9F4`，当前 ZIP `BCE4D4F803CDE8119F5D13970AC5CAA8EBD05D8E399BB0A01EBC178CD7B43693`）。发布提交 `8cbdfeb` 已推送到 Git 服务器 `main`，后续发布说明校正同步到同一分支。真实 150% DPI、多显示器交互和主观截图检查仍为 0.4.x UI/UX 阶段的未完成验收风险；首次运行向导按既定决定继续 Deferred：

```text
GUI Visual Acceptance
```

避免一次修改过大。

---

# 74. 当前开发核心原则

整个 0.4.x 阶段遵循以下原则：

1. **先把窗口基础做好，再重新设计布局。**
2. **UI 改造期间尽量冻结音频核心。**
3. **一次 Codex Task 只解决一个主要问题。**
4. **普通用户界面优先展示状态和操作。**
5. **高级参数默认折叠。**
6. **技术诊断信息与正常操作分离。**
7. **PID 不再作为普通用户的核心概念。**
8. **校准是明确操作，不是每次 Start 自动执行。**
9. **目标应用可以自动发现，但自动均衡仍由用户明确启动。**
10. **达到音量边界时给出明确说明。**
11. **保持旧设置文件兼容。**
12. **窗口位置恢复必须考虑多显示器变化。**
13. **必须验证常见 DPI Scaling。**
14. **每个重大修改都 Build/Test。**
15. **每个重大修改都 Review Git Diff。**
16. **不因为 UI 改造引入重复 Audio Engine 实现。**
17. **实际 Repository 状态优先于文档中的示例目录。**
18. **开发目标是提高真实会议使用价值，而不是单纯增加功能数量。**

---

# 75. Definition of Done

0.4.x UI/UX 产品化阶段最终完成的判断标准是：

一个已经完成基本设置的普通用户能够：

```text
启动 Meeting Audio Normalizer
        |
        v
看到正确的目标应用
        |
        v
理解当前运行状态
        |
        v
点击一个主要按钮开始均衡
        |
        v
知道程序正在提高、降低还是保持音量
        |
        v
发现音量达到边界时知道原因
        |
        v
需要时展开高级设置
        |
        v
需要排错时展开 Diagnostics
        |
        v
点击停止并安全恢复原会话音量
```

整个过程中不要求用户理解：

```text
WASAPI
COM
Audio Session Internals
PID Lifetime
K-weighting Implementation
Feedback Controller Internals
```

这就是当前 Meeting Audio Normalizer 0.4.x 产品化阶段的主要开发目标。

---

# 76. 后续工作树修复：紧凑指示条与用户缩放（本地实现完成）

## 用户可见问题

- 高级设置下，正常尺寸和最大化窗口只显示第一条指示条。
- 最大化/还原与不同缩放组合下，控件会相互覆盖或挤出可视区域。
- 用户希望能自行调整界面比例，作为字体和控件大小的可控适配方式。

## 实现

- 紧凑可视化分支不再只画目标电平；改为三行独立的目标电平、当前调整、会话音量轨道，并把所选会话音量值提取到紧凑/完整分支共用。
- 高级设置新增 80%–150%、步进 10% 的缩放选项，控件/字体/自绘图形同步缩放。选择即时应用；点“保存设置”后写入设置文件。设置 schema 升至 8，旧文件默认 100%。
- 以显示器可用工作区和紧凑图形最低高度估算当前布局可承受的最大缩放比例；超过时回调到可用值，并同步下拉框。当前 1920×1080、125% DPI 工作区矩阵最大允许 110%；较宽窗口的计算会根据实际逻辑宽度采用对应阈值。
- 窗口标题与目标应用标签纳入 `LayoutControls()`，不再留在创建时的 DPI 坐标，避免 UI 缩放后与下方控件相交。
- 几何验收脚本覆盖 80%–150% 请求值与实际可用值，以及最大化/还原；最小窗口高度断言改为和当前窗口策略一致。

## 当前验证

- 2026-10-04 Release 与 Debug GUI/测试构建成功。
- Release 和 Debug CTest 均 6/6；Release CLI `self-test` 通过。
- 当前主机 125% DPI 下，默认、高级、诊断、80%–110% 实际缩放、受限窗口、最大化/还原、模拟 DPI 消息几何矩阵通过；请求 120%–150% 会受限回调，子控件无重叠/越界。
- 三条图形轨道的绘制逻辑已补齐，但本机 Computer Use 会话未枚举到可访问的原生窗口；几何脚本检查的是子控件矩形，不是父窗口自绘像素。因此三条轨道尚未完成截图像素级人工复核。

## 测试交付与验收边界

- 已生成独立测试包 `dist/MeetingAudioNormalizer-0.4.4-ui-test-4-x64.zip`；包内 GUI 与 Release 产物 SHA-256 均为 `548857B736DBA17AE2BC362F04729DC47C98D4E277E827BA40EAAB188D75B5E7`，ZIP SHA-256 为 `9C70D8C96209D10326C0C19D3A51767B64F7445E44626563AF506156F11150E2`。
- 几何矩阵证明可见子控件无相互重叠或越界；尚未用截图对自绘三条轨道作像素级人工确认，真实 100%/150% DPI 与多显示器也仍待实际桌面验收。
- 本里程碑不更新版本号或覆盖正式包；正式发布版本仍为 0.4.4。

---

# 77. 2026-10-04 全项目审计与开发交接

## 当前状态

- 正式版本基线仍为 0.4.4；本轮没有修改版本号，也没有覆盖 `dist/` 中的正式发布包。
- 本轮开始时主分支基点为 `e4e132f`；审计修复已提交为 `477d945` 并推送到 `origin/main`。用户确认缩放设置和三条紧凑指示轨道被删除属于误改；本轮已保留仓库中原有实现，并未回退这两项功能。
- 审查覆盖 GUI 布局与生命周期、音频分析/采集、反馈与均衡流程、进程树识别、会话音量读写/恢复、CLI、自检、设置/预设持久化、构建配置和验证脚本。未发现更多已复现的功能性故障。

## 本轮修复

1. 静音 WASAPI 缓冲区允许 `data == nullptr`。分析器此前仍会对空指针做帧偏移运算；现在静音帧不计算/解引用缓冲区地址，现有静音输入测试覆盖此路径。
2. 进程路径和模块路径的 32K 字符缓冲区从栈数组移至 `std::wstring` 堆存储，覆盖会话管理、进程跟踪、GUI 设置/快速指南路径和登录启动快捷方式。路径容量及失败回退行为保持不变，避免这些函数各自占用约 64 KB 栈空间。
3. `wWinMain` 参数补齐与 Windows SDK 一致的 SAL 注解，消除 MSVC 静态分析的签名注解不匹配提示。
4. `ARCHITECTURE.md` 产品基线元数据由过期的 0.3.1 校正为实际 0.4.4；架构边界和决策未改变。

## 验证证据

- Visual Studio 2026 / MSVC x64：Debug、Release、Release GUI 均成功构建；额外 `/analyze` 构建成功，修复上述栈使用提示及签名注解提示后无 MSVC 分析告警。
- Debug CTest 6/6、Release CTest 6/6 通过；Release CLI `self-test` 通过。
- `tools/validate_gui_layout.ps1` 通过。当前桌面实际 DPI 为 120（Windows 显示缩放 125%）；覆盖普通/高级/诊断、80%–150% 缩放请求（超过可用上限时正确限制至 110%）、受限尺寸、窄窗口、最大化/还原及模拟 125%/150% DPI 变化。最大化客户区 1920×1001；检查到的 38 个可见控件矩形均无相交或越界。
- `tools/validate_phase1.ps1 -ToneSeconds 8 -NormalizeSeconds 3` 通过。WASAPI 测试音会话从 40% 调整后恢复至 40%，清理测试音进程成功。
- `git diff --check` 通过。

## 交接边界与剩余风险

- 本轮布局矩阵断言的是 Win32 子控件矩形，不能验证父窗口自绘区域中的三条图形轨道像素是否正确显示。Computer Use 原生窗口截图连续超时，因此仍需人工目视确认高级设置下三条轨道。
- 尚未在真实 100%/150% 显示缩放和多显示器间拖动环境做视觉验收；模拟 DPI 消息不替代真实显示器测试。
- WASAPI 验证仅覆盖当前 Windows 默认播放端点和合成测试音；不等于真实会议软件、真实会议网络或不同声卡驱动的完整验收。
- 常见 5.1/7.1 LUFS 通道权重已在 #78 按 `WAVEFORMATEXTENSIBLE` 通道掩码实现并加入单元测试；真实多声道端点仍未有设备级验证。
- 代码和文档验证不代表正式安装包已重建；如要交付二进制，应由 Release 构建重新生成单独测试包并核对哈希，正式 0.4.4 包保持原样。

## 下一轮建议顺序

1. 在用户实际桌面目视检查普通/最大化窗口的高级设置三条轨道及会话音量条；保存截图作为 UI 验收证据。
2. 有条件时再测真实 100%、150% DPI 和至少一次跨显示器移动/最大化/还原；若无对应显示器环境，记录为未覆盖而不要用模拟结果替代。
3. 如有可用的多声道播放端点，补做真实 5.1/7.1 捕获验证；不应以软件生成的声道样本测试替代设备级验证。
4. 以上验收之外没有已知阻塞当前 C++ 单元测试、CLI 自检或 WASAPI 会话恢复的缺陷；不要仅为完成审计而扩展首次运行向导或改写音频架构。

## 可复用验证命令

在带有 MSVC x64 工具链的 Visual Studio Developer PowerShell 中，从仓库根目录运行：

```powershell
cmake -S . -B build-vs -G "Visual Studio 18 2026" -A x64 -DBUILD_TESTING=ON
cmake --build build-vs --config Debug --parallel
ctest --test-dir build-vs -C Debug --output-on-failure

cmake --build build-vs --config Release --parallel
ctest --test-dir build-vs -C Release --output-on-failure
.\tools\validate_gui_layout.ps1 -GuiPath .\build-vs\Release\meeting_normalizer_gui.exe
powershell -ExecutionPolicy Bypass -File .\tools\validate_phase1.ps1 `
  -NormalizerPath .\build-vs\Release\meeting_normalizer.exe `
  -ToneSourcePath .\build-vs\Release\meeting_tone_source.exe `
  -ToneSeconds 8 -NormalizeSeconds 3
```

---

# 78. 2026-10-04 LUFS 多声道映射与干净构建复核

## 完成本轮开发

- 修复 LUFS 分析器把固定索引 3/4 一律加权的缺陷。现在依据 `WAVEFORMATEXTENSIBLE.dwChannelMask` 按扬声器位从低到高对应流中的声道顺序；LFE 不计入响度，5.1-back 的后置环绕与 5.1-side 的侧置环绕按标准环绕权重处理；Windows 7.1 布局中后置声道保持单位权重、侧置环绕加权。缺少扩展格式/掩码时退回单位权重，不猜测声道角色。
- 新增 5.1-back、5.1-side、7.1 和无掩码的确定性测试，覆盖 LFE 排除、环绕权重及左右映射。Release 测试在包含 `<cassert>` 前显式取消 `NDEBUG`，确保优化构建不会因断言被编译掉而产生“假通过”；同时修复进程树测试的有符号/无符号比较警告。
- 检出本机 Ninja 依赖跟踪故障：CMake 4.3 生成的 `CMakeFiles/rules.ninja` 中 `msvc_deps_prefix` 在中文环境成为乱码，而 MSVC 实际输出为“注意: 包含文件:”；`ninja -t deps` 对 `main.cpp.obj` 确认 `#deps 0`。因此头文件变更可能留下旧对象，并曾在新旧分析器对象混用时导致 CLI 访问冲突。`VSLANG=1033` 未修复生成前缀；本项目改为使用 Visual Studio/MSBuild 生成器完成验证，并更新本文件、`AGENTS.md` 和 README 构建命令。旧 Ninja 目录不应再用于本轮的验证结论。

## 验证结果

- Visual Studio 2026 / MSVC x64 新目录 Debug、Release 均完整构建；两套 CTest 各 6/6 通过。新增通道测试在 Debug 和 Release 都执行通过。
- `/analyze` Debug 全项目构建通过，未报告静态分析告警。
- Release CLI 对当前默认 WASAPI 端点完成合成音频会话均衡；确认“Original session volume restored”，会话音量恢复至 40%。`tools/validate_phase1.ps1` 已增加可选 EXE 路径参数，能直接验证 Visual Studio 配置目录，不会误调用旧 `build/` 产物。
- Release GUI 几何脚本覆盖高级设置/诊断、80%–150%缩放请求、紧凑/受限窗口、最大化/还原和模拟 DPI；38 个可见子控件矩形无重叠/越界，最大化客户区 1920×1001。
- `git diff --check` 通过。正式版本号与 `dist/` 发布包未改动。

## 尚未完成的验收

- 原生桌面截图捕获本轮仍超时，无法目视确认自绘的三条图形轨道在真实应用窗口中的像素呈现；需用户检查新 Release GUI：`build-vs-release/Release/meeting_normalizer_gui.exe`。
- 真实 100%/150% DPI、多显示器拖动和真实多声道端点尚未验证。模拟 DPI 与合成声道测试不等同于这些设备级场景。
- Ninja 旧构建目录和其中的二进制/CTest 结果不作为可靠验证产物。可复用 VS 生成器命令已同步至 `AGENTS.md` 与 README。

## 交接优先级

1. 用上述 Release GUI 检查普通/最大化下高级设置的三条轨道及会话音量条；反馈仍有误时附新截图及分辨率/缩放比例。
2. 有相应显示器/端点时补验真实 100%、150%、多显示器及 5.1/7.1；没有硬件时明确保留为未覆盖项。
3. 不改变架构边界或正式 0.4.4 包；只有在需要正式交付时另行更新版本号、生成包并核验哈希。

---

# 79. 2026-10-04 最大化指标卡空间利用调整

- 最大化绘图区的 6 张指标卡原先每张宽度上限为 220 个逻辑像素；在 1920×1080、100% 缩放下会留下不必要的水平空白。上限提高至 320，卡片仍由网格按实际绘图区宽度计算，不改变控件布局或用户设置。
- 1920 逻辑像素宽时每卡约 304 px，卡片总宽约 1884 px；1536 逻辑像素宽（1920 屏幕的 125% 缩放）时每卡约 240 px，网格仍贴合可用宽度。
- 新的隔离 Release 构建目录 `build-vs-release-layout` 已完整构建；Release CTest 6/6 通过，CLI `self-test` 通过。
- 当前旧版 Release GUI 窗口仍开着，布局验证脚本会拒绝同名进程以免错误附着；未关闭该窗口，因此本轮没有对新卡片宽度重跑几何脚本。原生截图通道仍返回 `FrameArrived timed out: timed out waiting on channel`。新版本 GUI 位于 `build-vs-release-layout/Release/meeting_normalizer_gui.exe`，待窗口退出后再运行几何矩阵并做目视复核。

---

# 80. 2026-10-04 紧凑绘图区裁剪与轨道边界复核

## 修复

- 自绘 HDC 的映射设置顺序调整为先设置映射模式/比例，再设置视口原点；避免映射模式变更影响绘图区原点定位。
- 对父窗口绘制增加绘图区裁剪区域，指标卡、文本和轨道均不能画到面板外，避免图形覆盖相邻控件。
- 紧凑绘图区高度不足 110 逻辑像素时隐藏标题并压缩首行留白；轨道高度最低降到 1 像素，并按行单元裁剪，避免最低高度情况下条带行相互覆盖或越出面板。
- 每次 `LayoutControls()` 结束时显式使自绘图表区域失效，确保最大化/还原、DPI 与缩放后的新布局及时重画。

## 验证

- `build-vs-release-layout` Release 与 Debug 全量构建成功；两种配置 CTest 均 6/6 通过。
- Release CLI `self-test` 通过。
- 对紧凑轨道行/条带几何进行 3–2000 逻辑像素高度穷举，1998 个高度均产生三条互不重叠且位于各自行单元内的轨道；绘图区外溢由 GDI 裁剪限制。
- 代码级布局矩阵与截图验收尚未重跑：本机 PID 16700 的窗口仍由旧文件 `build-vs-release/Release/meeting_normalizer_gui.exe` 运行；新版与旧版共用 `Local\MeetingAudioNormalizer.SingleInstance`，启动新版只会唤前旧窗口。该进程保持未终止，避免在未知均衡状态时强制退出而漏掉会话音量恢复。
- 2026-10-04 再次枚举到唯一的旧版 GUI 窗口，但两次 `get_window_state` 分别返回 `FrameArrived timed out: timed out waiting on channel` 与 `window capture timed out: timed out waiting on channel`。按 Computer Use 恢复规则停止本轮 UI 操作；未点击任何控件，也未假设均衡状态。

## 下一步与验收边界

1. 先在旧 GUI 中停止均衡并通过托盘“退出”正常关闭，再启动本节新版 `build-vs-release-layout/Release/meeting_normalizer_gui.exe`；否则单实例机制展示的仍是旧二进制。
2. 旧进程结束后重跑 `tools/validate_gui_layout.ps1 -GuiPath .\build-vs-release-layout\Release\meeting_normalizer_gui.exe`，再人工检查普通窗口/最大化/高级设置下三条轨道及会话音量条。
3. 本节修复已通过构建、单元测试和轨道几何穷举，但不能替代 Win32 子控件矩阵及真实像素截图验收；正式 0.4.4 包未更新。

---

# 81. 2026-10-04 Chrome 声音未进入进程环回：诊断中

用户提供的运行中截图显示 Chrome 会话 PID 24348、会话音量 100%，但实时 RMS -96 dBFS、Momentary/Short-term 约 -90.6 LUFS、校正量 0 dB，状态“静音，保持当前音量”；用户确认当时确有来自所选程序的声音。不能把“会话 active”当作有声证据。Chrome 主进程 PID 22484 及其音频服务子进程 PID 24348 的 `monitor-process` 读取均接近静音，单纯改成捕获主进程树没有证据能修复。

本机复核发现只有一个活动播放端点，Chrome 会话在复核时已变为 inactive，因此未能同步测到用户报告的持续播放时段。新增 CLI `sessions-all`，列出所有活动播放端点及会话 PID、状态和瞬时峰值；GUI 下拉标签改为“活动/非活动会话”，不再误称“有活动声音”。进程环回按微软 API 定义不绑定物理端点，因此不能未经测量就把此问题归咎于默认端点角色。

`tools/validate_phase1.ps1` 的通过条件从“仅报告恢复原音量”加强为：40% 起点的合成音频在均衡期间至少出现一次 active 且会话音量高于 42%，最后恢复到 40%。本机新构建的 CLI、GUI 及测试目标构建成功，Release CTest 6/6；设备脚本实测音量升至约 94.9%，然后恢复 40%。这证明合成音频的核心控制路径可用，但不证明 Chrome 的真实场景已修复。浏览器自动测试音页面被浏览器安全策略拒绝；原生窗口截图连续超时，旧 GUI 进程仍在运行，未操作其停止按钮，也未用新 GUI 取代旧窗口。正式 0.4.4 包仍未覆盖。

下一步必须在 Chrome 持续播放时同步运行 `meeting_normalizer.exe sessions-all`、`monitor-process <所选会话PID> 5` 和 `monitor-process <Chrome主进程PID> 5`。若 Chrome 会话峰值为 0 但另一 PID 峰值非零，修正目标选择；若 Chrome 峰值非零而进程环回仍静音，查进程环回与会话 PID 关联；若所有峰值均为 0，先确认音频实际输出路径。修复后还要用真实目标证明 RMS 不再卡在 -96、第二条调整轨道发生变化，并验证停止后恢复原音量，才能宣布此问题解决或生成正式发布包。

## 用户持续播放后的复核与修复

- 用户在 Chrome 播放期间通知后，`sessions-all` 两次测到 Chrome 音频服务 PID 24348 的会话峰值分别为 0.2052、0.1312；`monitor-process 24348 5` 和 Chrome 主进程 PID 22484 均出现 -25 至 -46 dBFS 的真实音频包。此前 CLI 静音采样与本次有声采样不在同一时段，不能反推用户截图时没有播放；但可以排除 Chrome 在本机始终无法被进程环回捕获的假设。
- 发现可独立复现的饱和积分问题：会话音量 100% 且声音低于目标时，控制器仍累积最多 +30 dB 的不可执行修正；声音突然高于目标后，可能长期保持 100%，迟迟不降低。现将正向修正限制为当前基线到 100% 实际可用的 dB 空间。100% 时不会虚构增益，随后高音量可立即触发负向修正。增加 100% 与 50% 基线回归测试，并调整引擎/自检预期。
- 新版 `build-vs-release-layout` Release 和 Debug 均完整构建，各 CTest 6/6；加强后的 WASAPI 脚本再次测得合成音量 40%→94.9%→40%。用户重启新版 GUI 后确认在 Chrome 上看到了 RMS 和调整量变化。随后提供的截图则是另一个目标 qemu-system-x86_64 PID 23816：三条轨道可见，状态“自动均衡中：正在提高音量”。这些是用户反馈与截图证据，不应混同为本机自动验收了 Chrome GUI 的停止恢复流程。
- 一次独立 CLI 对 Chrome 的 `normalize-process` 测试观察到会话音量在 4.8%–12% 之间被外部控制频繁改动、连续 `external-volume-change`；与此同时用户正在切换/运行 GUI，因此这次 CLI 结果受并行控制干扰，不能作为独立均衡通过证据。两个控制器不可同时作用于同一 Chrome 会话。稍后确认 Chrome 会话已恢复到 100%，GUI 进程已退出。
- 用户的紧凑窗口截图还显示三个轨道只有左侧名称、缺少数值。紧凑绘制现在在轨道上方有足够行高时分别显示“当前/目标 dBFS 或 LUFS”“相对开始 ±dB”“当前会话 %”；数值区域与轨道分开，不增加新控件。第二条负值表示相对开始时仍降低，即使状态显示此刻正在回升也不矛盾。最新版 Release CTest 6/6 通过；原生截图通道仍超时，紧凑数值的真实像素验收待用户运行最新编译文件后复核。正式发布包仍未覆盖。

---

# 82. 2026-10-05 窗口还原残影与 1280×720 布局适配

## 修复

- 修复默认窗口→最大化→还原后右侧残留彩色块：`LayoutControls()` 之前只使新图表矩形失效，现改为擦除并重绘旧、新图表矩形的并集，同时请求受影响子控件重绘。这样窗口缩小时，旧图表范围中的父窗口自绘像素也会清除。
- 高级设置的 UI 缩放上限改为使用紧凑布局、当前诊断可见状态和快速指南实际需要的客户区高度，不再按完整非紧凑说明区的高度提前压低比例。窗口仍受显示器工作区限制；可用空间不足时沿用自动收起高级设置的保护路径。
- 按 1280×720 及以上的可用显示区域设计约束；保留现有工作区边界、紧凑布局和三条轨道行为，不改变音频控制逻辑。

## 验证与交接边界

- `build-vs-release-layout` Release、Debug 均完整构建；Release/Debug CTest 各 6/6 通过；Release CLI `self-test` 通过。
- Release GUI 几何矩阵覆盖默认/高级/诊断、80%–150% UI 缩放请求、窄尺寸、紧凑高度、最大化/还原及模拟 DPI；38 个高级+诊断可见子控件无矩形重叠或客户区越界，窗口未越出工作区。验证运行在本机 1920×1080、125% DPI；没有实际切换到 1280×720 显示模式，因此低分辨率结论目前来自工作区限制逻辑与受限窗口矩阵，并非真实 1280×720 桌面目视验收。
- 当前编译文件：`build-vs-release-layout/Release/meeting_normalizer_gui.exe`，SHA-256：`F301F6E1989DB70FF469B10F7E7EA45C4C98DE0FA4F0712A82F99A0871F54C69`。可先测试默认→最大化→还原并检查右侧；本轮未更新正式发布包。
- 几何脚本检查子控件矩形，不采样自绘像素；右侧残影修复通过重绘机制与最大化/还原流程间接验证，仍建议用户在 1280×720、100%/125% 环境目视确认。真实多显示器 DPI 切换仍未覆盖。

---

# 83. 2026-10-05 修复 Momentary LUFS 校准固定为 -60

## 根因与修复

- 3 秒探测把静音数据计算出的有效 `-96 LUFS` 也计入平均；由于目标滑块下限是 `-60 LUFS`，没有有效声音时仍会显示“检测完成”并把目标强制写成 `-60.0`。
- `AudioStats` 增加明确的“有帧、非静音、Momentary LUFS 有效”样本判定。探测只累计符合条件的 LUFS 数据；没有可用 LUFS 样本时结果保持无效，因此不会触发自动写入，状态提示用户连续播放声音后重试。RMS 探测及手动目标调节路径不变。
- `level_analyzer_tests` 新增静音有效窗口不能作为 LUFS 校准样本的回归测试。

## 验证与交接

- `build-vs-release-layout` Release、Debug 全量构建成功，CTest 各 6/6 通过。
- 本机进程环回测试音实测 RMS 约 `-27.4 dBFS`、Momentary LUFS `-25.02`，验证 LUFS 分析能读到有效非静音音频。
- `tools/validate_phase1.ps1` 通过：RMS 控制仍将测试会话从 40% 提升并在结束后恢复至 40%。
- Release GUI 测试文件：`build-vs-release-layout/Release/meeting_normalizer_gui.exe`，SHA-256：`4FACAAE886B24A846844DCE450F6E726D537619BE324632656FAE037D42D31D1`。尚未自动化真实 GUI 按钮的 3 秒完整交互；用户可用此版本确认播放期间自动目标设为实际 LUFS，而静音检测不再误设为 -60。正式发布包未更新。
