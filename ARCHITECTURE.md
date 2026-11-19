# Meeting Audio Normalizer Architecture

## 1. 文档信息

| 项目 | 内容 |
|---|---|
| 项目名称 | Meeting Audio Normalizer |
| 中文名称 | 视频会议音量均衡辅助应用 |
| 当前产品基线 | 0.4.4 |
| 当前架构阶段 | 0.4.x UI/UX 产品化 |
| 目标平台 | Windows 10 22H2、Windows 11 x64 |
| 核心语言 | C++20 |
| UI 技术 | 原生 Win32 |
| 构建系统 | CMake |

本文档记录 Meeting Audio Normalizer 已经形成结论的架构决策。

本文档描述长期架构原则和已经确定的产品边界，不作为开发日志使用。

尚未经过实现和验证的具体参数、视觉样式、像素尺寸和实验性功能，不应视为固定架构。

---

# 2. 产品目标

Meeting Audio Normalizer 是一个 Windows 桌面辅助程序，用于降低视频会议和相关媒体播放过程中用户感受到的音量差异。

典型目标应用包括：

- Zoom
- Microsoft Teams
- Webex
- 浏览器中的会议应用
- 浏览器中的共享视频
- 其他需要进行播放音量稳定的应用

主要解决的问题包括：

- 不同参会者麦克风和设备导致讲话音量差异。
- 不同发言人之间音量突然变化。
- 会议语音与共享视频之间响度差异明显。
- 用户需要频繁手动调节 Windows 应用音量。
- 某些持续偏大或偏小的声音影响会议体验。

产品目标不是使所有声音的瞬时振幅完全一致，而是：

**降低不同声音来源切换时用户感受到的响度差异，同时尽量保持自然动态。**

---

# 3. 当前产品边界

当前版本处理的是：

```text
用户听到的播放音频
```

不处理：

```text
用户麦克风输入
```

当前程序：

- 不改变麦克风输入链。
- 不替代 Zoom、Teams、Webex 自带的麦克风 AGC。
- 不进行说话人识别。
- 不识别人名。
- 不进行会议转写。
- 不进行降噪。
- 不进行回声消除。
- 不进行变声。
- 不上传原始音频。
- 不保存会议 PCM。
- 不要求用户账号。

所有音频分析和控制默认在本机完成。

---

# 4. 当前音频架构

当前产品已经建立以下音频处理和控制结构：

```text
目标应用
   |
   v
目标进程 / 进程树
   |
   v
Process-level WASAPI Loopback
   |
   v
PCM Capture
   |
   +-----------------------------+
   |                             |
   v                             v
RMS / Peak                 BS.1770 风格
                           K-weighting
                                 |
                     +-----------+-----------+
                     |                       |
                     v                       v
              Momentary LUFS          Short-term LUFS
                  ~400 ms                  ~3 s
                     |
                     v
              Selected Metric
                     |
                     v
              Feedback Controller
                     |
        +------------+-------------+
        |            |             |
        v            v             v
   Dead Zone    Silence Gate    Slew Limit
                     |
                     v
              Correction dB
                     |
                     v
          Windows Audio Session
                     |
                     v
           ISimpleAudioVolume
                     |
                     v
              Physical Output
```

当前控制指标包括：

- RMS dBFS
- Momentary LUFS

当前始终计算并可显示：

- RMS
- Peak
- Momentary LUFS
- Short-term LUFS

Short-term LUFS 当前只用于观察，不参与实时闭环控制。

---

# 5. 当前控制方式

Meeting Audio Normalizer 当前不是一个真正插入 Windows 音频播放链中的 DSP。

程序采用：

```text
测量输出
    ↓
判断当前电平
    ↓
计算需要的音量修正
    ↓
修改 Windows 应用会话音量
```

即：

```text
Loopback Measurement
        ↓
Feedback Control
        ↓
ISimpleAudioVolume
```

程序不能通过当前架构：

```text
Capture PCM
    ↓
修改 PCM
    ↓
重新插回原播放链
```

因此当前版本本质上属于：

**应用音频会话音量反馈控制系统。**

---

# 6. Loopback 的架构边界

WASAPI Loopback 是已经送往 Windows Audio Engine 的音频流旁路副本。

因此：

```text
Application
    |
    v
Windows Audio Engine
    |
    +------> Physical Output
    |
    +------> Loopback Capture
```

Loopback Capture 用于：

- 测量
- 分析
- 判断
- 控制反馈

但不能直接：

- 替换原始播放流
- 修改已经捕获的 PCM 后重新插回原播放路径
- 实现真正的 PCM Compressor
- 实现真正的 PCM Limiter

这些能力属于未来独立的音频处理架构阶段。

---

# 7. 当前捕获策略

目标应用音频捕获优先使用：

```text
Process-level Loopback
```

优点：

- 减少其他应用音频对测量的影响。
- 可以更可靠地对应目标应用。
- 避免系统所有声音共同影响控制器。

系统级 WASAPI Loopback 只适合作为：

- 兼容性模式
- 调试方式
- 监测方式

不应默认通过系统混合音频控制单个应用。

---

# 8. 目标应用模型

当前 GUI 一次控制：

```text
一个目标程序
+
它所对应的进程树
```

程序记录：

- 可执行文件完整路径
- PID
- 进程创建时间
- 子进程关系
- 音频会话集合

PID 不是长期身份。

原因：

```text
应用退出
    ↓
重新启动
    ↓
PID 变化
```

因此目标程序的长期身份优先使用：

```text
Executable Path
+
Process Creation Time
+
Process Relationship
```

而不是单纯进程名或 PID。

---

# 9. 进程重启处理

开始均衡后，程序记录：

