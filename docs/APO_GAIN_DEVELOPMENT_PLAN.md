# 会话音量到顶后的 APO 增益与播放设备选择

**当前进度（2026-11-23）**　本轮实机验收范围按用户要求聚焦不同配置的 Windows 10；Windows 11 暂无测试机，实机安装、增益和恢复均保持 `NOT_RUN`，但继续维护兼容所需的 Win11 驱动包。设备选择器、两级控制、APO DLL、提权安装管理器和安装事务已进入开发分支。主控制与 3 秒目标电平检测可回退到所选端点混音；混音来源无法确认时暂停控制、保持 APO 为 0 dB 或使检测结果无效。Win10 x64 和 Win11 x64 本地 TEST_ONLY 包已生成；签名预检现能正确识别 `0xE0000241`，但包暂存和设备安装仍未运行。扩展 INF 包含三项精确 ID 与三项待设备验收的兼容 ID 候选。基线工具 schema 2 会只读采集 `DisableProtectedAudioDG`。现有 Realtek 测试机的旧 R6 效果链待核实；第二台 Win10 `.14` 的设备基线待 SSH 认证后采集。[Win10 跨配置验收与 Win11 兼容方案](#apo-cross-windows-plan)

方案始于 2026-11-21，基于 GitHub `v1.0.0`（`d901ae4`），工作分支为 `codex/apo-device-gain-plan`。本文中的增益、时间和测量容差为首轮验收建议值。

## 1. 用户应看到的行为

1. 用户从安装器或主窗口打开“管理 APO 设备”，能看到自己的扬声器、耳机、HDMI 及虚拟输出。可以勾选一台或多台合格的播放设备，包括非默认设备。每台设备单独显示安装结果。
2. 在主窗口选定会议应用、实际播放设备，打开“会话音量到顶后补偿”。设备可以预先安装，运行时一次只控制一个输出。首次安装和读取旧配置时，补偿默认关闭。
3. 会议偏轻时，先沿用现有会话音量均衡。会话实际达到 100% 且会议应用持续有声、音量仍偏低，才平滑增加 APO 增益。主界面分别显示会话音量、实际补偿 dB 和限幅状态。停止均衡时撤销补偿，按现有流程恢复会话音量。
4. 例如，目标为 −20 dBFS，会议会话从 50% 升至 100% 后，设备在 APO 前仍测得 −26 dBFS。在没有其他音源、没有限幅且预算充足时，预期补偿约 +6 dB。Windows 会话仍显示 100%，系统主音量无需再提高。

首期采用播放端点的混音后效果（EFX）。同一端点上的会议、音乐和提示音都可能经过它。开启前向用户说明这一点。运行中通过会话活动状态和可用的峰值读数识别其他音源，发现其他应用发声或无法确认路由时，撤销端点补偿，继续可用的会话控制。短提示音可能早于控制器检测到，仍需 APO 内的峰值保护。[微软 APO 放置位置](https://learn.microsoft.com/en-us/windows-hardware/drivers/audio/audio-processing-object-architecture)

## 2. 发布基线与可复用的实验

| 开发入口 | 已有行为 | 下一步改动 |
| --- | --- | --- |
| `FeedbackController::Update`、`NormalizationEngine::Process` | 按 RMS 或 Momentary LUFS 调整会话，在剩余空间内施加正向修正，并按会话实例保存恢复值 | 保留原会话控制。增加“有声、已到顶、仍有缺口”的判定及独立的 APO 目标，让实际写入结果参与下一轮决策。[反馈控制](../src/audio/feedback_controller.cpp) · [会话均衡](../src/audio/normalization_engine.cpp) |
| `SessionManager::Refresh`、`GuiApp::WorkerMain` | 会话枚举从默认 `eRender/eConsole` 开始。GUI 捕获目标进程树，逐个写入会话音量 | 显式选择设备时按完整端点 ID 枚举、回读会话。进程树捕获用于识别会议活动，另核对它实际在哪个端点播放。[会话管理](../src/audio/session_manager.cpp) · [捕获](../src/audio/loopback_capture.cpp) · [GUI](../src/gui_main.cpp) |
| 配置与构建 | `v1.0.0` 以便携程序分发，已有会话均衡和预设 | 补偿开关和上限作为可选配置项，旧预设默认关闭。驱动组件单独安装，基础程序继续可单独使用。[预设](../src/preset_store.cpp) · [构建目标](../CMakeLists.txt) |

本地实验分支 `R6@919d8ad` 可供下一位开发者按文件核对。`src/apo/system_gain_apo.cpp` 与 `src/audio/system_gain_stage.cpp` 提供 float32 处理、渐变和限幅。`src/audio/system_gain_meter.cpp` 和 `src/audio/system_gain_control.cpp` 提供增益前测量、按端点分配的控制权及超时回退。`tools/r6_win10_install_manager.ps1`、`tools/system_gain_runtime_probe.cpp` 和 `tests/normalization_engine_tests.cpp` 分别提供端点事务、运行探针和剩余增益用例。优先移植可独立验证的部分。

R6 的 `0.4.59` 是 `TEST_ONLY` 候选。既有记录中，Realtek 端点重新枚举后 ID 变化，旧音效链的恢复仍待核实。XinYi Stereo 的蓝牙 A2DP 路径只有安装预检结果。移植时须重测上述两种情况。历史证据索引为 R6 的 `docs/apo/R6_CODE_REVIEW_AND_REPAIR_PLAN_2026-11-11.md`。这些文件属于本地实验历史，GitHub 发布基线另行维护。

## 3. Equalizer APO 提供的实现参照

已核对官方源码标签 `1.4.2`（`ca41d38`）。下表给出可在该版本源码包中定位的文件。[官方 1.4.2 源码包与版本说明](https://sourceforge.net/projects/equalizerapo/files/1.4.2/)

| 上游位置 | 观察到的机制 | 本项目采用方式 |
| --- | --- | --- |
| `DeviceSelector/DeviceSelector.cpp`、`DeviceAPOInfo.cpp` | 分别枚举播放与捕获设备，同时保留每个端点的选择、安装状态和原有效果信息 | 采用附件中的连接器、设备、状态三列及复选框。默认设备作为标记。变更限定在选中的播放端点 |
| `DeviceSelector/DeviceTestThread.cpp` | 安装后按设备测试效果初始化和原有子效果加载，还可按设备尝试不同处理位置 | 在安装后单独测试，并验证连续处理回调和实测增益。兼容模式只对经过验证的设备配置开放 |
| `filters/PreampFilter.cpp` | 将 dB 转为 `10^(dB/20)`，再乘到各声道样本 | 在自有 APO 中执行相同的数字增益运算，另加限幅、平滑和失联回退。用户使用此功能无需另外安装 Equalizer APO |

上游记录过 Windows 11 部分蓝牙立体声/免提组合的 EFX 兼容问题。SFX 位于单流、MFX 位于同一处理模式的混音后，EFX 作用于整个端点。若蓝牙 EFX 无有效回调，可单独评估覆盖目标模式的 MFX 配置。每条播放路径只允许一个正增益级，须重新验证默认/通信模式和原厂效果后再开放。[上游版本说明](https://sourceforge.net/projects/equalizerapo/files/1.4.2/) · [Equalizer APO 安装与原厂效果共存说明](https://sourceforge.net/p/equalizerapo/wiki/Documentation/) · [微软效果架构](https://learn.microsoft.com/en-us/windows-hardware/drivers/audio/audio-processing-object-architecture)

## 4. 两级增益控制

**读数的用途。** 进程树回环提供会议有声、静音和有效窗口信息。通过逐端点枚举会话核实当前会议的路由和音量。实际补偿取自**同一端点、本 APO 增益前**的测量，使用与目标相同的 RMS 或 LUFS 指标。若启用人声频段分析，须核对滤波与积分窗口一致，否则保持会话模式。增益后的读数用来校验输出。进程回环可以跨设备，普通端点回环的取样位置也须实测，不能单凭其中之一判定目标设备或实际放大量。[微软进程回环示例](https://learn.microsoft.com/en-us/samples/microsoft/windows-classic-samples/applicationloopbackaudio-sample/) · [微软回环取样点](https://learn.microsoft.com/en-us/windows-hardware/drivers/audio/ksproperty-audioloopback)

| 阶段 | 进入条件 | 控制动作 |
| --- | --- | --- |
| 会话调节 | 开始、补偿关闭、仍有会话余量、端点暂不可用 | 沿用原反馈控制，只向目标会话写 0–1 的标量。APO 目标为 0 dB，此阶段的修正以会话实际余量为上限。[Windows 会话音量范围](https://learn.microsoft.com/en-us/windows/win32/api/audioclient/nf-audioclient-isimpleaudiovolume-setmastervolume) |
| 确认到顶 | 选定端点上，本次参与控制的所有活跃、未静音目标会话实读 ≥0.999。会议有声，APO 增益前电平低于目标至少 2 dB，持续 ≥800 ms 且有至少两个独立有效测量窗口 | 等待写入后的新一轮回读。会话写失败、新会话未到顶、LUFS 尚未有效、用户正在调音量或路由不唯一，都重置观察窗口 |
| APO 补偿 | 补偿已开启，选定端点取得控制权，新的回调计数与增益前测量都在推进，同一输出上也没有其他应用发声 | 用下述公式计算绝对增益。到达输出目标后保持仍需要的补偿。限幅时显示实际增益，控制器冻结向上累积 |
| 退回会话 | 声源变响、用户调低会话音量、静音/无声、其他应用发声、设备切换或失去控制权 | 渐退至 0 dB。突发峰值在当前音频块限幅。声音持续变大时，撤回补偿并允许原会话控制及时衰减。路由恢复后从 0 dB 重新确认 |

在会话已确认到顶时，令 `T` 为目标，`Lpre` 为选定端点的增益前读数，`B` 为用户允许的 APO 上限与总正向调整剩余额度两者中的较小值。目标为 **`G = clamp(T − Lpre, 0, max(0, B))`**。总额度只扣除相对基线已实际用掉的会话提升，有多个目标会话时按其中最大的实读提升计算。验证取样点已包含会话调整后，每轮直接从 `Lpre` 重算绝对目标。零音量或静音、基线未知时保持补偿关闭，避免除零及重开后突响。

首轮建议启用时上限为 **+6 dB**，高级设置最多 **+12 dB**。增益前的缺口连续两个有效窗口 ≤0.75 dB 时退回 0 dB。正常升幅建议 ≤3 dB/s，撤回速度 ≥12 dB/s。有效读数中断时立即停止上升，连续无声 1 秒撤回。手动静音、停止、切换路由或写入失败立即解除正增益命令。

GUI 每 250 ms 发送心跳，仅在回调与测量都新鲜时续约。任一读数 1.5 秒未更新即撤回。GUI 失联时由 APO 在 1.5 秒租约到期后自行渐退至 0 dB。自动补偿使用用户原先设置的系统主音量和静音状态。

GUI 与 APO 复用 R6 的按端点共享状态。每次控制会话取得新的所有权标记和代次，APO 只采用本端点且租约有效的命令，旧进程的心跳不能续用新租约。

**实时音频路径。** 在 `LockForProcess` 协商同采样率、同通道布局的 float32 PCM，并预分配工作内存。`APOProcess` 先测量输入，再向各声道平滑施加相同的增益。限幅器按同一块内所有声道的最大绝对峰值工作，首轮采样峰值上限取 0.98 满幅。遥测区分目标 dB、实际 dB、输入/输出峰值以及限幅标志。旁路平滑结束后须逐样本透传合法 PCM，防止高于 0.98 的正常输入在关闭时仍被改变。覆盖静音缓冲、零帧、非有限样本及就地/分离缓冲，对不支持的格式在协商阶段退出。回调内只做有界运算，文件、UI、设备枚举、锁等待和内存分配均放到回调之外。[微软 APO 实现要求](https://learn.microsoft.com/en-us/windows-hardware/drivers/audio/implementing-audio-processing-objects)

## 5. 设备选择、安装与恢复

| 界面元素 | 预期行为 |
| --- | --- |
| 设备列表 | 按“播放设备 / 捕获设备”分组，显示连接器、设备友好名、默认播放/默认通信标记、设备状态。捕获设备只读。灰显禁用、未连接或缺少适配的播放设备，并给出原因。后台刷新，保留尚未应用的选择 |
| 复选框与“应用” | 勾选表示请求在该端点安装，取消勾选表示请求移除。再次打开时回显已安装设备，应用前列出增删清单。允许多个设备保持安装，活动增益只跟随本次选定且已验证的一个端点 |
| 状态与故障排除 | 分别显示“可安装 / 实验性 / 不支持”“已安装·待验证 / 需重启 / 恢复待处理”和实时的“处理中 / 正在补偿 / 限幅 / 已旁路”。故障排除可查看失败阶段、重测或恢复该设备。普通启动仅刷新状态 |

**当前已实现的选择器范围。** “APO 设备...”从 MMDevice 枚举播放和捕获端点，显示设备类型、友好名、默认角色及效果链状态。捕获端点只读。禁用、未连接、带旧 R6、布局不明的双 EFX 槽或带未验证 SFX/MFX 的播放端点不能新增选择。若端点只有一个有效的既有 EFX 槽，且无旧 R6、产品重复项或 SFX/MFX，选择器允许实验性追加；会保留原 CLSID 顺序并在末尾添加本产品 APO。“保存选择”把完整 endpoint ID 写入版本 11 的本机设置，已消失的端点可从偏好中移除。“安装所选 APO”另行检查设备、两个驱动包和管理器签名，通过后请求 UAC。运行时还需当前输出已勾选、产品 EFX 已关联且回调有效。用户移除已安装设备、恢复原链和跨机验证的下一步见[实施顺序](#apo-cross-windows-plan)。

**APO 兼容边界。** Equalizer APO 的设备选择流程可作为旧式全局 COM/AudioEngine 注册加所选端点 EFX 链接入的行为参照；该流程不等同于现代组件化 APO 驱动包。Windows 10 1803 及以后提供 Composite EFX：以 `REG_MULTI_SZ` 表示同一 EFX 位置上的多个 APO。当前实验路径只扩展单一、结构有效的端点 EFX 链：复制原 CLSID 顺序、末尾追加本产品；旧式 `REG_SZ` EFX 通过写前日志迁移到 Composite EFX，回滚按原类型、原字节恢复。该格式能力不证明不同 OEM/APO 的运行时共存，混合效果仍标为实验性；同时存在 SFX/MFX、legacy 与 composite 双槽、旧 R6 或产品重复引用均拒绝安装。微软要求组件化 APO 是对应音频设备的 PnP 子设备，因此正式支持仍按操作系统和经过验证的驱动硬件 ID/CHID 提供包；未匹配到兼容包的端点应灰显。[微软 Composite EFX 定义](https://learn.microsoft.com/en-us/windows-hardware/drivers/audio/pkey-compositefx-endpointeffectclsid) · [微软组件化 APO 部署说明](https://learn.microsoft.com/en-us/windows-hardware/drivers/audio/implementing-audio-processing-objects) · [Equalizer APO 设备效果链实现参照](https://github.com/mirror/equalizerapo/blob/master/DeviceAPOInfo.cpp)

2026-11-23 将扩展 INF 和只读父设备预检从 3 个精确子系统配置扩展到明确的通用候选 ID：`HDAUDIO\FUNC_01`、`INTELAUDIO\FUNC_01`、Bluetooth A2DP Sink 服务 ID；USB Audio Class 通用兼容 ID 因 Inf2Cat B2.6.4.9 的 VID/PID 匹配要求而暂不进入包，待基线报告后再加入精确 profile；原 Realtek、Intel Display Audio、NVIDIA Display Audio 精确 profile 仍保留。UI 现在把匹配只称为“设备包配置匹配”，明确签名和实机验证仍未完成。未知硬件 ID 继续拒绝。Microsoft 驱动文档说明 Extension INF 模型可用更通用的兼容 ID，并通过 `AddComponent` 添加 PnP 子组件；HDAUDIO/Bluetooth 标识来自其官方 ID 规则。通用 Intel compatible ID 仍需基线报告核对；所有新增 profile 及跨机 Windows 10/11 加载、AudioDG 增益和恢复仍待实际设备验收，不能视作已支持设备。[Extension INF 匹配规则](https://learn.microsoft.com/en-us/windows-hardware/drivers/install/using-an-extension-inf-file) · [HDAUDIO 标识规则](https://learn.microsoft.com/en-us/windows-hardware/drivers/install/identifiers-for-hdaudio-devices) · [USB Audio Class 标识](https://learn.microsoft.com/en-us/windows-hardware/drivers/usbcon/support-for-interface-collections) · [Bluetooth PnP 标识](https://learn.microsoft.com/en-us/windows-hardware/drivers/bluetooth/installing-a-bluetooth-device)

1. **身份和路由。** 用 MMDevice 枚举 Render/Capture、活动/禁用/拔出状态以及各角色默认值。使用不透明的完整 endpoint ID 打开设备，PnP 实例、容器及接口/拓扑用于关联和恢复。同名设备、同一声卡的兄弟端点要能区分。驱动更新后 ID 可能变化，只有唯一匹配且快照一致才允许恢复，有歧义则提示重新选择。拔插、默认设备变更或会议改道时，立即释放旧端点控制权，绝不把原增益自动转给新的默认输出。[微软端点 ID](https://learn.microsoft.com/en-us/windows/win32/coreaudio/endpoint-id-strings) · [设备变化通知](https://learn.microsoft.com/en-us/windows/win32/coreaudio/device-events)
2. **预检。** 核对选定播放端点、系统版本、体系结构、驱动/INF/签名、处理模式、增强开关、协商格式和已有效果链。按驱动能力与实际验证记录给出资格。若多个端点共享父设备，预先验证组件部署只会在已勾选端点接入增益。系统默认设备、友好名或声卡品牌都不足以作匹配依据。
3. **安装与效果链。** 按系统和硬件匹配扩展 INF 与 APO 组件 INF，注册产品 DLL，在选定端点允许的效果位置接入。若驱动会绑定整组设备且无法隔离，选择器灰显并说明原因。复用 R6 的逐值快照，为每个端点保存原值、类型、顺序、缺失状态、产品本次写入及包身份。对单一既有 EFX 槽，将旧 CLSID 列表按原顺序转换/保留到 Composite EFX，再追加产品 CLSID；旧 `REG_SZ` 删除和新 Composite EFX 写入分别记录为可恢复事务操作。恢复时精确回写原值并删除新建值。任何 SFX/MFX、双 EFX 槽、旧 R6、重复产品 CLSID、快照变化或未验证驱动组合均停止。该追加方式只消除了覆盖原链的风险，不等于已证明 OEM 或 Equalizer APO 与本产品可共存；此类端点在完成独立回调、增益和恢复验收前标作实验性。批量操作逐个提交结果。若 B 失败，只恢复 B 的本次变更，保留已经验证的 A。只在最后一个使用端点移除后卸载共享组件。
4. **验证。** 必要的音频引擎重建或系统重启应向用户说明。由选定端点打开共享模式测试流，先以 0 dB 证明回调计数、格式和输入测量随播放推进，再做低电平 A/B。GUI 权限仅用于日常控制，安装管理器独立提权。驱动注册、DLL 可创建或安装器退出成功只能推进到“已安装·待验证”。
5. **卸载与修复。** 解除该端点控制后，只恢复当前值仍等于本产品所写内容且能唯一对应的条目。外部修改、端点重建或中断留下歧义时，保留持久日志和快照，标记“恢复待处理”。重复安装、修复、重启后续办、移除单台和移除最后一台均须可重试。验收还要核对 OEM 效果顺序、其他端点、系统默认设备、主音量及静音状态。

## 6. 跨设备适配矩阵

下表是验证顺序。设备选择器按实际操作系统、驱动版本、端点、播放模式及格式记录结果。附件中的勾选只说明 Equalizer APO 在该机器上的状态。

| 播放设备或路径 | 下一步怎么测 | 升级为支持的条件 |
| --- | --- | --- |
| 内置扬声器/耳机，例如 Realtek HDAUDIO、INTELAUDIO | 首个物理端点做 0/+6/0 dB 和完整卸载，再交换默认与非默认角色，检查同一声卡其他输出 | 实测增益、效果链恢复及兄弟端点隔离均通过 |
| HDMI/DP，例如 HDTV 显示器音频 | 显示器设为非默认，会议单独路由到它，检查热拔插、重新枚举、立体声/可用多声道 | 实际 HDMI 路由通过，断开后扬声器仍为 0 dB 补偿 |
| 蓝牙耳机，例如 XinYi Stereo | 将 A2DP 立体声与 HFP/HSP 免提配置分开记录，验证开麦触发的切换、断连重连、驱动合并端点的情况 | 每个配置单独验证。A2DP 通过只开放对应配置，切到未验证的通话模式立即旁路 |
| USB 耳机/外置声卡 | 先选一个可识别的具体硬件/驱动包，验证拔插、同名双设备、44.1/48 kHz | 按验证过的硬件与驱动范围开放，通用 USB 类名仅作展示 |
| AudioRelay、DroidCam、RDP 等虚拟输出，禁用/未连接设备及所有麦克风 | 检查列表能解释状态。虚拟输出须有独立可测的处理链和接收端，远程重定向与实体输出分别辨识 | 虚拟输出须取得回调及下游实测证据。缺少可测试配置的设备和所有捕获端点只读 |

Windows 10 x64 与 Windows 11 x64 分别验收。Windows 10 用 `SoftwareComponent`、Windows 11 21H2 起用 `AudioProcessingObject` 的正式部署要求分别审查。R6 已记录 Win10 `InfVerif 2661` 与测试签名限制，正式包须解决。目标进程捕获也要单独验证，微软给出的进程回环最低 build 为 20348。低于该版本或进程回环启动失败时，主工作线程改用用户所选端点的共享模式混音；只有端点会话清单可读且目标进程树外没有未静音、非零音量的活动会话时才继续反馈。其他活动声音出现、或会话清单不可读时清空累计测量、暂停会话控制并将 APO 退回 0 dB。此处用会话活动状态作保守门禁，不把端点级峰值冒充为会话级电平；极短提示音仍需实机检查。[进程回环最低系统版本](https://learn.microsoft.com/en-us/windows/win32/api/audioclientactivationparams/ns-audioclientactivationparams-audioclient_activation_params) · [微软峰值计量说明](https://learn.microsoft.com/en-us/windows/win32/coreaudio/peak-meters) · [微软 APO 部署要求](https://learn.microsoft.com/en-us/windows-hardware/drivers/dashboard/deploying-audio-processing-objects)

首条支持路径定为 Windows 音频引擎共享模式。RAW、硬件卸载、独占、ASIO 和关闭增强分别记录，按实际处理位置与回调判定。RAW 的表现取决于效果所在层级。无法证明所选路由正在处理时，显示原因并保持 0 dB。[微软 APO 放置位置](https://learn.microsoft.com/en-us/windows-hardware/drivers/audio/audio-processing-object-architecture) · [硬件卸载效果](https://learn.microsoft.com/en-us/windows-hardware/drivers/audio/implementing-hardware-offloaded-apo-effects)

## 7. 开发顺序和验收

| 里程碑 | 开发交付 | 进入下一步的证据 |
| --- | --- | --- |
| M0　锁定基线 | 在 `d901ae4` 复核会话均衡、旧配置与恢复，建立只读端点清单，选定一台物理输出及一台对照输出 | 留存基线 CTest、自检、端点/驱动/音效链与测试路由。使用有旧 R6 恢复记录的设备时，先核实其原音效链 |
| M1　离线两级控制 | 在现有引擎中增加到顶回读、残差、迟滞与退出条件，移植最小 DSP 与端点控制，扩展现有测试 | 50%→100% 期间 APO 为 0、实读到顶才补偿、各类限值与失联回退通过。关闭路径与旧配置回归通过 |
| M2　单设备加载 | 提供只读预检、可选安装组件、持久事务与探针。先在一台物理输出安装透传 APO，再恢复基线 | 同一端点新回调持续增加，0 dB 透传。固定声源时会话 50%→100% 的增益前 RMS 变化约 +6 dB。其他端点独立、卸载后 OEM 链与原值一致。安装失败可从本次日志定位 |
| M3　主窗口端到端 | 主窗口接入目标进程、选定端点和实际增益，通过正常的“开始/停止均衡”入口运行 | 低声会议通过 0/+6/0 dB 对照。突发响声、提示音、手动调低、进程退出均按第 4 节退回 |
| M4　按设备选择与扩展 | 安装器和主窗口共用选择结果，补齐多选、非默认输出、设备热插拔和蓝牙模式变化 | 至少两类真实播放设备通过，其中一台为非默认。A/B 分别选用，移除 A 后 B 仍可用。若宣称支持 XinYi Stereo，另附该耳机实际结果 |
| M5　交付候选 | 验证安装、覆盖升级、修复、取消、待重启、卸载和失败恢复，形成按设备/系统的支持清单 | Release 构建及完整 CTest、对应 OS 包校验与正式签名、正常系统安全设置下实机验收。兼容表逐项注明通过、失败、证据不足或未测 |

**离线检查。** 使用仓库的 Visual Studio x64 构建，Debug/Release 分别运行 `ctest --test-dir build-vs -C Debug --output-on-failure` 和对应的 `-C Release`，再运行 Release CLI `self-test`。控制回归须覆盖命令成功但会话回读只有 80%、多个目标会话中有一条未到顶、手动静音、静音转响、LUFS 暖机、两端点同名、不同采样率/声道数、达到上限、租约过期、失败重试、驱动重装后 ID 变化、OEM 链在安装后被第三方修改。设备管理器的事务先用模拟环境做故障注入。

**实机 A/B。** 固定应用输出、会话标量、系统主音量和测量链路。用低电平测试音依次播放 0 dB、+6 dB、0 dB 三段，等待渐变稳定，记录每段至少 3 秒的 RMS、峰值、实际增益与限幅标志。无削峰时，选定输出升幅应为 +6 ±1 dB，撤回后与初值偏差 ≤1 dB。在未选输出做同一对照，变化应 ≤1 dB。使用已确认位于效果之后的独立取样点，或固定增益的线路回录/固定位置且关闭自动增益的外部采集。只有 APO 自报读数时，输出效果记为证据不足。再用突发峰值测样本限幅 ≤0.98，用真实会议验证语音、提示音和切换设备时的听感。

**验收记录。** 每次记录构建提交/包哈希、系统与驱动版本、脱敏端点标识、默认角色、模式/格式、会话实读、回调和测量序号、请求/实际 dB、输出对照、恢复结果。分别标注安装、回调、增益、隔离和恢复的 `PASS / FAIL / INCONCLUSIVE / NOT_RUN`。需要用户操作设备的里程碑进入 `WAITING_FOR_USER`，收到并核验本次测试报告后再推进依赖步骤。本分支已采集 M0 设备数据，但旧 R6 CompositeFX 引用使安装就绪判定为 `INCONCLUSIVE`；Realtek 端点恢复来源未核实前不得安装本项目 APO。

<a id="apo-cross-windows-plan"></a>

### 7.1 Win10 跨配置实机验收与 Win11 兼容交付

**本轮范围。** 用户决定先在两台 Windows 10 电脑上验证，暂不安排 Windows 11 实机测试；Win11 仍是兼容目标。两代系统共用 APO/DSP、设备相对注册和运行时控制，但不能共用一个 APO INF 类：微软要求 Windows 10 使用 `SoftwareComponent`，Windows 11 21H2（build 22000）及以后使用 `AudioProcessingObject`。因此按 OS 保留两种驱动包配置，并以同一份音频处理实现和 `HKR` 隔离注册设置为共同基线。不要为追求单 INF 而把一个类强行用于两代系统。[微软 APO 部署类别要求](https://learn.microsoft.com/en-us/windows-hardware/drivers/dashboard/deploying-audio-processing-objects) · [微软 APO 的 HKR 注册说明](https://learn.microsoft.com/en-us/windows-hardware/drivers/audio/implementing-audio-processing-objects)

**下一步。** 先取得 Win10 `.14` 的 schema 2 基线并与现有 LTSC 清单比较；只依据确切 PnP ID、驱动和效果链证据调整包 profile。随后完成安装/恢复日志的离线故障场景覆盖，再在原值明确且有可恢复镜像的单端点测试系统上评估首次写入。当前 Realtek 的旧 R6 问题只影响该机器的安装资格，不得通过覆盖原值来绕过。

#### 已有签名制品与预检结果

使用分支 `31f9fab` 工作树下已有的 Release 管理器和 APO DLL 副本。旧候选目录的 DLL 与当前 Release 哈希不同，本次先签当前 DLL，再用 WDK `10.0.26100.0` 为两个系统分别生成并签署扩展 CAT 和组件 CAT。每个 ZIP 含管理器、`apo-packages/` 下的两个 INF、两个 CAT、一个 DLL，以及公开证书和 `SIGNING-REPORT.json`。制品保存在本地 `build-vs-verify/apo-test-signed/31f9fab-win10-win11-20261122/`。

| 目标与组件类 | 实验签名 ZIP | ZIP SHA-256 |
| --- | --- | --- |
| Win10 x64 · `SoftwareComponent` | `MeetingAudioNormalizer-APO-Win10-x64-TEST_ONLY.zip` | `A1957C5C7176F3733D5CD4A6EFE2D2C27BA010023C5AEF22BEE7902190D691CE` |
| Win11 x64 · `AudioProcessingObject` | `MeetingAudioNormalizer-APO-Win11-x64-TEST_ONLY.zip` | `981A8AD47B925926ADD82C368616FB61E3C296799808FB065D57585C39936D5E` |

签名使用本机已有的 `Meeting Audio Normalizer APO Local Test` 自签证书，无外部时间戳，有效期至 2026-12-23。19044.7846 签名机原已信任此证书。每套制品的 EXE、DLL 和两个 CAT 均通过 `SignTool verify /pa`，两个 INF 和 DLL 均通过指定 CAT 的成员校验。交叉使用另一代系统的组件 INF 被拒绝。两套 INF 也通过各自的 `InfVerif /w` 规则。Win11 制品的这些结果取自签名机，Win11 系统运行结果仍待采集。

**签名预检语义与剩余门禁。** 微软说明：对于非 WHQL、但具有有效 Authenticode 签名且发布者证书位于 Trusted Publishers 中的 INF，`SetupVerifyInfFileW` 会返回 `FALSE / 0xE0000241`；该码表示发布者已受信，不代表签名被拒绝。代码现将它分类为 `TrustedPublisherAuthenticode`，随后继续核对签名 CAT 路径及 INF/CAT 摘要；`0xE0000242`（发布者信任未建立）和其他错误仍拒绝。此分类不证明目标系统允许驱动安装；包暂存和父设备安装仍由 Windows 策略裁决。当前未执行 `SetupCopyOEMInfW`、`DiInstallDevice`、驱动安装或 AudioDG 验收。[SetupAPI Authenticode 返回语义](https://learn.microsoft.com/en-us/windows-hardware/drivers/install/using-setupapi-to-verify-driver-authenticode-signatures) · [INF 附加签名属性](https://learn.microsoft.com/en-us/windows-hardware/drivers/install/inf-signatureattributes-section)

#### 从一台机器扩展到一类配置

1. **在每台电脑生成只读设备清单。** 已新增普通权限工具 `meeting_audio_device_baseline.exe <output.json>`，清单用 `P01`/`C01` 等别名记录 OS build/架构、端点方向/友好名/类型/状态/default roles、活动端点 mix format、Windows System Effects 开关、效果链状态和引用数量、完整 PnP 音频祖先链硬件/兼容 ID、驱动 provider/version/INF，以及本产品组件状态。共享报告结构不含完整 endpoint ID、PnP instance ID、容器 GUID、事务 GUID 或注册表原始字节；不可读取字段保留空、`unknown` 或 `null`，PnP 整组快照不可用时附通用告警。报告仍需由测试人员审阅友好名称后再跨机分享。
2. **让选择器和管理器选择同一份包。** 先按 OS、原生架构筛选，再按已验证的父设备硬件 ID、驱动版本范围及播放模式匹配。用受版本控制的适配记录同时约束 INF 模型表、GUI 展示和管理器二次预检。匹配唯一才列出可请求的安装操作。新型号或驱动更新超出范围时显示具体缺项，保留可用的会话均衡和 0 dB 补偿。换机后重新选择端点。当前父设备预检代码列出 3 个精确硬件 ID（`HDAUDIO\FUNC_01&VEN_10EC&DEV_0298&SUBSYS_10280774、HDAUDIO\FUNC_01&VEN_8086&DEV_280B&SUBSYS_80860101、HDAUDIO\FUNC_01&VEN_10DE&DEV_0083&SUBSYS_102807C0`）及 3 个候选兼容 ID（HDAUDIO audio-function、INTELAUDIO audio-function、Bluetooth A2DP Sink）；候选项只说明包模型可匹配，不代表驱动、系统或 APO 运行已通过。通用 USB Audio Class ID 已因 Inf2Cat B2.6.4.9 的 VID/PID 匹配要求从扩展包和可安装候选中撤回；需采集目标设备基线后再增加具体 VID/PID profile。所有 profile 均须逐项完成对应 OS/架构的包签名、设备安装、效果链隔离、增益和恢复验收。[当前硬件匹配](../src/audio/apo_component_preflight.cpp) · [扩展 INF 模型表](../packaging/system_gain_apo/AudioDeviceExtension.inf)
3. **共用运行实现，分目标交付驱动包。** 本轮在 Windows 10 x64 实机验证 `SoftwareComponent` 配置，优先覆盖 build 19044/19045 与不同厂牌或音频驱动；Win11 x64 的兼容包保留 `AudioProcessingObject` 类，最低目标 build 22000，当前只做包规则和静态检查，不安排实机验收。管理器必须按目标 OS、原生架构和经记录的父设备硬件 ID 选择匹配包，不得交叉安装另一代系统的 INF。共享 APO DLL、DSP 与设备隔离注册采用 Win10 1809 起支持的 `HKR` 模式。Windows Update 发布标签需分别设 OS 上下界。修改 INF、DLL 或硬件范围后重新生成 CAT、签名并登记哈希；相同已验证组合可在多台同配置设备复用。其他架构待有对应样机后再纳入。[微软分系统部署要求](https://learn.microsoft.com/en-us/windows-hardware/drivers/dashboard/deploying-audio-processing-objects) · [微软组件化 APO 注册要求](https://learn.microsoft.com/en-us/windows-hardware/drivers/audio/implementing-audio-processing-objects)
4. **按实际播放路径决定能否补偿。** 在目标端点检查共享模式、媒体/通信模式、增强开关、回调及增益前测量。Win10 19044/19045 先实测进程回环能力，该 API 文档给出的最低 build 为 20348。如果失败，拟用逐端点会话枚举和会话峰值核实只有目标进程树在发声，再从同一 APO 读取增益前 RMS/LUFS。峰值只用于识别活动。同端点混音来源、路由或测量不确定时即撤回增益。OEM、Equalizer APO 和蓝牙模式需分配置核实效果顺序、单一增益级和可恢复性。[进程回环要求](https://learn.microsoft.com/en-us/windows/win32/api/audioclientactivationparams/ns-audioclientactivationparams-audioclient_process_loopback_params) · [Windows 音效放置位置](https://learn.microsoft.com/en-us/windows-hardware/drivers/audio/audio-processing-object-architecture)

**Win11 首次实机验收时的补充核对（本轮延期）。** 两份组件 INF 都匹配 `SWC\VEN_MAN&CID_SYSTEM_GAIN_APO`。微软的 SysVAD 源文件同样用 `SWC\` 匹配 `AudioProcessingObject` 类，而实现指南的示例写作 `APO\`。取得 Win11 样机后，记录扩展实际创建的子设备硬件 ID、类 GUID、父实例和最终绑定的 INF，与目标包逐项比对。若类或绑定有误，记录 SetupAPI 选包日志，再修改对应包并重新签名。[SysVAD 组件 INF](https://github.com/microsoft/Windows-driver-samples/blob/main/audio/sysvad/TabletAudioSample/ComponentizedApoSample.inx) · [AddComponent 硬件 ID 规则](https://learn.microsoft.com/en-us/windows-hardware/drivers/install/inf-addcomponent-directive) · [APO 注册示例](https://learn.microsoft.com/en-us/windows-hardware/drivers/audio/implementing-audio-processing-objects)

#### 实施顺序、负责人和进入下一步的证据

**实验室先行。** 有可还原的专用系统、设备负责人的授权及适用的 Windows 测试签名策略时，可先用本轮制品开发只读的测试包验证。在独立实验版本中，同时核对项目测试公钥、证书链、CAT 来源和成员、签后哈希，以及该机驱动策略对测试包的结论。仅凭 `0xE0000241` 或一次 `/pa` 通过都不足以放行写入。系统接受该包、设备基线通过且回退已演练后，才进入单端点实验。若 Windows 或受保护 AudioDG 拒绝，记录具体返回码，改用微软返回的制品再试。日用系统维持日常安全配置。[微软驱动测试签名](https://learn.microsoft.com/en-us/windows-hardware/drivers/install/test-signing-driver-packages)

**普通电脑发行。** 由项目发行方或获授权的 OEM 合作方集中送签，用户只需选择已适配设备。尚无账户时，发行负责人先完成组织认证、Hardware Developer Program 注册和 EV 证书关联。每份 OS 提交 CAB 内为扩展包与组件包各建一个子目录，各放配套 INF 和 CAT，组件附本次 DLL 和 PDB。微软返回件可能替换 PE 签名并重建 CAT，交付时据此重新验签和计算摘要。[注册硬件开发者计划](https://learn.microsoft.com/en-us/windows-hardware/drivers/dashboard/register-for-the-hardware-program) · [微软送签文件要求](https://learn.microsoft.com/en-us/windows-hardware/drivers/dashboard/code-signing-attestation)

| 顺序 | 负责人及拟做的工作 | 通过标准与失败处理 |
| --- | --- | --- |
| 1 · 开发及包预检 | 开发者把候选包、实验签名包和微软返回包的清单分开。对每份包报告 OS/架构、INF 模型和类、CAT 成员、实际签名者、原生校验返回值。GUI 和管理器用同一判定。 | 本批测试签名准确显示“本地实验签名”。篡改文件、错用另一系统的组件或发布者不符均停止。`0xE0000241` 单独作为诊断信息。供普通电脑使用的路径继续要求目标系统接受驱动签名。 |
| 2 · 实机写入前的修复 | 暂存器现已核对 `SetupCopyOEMInfW` 返回的完整 Windows INF 路径并提取 `oemN.inf` 文件名。提权管理器新增 `--restore {endpoint-guid}` 与 `--resume-restore {restore-guid}`：只接受受保护日志中唯一且已完成的端点安装，重新读取组件/端点身份，生成独立恢复写前日志，并逐值核对后恢复原 FxProperties；APO 设备选择器提供单端点恢复入口。 | 新的命令解析、假设备恢复引擎和隔离 GUI 空选择安全门通过；管理器目录扫描及真实 Win32 执行尚未做安装态验收。此恢复只处理单端点效果链，不卸载共享软件组件或 Driver Store 包；只有先实现可靠的跨端点引用计数和组件移除恢复事务，才能安全移除共享包。后续需对目录扫描/并发日志、两设备共用父组件、中断续办、第三方改值及失败回滚补充离线测试，再用隔离设备验收。遇到歧义就保留日志。[暂存代码](../src/audio/win32_apo_pnp_package_stager.cpp) · [微软返回值说明](https://learn.microsoft.com/en-us/windows/win32/api/setupapi/nf-setupcopyoeminfw) · [管理器请求协议](../src/audio/apo_install_manager_request.cpp) |
| 3 · 签名交接（与前两项并行） | 开发者冻结提交和 Release 输入哈希，分别备好 Win10、Win11 的扩展/组件目录、PDB、WDK 日志和送签 CAB。发行负责人使用已注册的 Hardware Dev Center 组织账户及关联的有效 EV 证书提交。开发阶段可申请 Microsoft attestation 测试签名并核对所需 PETrust。正式发行走相应 HLK/WHCP 测试与 dashboard 签名。独立管理器 EXE 另用目标 Windows 信任的发行代码签名证书和 RFC 3161 时间戳签名。 | 收回提交 ID、签后 DLL、两个微软 CAT、管理器和时间戳记录。以签后字节重建清单，用每代目标系统默认信任策略分别验签、核对 CAT 成员及 PETrust，并通过管理器只读预检。若某项签名属性未签发，按微软要求补相应 HLK 功能测试。缺少发行身份时可继续前两项，正式设备资格留待返回件。私钥由签名方保管。[账户与证书要求](https://learn.microsoft.com/en-us/windows-hardware/drivers/dashboard/code-signing-reqs) · [测试签名与 WHCP 的适用范围](https://learn.microsoft.com/en-us/windows-hardware/drivers/dashboard/driver-signing-offerings) · [CAB 提交与返回文件](https://learn.microsoft.com/en-us/windows-hardware/drivers/dashboard/code-signing-attestation) |
| 4 · 取得可回退的实机基线 | 测试人员优先使用独立电脑，或在现有硬件上使用与日用系统隔离的干净测试盘。核实目标与对照输出、驱动版本、原厂效果链、系统音量/静音、Enhancements、Secure Boot/代码完整性策略及恢复镜像。现有 Realtek 的 M0 快照记录的是旧 R6 引用已经存在时的状态。 | 父设备、端点和效果链可唯一对应，安装预检就绪。要恢复现有系统时，先从原 R6 事务取得操作前快照，在测试副本比对 OEM 和 Equalizer APO 原值、类型及顺序。无法证明原值时转用干净测试系统，该项保留 `INCONCLUSIVE`。 |
| 5 · 安装、发声、撤销 | 测试人员只勾选一个合格播放端点，留一个未勾选端点作对照。记录父事务和逐端点日志。以固定低电平声源先跑 0 dB 透传，再经 GUI 运行“会话实读 50%→100%→补偿→停止”。覆盖另一个应用发声、静音、拔出设备及失联。最后移除并回读端点和包状态。 | 同一端点回调与测量序号持续增加。第 7 节的 0/+6/0 dB 三段各稳定采样 ≥3 秒，独立下游测量升幅为 +6 ±1 dB，撤回偏差与未选端点变化均 ≤1 dB。会话到顶前补偿为 0 dB，峰值限幅 ≤0.98，默认路由、系统音量/静音及原有效果链恢复符合基线。若仅有自报增益，增益栏记 `INCONCLUSIVE`。 |

#### 首批物理设备矩阵与发布判定

本轮只登记 Windows 10 实机。每行都要求真实输出和至少一个未选中的对照端点；第二台电脑应优先补足不同厂牌、芯片组或音频驱动栈。Windows 11 不作为本轮设备验收门槛。

| 系统和样机 | 目标输出 | 重点对照 |
| --- | --- | --- |
| Win10 LTSC 21H2，19044，当前笔记本 | 已取基线的 Realtek 0298；另以 NVIDIA HDMI 作未选对照 | 首先厘清旧 R6/OEM 链恢复来源；该设备当前仍不满足安装就绪门槛 |
| Win10 `.14`，版本/厂牌/音频栈待采集 | 运行 schema 2 基线后，从确切 PnP 硬件 ID、驱动版本及实际输出中选目标 | 比较与首台机器的父设备 ID、驱动模型和效果链；不因名称相同就复用 profile。当前 SSH 网络可达但认证被拒，尚无该机基线 |

首轮 Win10 发布表按“OS build + 原生架构 + 硬件 ID + 驱动范围 + 模式/格式”列出结果。只有两台不同配置 Win10 电脑上相应组合完成**安装、回调、独立增益、隔离、恢复**五项 `PASS`，才对该组合声明跨机覆盖；当前支持声明仍以实际通过的硬件和驱动范围为准。Win11 的静态包检查不能替代 Win11 实机验收，因此对应条目保持 `NOT_RUN`，不得写成已验证支持。旧 build、ARM64/x86、虚拟输出、RAW/独占/硬件卸载和未验证驱动分别列出结果。捕获端点只读。需要人工操作时交付本次提交/包摘要、脱敏端点代号、操作顺序和报告表，收到对应尝试的日志、测量与恢复结果再推进。[Win10 版本对照](https://learn.microsoft.com/en-us/windows/release-health/release-information) · [Win11 版本对照](https://learn.microsoft.com/en-us/windows/release-health/windows11-release-information)

## 8. 当前实施记录

2026-11-21 M0 基线数据已采集，但 APO 安装就绪结果为 `INCONCLUSIVE`：用户提供的截图显示 Windows 10 Enterprise LTSC 21H2，OS build `19044.7846`；默认输出为 `Speakers/Headphones (Realtek Audio)`，Microsoft 驱动日期 `2019-12-06`、版本 `10.0.19041.1`；系统音量为 100%。Equalizer APO 1.4.2 的设备选择器已选中 Realtek，设备测试在预混合和混合后检查均显示通过。NVIDIA High Definition Audio 的 DigitalOutput 作为对照端点。当前终端只读枚举与设备名称一致，并确认 Realtek 端点存在已有 Equalizer APO `FxProperties` 及其 Child APO 备份项；完整注册表值快照留在本地忽略目录 `build-vs/apo-m0-baseline-20261121.json`（SHA-256 `3A499F595E8C78466A9CDE28AB90A0D19A8F122306ABBAAE4E08D7BBEDF768A0`），没有提交端点 GUID 或原始快照。进一步检查发现 CompositeFX 属性仍引用旧 R6 CLSID `{743DBBC0-7F11-4AC0-9D8E-77841AC10A01}`，但当前 HKLM COM 和 AudioEngine 注册中均无该 CLSID；这与目标端点已有 Equalizer APO 链同时存在。本产品的全局 AudioEngine 项存在，但对应 COM 类注册不完整；只读检查未更改现有加载策略。截图中的 Equalizer APO 自检不验证旧 R6 引用是否可恢复，也不验证本产品 APO，因此必须由安装预检拒绝自动覆盖。此基线不代表本项目 APO 已安装、加载或通过增益测试。

2026-11-21 已完成 M1 离线代码切片：会话音量到顶回读、多会话/静音保护、APO 补偿默认关闭与 0 dB 撤销；接入版本化共享控制块、端点槽位、增益前 RMS/Momentary LUFS 计量、租约和 APO 失联回退；构建独立的 Windows APO DLL，并保留精确 unity 透传。

后续主窗口代码已增加活动播放端点枚举和选择、完整 endpoint ID 预设保存、按所选端点枚举会话、APO 控制租约与状态显示。M2 预检只读所选播放设备的 `FxProperties`、本产品的机器级 COM/AudioEngine 注册，以及现有未签名 APO 加载策略；不会写注册表或更改策略。当前全局注册预检只代表旧式 EAPO 兼容路径的就绪情况，不等于 Windows 组件化 APO 包已安装。端点预检覆盖历史单值、流效果、模式效果、端点效果以及硬件卸载的 legacy/CompositeFX 播放槽；只接受本产品 APO 在 endpoint EFX 中恰好出现一次，其他位置的产品引用、未知 APO 并存、旧 R6、无效链或不完整的全局注册都会锁住补偿。预检按设备选择/手动刷新更新，不在控制器定时器中反复读注册表。正增益仍需会话实读到顶、控制器确认存在剩余缺口、端点回调和新测量有效、同端点没有其他活动声音；人声频段分析启用时因计量口径不一致而保持 0 dB。APO 正向目标采用设备增益前测量，数字处理上升斜率为 3 dB/s、回退为 12 dB/s，峰值上限为 0.98。异常、停止和控制租约释放都会撤销增益命令。

本轮全局注册门禁改动后的 Debug/Release 构建均通过；新增 APO 预检分类回归用例随全量 CTest 在 Debug、Release 均通过（各 11/11），Release CLI `self-test` 通过。此进展仍不能视作 M2/M3 完成：主窗口端点下拉框用于选择本次均衡目标，不是 APO 安装选择器；仓库还没有设备安装/恢复管理器、正式 INF 包或签名流程。没有安装器时，若所选端点没有有效 APO 回调，补偿保持 0 dB。M0 目标 Realtek 设备当前已存在第三方 Equalizer APO 处理链，并有无法解析的旧 R6 CompositeFX CLSID；安装管理器必须先将此类状态标记为“恢复待处理”并拒绝写入。Equalizer APO、原厂效果链的共存与恢复及本项目 APO 声学增益仍为 `NOT_RUN`，没有任何硬件设备获得本项目支持声明。

2026-11-22 完成设备选择器 UI 切片：主窗口新增“APO 设备...”入口；选择器按播放设备、捕获设备和当前未枚举的已保存设备分段，展示连接器/设备类型、友好名、默认角色与状态。端点来自 MMDevice 全状态枚举，读取 FormFactor 和 ContainerId；捕获端点只读，禁用/未连接端点、旧 R6 引用及未验证的既有效果链不能新增选择。多选使用完整 endpoint ID 持久化到版本 11 设置；重新枚举不到的设备可在选择器里取消。选择结果作为本地目标偏好，不声称 APO 已安装，也不改动设备或注册表。主窗口补偿门禁现在还要求当前输出端点在该选择列表中。真实窗口只读核对显示用户的 Realtek 项被旧 R6 恢复门禁拦住，选择器没有保存任何设备变更；因此 M0 安装结论保持 `INCONCLUSIVE`，未做 APO 安装或音频增益验收。Debug/Release 构建通过，CTest 两种配置各 `11/11`，Release CLI `self-test` 通过。

2026-11-22 完成 M2 离线恢复事务规划切片：新增三份端点 `FxProperties` 快照的纯规划函数，逐值判断原始值、产品记录写入值与当前值；仅当产品拥有的当前值仍与记录写入一致时，才生成 compare-before-write 恢复项。第三方新增值保留；产品拥有值被外部改写、端点身份不一致或快照无效时拒绝整份计划；由本事务创建的键只标记为“值恢复后且确认键为空才可删除”。应用阶段必须重新核对键状态与每个当前值。本切片只有快照和合成用例，不包含注册表应用器、持久日志、安装/卸载或设备操作。Visual Studio x64 Debug/Release 构建通过，CTest 两种配置各 `11/11`，Release CLI `self-test` 通过。实际 M2 安装仍受未解析的旧 R6 Realtek CompositeFX 链、产品 COM 注册不完整及正式 INF/签名包缺失阻挡；未操作音频设备或注册表。

2026-11-22 按微软组件化 APO 部署模型补入 Win10 `SoftwareComponent`、Win11 `AudioProcessingObject` 及 HDAUDIO/INTELAUDIO/Bluetooth A2DP 候选扩展 INF，并新增包源静态检查和 WDK 包构建脚本。组件使用设备相对 `HKR` COM/AudioEngine 注册；不再把机器级全局 COM 注册作为正式组件包的部署依据。通用 USB、Bluetooth HFP、虚拟输出及每个硬件/驱动组合仍未验证；泛化扩展包的实际 PnP 影响面、端点隔离、设备事务和 GUI/安装器接入仍待实现。构建脚本只向忽略的 `build-vs` 生成无签名候选包，不执行安装或安全策略变更。`InfVerif` 与 `Inf2Cat` 对 Win10/Win11 两套候选均通过并生成 CAT；Visual Studio Debug/Release 构建通过，CTest 两种配置各 `12/12`，Release CLI `self-test` 通过。候选目录为 `build-vs/apo-component-packages/20261122-033849/`，CAT 未签名。当前运行时门禁仍依赖旧式全局注册，尚未接入组件包状态和持久安装事务；正式签名和实机验收未完成。

2026-11-22 完成 M2 组件化 APO 只读预检接入：通过 MMDevice endpoint GUID 查找当前 `AudioEndpoint` PnP 节点，再沿父链关联 HDAUDIO、INTELAUDIO 或 Bluetooth A2DP 音频设备，只接受该父链下唯一且已启动的产品组件。预检核对 Windows 10 build 19041+ 的 `SoftwareComponent`、Windows 11 build 22000+ 的 `AudioProcessingObject`、产品硬件 ID 与驱动版本；不写注册表、不安装驱动。主窗口正增益门禁现在允许符合组件包预检的设备路径，并保留既有全局注册作为旧式兼容回退；两者都仍要求所选端点 FxProperties 恰有一个本产品 EFX 引用、设备被用户选择且运行时回调/计量门禁有效。为遵守 HKR 隔离注册的 CLSID 独立性，组件包改用独立于旧式全局 APO 的 CLSID；扩展 INF 将该 CLSID 作为 `REG_MULTI_SZ` 写入 Composite EFX。组件状态只证明 PnP 结构、启动状态和部分包元数据，不证明 AudioDG 已加载或实际增益；`DriverInfPath` 当前只检查非空，尚未完成已发布 INF 的哈希/签名/事务来源认证。

Release GUI 的只读检查关联到当前 Realtek 默认端点及受支持音频父链，显示本项目组件尚未安装；端点效果链仍因旧 R6 引用待恢复而锁定补偿。设备选择器列出 18 个播放端点和 13 个捕获端点，说明保存只记录设备选择，本轮取消关闭且未保存任何改动。Visual Studio x64 Debug/Release 构建通过，CTest 两种配置各 `12/12`，Release CLI `self-test` 通过。没有安装 APO、写设备注册表或启动实际增益；旧 R6 FxProperties 恢复、实际注册表/驱动事务执行器、驱动包签名与 AudioDG/声学验收仍待完成。

随后按微软样例修正包绑定：扩展 INF 通过 `PKEY_CompositeFX_EndpointEffectClsid` 将新的组件化 CLSID 写入 Composite EFX `REG_MULTI_SZ`；APO DLL 的类工厂、`GetRegistrationProperties` 和 `Initialize` 按请求的 CLSID 区分旧式全局与组件化实例。旧 CLSID 继续用于全局兼容路径，端点预检将两者识别为本产品，但多个产品引用仍会锁定。包源静态检查通过；WDK `InfVerif` 和 `Inf2Cat` 对 Win10/Win11 候选均无错误或警告并生成无签名 CAT，输出位于 `build-vs/apo-component-packages/20261122-042502/`。修正后的 Visual Studio Debug/Release 构建和 CTest 各 `12/12` 通过，Release CLI `self-test` 通过。微软文档指出组件化 APO 需使用独立 CLSID，并以 Composite EFX 多字符串记录效果列表。[组件化 APO 注册与 CLSID 要求](https://learn.microsoft.com/en-us/windows-hardware/drivers/audio/implementing-audio-processing-objects) · [Composite EFX 属性定义](https://learn.microsoft.com/en-us/windows-hardware/drivers/audio/pkey-compositefx-endpointeffectclsid)

2026-11-22 增加 M2 离线写前事务日志：二进制日志包含 schema/revision、事务与关联恢复事务 ID、端点及 PnP 端点/音频父链/组件身份、OS build、已发布 INF/CAT 摘要、完整原始 `FxProperties` 值类型与字节，以及逐项期望前值/目标值和状态。保存使用排他锁、递增 revision、CRC32、写穿临时文件和同目录原子替换；损坏日志、事务 ID 不匹配或旧 revision 均拒绝覆盖。每项系统修改必须先保存 `IntentDurable`，再由未来执行器写入，并在读回目标状态后保存完成记录。重启恢复计划按同一端点、PnP 父链、组件实例/硬件 ID、已发布 INF、驱动版本和系统版本核对，只允许对照前值重试、对照目标值补记完成，其他状态均冲突停机且可写入持久冲突记录。新增恢复日志构造器复用逐值恢复规划并保留第三方值；组件预检快照现暴露端点实例 ID 和最近的受支持音频父设备实例 ID。日志 CRC 只用于检测意外损坏，不提供防篡改或签名证明；未来提权管理器仍须使用管理员保护目录，独立验证已签名 INF/CAT 的签名和摘要，并在每次写入前重读注册表。此切片没有注册表写入器、PnP 安装/卸载调用或 GUI 安装入口；本轮没有安装 APO、写系统注册表或改变设备状态。新增事务日志离线用例覆盖序列化往返、校验和损坏、递增 revision、写入前/后的崩溃判定、恢复日志构造、第三方值保留、PnP 父设备不匹配和外部改值冲突。Visual Studio x64 Debug/Release 全量构建通过，CTest 两种配置各 `13/13`，Release CLI `self-test` 通过。重开 Release GUI 后仍只读显示 Realtek 旧 R6 引用待恢复、组件未安装和补偿锁定；未保存选择或更改设备设置。

2026-11-22 增加逐值写前事务执行协调器。每次最多处理一项；安装侧先由存储适配器核验包，再保存 `IntentDurable`，之后才调用 compare-before-write 接口，并重新捕获端点快照，只有目标值读回一致才保存 `Applied`。重启后只接受磁盘日志中相同事务、revision 和阶段的持久意图；设备仍是精确前值时可重试，已经是目标值时只补完成记录，设备/PnP 身份变化、外部改值或包验证失败会持久化冲突。写入调用失败会重新读回，区分“未变，可重试”“已生效，可补记”和“状态不符，冲突”。恢复侧沿用相同步骤，但不要求安装包仍在。新增内存假设备测试覆盖意图先持久化、前值重试、目标值崩溃恢复、恢复写回、不合格包、外部改值、写入失败及日志不能落盘时不调用写入器。当前只实现了事务协调与接口契约；真实 Win32 适配器仍须在单次注册表写操作前重枚举身份、比较精确键和值，并独立验证已发布 INF/CAT 的签名和摘要。Visual Studio x64 Debug/Release 全量构建通过，CTest 两种配置各 `13/13`，Release CLI `self-test` 通过；Release GUI 已重新打开，只读状态仍为旧 R6 引用待恢复、组件未安装、补偿锁定。本轮没有触达真实设备或系统注册表。

2026-11-22 增加 APO 组件安装影响范围的只读预检：一次 PnP inventory 可计算所选端点最近受支持音频父设备下的 `AudioEndpoint` 实例。父设备下多个端点时标记 `SharedAudioParentScope`，父链枚举不完整时标记 `EndpointScopeUnknown`；这两类端点不能新增为增益目标，正增益门禁保持锁定。设备选择器对所有活动播放端点复用同一 PnP inventory，并要求 FxProperties 状态、组件支持状态和设备范围构成允许的组合；旧版全局路径仅在已注册且策略允许时保留其兼容选择条件。当前 Release GUI 的 Realtek 父设备枚举到 2 个端点，且旧 R6 引用仍待恢复，界面显示安装隔离未验证、补偿锁定；设备选择器只读打开后取消，没有保存选择。新增离线测试覆盖共享父设备、多端点、范围未知及选择组合策略。Visual Studio x64 Debug/Release 全量构建通过，CTest 两种配置各 `13/13`，Release CLI `self-test` 通过；没有安装驱动、修改设备注册表或改变音频设备。

2026-11-22 按 Equalizer APO 的端点关联方式修正组件包：其开发文档说明 APO 关联写在被选中的 Render endpoint GUID 下 `FxProperties`；候选扩展 INF 原先把 Composite EFX 关联挂到共享父设备接口，会使同父设备的兄弟端点受到影响。现在扩展 INF 只安装父设备下的 APO 组件，不再自动关联共享效果接口；之后由端点事务按用户选择更新单个 Render 端点。选择器仍因旧 R6 或未知效果链拒绝该端点，但共享父设备本身不再造成误拦。为容忍无关 PnP 节点缺少类别属性，预检现在只在所选端点或其关联 APO 组件类别无法确认时失败。验证：Visual Studio x64 Debug/Release 构建通过，CTest 均 `13/13`，Release CLI `self-test` 通过；包源检查通过，Win10/Win11 候选 `InfVerif` 与 `Inf2Cat` 均无错误和警告，未签名目录在 `build-vs/apo-component-packages/20261122-061047/`。Release GUI 已重新打开；只读选择器显示 18 个播放、13 个录音端点，Realtek 行因旧 R6 链不可选，取消后未保存设备偏好；主界面显示组件尚未安装、增益门禁锁定。没有安装驱动或修改系统注册表；端点事务执行器和 AudioDG/实机增益验收仍未完成。来源：[Equalizer APO developer documentation](https://sourceforge.net/p/equalizerapo/wiki/Developer%20documentation/)。

2026-11-22 增加 `Win32ApoInstallJournalDeviceStore`：实例绑定完整 endpoint ID，并经 MMDevice 核实数据流方向是 Render；只读采集稳定的端点 `FxProperties`、端点 PnP 实例、受支持音频父链、唯一已启动 APO 组件实例、硬件 ID、已发布 INF、驱动版本和系统 build。安装侧包核验通过 SetupAPI 将已发布 INF 映射回 DriverStore 原始 INF，核对原始 INF 名称和 INF/CAT SHA-256，并调用 `SetupVerifyInfFileW` 验证其目录签名。逐项 apply 只支持创建缺失的端点键、按期望前值设置/删除单个值、或在键为空时删除本事务创建的键；执行前重采设备/PnP 身份，注册表写入只定位所选 Render GUID，并保留其他值。FxProperties 有子键、超出日志上限、组件不唯一/未启动、身份变化、前值变化或包摘要/签名不符时拒绝继续。新增离线用例确认空 endpoint ID 和不匹配事务身份在任何设备访问/写入前被拒绝。Visual Studio Debug 全量构建成功；Release 的系统增益库、CLI 与测试目标成功构建；Debug/Release CTest 均 `13/13`，Release CLI `self-test` 通过。完整 Release GUI 链接被当前 GUI 进程占用的 exe 阻止：该程序收到关闭键后按产品行为隐藏到托盘而不退出；因此本轮没有重链 GUI，之后通过单实例入口恢复了可见窗口。本适配器未接入安装 UI/提权安装管理器，也没有被调用，因此不代表当前设备已写入或 APO 已加载。Windows 注册表没有期望值比较并写入的原子 compare-and-swap；外部写入者可在最后一次比对与单项修改之间竞争，现实现缩短该窗口并在后续回读时冲突停机，但仍需在设备验收中确认这一边界。组件移除必须晚于端点恢复，否则组件身份预检会拒绝恢复。没有安装驱动、写注册表或改变音频设备。

2026-11-22 增加单端点安装事务日志构造器：只接受有效且一致的 Render endpoint ID/GUID、已启动且版本和硬件 ID 匹配的组件快照、非空 INF/CAT SHA-256，以及已有 FxProperties 且无旧 R6/未验证效果链的端点。构造器保留完整原始 FxProperties 快照，并生成单项 Composite EFX REG_MULTI_SZ compare-before-write 操作；空的既有 EFX 值会作为精确前置值记录，缺失 FxProperties 或旧 R6 链拒绝生成日志。该纯逻辑函数不写文件或系统状态，未来调用方仍须在执行器前持久化日志。新增离线测试覆盖首次链接、空值替换前置条件、旧 R6 拒绝和缺失键拒绝。本轮未做设备或系统注册表操作。

2026-11-22 增加父设备共享组件生命周期规划器：以完整 Render 端点 inventory、父设备实例 ID、每个端点的效果链可知性、产品 EFX 链接及其可恢复性、目标勾选状态和组件包身份为输入，规划“先安装父组件、逐端点链接”“逐端点恢复后最后移除共享组件”或无操作。缺少父设备下任一 Render 端点、端点身份重复/不一致、效果链未知、产品链接无法恢复、或组件包身份不匹配时拒绝生成变更计划。规划器是纯逻辑函数，尚未连接设备枚举、日志执行器、PnP 安装器或选择器，也不构成设备安装验证。新增离线用例覆盖单端点、多端点共用组件、移除顺序、范围不完整和外部改链冲突；本轮不触碰设备、驱动或系统注册表。

2026-11-22 候选包构建现在生成 `APO-PACKAGE-MANIFEST.json`，记录 Windows 10/11 配置、最低 build、组件类、组件硬件 ID、APO CLSID，以及 Extension/组件 INF/CAT 和 DLL 的 SHA-256；`SHA256SUMS.csv` 同时包含清单本身。新增清单校验器检查 schema、文件名安全、文件集合、INF/CAT 角色、摘要和 CSV 一致性，并显式拒绝把 unsigned candidate 误标为已签名。WDK 对两套 INF 的 `InfVerif`/`Inf2Cat` 均无错误/警告，两套生成包的清单校验通过。清单哈希只证明包与自身清单一致，不证明签名可信；没有暂存/安装驱动、改系统安全策略或 AudioDG 验收。

2026-11-22 增加独立的 PnP provisioning 写前事务日志与 focused tests。每个事务绑定一个受支持音频父设备、该父设备下明确选择的 Render endpoint ID/GUID/PnP 实例，以及 Extension 与 APO 组件包的 INF/CAT 哈希；仅接受 Windows 10 build 19041–21999 或 Windows 11 build 22000+ 对应 profile，且包观测必须由调用方预先确认是精确、可信的已签名包并与事务哈希一致。固定操作顺序为“暂存 Extension 包、暂存组件包、按父设备应用 Extension”；每项必须先保存 `IntentDurable`，再调用未来的 PnP API，随后读取新快照确认状态并保存完成记录。恢复时，未知快照要求重新读取，父组件尚未启动时等待重新枚举，身份/包冲突进入 Conflict；日志保存使用独立格式标识、CRC、排他锁、递增 revision 和同目录原子替换。离线用例覆盖有序操作、崩溃前后判定、INF/CAT 哈希错配、父设备不匹配、未知/不可信包、未启动组件等待、捕获端点拒绝、序列化往返、CRC 损坏和 revision 防回退。Visual Studio Debug 全量构建通过，Debug/Release CTest 各 `15/15`；Release 系统增益库、PnP 日志测试、APO DLL、CLI 与 tone source 构建通过，Release CLI `self-test` 通过。Release GUI 未重链，以保留已打开窗口。第三步目前只是语义操作：微软文档说明 `DiInstallDevice` 可安装指定设备的预暂存驱动，而 `DiInstallDriver` 会对所有匹配设备安装；必须先证明扩展 INF 能按选中父实例安全应用，或将包限制到已验证的 OEM HWID/CHID，否则不能接入设备选择器。现有跨 HDAUDIO/INTELAUDIO/Bluetooth A2DP 的宽泛 INF 只是候选，不代表可正式发布。当前没有 SetupAPI/PnP 暂存、安装或卸载调用，也没有设备或注册表写入；下一步先验证实例级 PnP 安装模型，再实现真实包暂存与目标设备安装器。[SetupAPI 安装函数范围](https://learn.microsoft.com/en-us/previous-versions/windows/drivers/install/functions-that-simplify-driver-installation) · [Extension INF 匹配规则](https://learn.microsoft.com/en-us/windows-hardware/drivers/install/using-an-extension-inf-file)

2026-11-22 收紧父设备安装的驱动身份门禁：事务日志 schema/file format 升为 v2，并记录所选音频父设备当前基础驱动包的 INF/CAT 名称与 SHA-256。写日志和恢复到第三步都必须取得调用方已验证签名与哈希的精确可信观测；未知、不同或不可信的基础驱动身份会拒绝继续。未来适配器的候选 API 是 `DiInstallDevice`：必须传入所选父设备的 `SP_DEVINFO_DATA` 和与日志完全匹配的当前基础驱动 `SP_DRVINFO_DATA`；不得传空驱动参数，也不得用面向所有匹配设备的 `DiInstallDriver`。微软文档说明扩展 INF 按硬件/兼容 ID 匹配，并在设备安装时叠加；因此按指定 devnode 重装基础驱动是实例范围的候选路径，但文档没有保证这会按预期重新应用本项目扩展 INF，且已暂存的宽泛 INF 仍可能在其他匹配设备未来安装/更新时适用。新增离线用例覆盖基础驱动未知、哈希变化、路径注入和日志往返。验证：Visual Studio x64 Debug 全量构建通过，Debug/Release CTest 均 `15/15`；Release 仅重建本次 PnP 日志测试目标。没有调用 SetupAPI/PnP 安装、暂存或卸载 API，也没有写设备注册表。仍须先验证目标父设备安装后唯一 APO 子组件确实就绪，并证明其他端点/设备状态未变，再将适配器接入选择器。[DiInstallDevice 文档](https://learn.microsoft.com/en-us/windows/win32/api/newdev/nf-newdev-diinstalldevice) · [Extension INF 匹配与应用规则](https://learn.microsoft.com/en-us/windows-hardware/drivers/install/using-an-extension-inf-file) · [Extension INF targeting rules](https://learn.microsoft.com/en-us/windows-hardware/drivers/dashboard/extension-inf-targeting-rules)

2026-11-22 增加 `ApoPnpProvisionDeviceStore` 与 `ExecuteNextApoPnpProvisionOperation`：执行器每次只推进一项；重试前重新读取磁盘上的同事务、同 revision 写前意图；先核实本步所需包，再持久化意图，之后才调用适配器；调用后重新采集 PnP 快照并按状态记录完成、保留可重试意图或持久化冲突。当前只提供接口，没有接入 Windows SetupAPI/PnP 适配器。新增假存储用例确认适配器调用前磁盘日志已是 `IntentDurable`、按顺序完成三步、暂存失败保留意图、已改变系统状态但回执失败时由读回恢复、包校验失败不调用 apply 且持久化冲突。验证：Visual Studio x64 Debug 全量构建成功，Debug CTest `16/16`；Release 重建执行器和新测试目标，Release CTest `16/16`。没有调用真实设备 API、暂存驱动或写注册表；下一步实现只读包签名/哈希预检和 `SetupCopyOEMInf` 暂存适配器，并继续把第三步保持为未启用，直到选定父设备上的扩展 INF 行为通过受控验收。
2026-11-22 增加 `Win32ApoPnpPackageStager` 与共享包校验器：只读预检要求 INF/CAT 文件名和 SHA-256 与事务一致，并由 SetupAPI 验证 INF 的受信任目录签名；暂存后再把 OEM INF 映射回 Driver Store，复核原始 INF、摘要和签名。暂存调用采用 `SetupCopyOEMInfW`、`SPOST_PATH`、`SP_COPY_NOOVERWRITE`，只把包放入 Driver Store，不对设备安装驱动。现有端点事务包校验也改用共享实现。离线用例构造错误 INF 哈希，确认只读预检拒绝该包。验证：Visual Studio x64 Debug 全量构建成功，Debug CTest `16/16`；Release 重建包校验/暂存代码及执行器测试目标，Release CTest `16/16`。没有调用暂存函数或更改 Driver Store。该适配器尚未接入 PnP 执行器；`SetupCopyOEMInf` 会让包对匹配设备可用，而当前扩展 INF 仍包含宽泛 ID，因此须先收紧/审核目标范围，并在选中父设备与其他匹配设备上做受控对照，再开放安装。[SetupCopyOEMInf 预暂存说明](https://learn.microsoft.com/en-us/windows-hardware/drivers/install/preinstalling-driver-packages) · [SetupCopyOEMInfW 文档](https://learn.microsoft.com/en-us/windows/win32/api/setupapi/nf-setupapi-setupcopyoeminfw) · [Driver Store 与暂存/设备安装的区别](https://learn.microsoft.com/en-us/windows-hardware/drivers/install/driver-store)

2026-11-22 增加 `Win32ApoPnpProvisionDeviceStore` 候选适配器：只读快照绑定事务指定的音频父设备、所有所选 Render 端点、当前基础驱动 INF/CAT 身份、Driver Store 中的 Extension/组件包签名与哈希，以及父设备下唯一 APO 组件状态。暂存操作复用已验证的包暂存器。第三步重新确认父设备仍启动、基础驱动包与事务哈希相同，并把 SetupAPI 驱动列表限制为当前已安装项；只有唯一 INF 候选同时匹配当前已发布 INF 或日志记录的原始 INF、且签名包摘要匹配时，才向 `DiInstallDevice` 传入所选父设备 `SP_DEVINFO_DATA` 和该 `SP_DRVINFO_DATA`。没有空驱动参数、最佳匹配回退或面向所有匹配设备的安装调用。新增离线测试覆盖唯一精确项、空候选、多个候选和 INF 不匹配。Visual Studio x64 Debug 全量构建成功，Debug CTest `16/16`；Release 重建适配器/执行器测试目标，Release CTest `16/16`；Release CLI `self-test` 通过。适配器还未接入主程序安装管理器或选择器，本轮没有调用包暂存、`DiInstallDevice`、卸载或设备/注册表写入。实际扩展 INF 是否会在所选父设备重装时按预期添加唯一组件、其他共享父设备端点是否受影响，以及重启/故障恢复均未实机验证。现有 Extension INF 仍匹配宽泛 HDAUDIO、INTELAUDIO 与 Bluetooth A2DP ID；在签名包目标范围收紧或通过设备矩阵受控验证前，不进入真实安装。当前 Realtek 基线还有未解析旧 R6 CompositeFX 引用，不能用作安装验收设备。[DiInstallDevice 文档](https://learn.microsoft.com/en-us/windows/win32/api/newdev/nf-newdev-diinstalldevice) · [SetupDiBuildDriverInfoList 文档](https://learn.microsoft.com/en-us/windows/win32/api/setupapi/nf-setupapi-setupdibuilddriverinfolist) · [Extension INF 匹配与应用规则](https://learn.microsoft.com/en-us/windows-hardware/drivers/install/using-an-extension-inf-file)
2026-11-22 补齐首次构造 PnP provisioning 事务前的只读入口 `CaptureApoPnpProvisionPreflight`：调用方提供所选父实例、OS build、同父设备下明确选中的 Render 端点，以及 Win10/Win11 包目录；预检从固定 INF 文件读取并验证签名与包哈希，枚举当前父设备的受信任基础驱动包、Driver Store 中的候选包和端点组件状态，再把签名包身份与快照交给既有事务日志构造器。此前事务适配器只能由完整日志构造，而日志构造又要求该快照，首次事务没有自然的初始化入口。新增边界测试拒绝捕获端点、跨父端点和重复端点。Debug 全量构建成功，CTest `16/16`；Release 重建 provisioning 库与聚焦测试目标成功，CTest `16/16`。此入口只读，没有暂存包、重装父驱动、写注册表或连接 GUI。构建脚本当前仍只输出未签名候选包，因此此入口会拒绝当前候选包；没有使用本机证书库中的证书签包或更改信任设置。下一步仍需先取得可由 Windows 正常信任、与目标 OS 匹配且目标范围已审核的签名包，再在安全的非生产设备上验证父设备安装与其他匹配设备隔离，之后才开放安装 UI。当前 Realtek 因旧 R6 CompositeFX 引用仍不适合安装验收。
2026-11-22 收紧初始预检的 OS 包选择：`CaptureApoPnpProvisionPreflight` 现在通过 SetupAPI 读取签名组件 INF 的 `[Version] Class` 与 `ClassGuid`，Windows 10 build 19041–21999 只接受 `SoftwareComponent`，Windows 11 build 22000+ 只接受 `AudioProcessingObject`；跨版本包在枚举设备和构建日志前拒绝。新增解析 fixture 测试覆盖 Win10 接受、Win10 包在 Win11 拒绝及 Win11 接受。Debug 全量构建与 CTest `16/16` 通过，Release provisioning 库/测试目标构建与 CTest `16/16` 通过。签名流程核对微软官方文档：用于测试的 attestation signing 要求 Hardware Dev Center 账户关联 EV 代码签名证书；attestation 本身不是 Windows Certified，也不能面向零售用户发布到 Windows Update；需要 Windows Hardware Compatibility Program 发布时须走 HLK 测试和 dashboard 签名。[微软驱动签名选项](https://learn.microsoft.com/en-us/windows-hardware/drivers/dashboard/driver-signing-offerings) · [Attestation 签名流程](https://learn.microsoft.com/en-us/windows-hardware/drivers/dashboard/code-signing-attestation) · [SetupOpenInfFileW](https://learn.microsoft.com/en-us/windows/win32/api/setupapi/nf-setupapi-setupopeninffilew) · [SetupGetStringFieldW](https://learn.microsoft.com/en-us/windows/win32/api/setupapi/nf-setupapi-setupgetstringfieldw)。没有签包或更改系统信任设置；构建器仍只生成 unsigned candidate。
2026-11-22 将端点效果链恢复门禁前移到首次 PnP provisioning 预检：对事务中每个已选 Render endpoint 只读捕获 `FxProperties` 并运行既有分类器；仅 `ReadyForPackage` 可继续，旧 R6、已存在的未确认 APO、已有产品引用、缺失键或无效数据都会拒绝创建首次安装事务。这样包暂存和父设备驱动重装不会在目标端点恢复基线未知时开始。新增策略测试覆盖 clean、R6、第三方链和空目标集。Visual Studio Debug 全量构建、CTest `16/16` 通过；Release provisioning 库/测试目标构建及 CTest `16/16` 通过。没有调用初始 PnP 预检，不存在可信签名包可供该入口继续，且本轮没有暂存、重装、安装或系统状态写入。主 GUI/安装管理器仍未接入。
补充验证：Release `meeting_normalizer.exe self-test` 在本轮重链后通过。

2026-11-22 为多设备安装事务增加 `GroupApoPnpProvisionTargets`：按音频父设备实例 ID（不区分大小写）将选定播放端点分组，同一父设备下的端点共用一个 PnP provisioning journal，不同父设备分开处理；缺失身份、重复端点、捕获端点和无效 GUID 会拒绝整组输入。离线用例覆盖两个端点共享父设备、跨父设备拆组、重复项及捕获端点拒绝。Visual Studio x64 Debug 全量构建成功，CTest `16/16`；Release 重建 provisioning library 与聚焦测试，完整 CTest `16/16`。本切片只生成内存规划结果，没有接入 GUI、暂存驱动、安装设备或写注册表。

闭环核对：当前 GUI 每轮先读取所选播放设备上的会议会话音量，再把这些实读值交给 `NormalizationEngine::Process`；只有全部活动且未静音的目标会话都已读到会话上限（标量至少 `0.999`，界面显示为 100%）、反馈仍有持续缺口并通过稳定观察门槛，控制器才授权 APO 增益。会话写入没有生效、仅部分会话到顶或无活动可测会话时维持 0 dB。已有 `TestApoCompensationWaitsForSessionVolumeReadback` 覆盖写入后仍未读到上限时不得补偿。此轮只核对现有实现，没有改动运行闭环。

2026-11-22 将父设备分组接入 APO 设备选择器：对已选、效果链干净且组件包目标受支持的活动播放端点，保存后显示待安装端点数和按父设备分组数；旧 R6、其他未验证效果链、未枚举设备不计为可安装目标。Debug 与独立 Release 构建成功，Debug/Release CTest 均 `16/16`，Release CLI `self-test` 通过。新 Release GUI 已编译，但交互验收未完成：旧 `build-vs/Release` 进程仍在运行且没有可访问窗口，GUI 自动化启动新副本时未收到窗口就绪事件。该 UI 仍只保存选择和报告分组，不安装或改动设备；没有进行系统写入。

2026-11-22 增加 `ExecuteNextApoInstallWorkflowStep` 安装编排入口，将父设备 PnP journal 与逐播放端点 FxProperties journal 串成单步、可恢复流程：每次最多推进一项；父设备必须到达 `ComponentReady` 才会接触端点事务；在任何端点写入前，会验证所选 endpoint ID/GUID/PnP 实例、父设备、OS build、组件 INF 与 INF/CAT 摘要均匹配父事务，事务关联 ID 正确，且日志路径和事务 ID 不重复。缺少逐端点持久日志时返回 `AwaitingEndpointJournals`；任一身份不符则在调用设备存储前阻断；全部 FxProperties 操作写入并读回后只到 `ReadyForRuntimeValidation`，不代表 AudioDG 已加载、回调已运行或增益已验证。新增离线假存储测试覆盖三项 PnP 操作优先、组件就绪后仍等待端点日志、关联事务 ID 错配零写入、正确关联日志在持久化意图后执行，以及最终运行时验证门禁。Visual Studio x64 Debug 全量构建与 CTest `17/17` 通过；独立 Release 全量构建与 CTest `17/17` 通过；Release CLI `self-test` 通过。Graphify 已更新。尚未连接选择器、签名包预检入口、提权安装管理器或受保护 ProgramData journal 管理；未暂存/安装/卸载驱动、未写真实设备注册表。下一步需建立持久化的多父设备事务管理器，将只读预检、分组计划、每父事务日志和逐端点日志连接起来，并在任何真实执行入口开放前保留签名包及设备隔离验收门禁。

2026-11-22 增加 `ApoInstallWorkflowJournalSet` 文件存储层：父设备 journal 按规范化事务 GUID 命名，逐端点 journal 按父事务 GUID 与 endpoint GUID 派生独立文件名，不把任何 journal 字符串直接拼成可控路径。只允许在已存在的存储目录中保存；调用方（未来提权安装管理器）必须先创建带机器专属 ACL 的目录。首次创建拒绝覆盖已有日志，恢复时读取父日志并只探测其目标 endpoint GUID 对应的子日志；缺少子日志可继续等待，损坏、身份错配、父事务不匹配或组件包摘要不同则拒绝载入。子日志只有父组件达到 `ComponentReady` 且日志处于全新 `Prepared` 状态时才可创建。多父设备/多端点、缺失子日志、过早建端点日志、重复覆盖和路径注入用例均由离线测试覆盖。Visual Studio x64 Debug 全量构建及 CTest `18/18` 通过；独立 Release 全量构建及 CTest `18/18` 通过；Release CLI `self-test` 通过；Graphify 已更新。该存储层尚未连接选择器、UI、提权边界或实际设备存储适配器；未创建 ProgramData 目录、未暂存/安装/卸载驱动，也未写真实设备注册表。下一步把它接入一个可恢复的 elevated install manager，再以签名包和隔离设备验证为准入门槛连接设备操作。

2026-11-22 增加 `CreateOrVerifyApoInstallWorkflowStorageDirectory`：只能操作一个绝对路径的末级目录，父目录须已存在且可信；新目录使用受保护 DACL，只授予 LocalSystem 与 Builtin Administrators 完全访问，并将继承限制在目录内容；已有目录必须是普通目录且 DACL 精确符合该策略，否则拒绝，不自动放宽/修复 ACL。测试只在隔离临时目录创建此 ACL，并确认普通继承 ACL 目录会被拒绝。Debug/Release 全量构建与 CTest 均 `18/18`，Release CLI `self-test` 通过；Graphify 已更新。未创建真实 ProgramData 目录，尚无提权安装管理器调用此函数；真实设备、注册表、驱动与用户目录均未触碰。

2026-11-22 在 `ApoInstallWorkflowJournalSet` 上增加执行适配入口：按 endpoint GUID 将恢复出的端点 journal 绑定到设备存储适配器，再复用单步 `ExecuteNextApoInstallWorkflowStep`；缺少某端点适配器时返回 `Pending`，不对同一父事务中的其他端点先行写入；重复 GUID/空 GUID 绑定会阻断。新增持久化回环测试：先无适配器确认零写入，再用假适配器验证写前意图、重载磁盘 journal 并最终停在运行时验证状态。Visual Studio Debug 全量构建与 CTest `18/18` 通过，独立 Release 全量构建与 CTest `18/18` 通过，Release CLI `self-test` 通过，Graphify 已更新。此入口尚未由 elevated manager 或 GUI 调用，也未实例化真实 Win32 安装适配器；未写实际设备注册表或改动驱动。下一步创建独立的提权执行程序并将请求限制为受保护日志中的已预检目标；实际操作仍须等待 Windows 信任的签名包和隔离设备验收。

2026-11-22 根据当前设备只读硬件 ID `HDAUDIO\FUNC_01&VEN_10EC&DEV_0298&SUBSYS_10280774` 收窄首个扩展 INF profile；删除宽泛 HDAUDIO、INTELAUDIO 与 Bluetooth A2DP 匹配。组件预检快照现在保留所选音频父设备的 hardware/compatible IDs，选择器、PnP provisioning 预检和设备适配器均须匹配同一个已审核的 Realtek 0298 子系统 ID 才会将干净端点列为可安装目标；其他硬件仅可在新增并验证独立 profile 后支持。静态包检查更新为必须且只能存在这一条父硬件 ID。尚未更新/签名/暂存任何包，也没有对真实 Realtek 设备操作；该设备旧 R6 CompositeFX 仍未解决。Debug 与 Release 全量构建成功，CTest 均 `18/18`，Release CLI `self-test` 通过；WDK `InfVerif` 与 `Inf2Cat` 对 Windows 10/11 目标无错误或警告，构建出 unsigned candidate `build-vs-verify\apo-component-packages\20261122-123245`。新 GUI 已编译，但单实例旧窗口仍在运行，最新硬件筛选无法做交互验收；此前打开的选择器来自旧二进制，只证明旧版对话框可显示，不能算新筛选验证。尚未签名、暂存任何包或操作真实 Realtek 设备；该设备旧 R6 CompositeFX 仍未解决。

2026-11-22 将所选 Render 端点安装前的完整 FxProperties 快照按目标顺序写入父设备 provisioning journal（文件标识/版本升级到 MANAPNP3/schema 3），在签名包暂存和父驱动安装前持久化。CaptureApoPnpProvisionPreflight 现在返回这些只读快照；journal 校验要求每个 Render 目标有唯一、身份匹配且链状态干净的完整快照。PnP 达到 ComponentReady 后，只有当前快照仍逐项匹配原键存在状态、值名、类型和原始数据字节，且端点写前日志带回同一基线时，工作流才可继续；不匹配、重复或缺失快照均在端点写入前阻断。新增序列化往返、值顺序不敏感比较、驱动阶段 FxProperties 变化拒绝及零端点写入测试。Visual Studio Debug 与 Release 全量构建通过，CTest 均 18/18，Release CLI self-test 通过；Graphify 已更新。没有建立真实 ProgramData 事务目录、暂存/安装包、改动设备或注册表；signed package 与独立提权安装管理器仍待完成。
2026-11-22 新增独立 `meeting_normalizer_apo_manager` WIN32 安装管理器候选程序，并在二进制清单中嵌入 `requireAdministrator`、`uiAccess=false`。请求协议只接受固定的 `--install` 播放端点 GUID 列表或 `--resume` 父事务 GUID，拒绝任意命令、路径和重复端点；安装路径先做只读设备/签名包预检，经明确确认后才创建或核验受保护 ProgramData 事务目录，先保存所有父设备写前 journal，再逐项推进可恢复 PnP/端点工作流。端点日志只能在组件就绪且所有端点身份、父设备身份、OS build 与安装前 FxProperties 基线逐项匹配后补建；事务暂停/冲突不会自动越过，日志完成只报告“待 AudioDG/回调/增益验证”。新增受限请求解析离线测试。Visual Studio x64 Debug 与 Release 全量构建成功，CTest 均 `19/19`；Release CLI `self-test` 通过；从 Release 管理器二进制提取并确认 `requestedExecutionLevel=requireAdministrator`、`uiAccess=false`。管理器未启动，未触发 UAC；由于没有 Windows 信任且目标范围审核完成的签名包，未暂存/安装驱动、未创建真实 ProgramData journal、未写设备注册表或改变设备状态。GUI 尚未调用该管理器，当前选择器仍只保存偏好；Realtek 验收设备旧 R6 CompositeFX 问题仍未解决。下一步需先完成签名包获取与独立提权入口集成，再在隔离设备验证安装、恢复及 AudioDG 增益。
2026-11-22 将“安装所选 APO”接入设备选择器：GUI 只为当前已选且仍可预检的 Render 端点构造受限 GUID 请求；启动管理员管理器前，在普通权限下再次确认端点分组、OS build、设备和 INF/CAT Windows 信任签名，并验证管理器 EXE 的 Authenticode 签名。包或管理器未签名、端点不可选、目标超过 128 个或取消 UAC 时不进入提权安装；不会把未知设备 ID、路径或任意命令交给管理员进程。主界面补偿提示、默认快速指南、README 与使用说明均更新为当前开发分支状态。GUI 几何校验发现并修正默认 DPI 下播放设备标签/下拉框相交、APO 状态与按钮/高级滑块相交；校验器现在也实际打开 APO 选择器，核对 33 行设备列表及安装/保存/取消控件，再取消关闭且不保存选择。修正旧最小高度断言，并按物理像素比较显示器工作区。Visual Studio x64 Debug/Release 全量构建成功，CTest 均 19/19，Release CLI self-test 通过；GUI 全尺寸/DPI 验证无重叠或溢出，模拟 125%/150% DPI 通过。没有启动提权管理器、请求 UAC、暂存/安装包、创建真实事务目录或修改设备/注册表；当前仍无签名包，Realtek 旧 R6 链也未解决，未声明硬件支持。

2026-11-22 将 GUI 布局/选择器校验改为启动隔离副本，设置与快速指南仅写入 `%TEMP%` 测试目录；在 33 行设备列表中读取播放复选框状态，确保无目标被预选后点击“安装所选 APO”，核实界面报告没有可预检目标且没有启动安装管理器进程。完整 Release GUI 尺寸、高级布局、缩放、模拟 125%/150% DPI 和选择器几何校验均通过。该安全门验证不触发 UAC、不调用管理器、不安装包或修改设备；有可安装端点时的签名拒绝路径仍需有效签名包与签名管理器才能实测。当前主 GUI 仍通过其单实例互斥体保持打开；测试副本运行前由验证器正常关闭了此前由本任务启动的 Release GUI，并在本轮测试后重新开启。此步骤不能替代签名包、干净设备、AudioDG 回调、实测增益或恢复验收。
2026-11-23 修复 SetupCopyOEMInfW 返回完整 Windows\INF\oemN.inf 路径时，暂存器误按纯文件名拒绝的问题。现在先核对返回路径位于系统 Windows\INF，再提取 OEM INF 文件名，并把已发布完整路径交给 SetupAPI 映射到 Driver Store；新增路径、目录和文件名边界测试。安装包 SetupVerifyInfFileW 失败时保留拒绝行为，同时将 0xE0000241 显示为目标 Windows 驱动策略不信任目录发布者，并提示使用微软返回签名或隔离测试签名环境。Visual Studio Debug/Release 全量构建通过，CTest 均 19/19，Release CLI self-test 通过，Graphify 已更新。没有暂存或安装包、触发 UAC、写系统注册表或操作真实设备。签名包信任、端点回退/移除、Windows 10/11 实机及实际增益仍待后续阶段。

2026-11-23 只读盘点当前 Windows 10 build 19044.7846 的媒体设备和硬件 ID，新增 Intel Display Audio 280B subsystem 80860101（Intel 10.27.0.10，oem16.inf）与 NVIDIA High Definition Audio 0083 subsystem 102807C0（NVIDIA 1.4.5.7，oem133.inf）两个精确候选；Realtek 0298 subsystem 10280774 保持原 profile。扩展 INF、选择器/管理器共享硬件 ID 预检及静态包校验现在只允许这三个精确 ID，未知子系统和通用 HDAUDIO、INTELAUDIO、Bluetooth 仍拒绝。三项尚未逐设备/跨电脑/Win11 运行验收，因此仅为包匹配候选。Visual Studio Debug 构建和 CTest `19/19` 通过；WDK `InfVerif`/`Inf2Cat` 为 Win10、Win11 x64 目标包通过，组件 DLL、管理器 EXE 及两份 CAT 均由现有本机测试证书签名并经 SignTool 验证，CAT 成员核对通过，产出只用于隔离验证的本地 TEST_ONLY 包。Windows 10 主机上的 `SetupVerifyInfFileW` 仍对本地发布者返回 `0xE0000241`，管理器拒绝安装；微软文档要求测试签名驱动在测试模式下使用，测试包不能作为普通发行包。没有启用 TESTSIGNING、重启、安装/暂存驱动或写设备状态。当前所见 Realtek 6.0.8816.1 端点仍有旧 R6 基线问题。

2026-11-23 管理器新增 `--restore {endpoint-guid}` 和 `--resume-restore {restore-guid}`。恢复只匹配受保护日志中唯一、父组件已就绪、FxProperties 已完成写入的端点；先重读设备状态并构建独立恢复日志，用户确认后再逐项写入，意图持久化失败、设备身份改变或第三方改值均停止。既有未完成恢复可由选择器再次发起或按事务 GUID 续办；该操作恢复单端点 FxProperties，不卸载可能被其他端点共用的 APO 组件包。新增两种请求的 GUID 解析与额外参数拒绝测试；Visual Studio Debug/Release 全量构建通过，CTest 均 `19/19`，Release CLI `self-test` 通过。Release GUI 隔离验收核对 33 行设备列表、恢复/安装/保存/取消控件、无重叠溢出，并验证空选择的恢复/安装均在启动管理员管理器前拒绝。管理器恢复枚举及真实写入尚无隔离设备验收，未触发 UAC。测试签名包报告、适用系统策略、旧 R6 效果链基线和 Windows 10/11 实机安装、AudioDG 加载、独立增益及恢复仍需后续验证。

2026-11-23 完善恢复事务重复调用：如果某端点仅有已完成恢复记录，再次恢复返回无写入成功；若同一端点后来有新的有效安装事务，则仍按新事务恢复。选择器启动恢复前持久化关闭 APO 补偿并立即应用运行时设置；确认框明确只恢复该端点 FxProperties，保留 APO 软件组件与 Driver Store 包。GUI 布局校验改为以稳定结果判断空选择门禁（选择器关闭且没有新管理器进程），避免主窗口每秒刷新覆盖短暂状态提示造成误报。Debug/Release 全量构建和 CTest 均 `19/19` 通过，Release CLI `self-test`、隔离 GUI 几何与空选择门禁、包源码静态校验均通过，Graphify 已更新。GUI 测试只运行隔离副本，未启动提升管理器、触发 UAC 或修改设备。管理器事务目录扫描和 FxProperties 写入尚无隔离设备验收；签名策略、旧 R6 基线及 Windows 10/11 实机 AudioDG 加载、独立增益和恢复仍待验证。

2026-11-23 基于提交 `e766855` 重建当前 Win10/Win11 x64 本地 TEST_ONLY 包，避免复用旧 APO DLL 对应的 CAT。WDK 10.0.26100.0 的 INF/目录生成均通过且无警告；管理器、APO DLL、两个 CAT 的 SignTool `/pa` 验签和三个 CAT 成员核对通过。刷新后的两套包在本机 Windows 10 build 19044.7846 上执行只读 `SetupVerifyInfFileW`，四个 INF 均返回 `0xE0000241`，提权管理器会按门禁拒绝暂存。压缩包、摘要和签名报告位于 `build-vs-verify\apo-test-signed\e766855-TEST_ONLY-20261123`，只包含公开 `.cer`，不含私钥。未安装证书、启用测试模式、暂存驱动、请求 UAC 或改动设备。

2026-11-23 将管理器的只读安装/恢复 journal 选择逻辑提取到 `apo_install_manager_journal`，用现有端点与父事务 fixture 覆盖：唯一安装发现、完成恢复后的重复调用、较新安装优先、待安装事务拒绝、待续恢复识别及重复恢复 journal 拒绝。回归测试发现恢复扫描把 GUID 去掉连字符后按 32 字符匹配，但工作流存储文件名保留连字符并使用 36 字符 GUID 片段；现在按同一 GUID 解析/格式化规则扫描，消除合法安装记录漏检。Visual Studio Debug/Release 全量构建通过，CTest 均 `19/19`，Release CLI `self-test` 通过，Graphify 已更新。该验证只访问临时文件和假端点 fixture；SetupAPI 对测试包的 `0xE0000241` 拒绝仍阻止真实设备安装，未启用测试模式、触发 UAC、写设备状态或操作驱动。

2026-11-23 新增普通权限 `meeting_audio_device_baseline.exe <output.json>`，导出匿名 `Pxx/Cxx` 端点清单：包含 OS build/架构、方向/友好名/form factor/状态/默认角色、活动端点混音格式、System Effects 开关、效果链类别与计数、完整 PnP 祖先硬件/兼容 ID 和可读取的 provider/version/INF，以及关联 APO 组件状态。报告模型不包含端点 ID、PnP instance ID、容器 GUID、事务 GUID 或注册表原始字节；字段不可读时保留 unknown/null，PnP 整组不可用时附通用告警。实际运行生成并由 PowerShell JSON parser 读回 Win10 build 19044 x64 报告，共 31 个端点、别名无重复、未发现敏感标识字段，3 个活动端点带 PnP 祖先链；Release 嵌入清单已抽取验证为 `asInvoker`、`uiAccess=false`。新增序列化/转义/隐私字段测试；Visual Studio Debug/Release 全量构建通过，CTest 均 `20/20`，Release CLI `self-test` 通过，Graphify 已更新。工具只读枚举设备、端点属性及 FxProperties 并写入用户指定报告文件；未请求 UAC、未写设备/注册表或操作驱动。跨机分享前仍需人工审阅友好名称；受信驱动签名与 Win10/11 实机增益验收未解决。


2026-11-23 为低于 Windows 10 build 20348、或进程回环启动失败的环境增加主工作线程兼容捕获：先尝试目标进程树回环；失败后仅对当前用户选择的播放端点初始化共享模式端点回环。此模式每 100 ms 刷新端点会话，要求清单可读且目标进程树之外无未静音、非零音量的活动会话才驱动反馈；一旦出现其他声音或读取失败，清空混音测量、暂停会话音量控制并把 APO 目标退回 0 dB。状态显示兼容模式；新增策略测试覆盖目标树排除、其他活动会话阻断、静音/零音量/非活动忽略和空目标树 fail-closed。官方文档确认进程回环最低为 Win10 build 20348，IAudioMeterInformation 是端点级峰值接口，故不把端点峰值描述为会话独立电平。Visual Studio x64 Debug/Release 全量构建通过，CTest 均 21/21，Release CLI self-test 通过。当前 Windows 10 build 19044 的新回退路径尚未做运行/音频设备验收；100 ms 轮询可能漏过极短提示音，后续需结合 APO 限幅和硬件 A/B 验收。没有安装、暂存驱动、触发 UAC、写系统注册表或改动设备。

2026-11-23 补充旧版兼容模式目标电平检测：当进程回环不可用时，检测器改用当前选择端点的混音，但需复核目标映像、PID 创建时间、进程树、目标活动会话和其他活动会话；100 ms 轮询中任何身份或会话门禁失效都会中止检测且不标记结果有效。Debug/Release 全量构建通过，CTest 各 21/21，Release CLI self-test 通过。该探测回退仍未在 Win10 19044 实机进行音频验证。

2026-11-23 基于当前提交 `0b0ac07d97cc705cf01b03f423e01411f6a253db` 刷新 Win10/Win11 x64 本地 TEST_ONLY 包，替换此前与 Release 输出哈希不一致的 APO DLL，并重新生成、签署对应 CAT。WDK `10.0.26100.0` 的两种 INF 规则验证及 `Inf2Cat` 均通过；管理器、APO DLL、两份 CAT 在签名机经 SignTool `/pa` 验签通过，扩展 INF、组件 INF 和 DLL 的 CAT 成员核对通过。逐项比较 ZIP 内载荷与 `SIGNING-REPORT.json` 的 SHA-256，全部一致：Win10 `4CA407BAC71DA3EF28562E5A78BCAD0B168FD418AE5AA9399C6B0911708C97D7`，Win11 `9C22C295CCC4A655FA3FE9A22D277690C70A67C3A379187E94015305BD29F938`。报告与包位于本地 `build-vs-verify/apo-test-signed/0b0ac07-TEST_ONLY-20261123/`，仅含公开证书，不含私钥。四个 INF（每个系统包两个）在本机 Windows 10 build `19044.7846` 的只读 `SetupVerifyInfFileW` 检查均返回 `0xE0000241`，管理器按安全门禁拒绝暂存；未导入证书、启用 TESTSIGNING、触发 UAC、安装/暂存驱动或改动设备。物理安装、AudioDG 加载、独立输出增益、恢复及 Windows 11 实机验证仍为 `NOT_RUN`。新增其他 Windows 10 配置或 Windows 11 适配范围前，仍需对应机器的基线报告和后续分层验收。

2026-11-23 将只读设备基线报告升级为 schema 2，采集 HKLM 音频策略 `DisableProtectedAudioDG` 的 DWORD 值；键/值缺失表示未配置，读取错误以 Win32 状态码呈现，不把缺失误报为零。新增序列化回归覆盖值为 1 和值缺失两种情况。该字段供对照不同 Windows 10/11 机器上的 APO 加载策略，不会修改策略，也不放宽当前硬件白名单。当前测试机读得值为 `1`，build `19044`、x64、31 个端点；其他机器仍需各自运行并提交实际报告后纳入支持矩阵。跨机采集包 `build-vs-verify/MeetingAudioNormalizer-DeviceBaseline-schema2-20261123-win-x64.zip` 的 SHA-256 为 `98FE45A77082C83851B0E3144DA88203612C7812AE4CBC60981F712BDFFB8BE6`。

2026-11-23 复核本机此前 R32 EFX 运行记录：Win10 19044 的 Realtek 端点在 ClassicGlobal 诊断事务中通过 0/+6/-6 dB、+36 dB 限幅、映射回调、GUI 闭环和自动回滚，Windows 主音量未改变。该历史结果只证明一台机器上的 TEST_ONLY 兼容路径，不等于当前组件包安装、其他设备或 Win11 通过。当前分支 APO 已使用 DLL 级静态控制映射所有者；新增 `system_gain_apo_tests` 回归检查，在唯一已初始化 APO 实例释放后，以禁止创建新映射的方式重新打开并读回同一端点槽位，保护 R32 修复免于回退。

2026-11-23 实现实验性既有 EFX 保留：预检现在只允许“单一有效 EFX 槽、无旧 R6、无产品重复项且无第三方 SFX/MFX”的链进入追加路径；双 legacy/composite EFX 和其他未验证效果布局继续锁定。安装日志从 legacy `REG_SZ` 迁移时先记录删除旧值，再记录写入 `REG_MULTI_SZ` Composite EFX；原有 CLSID 保持顺序，本产品 CLSID 追加在末尾，恢复计划按原快照还原旧类型和值并删除产品创建的 Composite EFX。选择器标注该共存路径为实验性。新增预检、PnP 资格和安装/恢复日志测试；Visual Studio Release 全量构建成功，CTest `21/21` 通过，Graphify 已更新。没有安装/暂存驱动、触发 UAC、写系统注册表或改动音频设备。此代码不解除测试机快照中旧 R6 CLSID 的阻断；其他 Win10 配置、Win11 和现有 Equalizer APO 的实机共存/输出增益仍未验收。

2026-11-23 为提交 `cc98fd5e54b70814b388c5022324e7b61757b80a` 重新生成 Win10 `SoftwareComponent` 与 Win11 `AudioProcessingObject` 本地 TEST_ONLY 包。两个 ZIP 均含该提交 Release 管理器、当前 APO DLL、两份 INF、两份 CAT、公开测试证书和 `SIGNING-REPORT.json`；签名证书 SHA-256 为 `47A74C6435E40F699ADB44BEE613A2C0CBEAD5220296D0FB9563A235135E6323`，包中不含私钥。WDK `10.0.26100.0` 的 InfVerif/Inf2Cat 均通过；SignTool `/pa` 对两套管理器、DLL 和 CAT 均通过，CAT 对对应 INF/DLL 的成员校验均通过，且已逐文件核对 ZIP 内 7 个载荷哈希。Win10 ZIP `build-vs-verify/apo-test-signed/cc98fd5-TEST_ONLY-20261123/MeetingAudioNormalizer-APO-Win10-x64-TEST_ONLY.zip` SHA-256 `5914FF2200AA8782CA0128D0E2000F3A16099EBB1D8AF92AC4994DF3FDBB0689`；Win11 ZIP `.../MeetingAudioNormalizer-APO-Win11-x64-TEST_ONLY.zip` SHA-256 `670047968C6AE8B1BFCCD4B929A618ADB8A0D4B7970C6EDB184250FF1F123ECF`。本机 Windows 10 `19044.7846` 对本次四个 INF 的只读 `SetupVerifyInfFileW` 再次全部返回 `FALSE / 0xE0000241`，因此包仍无法经当前管理器暂存。未导入证书、启用 TESTSIGNING、触发 UAC、安装/暂存驱动或改动设备；两代系统的实机加载、增益、隔离和恢复仍为 `NOT_RUN`。此外，跨机基线采集器已从当前 Release 刷新，保留 schema 2 且包含新的 EFX 预检状态；`build-vs-verify/MeetingAudioNormalizer-DeviceBaseline-schema2-cc98fd5-win-x64.zip` SHA-256 `446E8BE5955627C3849883F66EAF0D10BE88D644674E50C2AD7D22274FC03DB8`，只含采集器 EXE 与 README。

2026-11-23 扩展音频族匹配后，通用 USB Audio Class compatible ID 在 WDK Inf2Cat 检查中触发 B2.6.4.9：第三方 USB 包必须使用含 VID/PID 的设备 ID。已从扩展 INF 与可安装预检候选中撤回通用 USB profile；USB 端点的 PnP 祖先仍可只读识别，但没有厂商/产品 ID 精确 profile 前仍不可安装。其余 3 个既有精确 ID 与 HDAUDIO、INTELAUDIO、Bluetooth A2DP Sink 三个明确候选共 6 个 INF 模型，在 WDK 10.0.26100.0 下 Win10 10_VB_X64 和 Win11 10_CO_X64/10_NI_X64/10_GE_X64 的 InfVerif、Inf2Cat 均通过，无错误或警告。Release 全量构建成功，CTest 21/21，组件包源校验通过。该包目前是 unsigned candidate；没有签署/暂存/安装驱动、导入证书、触发 UAC 或更改设备。Intel 通用 ID、其他电脑和两代系统实机加载、AudioDG 增益与恢复仍待验证。
2026-11-23 为提交 818e695bd70c217169967e1516198f2df30e6e85 的 6 个设备包 profile 生成 Win10/Win11 x64 本地 TEST_ONLY 签名包。复用本地 APO Local Test 证书（SHA-1 thumbprint 19B10D644AB89D1A57DE9AB607CB08E2E740874C，证书文件 SHA-256 47A74C6435E40F699ADB44BEE613A2C0CBEAD5220296D0FB9563A235135E6323，UTC 到期 2026-12-22 20:35:46）；未分发私钥。WDK 10.0.26100.0 InfVerif、Inf2Cat 无警告通过；SignTool /pa 对管理员、APO DLL、两份 CAT 验签通过，扩展 INF、组件 INF 与 DLL 的 CAT 成员校验通过。两个 ZIP 内报告列出的 9 个载荷哈希与 Manifest 中 5 个驱动包文件哈希均逐项匹配，压缩包不含私钥：Win10 ZIP SHA-256 C377910036C8111B17814612D3FCE9E5666EC388FB69098861CB4AF7B8FFB274；Win11 ZIP SHA-256 941CC767AEFF307D0103071568BC684A9227B7384D4BBAC27872E383D1DF4176，均位于 build-vs-verify/apo-test-signed/818e695-TEST_ONLY-20261123。Windows 10 build 19044.7846 的只读 SetupVerifyInfFileW 对四个 INF 仍全部返回 FALSE / 0xE0000241，管理器会拒绝暂存。未变更证书信任、TESTSIGNING、驱动、UAC 或设备状态；两代系统 AudioDG 加载、实测增益和恢复仍为 NOT_RUN。

2026-11-23 根据用户上传的设备截图记录本机基线：Windows 10 Enterprise LTSC 21H2，OS build 19044.7846；默认输出为 Realtek Audio，设备驱动提供方 Microsoft、版本 10.0.19041.1、日期 2019-12-06。Equalizer APO 1.4.2 设备选择器将该 Realtek 播放端点列为默认设备并选择安装，设备测试的预混合和后混合状态均显示通过，系统音量为 100。此证据说明该端点的 Equalizer APO 安装检测通过，不证明本项目 APO 包可暂存、AudioDG 已加载或本项目增益链工作。它是已有测试机证据，不是独立 Windows 10 22H2 或 Windows 11 基线；跨机兼容矩阵仍需其他配置设备的 schema 2 基线 JSON 及分层安装/运行验收。

2026-11-23 只读检查本机 TEST_ONLY 证书（thumbprint `19B10D644AB89D1A57DE9AB607CB08E2E740874C`）：在 LocalMachine 与 CurrentUser 的 Root、TrustedPublisher 四个存储中均存在，证书有效期至 2026-12-22 20:35:46 UTC。尽管证书在这些存储中，SetupAPI 对包仍返回 `0xE0000241`；仅凭证书存储状态不能解释或覆盖目标系统签名策略。当前 shell 读取 BCD 的 `bcdedit /enum` 返回 Access denied，因此 TESTSIGNING/启动策略状态记为 `INCONCLUSIVE`。未提升权限、未更改证书信任/启动策略、未暂存驱动或改动设备。后续由隔离测试系统管理员或正式签名方确认适用签名策略。

2026-11-23 修正 SetupAPI 签名结果分类：微软文档确认 `SetupVerifyInfFileW == FALSE` 且 `GetLastError() == 0xE0000241` 表示 Authenticode 签名有效、发布者已受信但非 WHQL，不能按“不受信”拒绝。现在该结果会继续精确 INF/CAT 路径与摘要核对；`0xE0000242` 和其他签名错误仍 fail-closed。新增离线分类回归用例。Visual Studio 18 2026 x64 Debug/Release 全量构建通过，CTest 各 `21/21`，Graphify 已更新。本轮未调用 `SetupCopyOEMInfW`/`DiInstallDevice`，未安装、暂存驱动或改动证书、启动设置和设备；实际系统安装策略、AudioDG 加载及增益仍待验收。

2026-11-23 为本地验证增加只读 `--verify-signed-inf <path>` 测试模式，并在 `build-vs-verify/apo-test-signed/818e695-TEST_ONLY-20261123` 提取的 Win10、Win11 包上分别核验扩展 INF 与组件 INF。四个 INF 均通过新的 C++ `ReadSignedApoDriverPackageIdentity` 路径，正确得到对应 CAT 路径并计算 INF/CAT SHA-256，证实 `0xE0000241` 分支已不再提前拒绝。该命令只读包文件和 SetupAPI 签名信息，不调用暂存/安装 API；驱动暂存、设备安装和 AudioDG 加载仍 `NOT_RUN`。修改后的测试目标 Debug/Release 构建通过，完整 CTest 两种配置均 `21/21`。

2026-11-23 按用户最新范围收敛实机计划：先验收两种不同配置的 Windows 10，暂不安排 Win11 实机测试；Win11 仍保留兼容目标。依据微软 APO 部署文档，Win10 必须使用 `SoftwareComponent`，Win11 21H2/build 22000 起必须使用 `AudioProcessingObject`，因此保留按 OS 区分的 INF/CAT，而共用 APO/DSP、运行逻辑和 Win10 1809 起可用的设备相对 `HKR` 注册。将 `.14` 加入第二台 Win10 基线矩阵；本机与 `192.168.10.14` TCP/22 可连且主机指纹已受信，但现有 OpenSSH 密钥未通过认证，本机没有活动 SSH agent，未提交密码，也未执行远端命令或产生基线 JSON。拿到可用 SSH 认证后再采集并据证据筛选 profile。此文档更新不表示 Win11 或第二台 Win10 已验收。