- 所选进程完整路径
- PID
- 创建时间
- 启动时已经存在的相关实例

如果目标实例退出：

```text
Target Process Exit
        |
        v
Pause Control
        |
        v
Wait for New Instance
        |
        v
Find Same Executable Path
        |
        v
Prefer Active Audio Instance
        |
        v
Resume
```

Windows 后续即使重复使用相同 PID，也必须通过进程创建时间判断是否属于新的进程实例。

---

# 10. Audio Session 控制原则

正常自动均衡默认控制：

```text
目标应用 Windows Audio Session Volume
```

通过：

```text
ISimpleAudioVolume
```

实现。

系统主音量：

```text
IAudioEndpointVolume
```

不作为自动均衡默认控制对象。

原因：

系统音量会影响：

- 会议软件
- 浏览器
- 音乐播放器
- 系统通知
- 其他程序

因此系统音量适合作为用户整体听音控制，而不是单个应用的自动均衡控制量。

---

# 11. 用户音量基线

开始自动均衡时，需要保存用户当前会话音量作为基线。

逻辑：

```text
baselineSessionVolume
        |
        v
baselineSessionDb
        |
        +
currentCorrectionDb
        |
        v
desiredSessionDb
        |
        v
desiredSessionScalar
```

即：

```text
desiredSessionDb =
baselineSessionDb + currentCorrectionDb
```

自动均衡不能直接把用户设置覆盖成某个固定百分比。

---

# 12. 当前反馈控制模型

核心误差：

```text
errorDb = targetDb - measuredDb
```

基本控制逻辑：

```text
if silence:
    hold

else if abs(errorDb) <= deadZone:
    hold

else:
    update correction
    apply slew limit
    clamp correction
    update session volume
```

设计原则：

- 有效声音偏大时降低会话音量。
- 有效声音偏小时提高会话音量。
- 接近目标时保持。
- 静音时保持。
- 调整必须受速度限制。
- 累计修正必须受上下限约束。
- 正向修正还必须受当前会话音量到 100% 的实际增益空间约束；达到上限时不累积不可执行的增益，以便后续突然变大时及时降低音量。

---

# 13. 调整方向原则

Meeting Audio Normalizer 不应该瞬间进行大幅度音量跳变。

控制必须平滑。

原则上：

```text
声音明显过大
    ↓
允许较快降低音量

声音偏小
    ↓
逐渐提高音量
```

目标是避免：

- 音量突然跳变
- pumping
- 高频来回振荡
- 用户明显感觉软件不断拖动音量

---

# 14. 静音保护

当前版本已经实现静音门限。

默认：

```text
silence_gate_dbfs = -72 dBFS
```

当 RMS：

```text
<= silence_gate_dbfs
```

进入静音保持状态。

此时：

```text
Session Volume
    HOLD

Correction
    HOLD
```

不继续根据低电平背景噪声提高音量。

声音重新超过门限后：

```text
Resume Feedback Control
```

这是当前音频架构必须长期保持的安全机制。

---

# 15. 外部音量变化处理

程序必须区分：

```text
程序自己修改会话音量
```

和：

```text
用户 / 其他程序修改会话音量
```

本程序写入会话音量时使用自己的事件上下文 GUID。

如果检测到外部变化：

```text
External Volume Change
        |
        v
Temporarily Pause Automatic Control
        |
        v
Read New Session Volume
        |
        v
Use It As New User Baseline
        |
        v
Reset Correction
        |
        v
Resume
```

自动均衡不能与用户手动操作持续争夺音量控制权。

---

# 16. 停止与恢复

开始均衡时保存原始会话音量。

停止自动均衡时：

```text
Stop Capture / Control
        |
        v
Attempt Session Volume Restore
```

以下情况都应该尝试恢复：

- 用户点击停止。
- 用户退出程序。
- 正常关闭均衡流程。

如果原音频会话已经不存在，则允许恢复失败。

恢复失败不能导致程序无限重试写音量。

---

# 17. RMS

RMS 计算：

```text
RMS =
sqrt(sum(sample²) / sample_count)
```

转换为：

```text
RMS_dBFS =
20 * log10(max(RMS, epsilon))
```

RMS：

- 响应较快。
- 适合当前快速闭环。
- 对频率的听觉权重不敏感。
- 不应与 LUFS 混淆。

当前 GUI 可以选择：

```text
RMS dBFS
```

作为自动控制指标。

---

# 18. LUFS

当前实现已经包含 BS.1770 风格的 K 加权响度分析。

主要指标：

```text
Momentary LUFS
≈ 400 ms
```

和：

```text
Short-term LUFS
≈ 3 s
```

Momentary LUFS 可以作为闭环控制指标。

Short-term LUFS 当前只用于观察。

当前不使用 Integrated LUFS 作为实时控制主指标。

### 多声道映射与权重

当输入为 `WAVEFORMATEXTENSIBLE` 且带有有效扬声器掩码时，按 `dwChannelMask` 中置位顺序映射样本流声道；`SPEAKER_LOW_FREQUENCY` 不参与响度能量累积，surround 声道权重按 BS.1770 使用 1.41。Windows 7.1 布局的后置声道保持单位权重，侧置 surround 使用 1.41；未提供掩码或非扩展格式时使用单位权重，避免仅凭索引猜测扬声器角色。通道掩码位序遵循 [Microsoft WAVEFORMATEXTENSIBLE 文档](https://learn.microsoft.com/en-us/windows-hardware/drivers/ddi/ksmedia/ns-ksmedia-waveformatextensible)，响度权重依据 [ITU-R BS.1770-5](https://www.itu.int/dms_pubrec/itu-r/rec/bs/R-REC-BS.1770-5-202311-I%21%21PDF-E.pdf) 与 [ITU-R BS.2217-2 的多声道映射表](https://www.itu.int/dms_pub/itu-r/opb/rep/R-REP-BS.2217-2-2016-PDF-E.pdf)。

原因：

Integrated LUFS 包含较长历史，不适合快速响应会议中：

- 发言人切换
- 视频开始
- 视频结束
- 突然的大声内容

---

# 19. RMS 与 Momentary LUFS 的定位

当前两种控制方式均保留。

## RMS dBFS

定位：

```text
Fast Response
```

优点：

- 响应较快。
- 实现稳定。
- 对突然变化更敏感。

缺点：

- 与主观响度并不完全一致。

## Momentary LUFS

定位：

```text
Perceived Loudness
```

优点：

- 使用 K 加权。
- 更接近人的平均响度感觉。
- 更适合比较语音和媒体内容。

缺点：

- 至少需要约 400 ms 窗口。
- 对突然变化响应慢于 RMS。

因此当前产品继续保留：

```text
RMS dBFS（快速）
Momentary LUFS（听感）
```

两种模式。

“检测 3 秒并设置目标”在 Momentary LUFS 模式下，只能把含实际非静音音频且 LUFS 窗口有效的样本纳入 3 秒平均。分析器对静音窗口返回的有效 `-96 LUFS` 不能视为音量测量；检测期间没有可用音频时，不修改目标滑块，并提示用户重试。

---

# 20. 当前 UI/UX 开发阶段

从 0.4.x 开始，开发重点从：

```text
底层功能可行性
```

转为：

```text
产品化 UI / UX
```

当前音频核心已经具备继续进行用户体验验证所需的主要能力。

因此 0.4.x 的原则是：

**冻结现有音频控制架构，优先改善界面、操作流程和状态反馈。**

除非发现明确缺陷，否则 UI/UX 开发期间不同时重构核心音频控制算法。

---

# 21. 0.4.x 架构边界

以下子系统在 0.4.x UI/UX 开发期间原则上保持现有行为：

- WASAPI 捕获
- Process-level Loopback
- RMS 计算
- Peak 计算
- K-weighted loudness
- Momentary LUFS
- Short-term LUFS
- Silence Gate
- Feedback Controller
- Session Volume 控制
- 外部音量操作检测
- Session Volume 恢复
- 目标进程重启跟踪

UI 必须调用已有引擎能力。

不得因为重新设计界面而建立第二套重复的音频控制实现。

---

# 22. 0.4.x 非目标

0.4.x 暂不实现：

- 虚拟音频设备
- APO
- PCM 回写
- Digital Gain
- Compressor
- Limiter
- Speaker Identification
- Transcription
- AI VAD
- 多程序同时独立均衡
- 大规模 DSP 架构重构

这些功能需要独立的架构设计和开发阶段。

---

# 23. UI 架构原则

主界面应该围绕：

```text
用户需要做什么
```

而不是：

```text
程序内部如何实现
```

默认界面必须让用户快速知道：

1. 当前控制哪个应用。
2. 自动均衡是否正在运行。
3. 当前声音比目标大还是小。
4. 程序目前正在提高、降低还是保持音量。
5. 当前是否存在无法继续调整的限制。

正常用户不需要理解：

- WASAPI
- COM
- PID
- Audio Session ID
- K-weighting 实现细节
- 内部控制器状态结构

这些信息可以保留在诊断界面。

---

# 24. UI 信息层级

UI 分成三层：

```text
Primary UI
    |
    +-- 日常操作和主要状态

Advanced Settings
    |
    +-- 均衡参数

Diagnostics
    |
    +-- 开发和故障排查信息
```

---

# 25. Primary UI

默认界面只显示日常会议真正需要的信息。

主要信息：

- 当前状态
- 目标应用
- 当前控制值
- 目标控制音量
- 当前调整
- 当前会话音量
- 重要警告

主要操作：

- 选择目标应用
- 校准
- 开始均衡
- 停止并恢复

正常用户不应该为了开始会议而进入高级设置。

---

# 26. 主窗口逻辑布局

建议的逻辑结构：

```text
+------------------------------------------------------+
| Meeting Audio Normalizer                             |
+------------------------------------------------------+
| 状态                                                 |
| ● 正在均衡 Zoom                                      |
+------------------------------------------------------+
| 目标应用                                             |
| [ Zoom                                           v ] |
|                                           [刷新]     |
+------------------------------------------------------+
| 均衡效果                                             |
|                                                      |
| 当前控制值                     目标                  |
|    -21.4 dBFS                 -20.0 dBFS             |
|                                                      |
| RMS        Momentary LUFS        Short-term LUFS      |
|                                                      |
| 当前调整                       当前会话音量           |
|   +2.4 dB                           46%               |
|                                                      |
| 实时均衡可视化区域                                   |
+------------------------------------------------------+
| [ 检测3秒并设置目标 / 校准3秒 ]                     |
|                                                      |
| [ 开始均衡 ]                                         |
+------------------------------------------------------+
| > 高级设置                                           |
| > 诊断信息                                           |
+------------------------------------------------------+
| 简短状态 / 操作提示                                  |
+------------------------------------------------------+
```

具体：

- 字体
- 颜色
- 控件高度
- 精确间距
- 像素位置

不属于本架构文档锁定内容。

这些应根据实际 Win32 GUI 进行视觉验证。

---

# 27. 主窗口必须可调整大小

当前固定窗口设计需要取消。

主窗口必须成为正常的 Windows 可调整窗口。

必须支持：

- 拖动窗口边框调整大小
- 最大化
- 还原
- 最小化
- 当前已有的关闭到系统托盘行为
- 最小可用窗口尺寸
- DPI Scaling

窗口不再使用固定大小作为长期 UI 架构。

---

# 28. 最大化

主窗口必须提供标准 Windows 最大化按钮。

最大化后不能简单：

```text
所有控件保持原位置
+
右边和下方出现大量空白
```

应当利用新增空间改善：

- 实时可视化区域
- 应用选择区域
- 状态信息
- 诊断数据显示空间

---

# 29. Responsive Layout

UI 不应继续依赖唯一固定窗口尺寸。

布局应根据：

```text
Client Width
Client Height
DPI
```

动态计算。

建议：

```text
顶部状态              固定高度
目标应用区域          固定高度
实时可视化            弹性高度
主要操作              固定高度
高级设置              内容高度
诊断信息              内容高度
底部提示              有限高度
```

其中：

**实时可视化区域优先获得窗口扩大后新增的空间。**

---

# 30. 窗口缩小时的原则

窗口缩小时必须保证：

- 控件不重叠。
- 标签不被切断。
- 按钮保持可点击。
- 目标应用列表仍可使用。
- Start/Stop 操作始终可访问。
- 当前状态仍然清楚。

程序必须定义最小窗口尺寸。

低于该尺寸时：

```text
Prevent Further Resize
```

而不是继续缩小直到布局损坏。

---

# 31. 窗口放大时的原则

窗口变大后：

优先扩大：

- 均衡效果区域
- 图形
- 应用选择列表
- 诊断数据展示空间

不要无意义扩大：

- Start 按钮
- Stop 按钮
- 普通标签
- 简单数值控件

---

# 32. Window Placement 保存

程序应该记忆上次正常窗口：

- X
- Y
- Width
- Height
- Maximized State

设置可增加类似：

```text
window_x
window_y
window_width
window_height
window_maximized
```

具体键名可根据现有代码命名规范确定。

---

# 33. Window Placement 恢复

退出时：

```text
GetWindowPlacement
        |
        v
保存 Normal Position
        |
        v
保存 Maximized State
```

启动时：

```text
读取保存位置
        |
        v
检查当前显示器布局
        |
        +---- 可用 ----> Restore
        |
        +---- 不可用 --> Safe Default Position
```

不能因为：

- 显示器被拔掉
- 分辨率变化
- 远程桌面切换
- 多显示器布局变化

而把程序恢复到屏幕之外。

---

# 34. 最小化状态

不应把：

```text
Minimized
```

作为正常下次启动状态永久保存。

如果用户关闭程序时窗口处于最小化：

下次正常启动仍应使用最后的：

```text
Normal Position
```

或：

```text
Maximized State
```

---

# 35. DPI 处理

新的可调整窗口必须考虑 Windows DPI Scaling。

不得假设：

```text
1 UI unit = 1 physical pixel
```

至少需要正确处理：

```text
100%
125%
150%
```

缩放比例。

当窗口移动到不同 DPI 的显示器时：

```text
Monitor A
100%

        ↓

Monitor B
150%
```

布局必须正确重新计算。

## 35.1 当前实现决定

0.4.x 使用原生 Win32 的 Per-Monitor DPI Awareness V2。控件和最小窗口尺寸以逻辑单位计算，再按当前 DPI 转换为物理像素；窗口收到 `WM_DPICHANGED` 时采用系统建议矩形并重新布局。实时图形使用同一 DPI 映射，避免高 DPI 下控件和图形使用不同坐标体系。

窗口位置保存采用设置文件中的 `window_x`、`window_y`、`window_width`、`window_height` 和 `window_maximized` 字段。恢复前检查当前显示器工作区的可见交集；无效位置回退到系统默认安全位置。旧设置缺少这些字段时保持兼容。

展开高级设置时，窗口扩展和位置调整不得超出当前显示器工作区；当可用客户区较矮时，采用紧凑高级布局隐藏说明行、保留操作控件，并压缩底部信息区。应支持 1280×720 及更大的显示区域；若当前 DPI/缩放组合放不下高级布局，应限制界面缩放或收起高级设置，不得让控件越出客户区。实时图形应使用剩余区域；图形区域过矮时显示简化的响度/目标/调整条。展开诊断时的最小跟踪高度应避免诊断信息与主操作按钮相交。

窗口布局变化时，自绘可视化需使旧布局与新布局的并集失效并重绘，避免最大化/还原或窗口收缩后残留旧图形像素；重绘应包含受影响的子控件。

用户可在高级设置中选择持久化的界面缩放比例（80%–150%，10% 步进）。缩放统一作用于控件、字体和自绘可视化；旧设置缺少该字段时默认为 100%。应用须根据当前显示器工作区和高级布局所需的最小图表高度限制实际生效的最大比例，并在选择被限制时同步修正界面选项。紧凑可视化必须始终分别表达目标电平、当前调整和会话音量；有足够行高时同时显示各轨道当前数值，空间不足时可缩小轨道高度或省略数值，但不能省略其中任一指标。

Windows 登录启动为可选功能：用户勾选高级设置中的选项后，仅在当前用户 Startup 文件夹创建应用快捷方式；快捷方式通过 `--startup` 参数启动 GUI 并直接隐藏到托盘。手动启动仍显示主窗口，取消选项只移除该应用自己的快捷方式，不需要管理员权限。

---

# 36. 目标应用展示

正常用户界面不再把 PID 作为核心概念。

优先显示：

```text
Zoom
Teams
Webex
Chrome
Edge
```

可以增加状态：

```text
Zoom - 有活动声音
```

PID 保留用于：

- 消除歧义
- 调试
- 诊断

例如多个同名实例时：

```text
Zoom
Zoom
```

可以显示：

```text
Zoom · PID 1234
Zoom · PID 5678
```

但 PID 是辅助信息，而不是用户首先必须理解的概念。

---

# 37. 应用候选排序

存在多个应用或进程候选时，优先顺序应倾向：

```text
有活动音频的会议应用
        ↓
有活动音频的其他应用
        ↓
会议应用候选
        ↓
其他候选
```

自动选择只是为了减少操作。

自动选择不能等同于：

```text
自动开始均衡
```

开始自动均衡仍应由用户明确触发。

---

# 38. Refresh 的定位

当前：

```text
Refresh
```

不应长期作为每次使用前必须执行的步骤。

正常情况下程序应逐步实现：

- 启动后自动扫描。
- 音频会话变化时更新。
- 目标应用重启后更新。

Refresh 按钮继续保留，作为：

```text
手动重新扫描
故障排查
恢复操作
```

而不是日常使用必需步骤。

---

# 39. 校准功能

现有：

```text
检测3秒并设置目标
```

继续保留。

产品概念上，它属于：

```text
Calibration
```

而不是启动自动均衡必须执行的步骤。

建议用户界面以后可以使用：

```text
校准3秒
```

或者：

```text
检测3秒并设置目标
```

最终名称由 UI 验证决定。

---

# 40. 校准逻辑

校准过程：

```text
播放具有代表性的会议声音
        |
        v
Capture 3 Seconds
        |
        v
Measure Selected Metric
        |
        v
Calculate Calibration Level
        |
        v
Update Target Control Level
```

校准不能：

- 改系统音量。
- 改会话音量基线。
- 自动开始均衡。

---

# 41. 不自动校准

点击：

```text
开始均衡
```

时，不应默认自动进行 3 秒校准。

原因：

用户可能已经明确设置：

```text
RMS Target = -20 dBFS
```

或者：

```text
LUFS Target = -18 LUFS
```

如果每次开始均衡都重新测量：

```text
当前恰好是特别小声的发言
        ↓
重新校准
        ↓
覆盖原目标
```

就会造成目标不可预测。

因此：

```text
Calibration = Explicit Action
Start = Use Existing Target
```

---

# 42. 日常操作流程

完成一次配置之后，理想日常操作流程：

```text
打开 Meeting Audio Normalizer
        |
        v
自动找到 / 恢复目标应用
        |
        v
开始均衡
```

即：

**正常重复使用应该尽可能只需要一次主要操作。**

---

# 43. 首次使用 / 重新校准流程

第一次使用或环境发生明显变化时：

```text
打开程序
    |
    v
选择目标应用
    |
    v
播放正常会议声音
    |
    v
校准3秒
    |
    v
开始均衡
```

不再要求普通用户每次理解：

```text
Refresh
PID
Process Tree
Session
```

这些属于程序内部机制和诊断信息。

---

# 44. Start / Stop 主操作

主界面只有一个最突出主要操作。

停止状态：

```text
[ 开始均衡 ]
```

运行状态：

```text
[ 停止并恢复 ]
```

这样用户不需要理解内部状态机才能决定应该点击什么。

---

# 45. Start 启用条件

如果当前没有有效目标：

```text
Start Normalization
```

应该 Disabled。

例如：

```text
未选择目标应用
```

或者：

```text
目标应用不存在
```

不应该让用户点击后才弹出一个本可避免的错误。

---

# 46. Advanced Settings

高级设置默认折叠。

高级设置包含当前已有的技术参数：

- 控制模式
- 目标控制音量
- 系统音量
- 目标会话音量
- 调整速度
- 最大调整量
- 检测间隔

以后如果暴露：

- 静音门限
- 其他控制参数

也应优先放在高级设置，而不是主操作区域。

---

# 47. Advanced Settings 运行中调整

当前允许用户在自动均衡运行时调整：

- 目标控制音量
- 调整速度
- 最大调整量
- 检测间隔
- 系统音量
- 目标会话音量

这一能力继续保留。

运行时修改目标会话音量：

```text
User Change
    |
    v
External Change Detection
    |
    v
Temporary Hold
    |
    v
New Baseline
    |
    v
Continue
```

不得因为 UI 重构破坏现有逻辑。

---

# 48. Diagnostics

增加或重新组织一个折叠的：

```text
诊断信息
```

区域。

可以包含：

- PID
- Executable Path
- Process Creation Time
- Session Count
- Active Session Count
- Capture State
- RMS
- Peak
- Momentary LUFS
- Short-term LUFS
- Current Correction
- Session Volume
- Silence State
- Selected Metric
- Last Error
- Last Stop Reason

Diagnostics 面向：

- 开发
- 测试
- Bug 排查
- 兼容性验证

不是正常日常操作的一部分。

---

# 49. 状态文字

主界面状态信息应该使用用户容易理解的语言。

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
Zoom 已重新启动，正在重新连接
```

不要在主界面默认显示：

```text
HRESULT
IAudioClient
COM
ActivateAudioInterfaceAsync
```

这些信息应该进入 Diagnostics。

---

# 50. 调节范围限制提示

当前架构存在明确限制：

```text
Windows Session Volume <= 100%
```

如果：

```text
Measured Level < Target
```

但：

```text
Session Volume = 100%
```

程序无法继续通过会话音量放大。

UI 应明确告诉用户：

```text
会话音量已达到 100%。
当前声音仍低于目标，无法继续通过 Windows
会话音量提高。
```

这不是：

```text
Application Error
```

而是：

```text
Control Range Limit
```

必须与故障状态区分。

---

# 51. 实时可视化

现有均衡效果图继续保留。

至少表达：

```text
Current Control Value
Target
Correction
Session Volume
```

让用户可以直观看到：

```text
声音偏小
    ↓
Correction +
    ↓
Session Volume ↑
```

以及：

```text
声音偏大
    ↓
Correction -
    ↓
Session Volume ↓
```

---

# 52. 可视化区域与窗口大小

窗口增大时：

**实时图形区域应优先获得新增空间。**

例如：

```text
Small Window
    ↓
Compact Meter

Large Window
    ↓
Larger Visualization
```

未来可以增加：

```text
30 秒历史响度图
```

但历史曲线不是第一阶段可调整窗口实现的必要条件。

---

# 53. 托盘架构

Meeting Audio Normalizer 继续保持：

```text
Tray Resident Application
```

关闭主窗口：

```text
Hide Window
```

而不是：

```text
Terminate Engine
```

真正退出继续通过：

```text
Tray -> Exit
```

完成。

---

# 54. 托盘功能

现有托盘能力继续保留：

- 打开控制面板
- 开始均衡
- 停止并恢复
- 使用说明
- 关于
- 退出

以后可以进一步显示：

```text
当前目标：Zoom
状态：正在均衡
当前调整：-2.3 dB
```

但托盘重新设计不属于可调整窗口第一阶段的必须内容。

---

# 55. 帮助系统

当前：

```text
使用说明.txt
```

机制继续保留。

它具有：

- 用户可编辑
- UTF-8
- 无需重新编译即可更新
- 托盘重新打开时重新读取

等优点。

主界面不应该永久显示大量帮助文字。

应该采用：

```text
Short Context Help
+
Detailed Usage Instructions
```

结构。

---

# 56. 设置兼容性

现有：

```text
MeetingAudioNormalizer.settings
```

格式继续使用。

新的 UI 设置应该在现有格式基础上追加。

例如：

```text
window_x=
window_y=
window_width=
window_height=
window_maximized=
```

旧设置文件中没有这些字段时：

```text
Use Safe Defaults
```

旧文件仍然必须能够正常加载。

---

# 57. 设置文件原则

设置升级必须满足：

- 向后兼容。
- 缺失字段使用默认值。
- 不因为增加 UI 设置就破坏旧配置。
- 无效配置不应被程序自动覆盖。
- 用户仍然可以手工编辑设置文件。
- 保存设置可以写入新的字段。

---

# 58. UI 与 Audio Engine 分离

UI 布局代码不能进入音频算法层。

依赖方向：

```text
Win32 UI
    |
    v
Application State / Controller
    |
    +------------------+
    |                  |
    v                  v
Audio Engine       Settings Store
```

Audio Engine 不应该：

- 移动 Win32 控件。
- 设置窗口位置。
- 直接修改标签。
- 管理 UI 展开/折叠。
- 负责窗口尺寸。

UI 通过状态和命令与音频核心交互。

---

# 59. 实时线程原则

音频捕获线程继续遵守实时安全原则。

不得因为 UI 重构而在捕获线程中加入：

- UI 调用
- 文件 I/O
- 长时间锁
- 动态布局计算
- 日志格式化
- 不确定耗时操作

UI 使用：

```text
Snapshot / State
```

读取音频状态。

---

# 60. 线程边界

总体线程职责继续保持清晰：

```text
UI Thread
    |
    +-- Window Messages
    +-- Tray
    +-- User Commands
    +-- Layout


Capture Thread
    |
    +-- WASAPI Capture


Analysis
    |
    +-- RMS
    +-- Peak
    +-- LUFS


Control
    |
    +-- Feedback
    +-- Session Volume
```

不同实现可以根据当前 Repository 合并某些工作线程，但职责边界不应混乱。

---

# 61. Repository 修改原则

任何架构文档中的示例：

```text
src/audio/
src/ui/
src/core/
```

都只是逻辑职责描述。

Codex 在修改项目之前必须首先检查真实 Repository。

不得因为架构文档存在某个示例名称就：

```text
Create Duplicate Module
```

如果已有等效实现：

```text
Modify Existing Code
```

优先于：

```text
Create Parallel Implementation
```

---

# 62. 多程序控制暂缓

当前产品仍采用：

```text
Single Target Application
```

模型。

未来可能实现：

```text
Zoom       ON
Teams      ON
Chrome     ON
VLC        OFF
```

但多程序独立控制需要每个目标分别维护：

- Process Identity
- Process Tree
- Session Set
- Capture State
- Loudness State
- Baseline Volume
- Correction
- Restore Snapshot
- Restart Handling
- Error State

这是：

```text
Architecture Change
```

而不是简单 UI 功能。

因此暂不与 0.4.0 窗口和界面改造一起实施。

---

# 63. 首次运行向导暂缓

首次运行向导具有产品价值，但不应在主窗口交互模型尚未稳定时开发。

正确顺序：

```text
Resizable Window
        ↓
Responsive Layout
        ↓
Main UI Hierarchy
        ↓
Simplified Workflow
        ↓
Validate
        ↓
First-run Wizard
```

避免向导基于随后又被改变的界面流程。

---

# 64. 均衡强度预设暂缓

未来可以考虑：

```text
温和
标准
强力
```

将多个参数映射成用户容易理解的设置。

例如可能同时影响：

- Correction Speed
- Maximum Correction
- Dead Zone
- 其他控制参数

但具体映射必须经过实机和听感测试。

因此目前不在 Architecture 中固定其具体参数。

---

# 65. 历史响度图暂缓

未来可以增加：

```text
过去 30 秒
```

的：

- RMS
- LUFS
- Target
- Correction

历史曲线。

该功能有助于：

- 调试
- 观察收敛
- 用户理解均衡效果

但它不是 0.4.0 UI 基础重构的前置条件。

---

# 66. 自动开始暂缓

未来可以考虑：

```text
检测到 Zoom 开始播放会议声音
        ↓
自动开始均衡
```

但自动开始涉及：

- 用户控制权
- 误识别
- 应用启动
- 静音状态
- 多个候选应用
- 是否真正进入会议

因此当前仍采用：

```text
Auto Detect Target
+
User Explicitly Starts Normalization
```

---

# 67. 参考成熟音频产品的 UX 原则

Meeting Audio Normalizer 可以吸收成熟音频和会议辅助软件中的通用产品原则：

1. 高频操作保持可见。
2. 高级技术参数使用渐进式显示。
3. 校准和测试是独立动作。
4. 后台运行时必须保持明确状态。
5. 用户必须能快速启用或停止处理。
6. 正常使用不要求理解底层音频技术。
7. 技术诊断信息仍然需要保留给高级用户。
8. 自动化应减少操作，而不是减少用户控制权。

项目不复制其他产品的 UI。

吸收的是：

```text
Interaction Principles
```

而不是具体视觉设计。

---

# 68. 0.4.x UI 产品化原则

当前 UI 产品化遵循：

```text
Simple by Default
Powerful When Expanded
```

默认界面：

```text
少量主要信息
+
少量主要操作
```

高级模式：

```text
完整参数
```

诊断模式：

```text
内部技术状态
```

---

# 69. 日常使用目标

完成当前 UI/UX 改造后，一个已经配置过的普通用户应该能够：

```text
打开程序
    |
    v
看到 Zoom 已被识别
    |
    v
看到当前状态
    |
    v
点击开始均衡
```

而不需要：

```text
刷新
    ↓
理解 PID
    ↓
判断进程树
    ↓
理解 Session
    ↓
每次重新校准
```

---

# 70. 状态可解释性

自动均衡必须尽量可解释。

如果软件改变了应用音量，用户应该可以知道：

```text
为什么调整
```

例如：

```text
声音低于目标
正在提高音量
```

或者：

```text
声音高于目标
正在降低音量
```

而不是只看到一个滑块自己移动。

---

# 71. 用户控制权

自动化功能必须遵守：

```text
Automatic Assistance
≠
Removing User Control
```

用户始终可以：

- 停止均衡。
- 修改目标。
- 修改会话音量。
- 修改系统音量。
- 修改高级参数。
- 恢复原始会话音量。
- 退出程序。

程序检测到用户主动修改会话音量时必须让出控制。

---

# 72. 安全状态

程序应该清楚区分：

```text
Normal
```

```text
Holding
```

```text
Waiting
```

```text
Control Limit
```

```text
Error
```

例如：

```text
静音保持
```

不是 Error。

```text
会话音量达到100%
```

不是 Error。

```text
等待 Zoom 重启
```

不是 Error。

只有真正无法继续正常工作的情况才进入 Error。

---

# 73. 0.4.x 开发原则

UI/UX 产品化期间采用小步开发。

推荐：

```text
Window Infrastructure
        ↓
Responsive Layout
        ↓
Window Persistence
        ↓
DPI
        ↓
Main UI Hierarchy
        ↓
Application Selection UX
        ↓
Calibration UX
        ↓
Start / Stop UX
        ↓
Status / Diagnostics
```

避免：

```text
一次 Codex Task
同时重写整个 UI
+
修改音频算法
+
增加多程序
+
加入新 DSP
```

---

# 74. 音频算法冻结原则

UI 重构期间，如果没有明确 Bug：

```text
Do Not Change Audio Behavior
```

原因：

如果同时改变：

```text
UI Logic
+
Control Algorithm
```

用户测试出现听感变化后将难以判断：

```text
到底是哪项修改造成
```

因此当前：

```text
Audio Engine = Baseline
UI/UX = Development Target
```

---

# 75. 测试原则

UI 改造不能只验证：

```text
Application Compiles
```

必须同时验证：

- 原有音频捕获仍正常。
- RMS 正常。
- LUFS 正常。
- Start 正常。
- Stop 正常。
- Session Restore 正常。
- Silence Gate 正常。
- External Volume Change 正常。
- Process Restart Tracking 正常。
- GUI resize 正常。
- Maximize 正常。
- Tray 正常。

---

# 76. UI 测试尺寸

可调整窗口至少测试：

```text
Minimum Supported Size
Default Size
~125% Default Size
~150% Default Size
Maximized
```

验证：

- 无控件重叠。
- 无文本明显截断。
- 无不可访问控件。
- 实时图形可正常绘制。
- 高级设置可正常展开。
- 诊断区域可正常使用。

---

# 77. DPI 测试

至少测试：

```text
100%
125%
150%
```

如果具备多显示器：

还应该测试：

```text
Monitor A 100%
        ↓
Monitor B 150%
```

检查：

- 窗口尺寸
- 字体
- 滑块
- ComboBox
- Button
- 图形
- 提示文字
- 最小窗口限制

---

# 78. 音频应用兼容性测试

UI 改造后仍然需要重新验证：

- Zoom
- Microsoft Teams
- Webex
- Chrome
- Edge
- VLC
- meeting_tone_source.exe

重点不是重新证明算法，而是确认 UI 重构没有破坏：

```text
Target Selection
Capture
Control
Restore
Restart Tracking
```

---

# 79. 自动化测试要求

当前已有自动化测试继续作为回归基线。

Release Candidate 至少应该完成：

```powershell
cmake --build <build-directory>
ctest --test-dir <build-directory>
meeting_normalizer.exe self-test
```

现有测试不应因为纯 UI 重构被随意删除或降低标准。

---

# 80. Codex 开发原则

Codex 负责：

- 阅读真实 Repository。
- 确认现有 UI 实现。
- 修改代码。
- Build。
- Test。
- 查看 Diff。
- 报告实际结果。

Chat / 架构设计负责：

- 产品逻辑。
- UI 原则。
- 架构选择。
- Task 拆分。
- Bug Root Cause。
- Review。

开发模式继续采用：

```text
Think
  ↓
Implement
  ↓
Verify
  ↓
Review
  ↓
Iterate
```

---

# 81. Codex Task 范围

每一个 Codex Task 尽量只有一个明确目标。

例如：

```text
Task:
Make the existing Win32 main window resizable.

Requirements:
- Add normal resize borders.
- Support maximize and restore.
- Add minimum tracking size.
- Preserve close-to-tray behavior.
- Do not redesign child-control layout yet.
- Do not modify audio engine behavior.

Verification:
- Build.
- Run tests.
- Verify maximize/restore.
- Show git diff.
- Do not commit.
```

之后单独：

```text
Task:
Implement responsive layout for existing controls.
```

这样更容易：

- Review
- Test
- Rollback
- 定位问题

---

# 82. 文档职责

项目长期文档分工：

## README.md

面向：

```text
Repository Overview
Build
Run
Current Features
```

## 使用说明.md

面向：

```text
End User
```

主要描述：

- 怎么使用。
- 各参数是什么意思。
- 常见问题。

## 最终开发方案.md

面向：

```text
完整产品设计基线
```

包含：

- 产品目标
- 技术路线
- 阶段规划
- 测试
- 风险

## ARCHITECTURE.md

面向：

```text
Architecture Decisions
```

记录：

- 当前架构
- 边界
- 长期原则
- 已形成的技术和产品结论

## DEVELOPMENT_PLAN.md

面向：

```text
Execution Plan
```

记录：

- 下一阶段任务
- 实现顺序
- 验收标准
- 完成状态

---

# 83. 文档更新规则

如果修改：

```text
音频路径
控制对象
核心状态模型
进程模型
多目标架构
虚拟音频架构
主要 UI 交互模型
```

必须评估是否更新：

```text
ARCHITECTURE.md
```

如果只是：

```text
某个 Task 完成
布局微调
Bug 修复
实现进度变化
```

优先更新：

```text
DEVELOPMENT_PLAN.md
README.md
使用说明.md
最终开发方案.md
```

根据实际影响决定。

---

# 84. 未来虚拟音频架构

当前应用仍使用：

```text
Session Volume Feedback Control
```

未来如果 MVP 证明具有足够用户价值，可以进入独立的：

```text
True PCM DSP
```

架构阶段。

可能的数据流：

```text
Meeting Application
        |
        v
Virtual Audio Endpoint
        |
        v
PCM
        |
        v
Loudness Analysis
        |
        v
Scene / VAD
        |
        v
Digital Gain
        |
        v
Compressor
        |
        v
Limiter
        |
        v
Physical Playback Device
```

这一阶段才能真正实现：

- PCM Digital Gain
- Compressor
- Limiter
- 首个瞬态保护
- 超过 Windows Session 100% 的数字增益能力
- 更精细的声音动态处理

---

# 85. 虚拟音频阶段的独立评审要求

在进入虚拟音频设备开发前，必须单独研究：

- Windows Driver Model
- Virtual Audio Device
- APO
- 驱动签名
- 安装权限
- Secure Boot
- Windows Update 兼容性
- 默认设备切换
- Routing
- Uninstall Recovery
- Crash Recovery
- Zoom / Teams / Webex Compatibility
- Latency

不能让：

```text
Virtual Audio Driver
```

成为当前 UI 产品化阶段的隐藏依赖。

---

# 86. 当前长期技术路线

项目当前长期路线保持：

```text
Phase 1
Session Volume Feedback
        |
        v
Validate User Value
        |
        v
UI / UX Productization
        |
        v
Compatibility / Real Meeting Testing
        |
        v
Evaluate Remaining Limitations
        |
        v
Decide Whether True PCM DSP Is Necessary
        |
        v
Virtual Audio Architecture
```

不应因为未来可能使用虚拟音频设备而提前破坏当前可工作的架构。

---

# 87. 核心产品原则

Meeting Audio Normalizer 长期遵循：

1. **目标是感知响度一致，不是 Peak 一致。**
2. **用户音量设置是基线，不应被自动控制粗暴覆盖。**
3. **静音期间不能持续放大背景噪声。**
4. **调整必须平滑。**
5. **系统总音量不是默认自动控制对象。**
6. **正常用户不需要理解底层 Windows Audio API。**
7. **高级参数应该存在，但默认隐藏。**
8. **自动化应该减少操作，而不是夺走用户控制权。**
9. **程序必须清楚解释当前正在做什么。**
10. **会话音量的物理范围限制必须明确呈现。**
11. **UI 与 Audio Engine 保持职责分离。**
12. **先验证现有架构用户价值，再增加高复杂度音频驱动。**
13. **重要改动必须 Build/Test。**
14. **重大修改必须 Review Git Diff。**
15. **保持小步、可验证、可回滚的开发方式。**

---

# 88. 当前架构结论

截至当前阶段，Meeting Audio Normalizer 的架构结论为：

```text
Windows Process-level Loopback
        +
RMS / BS.1770 Loudness Measurement
        +
Silence Protection
        +
Session-volume Feedback Controller
        +
User Baseline / External Change Handling
        +
Process Restart Tracking
        +
Native Win32 Tray UI
```

构成当前产品基础。

下一阶段不是重新开发音频核心，而是：

```text
Resizable Window
        ↓
Responsive UI
        ↓
Clear Information Hierarchy
        ↓
Simplified Operation
        ↓
Better Runtime Feedback
        ↓
Real Meeting Usability Validation
```

0.4.x 的核心目标是：

**把已经能够工作的音频均衡原型，逐步变成普通用户能够容易理解和长期使用的 Windows 桌面产品。**
