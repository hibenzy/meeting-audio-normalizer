# 会话音量到顶后的 APO 增益与播放设备选择

**当前进度（2026-12-05，本机 .100）**　分支为 `codex/apo-device-gain-plan`。C2-71 已安全对账并续跑 C0F 父事务；对应子日志进入 `AppliedPendingValidation`，设备效果链没有被本次对账改写。C2-72 在新 Release GUI 中完成了活动 Realtek 端点与测试音目标一致的运行诊断：会话到达 100%，端点链中有 Realtek、Equalizer APO 和本产品 CLSID；组件 `oem26.inf` 1.0.2.0 已启动，隔离 COM 注册存在，安装 DLL 与包内哈希相同，目录签名为本地 TEST 证书。但 AudioDG 未创建控制映射，GUI 多次重试后仍报 `OpenFileMappingW` Win32 2；当前没有证据证明产品 APO 已加载或实际增益生效。导致 AudioDG 不实例化本产品 APO 的具体 HRESULT 尚未取得。**本地 TEST 签名不满足受保护音频 PETrust 要求是一个待验证假设**，不得通过关闭受保护音频策略来绕过。下一步先取得 AudioDG/Audio ETW 的具体激活失败原因并准备有效 PETrust 签名包；只有看到本产品回调和测量序号增长后，才测数字 `+6 dB`、内置麦克风相对电平和 Equalizer APO 共存。完整卸载仍待后续，`.14` 与 Win11 实机验收暂缓。详细证据见 C2-71、C2-72、C2-73。

**2026-11-25 历史观察（当前状态见 C2-9）。** 当天 `.100` WASAPI 只读枚举共 18 个 Render 端点，唯一 `ACTIVE` 端点为默认 Realtek；NVIDIA 目标 `{61E5A091-0D73-4344-A6D0-C2B3EDAF485A}` 为 `NOTPRESENT`。15:40 后置设备基线确认 Realtek P17 `{A89D1151-AD5E-4B47-B21C-34B1FE5AF14D}` 仍为活动默认输出，旧 R6 CLSID `{743DBBC0-7F11-4AC0-9D8E-77841AC10A01}` 已从 Composite EFX 链清除；当时预检报 `EFFECT_CHAIN_UNVERIFIED`，因为 Equalizer APO 的 legacy EFX 与 Realtek OEM Composite EFX 同时存在，处理顺序尚未验证。仅恢复了 Composite 值到同一 HDAUDIO 父设备保存的 OEM 基线 `{A29EB043-6CE2-4ee2-B38C-F58719E0D88F}`；Equalizer APO 的 `{EC1CC9CE-…}` EFX、`{EACD2258-…}` PreMix 和其它 FxProperties 均保留。该端点随后因父设备重枚举换为 C2-9 记录的新 GUID；当天独立后置基线 `build-vs-verify/local-100-baseline-20261125-r2-post-cleanup.json` SHA-256 `8D7E1CCF791C75A767D0BE1F345ECFE0E439E442C1704D6088BBFD35D44FD547`，清理材料见 `build-vs-verify/local100-realtek-r6-cleanup-20261125/`。

**阅读顺序。** 下文原组件化设计和按日期排列的实施记录保留用于追溯；设备现状和当前执行顺序以文末最新记录为准。C2-2 传统注册实验与它提出的 ETW/重试顺序是历史记录，不是当前安装方案。旧记录中的 `--resume` 命令及临时目录不是当前执行指令。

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
| 复选框与操作按钮 | 复选框表示允许本程序在该播放端点启用 APO。再次打开时按实际 Endpoint EFX 链中的本产品引用回显已关联设备。取消勾选已关联端点并点“保存选择”会调用受保护事务日志恢复该端点原始效果链；“恢复勾选端点”逐项确认所有已关联且勾选的端点，并从启用偏好中移除恢复目标。每个端点独立核验，共享 APO 组件和驱动包保留。若同时新增与取消已安装端点，须先保存并完成恢复，再单独请求安装 |
| 状态与故障排除 | 分别显示“可安装 / 实验性 / 不支持”“已安装·待验证 / 需重启 / 恢复待处理”和实时的“处理中 / 正在补偿 / 限幅 / 已旁路”。故障排除可查看失败阶段、重测或恢复该设备。普通启动仅刷新状态 |

**当前已实现的选择器范围。** “APO 设备...”从 MMDevice 枚举播放和捕获端点，显示设备类型、友好名、默认角色及效果链状态。捕获端点只读。禁用、未连接、带旧 R6、布局不明的双 EFX 槽或带未知/非法非 Endpoint 效果属性的播放端点不能新增选择。标准 Stream/Mode 及已识别的 legacy/Composite Offload SFX/MFX 属性会保持原样；满足其他预检条件时，只允许在有效 Endpoint EFX 槽末尾追加本产品 APO，作为实验性共存路径。已安装状态从端点效果链的本产品 CLSID 检出，不再只依赖本机偏好。取消勾选并保存时，经安装前写入的受保护 journal 逐端点恢复，支持 1–128 个端点；恢复保留共享组件和 Driver Store 包。为避免混合事务，新增安装和移除已安装效果链分成两个操作。“保存选择”把完整 endpoint ID 写入版本 11 的本机设置，已消失的端点可从偏好中移除。“安装所选 APO”另行检查设备、两个驱动包和管理器签名，通过后请求 UAC。运行时还需当前输出已勾选、产品 EFX 已关联且回调有效。跨机验证边界见[实施顺序](#apo-cross-windows-plan)。

**APO 兼容边界。** Equalizer APO 的设备选择器、逐设备状态和原效果链保留可作为产品行为参照；不能据此推导该软件采用的旧式全局 COM/AudioEngine 注册可作为本产品在当前 Windows 上的受支持安装机制。微软文档明确：从 Windows 10 1809 起，APO 注册采用组件化音频驱动模型；驱动扩展 INF 通过 `AddComponent` 添加 APO PnP 子设备，APO INF 在该设备的软件注册区注册 COM/AudioEngine 项并声明效果；该子设备必须是音频设备的 PnP 子设备，与音频端点同级。组件化模型不允许全局注册一个 APO 供不同驱动共用，每个驱动必须注册自己的 APO。Win10 1809 起可用 `HKR` 进行包隔离注册；Win11 继续使用设备关联 INF/HKR。共享注册设置应保持兼容，但 INF 安装类须按 OS 分包：Windows 10 使用 `Class=SoftwareComponent`，Windows 11 21H2+ 使用 `Class=AudioProcessingObject`。硬件/兼容 ID 与父设备匹配仍须经过验证，不能保证任意 Windows 音频端点都可安装；未找到适配包或父设备关联不明确时，选择器应显示不支持并拒绝安装。**2026-11-25 `.14` 全局路径未加载 DLL 与此部署模型冲突相符，但现有事件/ETW 没有提供唯一 HRESULT，故只作为架构层强推断。** Win10/11 静态兼容不替代两代系统的实机验收。[微软组件化 APO 部署和要求](https://learn.microsoft.com/en-us/windows-hardware/drivers/audio/implementing-audio-processing-objects) · [微软按 Windows 版本规定 APO INF Class](https://learn.microsoft.com/en-us/windows-hardware/drivers/dashboard/deploying-audio-processing-objects) · [微软 Composite EFX 定义](https://learn.microsoft.com/en-us/windows-hardware/drivers/audio/pkey-compositefx-endpointeffectclsid) · [微软 Composite Offload ModeEffect 定义](https://learn.microsoft.com/en-us/windows-hardware/drivers/audio/pkey-compositefx-offload-modeeffectclsid) · [微软 Composite Offload StreamEffect 定义](https://learn.microsoft.com/en-us/windows-hardware/drivers/audio/pkey-compositefx-offload-streameffectclsid) · [Equalizer APO 设备选择器实现参照](https://github.com/mirror/equalizerapo/blob/master/DeviceAPOInfo.cpp)

2026-11-23 将扩展 INF 和只读父设备预检从 3 个精确子系统配置扩展到明确的通用候选 ID：`HDAUDIO\FUNC_01`、`INTELAUDIO\FUNC_01`、Bluetooth A2DP Sink 服务 ID；USB Audio Class 通用兼容 ID 因 Inf2Cat B2.6.4.9 的 VID/PID 匹配要求而暂不进入包，待基线报告后再加入精确 profile；原 Realtek、Intel Display Audio、NVIDIA Display Audio 精确 profile 仍保留。UI 现在把匹配只称为“设备包配置匹配”，明确签名和实机验证仍未完成。未知硬件 ID 继续拒绝。Microsoft 驱动文档说明 Extension INF 模型可用更通用的兼容 ID，并通过 `AddComponent` 添加 PnP 子组件；HDAUDIO/Bluetooth 标识来自其官方 ID 规则。通用 Intel compatible ID 仍需基线报告核对；所有新增 profile 及跨机 Windows 10/11 加载、AudioDG 增益和恢复仍待实际设备验收，不能视作已支持设备。[Extension INF 匹配规则](https://learn.microsoft.com/en-us/windows-hardware/drivers/install/using-an-extension-inf-file) · [HDAUDIO 标识规则](https://learn.microsoft.com/en-us/windows-hardware/drivers/install/identifiers-for-hdaudio-devices) · [USB Audio Class 标识](https://learn.microsoft.com/en-us/windows-hardware/drivers/usbcon/support-for-interface-collections) · [Bluetooth PnP 标识](https://learn.microsoft.com/en-us/windows-hardware/drivers/bluetooth/installing-a-bluetooth-device)

1. **身份和路由。** 用 MMDevice 枚举 Render/Capture、活动/禁用/拔出状态以及各角色默认值。使用不透明的完整 endpoint ID 打开设备，PnP 实例、容器及接口/拓扑用于关联和恢复。同名设备、同一声卡的兄弟端点要能区分。驱动更新后 ID 可能变化，只有唯一匹配且快照一致才允许恢复，有歧义则提示重新选择。拔插、默认设备变更或会议改道时，立即释放旧端点控制权，绝不把原增益自动转给新的默认输出。[微软端点 ID](https://learn.microsoft.com/en-us/windows/win32/coreaudio/endpoint-id-strings) · [设备变化通知](https://learn.microsoft.com/en-us/windows/win32/coreaudio/device-events)
2. **预检。** 核对选定播放端点、系统版本、体系结构、驱动/INF/签名、处理模式、增强开关、协商格式和已有效果链。按驱动能力与实际验证记录给出资格。若多个端点共享父设备，预先验证组件部署只会在已勾选端点接入增益。系统默认设备、友好名或声卡品牌都不足以作匹配依据。
3. **安装与效果链。** 按系统和硬件匹配扩展 INF 与 APO 组件 INF，注册产品 DLL，在选定端点允许的效果位置接入。若驱动会绑定整组设备且无法隔离，选择器灰显并说明原因。复用 R6 的逐值快照，为每个端点保存原值、类型、顺序、缺失状态、产品本次写入及包身份。对单一既有 EFX 槽，将旧 CLSID 列表按原顺序转换/保留到 Composite EFX，再追加产品 CLSID；旧 `REG_SZ` 删除和新 Composite EFX 写入分别记录为可恢复事务操作。恢复时精确回写原值并删除新建值。识别到的标准 Stream/Mode 和 Offload SFX/MFX 槽保持不变，安装事务只修改 Endpoint EFX；未知/非法非 Endpoint 效果属性、双 Endpoint EFX 槽、旧 R6、重复产品 CLSID、快照变化或未验证驱动组合均停止。识别 Offload 槽不表示硬件卸载路径受支持。追加方式只消除了覆盖原链的风险，不等于已证明 OEM 或 Equalizer APO 与本产品可共存；此类端点在完成独立回调、增益和恢复验收前标作实验性。批量操作逐个提交结果。若 B 失败，只恢复 B 的本次变更，保留已经验证的 A。只在最后一个使用端点移除后卸载共享组件。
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

**下一步。** .14 P13 XinYi A2DP 与 P09 Realtek Intel SST 的父链可追踪，现有 Endpoint EFX 可在保留原顺序前提下扩展；P09 的 7 个其它 APO 引用（含已识别 Offload 槽）由原槽位保留，安装事务不会改写。两端点组件仍 `NOT_INSTALLED`，这不证明 OEM 效果共存、AudioDG 加载或增益通过。当前精确 XinYi profile 包已基于 `3fd56e9799016eaca1ae1adaa025a19e896c1bf5` 构建；Win10/Win11 签名制品完成静态检查，Win10 两份 INF 在 .14 的只读签名身份核验通过。下一步完成 .14 选择器 GUI 检查和 P13/P09 双端点写前事务审查；任何设备安装仍须在隔离环境、回退演练和明确批准后逐个端点进行。

#### 已有签名制品与预检结果

当前制品基于已推送提交 `3fd56e9799016eaca1ae1adaa025a19e896c1bf5`，位于 `build-vs-verify/apo-test-signed/3fd56e9-offload-preserve-TEST_ONLY-20261124-r2/`。此版本包含与当前 Release 源一致的管理器与 APO DLL、Win10/Win11 对应的两个 INF 和两个 CAT、公开测试证书及 `SIGNING-REPORT.json`；不含私钥。之前 `4e77d38` 等包均为旧源版本，不应用于后续设备操作。

| 目标与组件类 | 实验签名 ZIP | ZIP SHA-256 |
| --- | --- | --- |
| Win10 x64 · `SoftwareComponent` | `MeetingAudioNormalizer-APO-Win10-x64-TEST_ONLY.zip` | `952A0A536F42F2243C8AE146CE12BC7982C0C22881A18F2C80EE1AB652CE4C09` |
| Win11 x64 · `AudioProcessingObject` | `MeetingAudioNormalizer-APO-Win11-x64-TEST_ONLY.zip` | `3F3AE1F2FCF6A339A3B6AF1D403F3FA5E591CE29D76A7257DDD4687A0CEC6B4C` |

WDK `10.0.26100.0` 对两个目标的 InfVerif 与 Inf2Cat 均通过且无错误/警告；两套管理器、APO DLL 与四份 CAT 均通过签名机 SignTool `/pa`，CAT 成员与 ZIP 内 7 个载荷摘要均与报告相符。Win10 两份 INF 在本机只读 `--verify-signed-inf` 通过；同一 Win10 包复制到 .14 后，对扩展 INF 与组件 INF 再次只读核验均退出码 0，INF/CAT 哈希与签名报告一致。签名使用本机 `Meeting Audio Normalizer APO Local Test` 自签证书，无外部时间戳，thumbprint `19B10D644AB89D1A57DE9AB607CB08E2E740874C`，SHA-256 `47A74C6435E40F699ADB44BEE613A2C0CBEAD5220296D0FB9563A235135E6323`，到期 `2026-12-22 20:35:46 UTC`。签名只证明本地 TEST_ONLY 制品完整与 .14 的 INF/CAT 身份核验通过，不证明 .14 已暂存或安装、AudioDG 已加载或实测增益通过。Win11 仅完成包规则/签名检查，无实机验证。

**签名预检语义与剩余门禁。** 对于非 WHQL、但具有有效 Authenticode 签名且发布者证书位于 Trusted Publishers 中的 INF，`SetupVerifyInfFileW` 会返回 `FALSE / 0xE0000241`；此码表示发布者已受信，不代表签名被拒绝。当前分类器将它映射为 `TrustedPublisherAuthenticode`，随后继续核对签名 CAT 路径及 INF/CAT 摘要；`0xE0000242`（发布者信任未建立）和其他错误仍拒绝。签名机原始 API 结果与当前管理器分类会分别记录，不能混为同一结论。目标机 .14 对当前 Win10 包两份 INF 的只读签名/目录核验均通过；这仍不证明 Windows 已暂存驱动或允许父设备安装。当前未执行 `SetupCopyOEMInfW`、`DiInstallDevice`、驱动安装或 AudioDG 验收。[SetupAPI Authenticode 返回语义](https://learn.microsoft.com/en-us/windows-hardware/drivers/install/using-setupapi-to-verify-driver-authenticode-signatures) · [INF 附加签名属性](https://learn.microsoft.com/en-us/windows-hardware/drivers/install/inf-signatureattributes-section)

#### 从一台机器扩展到一类配置

1. **在每台电脑生成只读设备清单。** 已新增普通权限工具 `meeting_audio_device_baseline.exe <output.json>`，清单用 `P01`/`C01` 等别名记录 OS build/架构、端点方向/友好名/类型/状态/default roles、活动端点 mix format、Windows System Effects 开关、效果链预检状态、脱敏原因和引用数量、完整 PnP 音频祖先链硬件/兼容 ID、驱动 provider/version/INF，以及本产品组件状态。共享报告结构不含完整 endpoint ID、PnP instance ID、容器 GUID、事务 GUID、APO CLSID 或注册表原始字节；不可读取字段保留空、`unknown` 或 `null`。批量 PnP 快照失败时，采集器现在逐个重试活动端点，并在端点级 flags 与脱敏告警中标记仍未能读取的项目。报告仍需由测试人员审阅友好名称后再跨机分享。
2. **让选择器和管理器选择同一份包。** 先按 OS、原生架构筛选，再按已记录的父设备硬件 ID、驱动版本范围及播放模式匹配。用受版本控制的适配记录同时约束 INF 模型表、GUI 展示和管理器二次预检。匹配唯一才列出可请求的安装操作。新型号或驱动更新超出范围时显示具体缺项，保留可用的会话均衡和 0 dB 补偿。换机后重新选择端点。当前有五个精确 profile：首台机器的三个 HDAUDIO ID，以及 .14 的 Realtek `INTELAUDIO\FUNC_01&VEN_10EC&DEV_0295&SUBSYS_103C84C3`（6.0.1.8515）和 XinYi A2DP `BTHENUM\{0000110B-0000-1000-8000-00805F9B34FB}_VID&000105D6_PID&000A`（Microsoft 10.0.19041.1）；另有两个 HDAUDIO/INTELAUDIO 功能级候选。其他 Bluetooth A2DP 的宽泛兼容 ID 已从安装 profile 移除，须按各自 VID/PID 获取基线后再加入。候选匹配只说明包模型可匹配，不代表驱动、系统或 APO 运行已通过。最新 .14 schema 2 报告有 29 个端点、8 个活动端点、0 条告警和 8 条完整活动 PnP 链；默认 P13 XinYi A2DP 与非默认 P09 Realtek Intel SST 的 `FxProperties` 预检均为 `EXISTING_EFX_CHAIN_CAN_BE_EXTENDED`，组件均 `NOT_INSTALLED`。P09 的已识别 Offload 槽保持不变，卸载播放路径仍不支持；这两项结果仅是预检，不是安装/共存/运行验收。USB Audio Class 通用 ID 已因 Inf2Cat B2.6.4.9 的 VID/PID 匹配要求撤回；本次 USB 设备是捕获麦克风，不作为播放 profile。所有 profile 均须逐项完成对应 OS/架构的签名、安装、隔离、增益和恢复验收。[当前硬件匹配](../src/audio/apo_component_preflight.cpp) · [扩展 INF 模型表](../packaging/system_gain_apo/AudioDeviceExtension.inf)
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
| Win10 .14，19044 x64，Intel SST + Realtek + Bluetooth | 默认输出 XinYi Stereo A2DP P13（Microsoft 10.0.19041.1，精确 VID/PID）；非默认 Realtek Intel SST P09（6.0.1.8515） | 最新只读报告有 29 个端点、8 个活动端点、0 条告警和 8 条完整活动 PnP 链。P13/P09 均为 `EXISTING_EFX_CHAIN_CAN_BE_EXTENDED`，父组件识别成功且本项目组件 `NOT_INSTALLED`；P09 已识别 Offload 槽会保持不变，Offload 播放路径不在支持范围。此前报告中的 3/7 个外部 APO 引用不导出 CLSID。尚未安装/运行/GUI 验收；仅只读采集。 |

首轮 Win10 发布表按“OS build + 原生架构 + 硬件 ID + 驱动范围 + 模式/格式”列出结果。只有两台不同配置 Win10 电脑上相应组合完成**安装、回调、独立增益、隔离、恢复**五项 `PASS`，才对该组合声明跨机覆盖；当前支持声明仍以实际通过的硬件和驱动范围为准。Win11 的静态包检查不能替代 Win11 实机验收，因此对应条目保持 `NOT_RUN`，不得写成已验证支持。旧 build、ARM64/x86、虚拟输出、RAW/独占/硬件卸载和未验证驱动分别列出结果。捕获端点只读。需要人工操作时交付本次提交/包摘要、脱敏端点代号、操作顺序和报告表，收到对应尝试的日志、测量与恢复结果再推进。[Win10 版本对照](https://learn.microsoft.com/en-us/windows/release-health/release-information) · [Win11 版本对照](https://learn.microsoft.com/en-us/windows/release-health/windows11-release-information)

## 8. 当前实施记录

本节为历史实施记录；后续记录可能已修正较早判断。历史命令不应直接重跑，尤其不能继续使用 `.14` 的 RAM disk `R:\Temp` 作为持久测试目录。当前方案与实施边界见[文末推进计划](#apo-global-registration-plan-20261125)。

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

2026-11-24 在用户提供 SSH 登录密码后，对 `benzy@192.168.10.14` 进行只读 Win10 基线采集。远端为 Windows 10 Enterprise LTSC build `19044` x64；报告 schema 2、29 个音频端点、`DisableProtectedAudioDG=1`。采集器报告 PnP parent/component snapshot incomplete，故保存为部分基线，不用其缺失数据下设备兼容结论。SSH 创建的 PowerShell token 为 High integrity。只读 `Get-PnpDevice` 跟进查询发现 Realtek Intel SST 硬件 ID `INTELAUDIO\\FUNC_01&VEN_10EC&DEV_0295&SUBSYS_103C84C3`，Realtek driver `6.0.1.8515`、`oem32.inf`；同时观测到 Bluetooth A2DP parent 与 USB capture microphone。新增该 Realtek ID 为实验包精确匹配并更新源包一致性校验，尚未进行签名重建、驱动暂存/安装、AudioDG 加载或真实增益验收。报告仅存于忽略目录 `build-vs-verify/remote-baselines/win10-192.168.10.14-20261124.json`，未提交；本机原始 PnP instance IDs 未写入该报告。

2026-11-24 继续为包含 `.14` Realtek Intel SST ID 的包 profile 重建 Win10/Win11 x64 本地 TEST_ONLY 包。WDK `10.0.26100.0` 的 InfVerif 和 Inf2Cat 两种目标配置均通过、无警告；管理器、APO DLL 和四份 CAT 经 SignTool `/pa` 验签，CAT 对扩展 INF、组件 INF、DLL 的成员检查均通过；四个 INF 经只读 `--verify-signed-inf` 检查通过，未调用暂存或安装 API。两个新 ZIP 的文件清单与哈希保存在各自 `SIGNING-REPORT.json`，Win10 ZIP SHA-256 为 `7A0317DA3F503595A243EE8CA8F16F87636725E1F1BB41950E1940C40F616FFD`，Win11 ZIP 为 `7406DAD434E681FA8284C09D40A2BF561694CC967D55564D8FDB691A16B98354`；制品位于忽略目录 `build-vs-verify/apo-test-signed/457a52e-TEST_ONLY-20261124/`，只含公开测试证书。签名证书未导入 `.14`，没有更改 `.14` 的设备、驱动、服务、证书信任或启动策略。Win10/Win11 包暂存、AudioDG 加载、设备隔离、实测增益和恢复仍为 `NOT_RUN`；`.14` 的 PnP 基线仍为部分结果。

2026-11-24 修复跨设备基线采集的端点级回退：批量 PnP 快照失败时，逐个重试活动端点，并按端点写入可用状态与脱敏错误；为兼容 `.14` SetupAPI 返回的单终止 NUL 字符串列表，增加有界解析与畸形列表回归测试。重新在 `.14` 只读采集得到 schema 2 报告，Win10 build 19044、29 个端点、8 个活动端点及 8/8 完整活动端点 PnP 祖先链；初始完整报告 SHA-256 `a370e37b79ed0383c2ada85ae22972d90200959a3877a40e80f0bad75d1dfe3b`，文件仅在忽略目录 `build-vs-verify/remote-baselines/`。证据确认默认输出 P13 为 XinYi Stereo A2DP（VID 105D6/PID 000A），非默认 P09 为 Realtek Intel SST。完整 FxProperties 预检显示两端点均 `EFFECT_CHAIN_UNVERIFIED`，原因是存在未验证 stream/mode effect，分别有 3/7 个其它 APO 引用；故保持安装阻断。由此将宽泛 Bluetooth A2DP profile 改为 XinYi 精确 ID；之前 `457a52e` TEST_ONLY ZIP 包含旧通用 ID，作废且不可用于设备操作。当前 INF 的 Win10/Win11 WDK `InfVerif`/`Inf2Cat` 均无错误或警告；Debug/Release 构建、完整 CTest 各 `21/21`、Release CLI self-test、包源静态校验均通过。没有对 `.14` 暂存或安装驱动、导入证书、改启动策略或写设备配置；签名后的新包、AudioDG 加载、增益、隔离和恢复仍待后续验收。

2026-11-24 为便于跨机审阅，把 FxProperties 分类器的脱敏 `reason` 文本加入 schema 2 报告，不暴露 APO CLSID、注册表原始值或端点标识。用更新后的 Release 采集器在 `.14` 再次只读运行，取得 29 个端点、8 个活动端点、8/8 PnP 链、0 条告警；P13/P09 的分类原因均明确为存在未验证的 stream/mode effect，另有 3/7 个其它 APO 引用。报告 SHA-256 `8B63C2A3F678493C430F5EE739B19A2426AC8BEAA3BEA5A4293DE5C455DCF5ED`，路径 `build-vs-verify/remote-baselines/win10-192.168.10.14-preflight-reason-20261124.json`。该信息确认当前安全门禁有效；没有改 `.14` 设备或驱动。增加 UTF-8 JSON 序列化断言；Debug/Release 全量构建、CTest 各 `21/21` 与 Release CLI self-test 均通过。

2026-11-24 基于并已推送至 GitHub `codex/apo-device-gain-plan` 的提交 `1df855f71b584750e8b92c70f7e9406670049046`，为当前精确 XinYi VID/PID profile 生成 Win10 `SoftwareComponent` 和 Win11 `AudioProcessingObject` TEST_ONLY 包。WDK `10.0.26100.0` 的 InfVerif/Inf2Cat 两目标无错误或警告；管理器、Release APO DLL、四份 CAT 均由本地 APO Local Test 身份签名并通过 SignTool `/pa`；CAT 成员对应关系、四份只读 `--verify-signed-inf` 以及 ZIP 中 7 个载荷摘要与报告一致性全部通过。Win10 ZIP SHA-256 `8A13083E33CA62369B7A01580C79747FCD2518D9DE123D0A1BCF100072E6BC77`，Win11 ZIP `0D59C9A28B1F407D2FD5B54F5124EC31B26C8AB793F034F14238FFEBE2B045AA`；本地目录 `build-vs-verify/apo-test-signed/1df855f-xinyi-bthenum-TEST_ONLY-20261124/`。ZIP 只含公开证书，不含私钥。未在 `.14` 暂存或安装驱动、导入证书、改启动设置或设备状态；Win10/Win11 实机安装与 AudioDG 加载、独立增益、设备隔离和恢复仍 `NOT_RUN`。

2026-11-24 基于并已推送至 GitHub `codex/apo-device-gain-plan` 的提交 `4e77d380d1358dd0383b7d653fba50e5b9349004`，为最新 Release 管理器和 APO DLL 刷新精确 XinYi VID/PID profile 的 Win10/Win11 x64 TEST_ONLY 包。WDK `10.0.26100.0` InfVerif/Inf2Cat 对两目标无错误或警告；管理器、DLL、CAT 的 SignTool `/pa`，扩展 CAT→扩展 INF、组件 CAT→组件 INF/DLL 成员关系，以及四份只读 `--verify-signed-inf` 全部通过。每个 ZIP 的 7 个载荷摘要与签名报告匹配。Win10 ZIP SHA-256 `952A0A536F42F2243C8AE146CE12BC7982C0C22881A18F2C80EE1AB652CE4C09`，Win11 ZIP `3F3AE1F2FCF6A339A3B6AF1D403F3FA5E591CE29D76A7257DDD4687A0CEC6B4C`；目录 `build-vs-verify/apo-test-signed/4e77d38-xinyi-bthenum-TEST_ONLY-20261124/`。ZIP 只含本地 TEST_ONLY 公共证书，不含私钥。没有在 `.14` 暂存或安装驱动、导入证书或改动启动/设备配置；Win10/Win11 实机加载、独立增益、隔离和恢复仍 `NOT_RUN`。

2026-11-24 cfc1631d283a40207efac345baa2a7fabf707593 将已识别的普通 legacy/Composite Stream 与 Mode APO 属性视为可共存：不删除、不覆盖 SFX/MFX，只允许事务在已验证的 EFX 属性上追加/迁移产品 APO，并将原 SFX/MFX 保留在恢复快照。Offload 与辅助/未知效果槽仍阻断。新增分类器用例及 journal 回归用例。Visual Studio 18 2026 x64 Debug/Release 全量构建通过，CTest 两种配置均 21/21，Release CLI self-test 与包源静态校验通过。

2026-11-24 基于上述提交重建 Win10/Win11 x64 TEST_ONLY 包，WDK InfVerif/Inf2Cat 均无错误或警告，SignTool /pa 与 CAT 成员检查通过。Win10 ZIP SHA-256 526E7DDEC8620895030C9E955F57BBCB7B767E854C01D3E1D7F84315EC4DBEA4，Win11 ZIP F3E7648D5B310F681B690629C5532E0DD06AAD6626D0F5C336495C1511EBC43B；目录 build-vs-verify/apo-test-signed/cfc1631-standard-sfx-mfx-TEST_ONLY-20261124-r2/。Win11 包只完成本地构建/签名与静态验证，没有 Win11 设备验收。包内签名报告记录签名主机 SetupVerifyInfFileW 原始 FALSE / 0xE0000241，并据原始布尔值标注 BLOCKED；当前 C++ 代码将该错误分类为已信任发布者的 Authenticode 签名，继续核验精确 INF/CAT 身份。该报告派生字段没有套用当前分类器，应以目标机验证及当前源代码分类为准。

2026-11-24 对 .14 执行 Win10 包只读签名核验：目标为 Windows 10 Enterprise LTSC 2021 21H2 build 19044.7846，TESTSIGNING 为 Yes，测试证书已在 LocalMachine/CurrentUser Root 与 TrustedPublisher 四个存储中；AudioEndpointBuilder 与 Audiosrv 均运行。apo_pnp_provision_executor_tests.exe --verify-signed-inf 对 AudioDeviceExtension.inf 与 MeetingAudioNormalizerSystemGainAPO.inf 均退出码 0，解析到预期 CAT 并计算了 INF/CAT SHA-256；包内 APO DLL 与两个 CAT 的 Authenticode 状态为 Valid。旁证 build-vs-verify/apo-test-signed/cfc1631-standard-sfx-mfx-TEST_ONLY-20261124-r2/REMOTE-VERIFICATION-WIN10-192.168.10.14.json。签名核验仅证明目标机接受签名/目录身份，不证明 INF 暂存、PnP 安装、FxProperties 绑定、AudioDG 加载或增益。签名 ZIP 与验证器只复制到 .14 用户 Temp；未改设备、驱动、注册表、证书存储、启动项或音频服务。

2026-11-24 用 R6 0.4.59 的只读 ListEndpoints 在 .14 枚举到 3 个活动 Render 选择项：XinYi Stereo（BTHENUM_A2DP，默认，未安装本项目 APO）、Realtek 喇叭/耳机（INTELAUDIO，可识别，未安装 APO）以及不受支持的 AudioRelay Virtual Speakers。此结果确认当前设备家族枚举方向，不能替代本功能分支设备选择器的 GUI 验收。GUI 验收尚待 .14 桌面会话；Computer-use 禁止代填 RDP 凭据，且远端存在活动 console 会话，连接可能切换桌面。用户需自行建立并保持解锁的 RDP 会话后才能继续可视检查。驱动暂存/安装、AudioDG、增益、隔离和回滚均为 NOT_RUN。

2026-11-24 使用 cfc1631 Release `meeting_audio_device_baseline.exe` 在 .14 执行只读 schema 2 基线。结果为 29 个音频端点、8 个活动端点、0 条采集警告。默认 XinYi Stereo（P13，精确 Bluetooth A2DP profile）的 FxProperties 分类更新为 `EXISTING_EFX_CHAIN_CAN_BE_EXTENDED`：现有 endpoint EFX 可保留顺序并通过 Composite EFX 扩展，stream/mode 槽保持不变；共存的运行时效果仍属实验性。Realtek Intel SST（P09）为 `EFFECT_CHAIN_UNVERIFIED`，原因是存在尚未验证共存的非标准非 endpoint 效果槽；两者组件状态均为 `NOT_INSTALLED`。报告 SHA-256 `D32F8835BDA0FAEBE5F80E89C52AAB40F2CC0447AA39D31BF694BBD5615BFD46`，路径 `build-vs-verify/remote-baselines/win10-192.168.10.14-cfc1631-preflight.json`（忽略目录）。这只读结果证明最新分类器对两个不同设备配置给出不同门禁判断，不代表功能分支 GUI 选择器、PnP 安装、AudioDG 加载或增益通过；本轮没有对 .14 写设备、驱动或注册表。

2026-11-24 通过 CUA 在本机启动功能分支 Release `meeting_normalizer_gui.exe` 并打开 APO 设备选择器。页面显示 18 个播放设备、13 个录制设备（录制设备注明仅供查看）；默认 Realtek 播放端点被标记为发现旧版 R6 APO，恢复验证前不可选择，且主界面补偿控件保持锁定。该观察验证本机界面和门禁提示可显示，不是 `.14` 的 GUI 验收；没有勾选设备、保存选择、触发 UAC 或安装组件。桌面中未发现 `.14` RDP 会话，故目标机可视验收等待用户登录桌面。

2026-11-24 当前分支将预检扩展为识别 legacy/Composite Offload SFX/MFX 属性索引 11、12、19、20：只要类型与结构有效，就把它们作为非 Endpoint EFX 的已知效果槽原样保留；安装 journal 仅为 Endpoint EFX 生成写入操作。未知辅助槽、格式错误值、旧 R6、双 Endpoint EFX 布局及重复产品 CLSID 仍保持阻断，代码没有加入 Offload APO 路径支持。增加预检与 journal 回归用例，验证 Offload 属性不改变分类为可追加的 EFX 链、也不会被事务写入。Visual Studio x64 Debug/Release 全量构建通过，CTest 各 21/21。

使用本轮 Release `meeting_audio_device_baseline.exe` 在 .14 执行 schema 2 只读采集：Windows 10 x64 build 19044.7846，29 个端点、8 个活动端点、0 条告警。P13 XinYi Stereo A2DP 与 P09 Realtek Intel SST（6.0.1.8515）均为 `EXISTING_EFX_CHAIN_CAN_BE_EXTENDED`，本项目 APO 组件均为 `NOT_INSTALLED`；P09 reason 确认已识别 Offload 槽保持不变，Offload 播放路径仍在范围外。报告 SHA-256 1C89344E1690C1B3555D75412258EDCBB91C9E1136CA129D204DB5EAA3F38698，本机路径 build-vs-verify/remote-baselines/win10-192.168.10.14-apogain-preflight-20261124.json（忽略目录）。本次只将采集器和匿名报告暂存于 .14 用户 Temp，没有暂存或安装驱动、写设备 FxProperties、导入证书、改启动策略或操作音频服务。当前源码对应的 TEST_ONLY 包尚待重建/签名；.14 GUI、PnP 安装、AudioDG、增益、隔离和恢复仍 `NOT_RUN`，Win11 仅保留兼容包、无实机验证。

2026-11-24 基于提交 `3fd56e9799016eaca1ae1adaa025a19e896c1bf5` 生成当前 Win10 `SoftwareComponent` 与 Win11 `AudioProcessingObject` x64 TEST_ONLY 包（`build-vs-verify/apo-test-signed/3fd56e9-offload-preserve-TEST_ONLY-20261124-r2/`）。Win10 ZIP SHA-256 `CD0936270F63AF6C440B93E8A6644EC04554124481A6B980AF881DC94F64A97F`；Win11 ZIP SHA-256 `B0DA3ED786E7C8F1386A3C3A80E4AA2DC78B2EAEFA76EA9B9854900B668D18D4`。WDK `10.0.26100.0` InfVerif/Inf2Cat、SignTool `/pa`、CAT 成员校验及 7 个载荷哈希校验均通过；签名机 SetupVerify 原始 `FALSE / 0xE0000241` 经当前分类器标为 `TRUSTED_PUBLISHER_AUTHENTICODE` 并继续校验 CAT 身份/摘要。只读执行 `apo_pnp_provision_executor_tests.exe --verify-signed-inf` 在 .14 对两份 Win10 INF 均退出码 0：AudioDeviceExtension INF `16347159FD6429CEA8020496C63ED595FFA7184080F4E31DF34DC5DDB70EE770`、CAT `1AFBD1400A56F93646DD0613D46D0D0075C8DC407CE5D036A51E7F9F9CFBF71C`；组件 INF `867368C266D417BBF74C6CF239F839EFAC3EC2C7D132A86917D8BFC3B0AACC71`、CAT `E8087353092174728454170AB4AB6733169448185942A01362E53589B5DF51C7`。未在 .14 暂存/安装驱动、导入证书、写设备 FxProperties、改变启动策略或操作音频服务；安装、AudioDG 加载、增益、隔离与恢复仍为 `NOT_RUN`。

2026-11-24 完成设备选择与逐端点恢复实现：选择器通过只读 FxProperties 分类识别 Endpoint EFX 中本产品引用并回显已关联状态；取消勾选并保存后，将 1–128 个端点 GUID 交给提升管理器，按各端点受保护的安装前 journal 单独核对、单独确认并执行恢复。显式“恢复勾选端点”只处理当前勾选且已关联的设备，并从启用偏好中移除恢复目标。恢复仅还原端点效果链，保留共享 APO 组件和驱动包；安装与恢复混合的选择会被阻止，要求分开操作。新增选择差异与管理器批量 GUID 解析测试。Visual Studio 18 2026 x64 Debug/Release 全量构建成功，CTest 两种配置各 `21/21`。本机 Release GUI 只读打开选择器，显示 18 个播放端点和 13 个捕获端点；本机默认 Realtek 当前因旧 R6 引用被阻止。对 `192.168.10.14` 的只读 SSH 核查确认 Windows 10 Enterprise LTSC build 19044 x64、HP Pavilion Laptop 15-cu0xxx，并枚举到 Realtek、XinYi Stereo、Intel 显示音频及虚拟设备；`testsigning` 为 Yes。没有在 `.14` 暂存/安装驱动、写 FxProperties、导入证书或改启动配置；目标机 GUI、AudioDG、增益、隔离和恢复仍 `NOT_RUN`，原因是没有桌面会话且设备安装需另行批准。

2026-11-24 为提交 `5fe7e8253364f0594d314ff8b51945f401d4c533` 刷新 Win10/Win11 x64 TEST_ONLY 包，目录 `build-vs-verify/apo-test-signed/5fe7e82-selection-restore-TEST_ONLY-20261124/`。Win10 ZIP SHA-256 `0206656B42E2631444F0D595F064143E8BBE58D3B4D83CD1008D57839F569642`，Win11 ZIP SHA-256 `D92317502A0439CA2FC5606C11F767690FDAC2CF7D40509E1064AEB02512A464`。签名报告对应本提交；两包各 7 个载荷哈希匹配，管理器、APO DLL 与 CAT 的 SignTool `/pa` 验签、CAT 成员核对均通过，ZIP 只包含公开测试证书，不含私钥。签名主机上的 `SetupVerifyInfFileW` 对 INF 返回 `FALSE / 0xE0000241`，不能据此宣称签名主机允许安装。Win10 ZIP 与 Release `apo_pnp_provision_executor_tests.exe` 复制到 `.14` 用户 Temp 后，远端确认 ZIP 哈希一致，管理器、DLL、CAT 的 Authenticode 状态均为 `Valid`，两份 Win10 INF 的只读 `--verify-signed-inf` 均退出码 0。此结果只证明签名身份和 INF/CAT 对应关系；没有暂存/安装驱动、写 FxProperties、导入证书或改变启动配置。Win11 只有静态包/签名检查、没有实机验收；`.14` GUI、AudioDG、增益、设备隔离和恢复仍 `NOT_RUN`。后续 P13 安装须有可见桌面会话和针对该设备的明确安装批准。

2026-11-24 为当前提交 `5fe7e8253364f0594d314ff8b51945f401d4c533` 的只读 .14 设备选择器检查生成 GUI 冒烟 ZIP，目录 `build-vs-verify/apo-test-signed/5fe7e82-selector-gui-smoke-20261124/`。ZIP SHA-256 为 `96C21A06AE96CA5C8808F39F4F88B97CFF8664673BA0561F22C19B41E43061C0`；GUI 与管理器 Authenticode 均为 `Valid`，清单所列 10 个文件的长度及 SHA-256 全部匹配 ZIP 载荷。包内 README 明确要求仅打开选择器后取消退出，不点击安装或恢复。该 ZIP 已复制到 `C:\Users\benzy\AppData\Local\Temp\MeetingAudioNormalizer-APO-selector-gui-smoke-20261124.zip`；SSH 连接时按用户指示接受 .14 当前主机密钥，远端计算的 ZIP SHA-256 与本地一致。没有在 .14 解压或运行此包，也没有写设备、FxProperties、证书存储、启动项或服务。可视 GUI 验收等待用户建立并保持解锁的 .14 桌面会话；P13 驱动暂存/安装仍需单独明确批准。

2026-11-24 从当前工作站 `192.168.10.100` 对 `.14` 做只读连接状态检查：TCP 3389 可达；本机没有 `mstsc` 进程或到 `.14:3389` 的已建立连接。远端冒烟 ZIP 仍存在于用户 Temp，重新计算的 SHA-256 与本机一致。没有代填 RDP 身份验证、启动远端 GUI 或改动设备。按 computer-use 技能的“不得自动化用户身份验证对话框”要求，目标机 GUI 检查需用户手动建立并保持解锁的桌面会话；启动新取得的测试 GUI 仍须在操作时确认。

2026-11-24 修复 APO 启用条件下的多会话音量调度死角：当目标进程树的参考会话已经 100%、另一个活动会话较低时，原先仅在参考会话音量变化时生成写入命令，导致次级会话可能永远到不了 100%，从而阻断 APO 增益。现在控制器启用且读数有效时按每个会话独立比较其基线与目标，按需下发命令；剩余会话 headroom 不超过 `0.05 dB` 时写到标量 `1.0`，消除浮点边界造成的“接近但未到顶”。新增 `TestApoGainWaitsForEveryActiveSessionAtMaximum`，覆盖次级会话补到 100%、回读前不启用 APO、稳定确认后才输出 `+6 dB`。Visual Studio 18 2026 x64 Debug/Release 全量构建通过，CTest 均 `21/21`。

为提交 `03ec4739c13ed23cdf21201a3e96de8faf08aacb` 重建 GUI 只读冒烟包：GUI SHA-256 `2E6B9ADDD13DAB9A80D41F61A216A0DCDB4574E98B3B5CEC53E1B1967B8ABD27`，Win10 ZIP SHA-256 `66295800B77B30F50C75FF01E8669831C1FB33587D0358DFF7574D7B643A2060`。包清单的 10 个载荷长度和哈希与 ZIP 全部相符，GUI/管理器 Authenticode 与 SignTool `/pa` 验证通过，既有 Win10 INF/CAT 成员关系复核通过。ZIP 上传到 `C:\Users\benzy\AppData\Local\Temp\MeetingAudioNormalizer-APO-selector-gui-smoke-03ec473-20261124.zip` 后，远端 SHA-256 一致。随后解压到 `C:\Users\benzy\AppData\Local\Temp\MeetingAudioNormalizer-APO-selector-gui-smoke-03ec473-20261124`；解压前 ZIP 哈希匹配，解压后 10 项载荷哈希与 GUI/管理器签名均验证通过。没有启动 GUI 或进行设备写入。

2026-11-24 使用用户提供的 SSH 凭据对 `.14` 只读补充核对：HP Pavilion Laptop 15-cu0xxx，Windows 10 Enterprise LTSC x64 build 19044；当前 PnP 查询列出 8 个 present AudioEndpoint，含 XinYi Stereo、Realtek(R) Audio 及 AudioRelay/DroidCam 虚拟端点。Realtek HDA 驱动为 `6.0.1.8515`，Intel Bluetooth 为 `20.100.7.1`。`benzy` 控制台会话 ID 1 有 Explorer；SSH/PowerShell 在会话 0。会话 1 中 PID `12216` 的 `meeting_normalizer_gui.exe` 实际来自 `D:\P\MeetingAudioNormalizer-v1.0.0-windows-x64`，不是当前 TEST_ONLY 包。新包 GUI 仍位于用户 Temp，SHA-256 为 `2E6B9ADDD13DAB9A80D41F61A216A0DCDB4574E98B3B5CEC53E1B1967B8ABD27` 且 Authenticode 为 `Valid`，但尚未运行。当前工作站的 Computer Use 窗口列表没有连接 `.14` 的 RDP 桌面；SSH 会话 0 不能用于观察控制台会话 1 的 GUI。选择器目视验收、驱动暂存/安装、AudioDG 加载、增益、隔离及恢复仍为 `NOT_RUN`；本次只读检查没有更改端点、FxProperties、证书存储、音频服务、主音量或默认设备。下一步需让 `.14` 桌面在当前工作站的 RDP 窗口中可见后再继续 GUI 验收，且 P13 驱动安装仍按设备单独审批门槛执行。

2026-11-24 在当前开发工作站 `DESKTOP-P4KE07O` 运行已签名的 `03ec473` TEST_ONLY 主 GUI（SHA-256 `2E6B9ADDD13DAB9A80D41F61A216A0DCDB4574E98B3B5CEC53E1B1967B8ABD27`，Authenticode `Valid`）；主窗口和 APO 设备选择器均打开成功，列表显示 18 个播放端点、13 个录音端点。用“取消”退出，未保存、安装、恢复或改动音频设置。该工作站的默认 Realtek 行检测到旧版 R6 引用，恢复核验前不可选择。用户截图中的“APO 安装管理器请求无效”对应管理器对空或不支持参数的保护提示；GUI 仅在显式安装/恢复流程中构造 `--install`/`--restore` 请求，打开选择器没有触发该错误，因此截图不能证明驱动安装失败。随后对 `.14` 的只读 SSH 核对确认旧版 GUI 已退出，控制台 `benzy` 会话仍活动且当前无本产品 GUI/管理器进程；新 GUI 尚未在 `.14` 运行，远端选择器、AudioDG、增益与恢复仍 `NOT_RUN`。本次没有对 `.14` 做设备或系统写入。

2026-11-24 更正本机 APO 管理器错误弹窗的来源：检查 9 个弹窗进程的实际命令行后，确认错误验签命令把 `--verify-signed-inf <INF>` 传给了 `meeting_normalizer_apo_manager.exe`；该只读参数只由 `apo_pnp_provision_executor_tests.exe` 支持，管理器仅接受安装/恢复事务参数。管理器在 COM 初始化和设备访问前拒绝请求，未执行安装、恢复或设备写入。9 个弹窗进程已退出；后续签名核验使用测试验证器，不改管理器命令协议。

2026-11-24 在 `.14` 建立可视 GUI 验收时，将 RDP 远程音频设置为“在远程计算机上播放”，避免客户端重定向端点替代目标机设备。新版 GUI 的 APO 选择器成功打开并枚举 17 个播放端点、13 个只读捕获端点；可见 Realtek、XinYi Stereo、Intel 显示音频及虚拟/未连接设备，并显示各自预检状态。未确认勾选交互结果，最终取消选择器；没有保存偏好、安装/恢复 APO 或改动设备。GUI 当前的 `mstsc` 会话无活动音频会话，因此会话音量调节及 APO 增益仍未验证。设备枚举 PASS；勾选行为、PnP 安装、AudioDG 加载、增益、隔离和恢复仍未验证。Win11 仍只有兼容性设计/静态检查，没有实机验证。

2026-11-24 用户确认仅在 `.14` 默认 XinYi Stereo A2DP 端点安装 Win10 TEST_ONLY APO 包，并手动通过 Windows UAC。GUI 可视选择器显示 17 个播放端点、13 个只读录音端点；勾选并保存 XinYi 后报告 1 个已选端点、1 个可预检事务。安装管理器写入受保护父事务 `{A489205E-DEB8-430B-96BD-65AE5A7C733B}`（Windows 10 x64，19044；父 PnP ID 为 `BTHENUM\{0000110B-0000-1000-8000-00805F9B34FB}_VID&000105D6_PID&000A\7&942FA1F&0&BF0515317E0B_C00000000`，端点 GUID `{A2A598FC-21E8-4C6A-AA15-5AF16DF66040}`）。事务日志 revision 2：`StageExtensionPackage` 为 `IntentDurable`，组件暂存和父设备安装仍 `Planned`；端点基线含 9 个 FxProperties 值。Windows `setupapi.dev.log` 记录扩展包签名校验后成功发布 `oem96.inf`（20:11:07），但管理器因 Driver Store 扫描器漏掉目录中的 `.inf` 扩展名而误判操作前状态，安全暂停并显示“可安全重试”。未改写端点 FxProperties，未暂存 APO 组件，未执行父设备重装或恢复。修复 `IsApoDriverStoreDirectoryNameForInf` 并添加正/负目录匹配测试；Visual Studio x64 Debug 与 Release 全量构建成功，CTest 两配置均 `21/21`，Release CLI `self-test` 通过。Graphify 已更新。待重签/复验管理器，续办同一事务并核实真实设备状态；AudioDG 加载、增益、设备隔离和恢复尚未验证。

2026-11-24 为提交 `67c59b70d395ea5e32d576f26ebe2b0f1176b15e` 重建 Win10/Win11 TEST_ONLY 包。Win10 ZIP SHA-256 `3188F837A437B2F0F62F4A8CEE9250A691F70C3D4822EAF791A310BA45C5C05E`；本机签名、INF/CAT 成员核验通过，包复制至 `.14` 后远端 ZIP 哈希一致，远端管理器 Authenticode 为 `Valid`。恢复启动尝试没有运行管理器：受限计划任务直接启动返回 `0x800702E4`；改用交互任务调用 `Start-Process -Verb RunAs` 后任务结果为 `1`。随后只读核对确认管理器进程不存在，事务日志仍为 3994 字节、最后写入时间 `2026-11-24 20:11:06`（revision 2），软件组件 PnP 设备不存在，FxProperties 仍为 9 个基线值，AudioDG 中未加载本产品 DLL，SetupAPI 没有本次包的新记录。临时计划任务和启动脚本已删除；该结果判定为 `RESUME_NOT_EXECUTED`，不是安装或 APO 运行失败。远程桌面持续提示另一连接已建立；远端 `benzy` 控制台会话为 ID 1，而 SSH 命令不能直接操作其可见 UAC 桌面。设备安装、AudioDG 加载、独立增益测量及恢复仍为 `NOT_RUN`。继续时需由 `.14` 登录用户在普通 PowerShell 中运行以下命令并在可见 UAC 选择“是”，再依据管理器结果、事务日志和设备状态推进：

```powershell
Start-Process -FilePath "$env:TEMP\MNA-APO-67c59b7-A489205E\meeting_normalizer_apo_manager.exe" -ArgumentList '--resume {A489205E-DEB8-430B-96BD-65AE5A7C733B}' -Verb RunAs -Wait
```

2026-11-24 用户实际运行上述命令时收到“系统找不到指定的文件”。复核发现 `.14` 的用户级 `TEMP` 实际为 `R:\Temp`，而此前解压目录位于 `C:\Users\benzy\AppData\Local\Temp`，导致命令路径错位。现已将完整 Win10 包解压至 `R:\Temp\MNA-APO-67c59b7-A489205E`；该路径下管理器文件存在、Authenticode 为 `Valid`，`apo-packages\AudioDeviceExtension.inf` 存在。此次只修正临时目录中的测试包位置，没有启动管理器或写设备。使用 `.14` 普通 PowerShell 中的 `$env:TEMP` 路径重试后，再检查同一事务日志和 SetupAPI 记录。

## 2026-11-25 端点重枚举恢复修复与交接

**已确认的恢复问题。** 父设备安装/音频服务重建后，Windows 可为同一物理音频父设备重新分配 MMDevice endpoint GUID。恢复 journal 保存的是旧 GUID；旧实现按该 GUID 查询组件，端点重枚举后返回 `Unknown`，管理器因此安全暂停并提示重新读取设备子组件状态。该暂停是保护行为，不代表安装成功，也不代表设备/APO 已损坏。后续只读分析确认，这只是已定位的恢复问题；基础驱动重装后仍没有本产品子组件，不能把 GUID 变化视为整个安装卡点的完整根因。

**本地修复。** 当前 `codex/apo-device-gain-plan` 分支实现了按稳定音频父设备重新发现活动播放端点，并在满足严格唯一条件时重绑定恢复 journal。只对单一所选目标、且同一父设备下恰好有一个受支持的活动播放端点自动重绑定；没有候选端点、多个端点、父设备不匹配或基线不一致时均拒绝继续。重绑定仅能发生在父设备操作完成、journal 到达 `ComponentReady` 且所有 Endpoint EFX 写入尚未开始时。程序先读取当前 endpoint 身份及 FxProperties 基线、递增 journal revision 并持久化，再开始端点操作；不会用新值覆盖同 GUID 设备已有但发生变化的基线。`ObserveComponents` 现在依据当前活动播放端点及稳定父设备识别组件状态，不再依赖陈旧 endpoint GUID。

新增 journal 用例覆盖过早重绑定拒绝、同父设备唯一端点重绑定及 revision 更新、禁止重置同一身份的变化基线、拒绝父设备不匹配。Release 管理器与 7 个相关测试目标构建成功；选定 CTest 7/7 通过，`git diff --check` 通过，Graphify 已在源码修改后更新。此记录不把离线测试等同于实机安装或运行验收。

**TEST_ONLY 包。** 供续办的 Win10 测试包位于 `.14` 的 `D:\TEMP\999B70E5-rebind-recovery-TEST_ONLY-20261125`，本地对应目录为 `build-vs-verify/apo-test-signed/999B70E5-rebind-recovery-TEST_ONLY-20261125/`。管理器 SHA-256 为 `CC829115533F2CE8D262F1E91DE4A01D88AF29F45B8CF700D7291D631A66FACF`，签名与包内原 Win10 INF/CAT/DLL 文件摘要已核验；远端文件摘要与本地一致。此包使用本地 TEST_ONLY 测试签名，不是生产签名。只读 INF 验证应调用 `apo_pnp_provision_executor_tests.exe --verify-signed-inf`；该参数不属于管理器协议。曾有一次将此验证参数误传给管理器，管理器因无效参数拒绝请求，随后已停止该误启动进程；没有由该错误命令执行设备写入。

**`.14` 当前已知状态。** 2026-11-25 用户报告主机重新上线后，远程桌面显示 Windows 10 LTSC 桌面。只读检查显示 `AudioEndpointBuilder` 与 `Audiosrv` 正在运行；`耳机 (XinYi Stereo)` 端点状态为 `OK`，当前 ID 为 `SWD\MMDEVAPI\{0.0.0.00000000}.{8DF32C08-20EB-4C49-BACA-64C1A9102CB7}`；present SoftwareComponent 查询未发现本产品组件。父事务 `{999B70E5-0D17-41A9-BCB3-0D8C26B7FD47}` 的受保护 journal 仍存在，大小 3652 字节，最后修改时间 `2026-11-25 00:48:42`；恢复尝试后没有变化。临时提升任务 `MNA-APO-Install-015019F9` 已禁用，当前没有管理器进程。最近一次恢复窗口显示“用户取消了恢复”并退出码 4；原因可能是交互输入冲突，现有证据不能认定是用户有意取消。此后没有再次运行安装或恢复，也没有新的设备写入。当前事务需要继续恢复的许可；在确认前不得重试。

**历史交接顺序（已被文末方案替代，不再按以下步骤续办）。**

1. 先只读重新核对该父事务 journal 的当前 revision/操作阶段、同一父设备下的活动播放端点唯一性、FxProperties 当前内容、SetupAPI 记录及 SoftwareComponent PnP 状态。不要新建事务、清理保护日志或把旧基线改写成当前值。
2. 用户确认重试后，对同一父事务执行 `--resume {999B70E5-0D17-41A9-BCB3-0D8C26B7FD47}`，在 `.14` 可见桌面逐个观察确认窗口，不用 Enter 盲选。若仍暂停，保存当前管理器日志和 journal revision，按失败阶段继续诊断。
3. 若事务完成，独立验证所选 XinYi Stereo 的组件存在、Endpoint EFX 恰有一个本产品引用且原链顺序保留、设备与音频服务状态正常。出现重启要求时先记录事务状态，再按用户指示重启并复核。
4. 随后分别验收 AudioDG 是否加载 DLL、APO 回调/测量是否推进、端点增益是否符合请求、其他播放端点是否隔离，以及恢复是否精确还原 FxProperties。SetupAPI 成功或组件存在都不能替代这些运行时门槛。

目前已验证的仅为 Win10 x64 build 19044 上的选择器观察、包与签名检查、代码构建/单元测试及本轮设备只读状态。`.14` 此次事务恢复、实际 APO 激活、独立增益、设备隔离和回滚均尚未通过；Win11 没有实机验证。

<a id="apo-global-registration-plan-20261125"></a>

## 2026-11-25 卡点复核与传统全局注册推进计划

**状态：仅规划，尚未实施。** 用户已选择“优先评估传统注册”和“规划可选兼容模式”，随后要求先写入开发文档。以下新增命令、事务格式、安装方式及测试步骤均是下一轮开发规格，不是已经实现的能力。本次文档保存没有启动安装/恢复、清理驱动包、修改注册表/证书/音频服务或重启设备。

**目标。** 保留“先调目标会话，实际到 100% 后仍偏低才增加 APO 增益”的产品行为。下一阶段先打通一个真实播放端点的“安装—0 dB 加载—恢复”，再验证固定增益、自动控制和多设备选择；不把历史版本的 Realtek 成功或当前单元测试当作本分支的实机通过。

### A. 当前证据与卡住原因

以下设备事实来自 2026-11-25 分析轮的只读核对，源码基线为 `e8bc8f3b6a82c7a200a697c517bd5732cb77b7ca`。文档保存不构成新一次实机复测，开始执行前必须刷新设备事实。

| 层次 | 证据 | 结论/边界 |
| --- | --- | --- |
| 功能与构建 | 会话到顶、APO DSP、端点控制、选择器及恢复已有代码；最近相关 Release 构建与选定 CTest 7/7 通过 | 可复用，但不是当前完整 Debug/Release 回归或 AudioDG 验收 |
| 包暂存 | `.14` 的 `oem96.inf` 对应本产品 `AudioDeviceExtension.inf`；`oem97.inf` 对应 `MeetingAudioNormalizerSystemGainAPO.inf`，均为测试签名包 | 两包已进 Driver Store，不能据此认定 Extension 已应用 |
| 持久事务 | `pnp-999B70E5-0D17-41A9-BCB3-0D8C26B7FD47.apo-journal` 为 3652 字节，二进制格式 `MANAPNP3`、schema 3、revision 2，CRC 校验通过 | `Applying`；两项 Stage 操作为 `Applied`，`InstallParentExtension` 为 `IntentDurable`，`lastError` 为空 |
| 端点身份 | 该事务保留旧端点 `{8EC4E204-2A96-4A87-A46E-DCEBB4B2286D}` 和 7 项 FxProperties 基线；当前端点为 `{8DF32C08-20EB-4C49-BACA-64C1A9102CB7}` | 不能与较早 A489 事务的 9 项基线混用，也不能直接覆盖旧日志 |
| PnP 状态 | 稳定 XinYi A2DP 父实例正常，ProblemCode 为 0；父实例当前只见 MMDevice 播放子节点，所有设备查询未发现产品组件 | 未达到 `ComponentReady`；不能把设备恢复可用写成 APO 安装成功 |
| SetupAPI | 最新相关完整区段为 2026-11-25 00:48:42.910–00:48:43.525，仅配置 `microsoft_bluetooth_a2dp_src.inf` / `BthA2dpSrc` 并重启父子树，退出 SUCCESS | 该区段没有本产品 Extension 配置或 AddComponent 处理；SUCCESS 指向所执行的基础驱动操作 |
| 重启历史 | 2026-11-24 23:20 的基础驱动操作出现 `PNP_VetoOutstandingOpen`、`CR_REMOVE_VETOED` 和需要重启的记录 | 能解释部分“稍后重启后继续暂停”；不是证明组件已经安装 |
| 全局路径基线 | 原生 64 位产品传统 COM/APO 注册均不存在；`DisableProtectedAudioDG=1` 已存在；当前 XinYi 有 7 项 FxProperties，含原 SFX/MFX、无 EFX 产品引用 | 可以作为传统路径评估对象；通过结果仅覆盖继承现有兼容设置的环境 |
| 功能验收 | 当前事务没有完整 AudioDG 加载、独立实际增益、端点隔离和恢复的通过报告 | 以上门槛仍未通过，不能按包签名或安装器退出码替代 |

稳定父实例为 `BTHENUM\{0000110B-0000-1000-8000-00805F9B34FB}_VID&000105D6_PID&000A\7&942FA1F&0&BF0515317E0B_C00000000`。受保护事务位于 `.14` 的 `C:\ProgramData\MeetingAudioNormalizerApoTransactions`，SetupAPI 原始日志位于 `C:\Windows\INF\setupapi.dev.log`。后续证据包应保留相应完整操作区段，而非只截取 SUCCESS 行。

**已确认的机制缺口。**

1. `InstallCurrentParentDriver` 设置已安装驱动筛选条件，选择当前基础驱动并调用 `DiInstallDevice`。实际日志表明基础驱动被重装，但没有建立产品 Extension/子组件安装成功的证据。Extension 为什么未被选中仍未完全查明，不能直接归因于某个 INF 修饰、签名或权限。见 [Win32 PnP 适配器](../src/audio/win32_apo_pnp_provision_device_store.cpp)。
2. `PlanApoPnpProvisionRecovery` 在 `IntentDurable` 且组件仍 Missing 时允许 `RetryAfterCrash`；执行器缺少持久的 API 结果、重启需求与无进展次数。这可能重复父驱动操作，再次触发端点重枚举。GUID 修复仅解决查找问题，自动重绑定还要求先到 `ComponentReady`。见 [PnP 日志](../src/audio/apo_pnp_provision_journal.cpp) 与 [执行器](../src/audio/apo_pnp_provision_executor.cpp)。
3. 当前 `DiInstallDevice` 的 `NeedReboot` 参数为 null，由系统自行显示重启窗口；管理器随后只得到泛化的等待/暂停结果。将来恢复组件化路径前，必须持久记录调用结果与重启要求，限制无进展重试。[微软 DiInstallDevice 文档](https://learn.microsoft.com/en-us/windows/win32/api/newdev/nf-newdev-diinstalldevice)
4. RAM disk 临时路径、签名包与日志摘要不一致、UAC 可见性及错误参数曾分别阻塞尝试；这些问题要在交付流程中消除，但不是“子组件仍不存在”的完整解释。

**后续必修的运行预检问题。** 当前全局预检主要检查注册项/文件存在及名称，GUI 又把 `DisableProtectedAudioDG=1` 作为传统路径的必要条件；它没有充分校验实际 DLL 身份，也不能表达“保持默认策略但已验证可以加载”。此外，当前允许保留 OEM EFX 后追加产品，但追加后的混合链又会进入 `ExistingEffectChainNeedsValidation`。后续必须通过受保护安装记录、精确效果链和实际回调判断可用，不能无条件放开混合链。见 [注册预检](../src/audio/apo_install_preflight.cpp) 与 [GUI](../src/gui_main.cpp)。

### B. 选定路线、接口与安全策略

本轮选定的实验路线为：稳定位置的 APO DLL → 全局 COM/APO 注册 → 仅向所选播放端点追加 Endpoint EFX → AudioDG 运行验证 → 自动增益。它避开当前未打通的父驱动重装环节，采用 Equalizer APO 的全局注册思路，并继续使用本项目的逐端点控制和恢复。[Equalizer APO 开发文档](https://sourceforge.net/p/equalizerapo/wiki/Developer%20documentation/)

| 项目 | 下一轮确定的实现边界 |
| --- | --- |
| 复用部分 | 保留现有 DSP、限幅、平滑、共享控制通道、租约、增益前计量和目标会话调度；不重写声音处理算法 |
| 全局身份 | 复用 `CLSID_SystemGainApo`：`{7BFB47E5-40C2-4798-9DB5-A8CAB8BD746B}` |
| 组件身份 | 保留 `CLSID_SystemGainApoComponentized`：`{5942E524-E2ED-4EAB-A5B7-9B2587240838}`，继续用于旧组件化路径；不能用它冒充全局注册身份 |
| 安装入口 | 拟新增 `--install-global {endpoint-guid}`，首个切片只处理一个明确的 Render 端点；现有 `--install` 不静默改变语义 |
| 恢复入口 | 现有 `--resume` / `--restore` / `--resume-restore` 按受保护事务格式识别安装方式；存在歧义时停止，不猜测或迁移旧日志 |
| 兼容选项 | 拟新增仅对传统安装有效的 `--allow-unprotected-audio`，必须对应用户主动选择的兼容模式；默认不更改策略 |
| 持久身份 | 新增独立、版本化的传统安装事务，复用受保护目录、锁、CRC、revision 和原子保存机制；原 PnP v3 日志保持原语义 |
| 全局注册 | 只操作本产品原生 64 位 COM 与 AudioEngine APO 注册；使用稳定安装目录的 DLL，校验路径、哈希、签名及注册元数据 |
| 元数据 | 与该 DLL 的 `GetRegistrationProperties` 一致并做一致性验证；不照搬组件 INF 中的属性常量 |
| 端点接入 | 保留原 EFX 顺序，通过 Composite EFX 追加产品一次；原 SFX/MFX/Offload 值保持原样；不同时尝试多个增益位置 |
| 状态展示 | 分开显示“已注册”“等待音频引擎重建”“已加载”“增益验证通过”“恢复待处理”；只有实际运行证据才升级状态 |

传统注册不需要虚构一个已启动的 PnP 子组件，也不能复用组件安装器要求 INF/CAT/组件实例的前置条件。现有 DLL 已区分两种 CLSID，注册方式、端点上的实际 CLSID、DLL 身份和运行回调必须一致。Composite EFX 是多字符串效果列表，Windows 10 已支持；保留原顺序仍不等于 OEM 共存已经通过。[微软 Composite EFX 文档](https://learn.microsoft.com/en-us/windows-hardware/drivers/audio/pkey-compositefx-endpointeffectclsid)

**可选兼容模式。**

- 默认保留 `HKLM\SOFTWARE\Microsoft\Windows\CurrentVersion\Audio\DisableProtectedAudioDG` 的原始状态；不能仅因为值不为 1 就否定已经取得实际加载证据的路径。
- 用户主动选择兼容模式后才允许写入 DWORD 1。GUI 必须说明它是全机设置，可能影响要求受保护音频路径的应用，不能包装成单设备开关。
- 事务保存原值是否存在、类型和原始内容。只有本产品拥有该次修改、没有其他受管理端点依赖且当前值未被外部改变时，才还原原始状态。
- `.14` 已有值 1，测试报告必须写“继承已有兼容设置”；本产品卸载不能将它擅自改为 0 或删除。
- 不自动修改 Secure Boot、TESTSIGNING 或其他系统安全策略。已有或生成的自签测试证书只用于 `TEST_ONLY`，不能宣称等同于微软认可的生产签名。签名 Valid 也不能代替受保护 AudioDG 的加载证明。

### C. 六步执行顺序与通过条件

#### C1. 固定证据并停止重复续办旧路径

1. 本次先修正文档中的当前状态与原因判断；将旧的“继续恢复父事务”步骤标记为历史方案。下一轮实施仍从当前分支开始，不改动另一个 R6 工作区。
2. 实施前重新采集原日志、包身份、完整 SetupAPI 操作区段、所有相关 PnP 节点、当前端点/FxProperties、默认角色、主音量/静音及音频策略；每个报告包含采集时间和尝试标识。
3. 在交接记录中停用旧 `999B70E5…` 续办流程，保留受保护原日志，不把它标记为完成或已恢复，不用新端点基线覆盖旧记录。
4. 测试材料固定放在 `.14` 的 `D:\TEMP`。后续加载的 DLL 放在受保护的稳定安装目录，不能引用 `R:\Temp`、用户临时目录或容易被普通用户替换的位置。
5. 在首次传统路径实机测试前核对旧暂存包的使用关系，并导出、校验精确身份。仅当确认无设备引用时，逐包使用正常、非强制的 Driver Store 删除；不用 `/force`、`/uninstall`、批量删除或父驱动重装。`oem96.inf` / `oem97.inf` 是本次 `.14` 的观测值，不能硬编码到其他机器。若包在使用或关系不明，则停止清理与后续依赖操作，单独形成恢复结论。[PnPUtil 参数](https://learn.microsoft.com/en-us/windows-hardware/drivers/devtest/pnputil-command-syntax)

**交付与门槛：** 可核对的证据索引及旧路径状态；能区分原始基线、当前状态与未完成操作，没有运行中的安装器或未处理的设备重启要求。该步骤不把停用旧流程冒充为完整回滚。

#### C2. 最小传统注册与恢复闭环

先实现单端点命令行路径，暂不扩展选择器。顺序固定为：只读预检 → 保存写前日志 → 安置已核验 DLL → 写产品 COM/APO 注册 → 根据明确选择处理兼容策略 → 修改所选 EFX → 逐项读回 → 记录“已注册、运行待验证”。

- 相同身份和内容的重复安装幂等；相同 CLSID 已指向未知 DLL 时停止，不覆盖。全局预检需要返回足以核对路径、文件身份和完整注册值的快照，不能只返回“存在”。
- 快照保存注册值是否存在、类型、原始字节，以及确实需要改动的键/安全信息。每次先持久化意图，再写入，再读回；中断后按真实状态判定已完成、待执行或冲突。
- 原 EFX 为单值时，删除原值与写 Composite EFX 分别记录；恢复时精确还原原值并移除本次新建值，不能丢失 OEM 原链。
- 外部改值后拒绝覆盖，保留日志并显示冲突。卸载单台只恢复该端点；最后一个受管理端点移除后，才能撤销本产品拥有的共享注册与策略修改，仍需核对全部实际引用。
- 只管理本产品拥有的文件和键，不删除第三方注册，不覆盖或强删正在使用的 DLL；未完成清理要有持久状态。
- 安装/恢复记录包含事务、尝试时间、管理器与 DLL 摘要、实际端点、阶段、错误及刷新/重启需求。取消、未执行、等待重启、运行失败必须可区分。

**交付与门槛：** 最小安装/恢复入口及离线故障测试通过；每个写入边界退出、重复恢复都不会丢失原始状态。此时仍不能标记实机功能通过。

#### C3. `.14` XinYi 的 0 dB 加载与精确恢复

1. 重新枚举 XinYi A2DP 的完整当前端点 ID、稳定父实例与播放路由，不硬编码旧 GUID，也不把 A2DP 结果套用到免提模式。
2. 固定同一份签名、哈希已核验的测试包，补偿关闭、初始 0 dB。复用已有测试证书，不在每次重试时重签同一事务绑定的包。
3. 注册后重建测试音频流；必要时只做一次有记录的音频服务刷新。需要重启时先持久记录等待状态，后续按该状态恢复，不重复安装。
4. 明确使用 XinYi 的共享模式播放，远程桌面设置为在远端计算机播放；检查实际端点，避免误测远程重定向设备。
5. 同一尝试需取得：AudioDG 的预期 DLL 加载证据、绑定当前端点的 APO 初始化、连续回调计数、随信号变化的增益前测量及端点控制隔离。普通进程 CoCreate 成功不能代替这些证据。
6. 活动测试流下观察 30 秒。若仍未加载，收集 APO 跟踪、Code Integrity 和音频事件后停止，不连续重装、重签或重启。
7. 运行一次完整恢复，逐项核对 FxProperties、全局注册、策略、默认角色、主音量和静音基线，确认其他端点仍正常。

**交付与门槛：** 同一测试包完成“安装—0 dB 实际回调—恢复”。如果全局注册正确但 XinYi 无 EFX 回调，记录该播放路径仍未兼容，转 Realtek 做对照诊断；对照通过不能升级 XinYi 的支持状态。首轮不自动换插入点或引入第二个增益级。

#### C4. 固定增益与会话到顶后的自动补偿

复用 C3 已完成恢复的同一制品重新建立受控测试，先验证固定增益，再验证主窗口行为。

1. 固定低电平测试信号，依次 0 → +3 → +6 → 0 dB；每段 10 秒，舍弃前 3 秒过渡。未触发限幅时，稳定增益误差目标为 ±0.5 dB。
2. 使用独立采集核验，并确认采样点位于 EFX 之后。若仅有 APO 自报数据，只记录 DSP/回调结果，端到端增益保持待验证；不能以相同的内部目标值和回读值构成实测证明。
3. +6 dB 测试停止或控制器失联后，3 秒内回到接近 0 dB（绝对值不超过 0.25 dB）；Windows 主音量、静音和默认设备保持基线。
4. 从主窗口开始均衡：会话未到顶时 APO 为 0；所有参与控制的活动目标会话实读 ≥0.999，低于目标至少 2 dB、持续至少 800 ms，并取得两个独立有效窗口，才允许补偿。
5. 输入变响时补偿下降；限幅时停止向上累积；手动降低音量、目标退出、其他应用发声、测量失效、设备切换或路由不确定时撤回补偿。
6. 停止均衡后恢复本次目标会话状态。Win10 不假设进程回环一定可用，继续使用已有保守端点测量与会话活动门禁；短提示音风险单独记录。

**交付与门槛：** 固定增益独立验证、正常 GUI 自动补偿及停止/异常退出报告。必须实际证明会话到顶后仍可放大；主音量变化、取样位置不明或只读到内部目标均不能算通过。

#### C5. 选择器与多设备判定

- 单设备完整闭环通过后才接入选择器。每行分别显示安装方式、注册、加载、增益验证和恢复状态；默认设备只是标记。
- 传统路径资格按 OS、架构、端点、实际效果链及验证记录决定，不依赖组件 INF 的硬件白名单；“可实验安装”与“实测支持”分开显示。
- 修复混合 EFX 门禁：只有受保护日志与原链一致、包身份正确且产品引用恰好一次时，才进入运行验证；不能把任意混合链当作安全，也不能对已记录、已验证的链永久锁定。
- 多选按端点逐个提交结果。B 失败只处理 B 的本次变更，不撤销已通过的 A；恢复 A 后验证 B 仍可用。
- 同名设备以完整端点身份区分；重新枚举或路由改变后撤回旧增益并重新核验，不自动转移到新默认端点。
- 禁用/未连接端点、所有捕获端点及缺少验证条件的虚拟输出明确显示原因，不能用选择复选框代替适配验证。

**交付与门槛：** A/B 两端点分别安装、控制、恢复，默认与非默认输出隔离通过，移除单台不影响另一台。

#### C6. Windows 10 跨配置验证与发布判定

首轮保持现有 x64 / Win10 build 19041+ 的实现基线，优先实测 19044/19045；不因一个设备通过就扩大到所有版本或架构。

| 顺序 | 配置 | 必须覆盖 |
| --- | --- | --- |
| 1 | `.14` XinYi A2DP | 0 dB 加载、固定增益、断连重连、完整恢复 |
| 2 | `.14` Realtek / Intel SST | OEM 效果共存、其他端点隔离 |
| 3 | 另一台 Win10 的实际声卡 | 不同驱动版本、正常重启后加载、原安全策略下的行为；如有旧 R6 记录先验证其恢复 |
| 4 | 可用 HDMI/DP、USB | 非默认输出、拔插、受支持的采样率/声道配置 |
| 5 | 蓝牙免提、RAW/Offload/独占等特殊路径 | 单独记录；未证明实际经过该 APO 的路径保持旁路，不沿用 A2DP/共享模式结果 |

至少两台 Win10、两类真实输出完成闭环后才能扩大支持范围。每项绑定 OS build、驱动版本、硬件、端点模式、格式、安全策略和包摘要；缺少样机标记 NOT_RUN。默认安全设置与兼容模式分别计分，`.14` 已有值 1 的通过不能证明默认受保护环境通过。Win11 本轮只检查共用 API、原生注册表视图和构建兼容性，没有实机就不标记支持已验证。

**发布判定：** 传统注册的真实加载、增益、异常回退和恢复均通过才进入可用性结论；仅兼容模式通过时明确标注限制，包继续 TEST_ONLY。无法满足加载或恢复门槛则保留实验结论，不用更多父驱动重装掩盖未通过项。

### D. 测试与验收清单

| 测试类别 | 必须覆盖的情形 |
| --- | --- |
| 注册身份 | 原生 64 位视图、错误 DLL 路径、签名/哈希不符、已有未知 CLSID、元数据与实际 DLL 不一致 |
| 事务恢复 | 每个写入边界退出、重复安装/恢复、日志损坏、revision 防回退、外部改值和中途音频引擎刷新 |
| 兼容策略 | 原值缺失/0/1、用户未选兼容模式、多端点共享依赖、恢复时出现外部修改 |
| 效果链 | 空 EFX、单 EFX、Composite EFX、OEM 顺序、重复产品引用、双 EFX 槽及组件/全局身份错配 |
| 运行控制 | 未到顶不补偿、有效窗口门槛、限幅、失联、其他音源、设备切换和停止恢复 |
| 多设备 | 同名、非默认、拔插、恢复单台不影响另一台、默认安全策略与兼容模式分开记录 |
| 旧路径回归 | 旧 PnP 日志仍正确读取，不被当作传统注册事务，也不被伪造为 ComponentReady |

下一轮有源码改动的里程碑使用 Visual Studio 生成器，避免已有 Ninja 本地化头依赖问题。以下为届时的构建验证命令，本次文档更新没有执行构建或设备测试：

```powershell
cmake -S . -B build-vs -G "Visual Studio 18 2026" -A x64 -DBUILD_TESTING=ON
cmake --build build-vs --config Debug --parallel
ctest --test-dir build-vs -C Debug --output-on-failure
cmake --build build-vs --config Release --parallel
ctest --test-dir build-vs -C Release --output-on-failure
.\build-vs\Release\meeting_normalizer.exe self-test
```

实机报告采用 PASS / FAIL / INCONCLUSIVE / NOT_RUN，分别列出注册、加载、实际增益、设备隔离和恢复结果。报告必须关联本次尝试 ID、事务、制品哈希、时间、实际端点及日志；旧结果文件、目录存在或“已点击是”不能代表本次测试成功。需要人工硬件操作时，以实际结果/报告为后续步骤依据。

### E. 交付顺序与当前边界

按“诊断与计划文档 → 最小传统注册/恢复 → 实机加载与增益 → 选择器与跨机验证”形成小范围、可审查的提交，继续使用 `codex/apo-device-gain-plan`。每个实现阶段完成对应检查后才推进，图谱按源码修改规则更新；不把未跟踪图谱、机器配置、签名私钥、凭据或生成二进制加入文档提交。

后续每个阶段在本文件记录实际命令、制品身份、报告位置、通过条件和剩余限制。旧组件化方案保留为独立研究方向；重新启用前必须补齐 Extension 实际应用证据、持久重启结果与无进展重试限制。当前优先完成传统路径的真实闭环，不把新方案视为已修复或已部署。

**本次交付范围：** 保存上述分析和开发规格，修正顶部状态与历史续办提示。所有新增实现、驱动包处理、签名变更、注册表/设备写入、音频服务刷新、重启和实机测试均未在本次文档工作中执行。

#### C1 执行记录（2026-11-25）

本次 C1 通过当前目标分支的只读检查和一次性、非强制的旧包清理完成；传统 APO 全局注册、端点 FxProperties、音频策略、音量与服务均未写入或变更。

| 核对项 | 采集结果 |
| --- | --- |
| 主机 | `.14`，Windows 10 企业版 LTSC x64，build 19044；本轮采集时间约 `2026-11-25 02:52–02:58 +08:00` |
| 运行状态 | `AudioEndpointBuilder` 与 `Audiosrv` 均为 Running；当前 XinYi Stereo A2DP 端点 `SWD\\MMDEVAPI\\{0.0.0.00000000}.{8DF32C08-20EB-4C49-BACA-64C1A9102CB7}` 状态 OK，别名 P12、活动、立体声 44.1 kHz IEEE float |
| 默认音量基线 | Console、Multimedia、Communications 三种角色各为 `0.580000`、未静音；本轮没有改系统端点音量、静音或默认设备 |
| XinYi 效果链 | 7 项 FxProperties，分类 `READY_FOR_PACKAGE`，未引用产品 EFX；当前无本产品 SoftwareComponent 实例 |
| 全局注册/策略 | 传统 `{7BFB47E5-40C2-4798-9DB5-A8CAB8BD746B}` 与组件化 `{5942E524-E2ED-4EAB-A5B7-9B2587240838}` 的 COM 键均不存在；`DisableProtectedAudioDG` 已是 DWORD 1，沿用既有值 |
| 旧父事务 | `pnp-999B70E5-0D17-41A9-BCB3-0D8C26B7FD47.apo-journal` 3652 字节，时间仍为 `2026-11-25 00:48:42`，SHA-256 `6A9F398B717EFD4952C735CDC4B540613C3972CE4D6B0ACEB8B6F88FEF1F5ABF`；未修改或续办 |
| 旧测试包 | `oem96.inf` Extension 和 `oem97.inf` SoftwareComponent 均先导出、核验后逐个正常删除。PnPUtil 在 XinYi、Realtek/Intel 音频和断开设备中均未发现已绑定引用；两个产品 INF 不再列于 Driver Store |
| 导出制品 | 远端 `D:\\TEMP\\MNA-APO-C1-20261125\\oem96`、`oem97`；两个 CAT 签名为 Valid，INF/CAT/DLL SHA-256 与本地同一 TEST_ONLY 包一致。未以 INF 文件自身 Authenticode 状态替代 catalog 签名验证 |
| 设备基线报告 | 远端 `baseline-after-package-removal.json`，45,056 字节、SHA-256 `5ADB108925BEE3B96B48B4CC796031DB076DD0226EA1099DF3062D61FEAA08EE`；删除前后报告哈希相同，设备状态未改变 |
| 重启门槛 | CBS 与 Windows Update 的重启标记均不存在；`PendingFileRenameOperations` 有 6 项 Chrome 临时升级路径，没有 MNA/APO、音频驱动或 `oem96/oem97` 项。未请求或执行重启 |

本次 Driver Store 清理只使用 `pnputil /delete-driver oem97.inf` 和 `pnputil /delete-driver oem96.inf`，没有 `/force` 或 `/uninstall`；两条命令均报告成功。候选包只匹配设备但未处于已安装状态，因此移除后 OEM 音频扩展和 XinYi 仍保持原状。原父事务和四个相关历史事务均保留在受保护目录，不表示这些事务已经恢复。

**C1 判定：PASS。** 当前 Win10 19044 设备基线、旧事务和包身份均已留证，旧包无已安装引用并已安全移除，没有产品相关待重启操作。下一阶段从文档检查点 `8858264210885ac06421146094cc523f8360a761` 开始；实现阶段不得把本记录误读成传统注册、AudioDG 加载或增益验收结果。

#### 现阶段阻塞分析与 C2 执行单（2026-11-25）

本节最初记录 C1 通过后的 C2 阻塞分析和执行单。随后已进入 C2-2 实施：离线代码及测试现已完成，实机安装、AudioDG 加载/回调和恢复仍待验证。用户已授权在本任务范围内自动操作 `.14` 与本机 `.100` 的 GUI、UAC 和音频测试窗口；该授权不跳过安装预检、签名校验、事务日志或恢复核验。

**已经证实的事实**

- 旧组件化父事务 `{999B70E5-0D17-41A9-BCB3-0D8C26B7FD47}` 长时间停在 `Applying`；C1 读取的阶段记录包括 Extension/Component 包阶段已应用、`InstallParentExtension` 仍是持久化意图。事务本身保留未动，不能用 `--resume` 将它转成传统注册事务。
- 先前续办中出现过包目录/文件签名与目标记录不一致、要求重新读取设备子组件状态，以及恢复进程退出码 5 等结果。期间 XinYi 曾显示不可用；用户后来报告设备重新上线，C1 的新基线也确认端点状态为 OK。历史失败与本轮基线分开记录。
- C1 确认当前 XinYi 端点不含产品 EFX、传统/组件化产品 CLSID 全局注册均不存在，也没有本产品 SoftwareComponent 实例。候选 `oem96.inf` / `oem97.inf` 已核验后正常移除；基线前后报告摘要一致。故当前没有证据证明旧路径完成安装、AudioDG 加载或 APO 运行。
- `.14` 的 `R:\Temp` 是 RAM 磁盘映射，重启后不适合作为事务材料位置。后续 `.14` 材料固定放 `D:\TEMP`；实际安装的 DLL 必须进入受保护、稳定的安装目录，不能从临时目录加载。

**阻塞原因判断与证据边界**

主要阻塞是执行路线与当前证据不匹配：旧方案把该路径当作需要 Extension/SoftwareComponent 子节点的 PnP 安装，并要求在端点重枚举后续办父事务；但现有 SetupAPI/PnP 证据没有显示 XinYi 上实际应用了产品 Extension、创建了预期子组件或形成产品 EFX。反复点击恢复/续办无法补足缺失的设备适用性与加载证据，还引入签名包身份、旧子组件快照和跨重启临时文件等变量，并造成过设备短暂不可用。

这是对失败链的机制性判断，**不是已经证实的单一 Windows 根因**：现有证据尚不能单独区分扩展 INF 适用性、PnP 重枚举时的事务快照失效、安装包身份漂移或 AudioDG 策略限制各自的贡献。为避免继续用重复安装尝试“定位”，旧父事务保留为历史诊断材料，不再作为下一步入口。C2 改用独立的传统全局注册事务，先用离线测试证明精确写入/恢复，再进行单端点 0 dB 实机加载验证；该路线本身也只是待验证假设。

| 门槛 | 当前判定 | 进入下一步所需证据 |
| --- | --- | --- |
| 设备恢复至可测基线 | PASS（C1） | XinYi 在线、音频服务运行、三类默认角色音量/静音及 FxProperties 已留档 |
| 旧 PnP 路径清理 | PASS（限 C1 已移除的两个候选包） | 包无设备引用，非强制删除成功；旧事务仍保留且未恢复 |
| 传统 COM/APO/EFX 注册 | NOT_RUN | 代码、离线事务测试、签名包和一次受控安装日志 |
| AudioDG 实际加载与回调 | NOT_RUN | AudioDG 模块加载、选中端点 APO 初始化、连续回调及音频流证据 |
| 固定增益/自动补偿/完整恢复 | NOT_RUN | 独立采样验证实际增益，停止/故障回退及逐值恢复报告 |

**历史 C2 实施步骤（用于传统全局注册实验；仅供追溯，不是当前执行方案）**

1. **冻结起点与工作范围。** 从当前分支检查点 `8858264` 开始；只在 `codex/apo-device-gain-plan` 操作，不改动主工作区 `Meeting Audio Normalizer` 或 R6 worktree。先复核未提交变更与生成文件，保持 `graphify-out/` 不进入文档提交。保存 C1 证据摘要和本次事务 ID。
2. **分离事务协议。** 新增传统注册专用的版本化日志格式和读写器，不伪装成现有 PnP journal，不填造 INF/CAT/SoftwareComponent 身份。日志至少保存事务/尝试 ID、端点完整 ID、安装包管理器/DLL 摘要、稳定 DLL 路径、每个注册表值及 FxProperties 原始存在性/类型/字节、兼容策略原值、逐操作意图/结果、revision、错误和重启状态；日志使用现有受保护目录 ACL、原子替换、校验和及拒绝旧 revision 回放。
3. **实现只读预检与 DLL 元数据读取。** 在注册前验证目标是活动播放端点、现有效果链布局可识别且没有未知产品 CLSID 冲突；对 COM、AudioEngine 和策略读出完整快照。通过加载已签名候选 DLL、调用其类工厂并读取 `GetRegistrationProperties` 生成传统 CLSID 的注册元数据，核对 CLSID、接口、线程模型、位数和版本；不复制 INF 常量作为实际 DLL 元数据。
4. **建立稳定文件安装。** 在受保护的稳定机器级目录安置 DLL；先校验签名者和 SHA-256，拒绝占位文件或身份不一致的已存在文件，写后再次核验。所有升级/恢复只针对日志明确拥有且摘要匹配的本产品文件；不得覆盖或强删正在使用的未知 DLL。实现采用 `%ProgramData%\MeetingAudioNormalizerApoTransactions`，复用已有事务目录的受保护 ACL，并把 DLL 与日志放在同一目录；不从临时目录加载。
5. **接入管理器命令。** 增加明确的单端点安装命令（计划接口：`--install-global {endpoint-guid}`）和显式兼容模式选项（计划接口：`--allow-unprotected-audio`）。让 `--resume`/恢复命令按日志格式识别旧 PnP 与新全局事务，拒绝交叉解释；解析失败、端点不匹配和日志格式未知都必须在任何系统写入前退出。同步增加请求解析单元用例。
6. **实现写前日志执行器和精确恢复。** 顺序固定为预检 → 持久化写前快照/意图 → 安置 DLL → 写入仅属于本产品的 COM/APO 与 AudioEngine 注册 → 按用户选择处理策略 → 只改选中端点 EFX → 逐项读回并确认。每一步必须可在写前、写后、读回后模拟中断；按 CAS 规则处理原值/目标值/第三方值，冲突时保留事务并停止覆盖。撤销单端点先精确恢复 FxProperties；只有在没有其他受管理端点引用、且值仍与本事务写入一致时，才撤销共享注册/本事务所写策略。
7. **兼容模式保持显式且可逆。** 缺省完整保留 `DisableProtectedAudioDG` 原状态；`.14` 当前 DWORD 1 是既有值，应记作“继承”，不能归为本产品写入或在卸载时改写。只有命令行明确选择时才允许设置 DWORD 1，并记录原类型/字节；如果用户未选择、策略键状态无法读取或恢复时值已被外部改变，拒绝静默改写。
8. **先过离线故障测试。** 覆盖注册值缺失/同值/未知 CLSID、DLL 哈希/签名错误、原 EFX 单值与 Composite 顺序、策略值缺失/0/1、每个写入边界退出、重复安装/恢复、revision 回放、外部改值冲突及不同端点隔离。随后使用 Visual Studio 生成器构建 Debug/Release、运行全量 CTest 和 CLI self-test；若任一恢复测试失败，不将包放入实机安装阶段。已有 graphify 图谱时源码修改后执行 `graphify update .`，不提交图谱产物。
9. **制品转移与单端点安装门禁。** C2 通过后才生成并签署 `TEST_ONLY` 包，核对 Manager、DLL、目录及签名摘要，上传至 `.14` 的 `D:\TEMP` 和 `.100` 的独立临时目录。安装前再次取得在线端点 ID/驱动/策略基线；任何摘要变化、设备离线、待重启状态或旧日志异常均停止。用自动化 GUI/UAC 启动已授权的事务，但不禁用 UAC、不绕过签名校验，不对未知弹窗盲目确认。
10. **按设备分阶段验收。** 先在 `.14` XinYi A2DP 以 0 dB 验证安装、AudioDG 加载、端点 APO 初始化和回调；完成相同制品的完整精确恢复。通过后再测试固定增益和控制器，之后转 `.14` Realtek/Intel 与本机 `.100` 的真实播放端点。每次尝试生成包含 OS build、驱动、端点 ID、模式/格式、安全策略、制品摘要、事务日志、GUI/UAC 结果、增益测量和恢复差异的机器可读报告。Win11 仅静态兼容检查，不得标记实测通过。

**自动化停止条件。** 任何签名或摘要不一致、端点身份变化/离线、未知效果链、事务恢复冲突、设备仍显示不可用、音频服务异常，或“操作已成功”但缺少独立回读证据时，停止后续写入和自动重试；先保留日志/事件/SetupAPI 证据，优先执行该事务自身的精确恢复并验证音频基线。用户已经授权设备窗口与 UAC 自动操作，但该授权不取消这些数据完整性与恢复门槛。

**文档先行记录：** 本方案先于 C2 实施写入开发文档；那次文档提交没有源码修改、构建、签名、安装、注册表写入、音频服务重启或设备测试。之后新增的 C2 实际进度见下方执行记录。设备操作使用用户对 `.14` 与 `.100` 的自动 GUI/UAC 授权，并遵守上述停止条件。后续架构复核已取代本执行单中“继续诊断/重试传统全局注册”的建议，当前应按文末 2026-11-25 组件化 APO 执行单开展。

#### C2-1 执行记录：请求协议与事务日志（2026-11-25）

- 增加 `--install-global {endpoint-guid}` 和可选 `--allow-unprotected-audio` 请求解析；兼容策略必须显式选择，未知参数仍被拒绝。原有 `--install`、`--resume`、`--restore`、`--resume-restore` 解析保持原行为。
- 新增独立的 `MNAGLJ1` 事务日志模型及编码器，包含操作前后注册表/文件状态、写前意图、phase、revision 和 CRC；写入采用独占锁、刷新文件缓冲区与同卷原子替换，拒绝损坏日志及 revision 回退。路径校验限制到产品 CLSID、AudioEngine、显式策略键和本次端点 FxProperties。
- 增加恢复规划逻辑：未写意图时必须匹配原状态；意图持久化后只接受原状态可重试、目标状态可回读确认；第三种状态记录为冲突，不覆盖。DLL 文件以 SHA-256 对照。
- 管理器新命令暂返回“事务执行器尚未完成”，不会触碰系统；本记录不代表真实注册或恢复已实现。

**验证：** 使用已有 Visual Studio 18 2026 x64 Debug 构建目录，目标 `apo_global_install_journal_tests`、`apo_install_manager_request_tests`、`meeting_normalizer_apo_manager` 构建成功；CTest 定向结果 2/2 通过，覆盖参数拒绝、策略显式授权、日志往返/CRC/revision 回退和事务中断重试/恢复判定。`git diff --check` 通过；按仓库规则已运行 `graphify update .`，其输出未纳入提交。未运行完整 CTest、Release 构建或任何设备安装测试。

**历史 C2-1 边界（已由 C2-2 扩展）：** 当时尚未实现 Windows 只读设备/注册快照、APO 元数据提取、DLL 安置、COM/AudioEngine/兼容策略/EFX 写入与恢复执行器；这不再代表当前源码状态。C2-2 的设备加载/恢复验收仍未完成，不能把管理器的事务写入结果视为 APO 已运行。

#### C2-2 执行记录：传统全局注册执行器与离线验收（2026-11-25）

- 新增 Windows 全局注册设备存储层：从签名 APO DLL 的类工厂读取 `GetRegistrationProperties`，生成 COM 与 AudioEngine 注册值；对管理器和 DLL 分别验证 Authenticode、SHA-256 及相同签名者指纹。目标 DLL 固定安置在受保护的 `%ProgramData%\MeetingAudioNormalizerApoTransactions`，拒绝已有未归属文件或注册值。
- 安装命令仅接受一个当前活动播放端点。事务先保存受保护写前日志，再按意图落盘、执行操作并精确读回。日志格式升级为 `MNAGLJ2` / schema 2，新增管理器摘要、APO 签名者与事务起始时间。策略默认只读快照并原样保留；只有显式 `--allow-unprotected-audio` 才写策略键。
- 安装仅改变选中端点 EFX：旧 `REG_SZ` 链被迁移为 Composite EFX `REG_MULTI_SZ`，保留原 CLSID 顺序并在末尾追加本产品。恢复先复原该端点；其他受管端点仍在使用时保留共享注册和 DLL，最后一台设备恢复时才按首个共享事务的原始基线移除共享注册、策略改动和 DLL。任何外部状态冲突都会暂停而不覆盖。
- 注册元数据单元测试使用构建出的测试 APO DLL 校验 15 个值及稳定 DLL 路径。新增全局事务完成、恢复、进程中断恢复决策及策略只读/显式修改测试。
- **离线验证：** Visual Studio 18 2026 x64 Debug 与 Release 完整构建通过；两种配置的全量 CTest 均 22/22 通过；Release `meeting_normalizer.exe self-test` 通过。Debug 全量测试首次有一个 PowerShell/.NET CLR 内部错误，隔离重跑通过，随后完整重跑 22/22 通过。`git diff --check` 通过。Graphify 已更新，产物不提交。
- **签名包状态：** 已用本地 TEST_ONLY 证书对管理器和 APO DLL 签名并通过 SignTool Authenticode 校验。现有临时包仍记录旧的 `bc34ab5` 源提交；提交本次源码与本文后，必须从该提交重新构建、重签、更新清单和 ZIP，再转移到设备。证书私钥不随包导出。
- **设备状态：** 此记录写入时没有启动安装事务；未修改 `.14` 或 `.100` 的设备注册表、EFX、音频服务或驱动。`.14` 最新基线和目标 endpoint GUID 必须现场重采；先在 XinYi Stereo A2DP 上做 0 dB 测试并精确恢复，再决定是否进入 `.100`。实际 APO 注册、AudioDG 模块加载、回调、测得增益和逐值恢复均为 **NOT_RUN**。

**后续执行门槛：** 先提交并推送 C2-2 源码/文档，按提交号重建签名包；逐机核对包摘要、测试证书信任、OS/设备/待重启状态和端点 GUID。首次设备写入仍以单端点 TEST_ONLY 0 dB 为限。只有结构回读、AudioDG 模块、APO 初始化与连续回调均有独立证据且恢复差异为零，才将该设备标记为通过，并进入自动补偿实现与验收。`.14` 通过后才轮到 `.100`；若要求系统重启，保留待重启事务并停下，不自动重启。

#### C2-2 实机执行记录：`.14` 注册安装与运行时门槛（2026-11-25）

**源码修复与制品。** 提交 `422f350f2af1f2ce51289fc7bdcab686dedb2d34`（`Fix APO registry write access`）已推送至 GitHub `codex/apo-device-gain-plan`。修复点是正常注册表值写入句柄曾请求不必要的 `DELETE` 权限；XinYi 的 `FxProperties` ACL 不授予该权限，导致写入返回 Win32 5。安装路径现在只请求读取/设置值所需权限；真正删除键的恢复路径仍独立请求 `DELETE`，没有修改目标 ACL。基于该提交重建的 Win10 TEST_ONLY 包位于 `.14` `D:\TEMP\MNA-APO-C2-TEST_ONLY-422f350-regaccessfix`，ZIP SHA-256 `7F1F936DBAD905E17B5267487CC1E7E4B135102CC87700BF4FB5FF403BECC9AE`。管理器 Authenticode 有效；安装 DLL SHA-256 `1BE4A441C81A845A3CC60D803278B865B75CD7414F8C8965F2C2C7F6AAA98595`，签名者 `CN=Meeting Audio Normalizer APO Local Test`，thumbprint `19B10D644AB89D1A57DE9AB607CB08E2E740874C`。该包是仅供本机验证的 TEST_ONLY 包，不是生产签名。

**安装与独立结构回读。** `.14` 为 Windows 10 Enterprise LTSC x64 build `19044.7846`。目标为活动、默认的 `耳机 (XinYi Stereo)` A2DP 输出，endpoint GUID `{8DF32C08-20EB-4C49-BACA-64C1A9102CB7}`。用户已批准该端点的 0 dB TEST_ONLY 安装。安装事务 `{5F49F80B-6A69-4C64-8319-F6EDE2A228A4}` 写入受保护 journal `C:\ProgramData\MeetingAudioNormalizerApoTransactions\global-{5F49F80B-6A69-4C64-8319-F6EDE2A228A4}.apo-journal`；修复访问权限后管理器报告事务完成，未再次续办旧 PnP 父事务。管理员独立读取确认 Endpoint EFX 的 Composite 链含本产品 CLSID `{7BFB47E5-40C2-4798-9DB5-A8CAB8BD746B}`，对应 COM `InProcServer32`、AudioEngine APO 元数据及受保护 DLL 均存在，DLL 摘要和签名与包匹配。此项判为 **PASS（安装结构）**，不能替代运行时加载。

安装后 XinYi 端点仍为 PnP `OK`，`AudioEndpointBuilder` 与 `Audiosrv` 均运行；`DisableProtectedAudioDG=1` 是既有策略值，安装未更改。未执行重启，也未恢复本次全局注册事务。旧组件化 journal `{999B70E5-0D17-41A9-BCB3-0D8C26B7FD47}` 保留不动。

**交互会话运行时探测。** `.14` 的交互登录会话为 Session ID 2。此前把受限用户探测日志写到 `D:\TEMP` 时没有生成报告；ACL 回读显示该目录只给 `SYSTEM` 和 `Administrators` 完全控制、`BUILTIN\Users` 只有读取/执行。没有修改 ACL；把小型探测报告改写到用户实际 Documents 路径 `D:\Documents` 后，交互计划任务以 `benzy` Limited/Interactive 身份完成，`LastTaskResult=0`。报告 `D:\Documents\apo-c2-ui-runtime-20261125c.json` SHA-256 `21E4FC646CB9EF1131C7D61AB2A6C6EE763C64B01B2BEAADD9FE9E88636166B8` 记录脚本确在 Session 2 执行，并播放 192,044 字节的全零 PCM WAV；因此没有发出可听测试音。

同一 Session 2 中运行只读设备基线采集器成功，报告 `D:\Documents\apo-c2-interactive-session-20261125.json` SHA-256 `2765DF8D0FB8E9AAC48C780108CE09222406337C1EDF4FB1887CDD92022A9B34`：P12 `耳机 (XinYi Stereo)` 为 `active`、`default_console=true`、`default_communications=true`，并报告 `PRODUCT_APO_REFERENCE_FOUND`、`product_effect_referenced=true`、`legacy_r6_referenced=false`；音频策略仍为 1。该会话基线把静音流的默认路由核实为 XinYi。探测随后只看到 AudioDG PID `4768`（Session 0），脚本结果 `ApoModuleHits` 为空；管理员再运行 `tasklist /m MeetingAudioNormalizerSystemGainAPO.dll` 也没有进程匹配。最近 30 分钟的 `Microsoft-Windows-Audio/Operational` 与 `Microsoft-Windows-Audio/PlaybackManager` 中未找到匹配 APO/效果/端点的 Warning/Error。结论为 **运行时模块加载未观察到，加载门槛未通过**；现有证据不能确定是 EFX 激活、APO 类激活、进程/流创建时序还是其他 Windows 音频兼容原因。

**分层判定。**

| 门槛 | 结果 | 证据/缺口 |
| --- | --- | --- |
| 包身份与签名 | PASS | 包、管理器、DLL 的摘要/签名已核验 |
| 全局注册与端点 EFX 写入 | PASS | 管理器事务完成后由管理员独立读回 |
| `.14` 设备状态与默认路由 | PASS | PnP `OK`；Session 2 基线确认 XinYi 活动且为 Console/Communications 默认 |
| AudioDG 加载产品 DLL | FAIL / NOT OBSERVED | 静音默认端点流后无进程映射产品 DLL；AudioDG PID 4768 在 Session 0 |
| APO `Initialize` 与连续处理回调 | NOT_RUN | 尚无初始化日志、回调计数或流内观测 |
| 0 dB 独立输出验证、增益、限幅 | NOT_RUN | 本轮只播全零 PCM，没有非零音频测量 |
| 端点隔离与精确恢复 | NOT_RUN | 尚未恢复 journal，也未比较恢复前后逐值快照 |
| `.100` 验收 | DEFERRED | 等待 `.14` 完成运行时、增益与恢复闭环；`.100` 另有 `LEGACY_R6_RECOVERY_REQUIRED` 阻塞 |

**UAC 与自动化记录。** 本轮从 `.14` RDP PowerShell 发起的提升只读探测显示空白安全桌面，`Start-Process -Verb RunAs` 最终返回“操作已被用户取消”；没有观察到提升探测进程，也没有由该次请求产生系统写入。非提升、Interactive 计划任务可运行，但输出必须写到用户有权限的路径；后续不要因 UAC 画面不可见而盲发确认键。需要管理员证据时优先从已有授权的 SSH 管理上下文做只读采集，必须有 GUI/UAC 的操作再定位安全桌面的可视自动化通道。

**当时提出的下一步执行顺序（已由下文架构结论取代）。**

1. 保留本次 journal 和当前注册表/设备状态，不重复安装、不改写 `DisableProtectedAudioDG`，也不续办旧 PnP journal。
2. 以只读方式采集 AudioDG/COM 激活失败证据：检查完整 Audio Operational/PlaybackManager 事件区间、可用的 AudioEngine/APO ETW Provider 与 HRESULT；记录 AudioDG PID、Session ID、模块清单。若系统日志没有原因，再用可控 ETW 会话短时跟踪一次端点流建立，结束后导出 ETL 并校验时间窗。
3. 核对该提交生成的 APO 元数据与 Windows 实际 EFX 发现要求（类工厂属性、AudioEngine 注册项、`FxProperties` property key/type/顺序、进程位数与签名）。先用只读报告列出实值与官方约束，确认缺项后才做单字段修复；所有写入都先做本事务 journal 与读回计划。
4. 通过可见交互任务对 XinYi 默认端点重新触发流；先用全零流复测模块映射，再以限时、低幅度的非零信号验证 APO 初始化及连续回调。对照输入/输出捕获证明 0 dB 路径不改样，且非零增益达到设定值、限幅正常；不以单纯 DLL 存在、注册表引用或 AudioDG 进程存在作为通过。
5. 运行本事务恢复，逐项比对 FxProperties、共享注册、策略和 DLL 与安装前快照，差异为零且 XinYi 仍可用后，才把 `.14` 这一设备路径标为通过。
6. 只有 `.14` XinYi 闭环通过后，处理 `.14` Realtek；再先解决 `.100` 的旧版 R6 恢复状态，确认它的基线与恢复门禁后才安装/测试 `.100`。Win11 仍只有兼容检查，不标记实机通过。

#### 传统全局注册恢复闭环与组件化 APO 推进单（2026-11-25）

**结论和当前设备状态。** C2-2 的传统全局 TEST_ONLY 安装虽通过了注册表/EFX 写入和独立结构回读，但 `.14` XinYi 的 AudioDG 中未观察到本产品 APO DLL，因此全局方案没有通过运行时门槛。随后按原受保护 journal 完成恢复。恢复事务 `{8030BBE3-4389-4E2B-A8DC-7FC88C5CC491}`（关联安装事务 `{5F49F80B-6A69-4C64-8319-F6EDE2A228A4}`）由修复后的管理器续办；交互恢复任务 `MNA-APO-ResumeRestore2-8030BBE3-20261125` 结果码为 0，管理器报告“全局 APO 注册、受保护策略与端点 EFX 已恢复到写前状态”。

恢复过程中定位并修复了两处 journal 回放缺陷：删除注册表值时同时删除空键，需要在打开句柄时请求 `KEY_SET_VALUE` 与 `DELETE`；同一路径后续已完成的键删除会使早先已恢复的值删除在下一轮重放时看似偏离目标，回放器现在识别这种由后续操作造成的预期状态。修复提交 `08c31f8079074599de1efe4f4143fd8132fd1f0f`（`Fix global APO restore replay`）已推送 GitHub。续办管理器 SHA-256 为 `95E372A6FC8435F6BFD12E077D78FFF38F82E40C5166207882DFEC16C043A977`，Authenticode 有效，签名指纹仍为本地 TEST_ONLY 证书 `19B10D644AB89D1A57DE9AB607CB08E2E740874C`。

管理员在 `.14` 独立回读：XinYi PnP 状态 `OK`；端点 EFX 中没有产品引用；产品 COM CLSID、AudioEngine APO 项和安装 DLL 均不存在；`Audiosrv` 与 `AudioEndpointBuilder` 正在运行；既有 `DisableProtectedAudioDG=1` 未改动；恢复 journal 长度为 8225 字节。**当前判定：全局安装精确恢复 PASS；产品 APO 运行时加载 FAIL / NOT OBSERVED；设备音频基线可用；增益验收未运行。** 旧组件化父事务 `{999B70E5-0D17-41A9-BCB3-0D8C26B7FD47}` 没有续办或清理，`.100` 未操作。

**为什么进度卡住。** 之前把“注册表值写入成功、EFX 引用存在”当作推进条件，随后使用全零 PCM 只能证明流已建立，不能证明 Audio Engine 接受 APO 类、运行初始化或处理回调。虽然同一轮未发现音频事件错误，缺少 ETW/初始化记录使单一激活 HRESULT 无法确定。更关键的是，回头核对微软部署说明后发现架构前提错误：Windows 10 1809 起官方模型要求用驱动扩展 INF 将 APO 作为对应音频设备的 PnP 子组件加入，再由 APO 组件 INF 进行设备隔离注册；单独全局注册 COM/AudioEngine 并修改运行时 EFX 不构成该组件化部署。此部署差异是当前最强的架构原因推断，但不能声称已证实它就是本次 DLL 未加载的唯一根因。Equalizer APO 的设备选择器仅继续作为产品行为参考，不照搬旧式全局安装路径。`.14` 系统为 Windows 10 Enterprise LTSC 21H2 build `19044.7846`，因此适用该组件化模型。[微软 APO 组件化安装说明](https://learn.microsoft.com/en-us/windows-hardware/drivers/audio/implementing-audio-processing-objects) · [Composite Endpoint EFX 属性要求](https://learn.microsoft.com/en-us/windows-hardware/drivers/audio/pkey-compositefx-endpointeffectclsid)

**下一阶段的可执行步骤。** 按顺序推进；每个阶段保存机器可读报告、摘要和日志，失败后停在该门槛，不重复盲装。

1. **冻结并确认基线。** 确认工作树、当前分支和已推送提交；保持 `graphify-out/` 不提交。通过 `.14` 管理员只读采集确认 Win10 build、Secure Boot/测试签名状态、XinYi endpoint 与父 PnP 链、所有相关硬件/兼容 ID、蓝牙 A2DP/HFP 对应节点、当前驱动包、设备状态、默认角色、端点 EFX 全部属性、音频服务、产品文件/注册项缺失状态及待重启标志。把此报告与恢复 journal ID 关联；若产品引用仍在、XinYi 不可用或身份映射有歧义，先调查，不安装。
2. **审计旧组件化尝试，不写设备。** 只读检查 `.14` 所有 `pnp-*.apo-journal`、候选 INF/CAT/扩展包、SetupAPI.dev.log 对应时间窗、设备安装事件及当前 Driver Store。区分旧组件化事务、尝试事务和已恢复的全局事务，计算每个文件摘要，查明此前“Extension 包未知/不可信/与目标不同”究竟发生在包发现、签名、硬件 ID 匹配、组件创建还是 APO INF 应用阶段。不得删除、续办、覆盖或把旧 journal 重新标成当前事务。
3. **先确定可支持的设备关联方式。** 依据步骤 1 的父子 PnP 树和官方 SYSVAD 样例，确认 XinYi 的真实适配器/软件组件父节点及 INF 可匹配 ID；不可把 `SWD\MMDEVAPI` endpoint GUID、友好名或仅端点 EFX 当成驱动父节点。检查驱动是否允许 Extension INF 的 `AddComponent`，该组件 ID 是否唯一，HKR CLSID/AudioEngine 注册及 Composite EFX 由父/扩展包设置的职责是否符合要求。复用注册设置但按目标 OS 生成 INF：Win10 `Class=SoftwareComponent`，Win11 21H2+ `Class=AudioProcessingObject`；不把 Win10 包误装到 Win11。若蓝牙栈没有受支持、可隔离的挂接点，XinYi 先标为不支持，转选 `.14` Realtek HDAUDIO 做第一条验证路径；不要为“适配不同设备”退回全局注册。
4. **先做离线 INF 与签名审查。** 以已证实的硬件/兼容 ID 生成单一目标的扩展 INF 和独立 APO 组件 INF，避免宽泛匹配未知驱动。用 InfVerif、Inf2Cat、SignTool、只读 PnP 设备/驱动枚举和本地包解析工具验证 INF 架构、Decorations、目录签名、组件身份、安装顺序、OS 覆盖、HKR 注册隔离和卸载/恢复行为；不得把 `pnputil /add-driver /install` 当作预检，因为它会暂存/安装驱动并修改系统。核对 Win10 1809+ 与 Win11 的官方设置，不声明未经验证的普适兼容。先通过离线包检查和 Debug/Release 全量 CTest，再制作 TEST_ONLY 安装包。任何 ID、签名、CAT 或包清单不符都停止，不进入设备写入。
5. **检查并增强自动化证据链。** 生成带时间戳和事务 GUID 的预检/安装/恢复报告；安装过程分开记录扩展包匹配、SoftwareComponent/APO PnP 节点创建、APO INF 安装、驱动存储、HKR/COM/AudioEngine、端点效果发现、音频服务及重启要求。RDP/SSH 下的非交互报告写入 `D:\Documents` 等 benzy 可读位置；管理员临时包放 `D:\TEMP`，不依赖受限用户对该目录的写权限。提升任务必须有可观测的退出码、日志和 UAC 窗口状态；每个阶段独立读回，不能只凭 GUI 的“完成”。
6. **在 `.14` 执行一次单端点 TEST_ONLY 安装。** 仅当步骤 1–5 全通过且当前 XinYi/Realtek 节点身份未变化才启动已授权的提升流程。先确认组件 PnP 子节点及匹配 INF，再验证签名和设备管理器状态，最后刷新端点效果图。保存安装前后报告。若出现未知/未匹配扩展、签名拒绝、设备 Code、端点离线、待重启、音频服务异常或 journal 冲突，立即停止重试；优先用本次 journal 恢复到步骤 1 快照，按逐值差异和音频功能确认回滚。
7. **分层验证 APO 运行时。** 用 Session 2 对选定端点建立有限时长的共享模式非静音测试流；先查 AudioDG PID/会话、产品模块加载、`CoCreateInstance`/`Initialize`、格式协商、`LockForProcess` 和连续 `APOProcess` 计数。用 Audio Effects Discovery/API 与 ETW 记录引擎实际使用效果及失败 HRESULT。模块映射但未初始化、初始化但无回调、只有端点 CLSID 引用均分别记为 FAIL/INCONCLUSIVE，不能合并成通过。
8. **运行音频质量和增益测试。** 先 0 dB 对照输入/输出样本和声道，证明透明路径；再以限幅余量内的固定 +6 dB 输入/输出捕获验证倍率，之后撤回至 0 dB。检查平滑、峰值限幅、不同采样率/声道布局、静音/零帧、超时失联回退、会议会话已达 100% 的触发条件、其他应用发声时的旁路，以及 Windows 主音量与静音不变。每项记录信号、路由、测量算法、误差、实际增益、回调计数和设备状态。
9. **恢复并完成 `.14` 闭环。** 用当前组件事务的精确恢复流程还原扩展 INF/组件、设备关联注册及由本事务写入的 EFX 属性；保留其他 OEM 属性和由其他受管端点仍在使用的共享文件。把恢复前后逐值快照做机器比较；差异必须为零、XinYi 仍可用、PnP 和服务正常。先完成 XinYi A2DP；通过后在 `.14` Realtek 上独立重复安装、运行、增益、恢复与兄弟端点隔离检查。
10. **再处理 `.100` 与矩阵。** 只有 `.14` 至少一条正确组件化路径完整通过后，才读取 `.100` 当前状态；先解决并证明 `LEGACY_R6_RECOVERY_REQUIRED` 的精确基线/恢复，不清理未知历史状态。此后依次覆盖 `.100` 已授权设备，再逐一验证 HDMI、USB、蓝牙 HFP 等真实父设备和不同采样/驱动配置。每个经验证的硬件/驱动 profile 才可从灰显升级为“可安装”；Win11 当前只能做 INF 静态兼容和自动化构建检查，保持“未实机验证”。
11. **实现完成门槛与交付。** 安装管理器、选择器、恢复器和实时增益须使用同一组件事务身份与设备匹配结果；由测试覆盖 INF 选择、冲突、重复执行、中断恢复、驱动更新、endpoint GUID 变化、多设备引用计数和恢复 CAS。完成源码批次后运行 `graphify update .`、Debug/Release 构建、全量 CTest、Release self-test、`git diff --check`；只提交任务相关源文件/文档，显式推送 GitHub 分支并记录 SHA。生产发布仍需正式驱动包签名与受支持硬件列表；本地 TEST_ONLY 签名不能替代该门槛。

**停止与判定规则。** 自动化授权允许在 `.14`/`.100` 操作窗口、触发已计划的 UAC 并收集证据；不允许因脚本超时、任务“就绪”、GUI 不可见或设备暂时离线就假定已完成。遇到任何未知状态，保存当前 journal、ETL、事件和 SetupAPI 日志，不执行第二次系统写入；用独立只读回读判定 PASS/FAIL/INCONCLUSIVE。若必须重启，先验证恢复路径和待重启阶段，再执行本事务所需的最小重启并在上线后核对设备与 journal。任何失败都先恢复当前事务，不操作另一台机器。

#### C2-3 执行记录：PnP 重启结果与防重放门禁（2026-11-25）

- 将 PnP journal 升级到 v4，同时保留对旧 v3 文件的读取并在新写入时迁移。新增 `AwaitingReboot` 状态；`DiInstallDevice` 现在传入 `NeedReboot` 输出，不再让 Windows 隐式弹出不可观测的重启对话框。
- Windows 明确要求重启时，管理器先持久化等待状态，再重新读取组件状态。`--resume` 只核验设备重新枚举后的状态；在组件未出现时不会再次重装当前基础驱动。若旧版 `IntentDurable` 父设备操作仍是写前状态，也禁止自动重放并将事务转为明确冲突，避免再次进入无进展循环。
- 把预检错误拆分为 Driver Store 不可读、同名包不可信、可信包哈希不同等情况，替代原来“未知、不可信或不同”合并提示。设备操作仍使用按所选父 devnode 的 `DiInstallDevice`；没有改为影响所有匹配设备的 `DiInstallDriver`。
- `.14` 新只读基线：XinYi Stereo 及当前列出的 Intel Display Audio、Realtek、USB、DroidCam、AudioRelay 设备均为 PnP `OK`；Driver Store 中没有本产品 Extension/APO INF 候选包。该读回发生于新安装之前，不能证明 APO 已安装或运行。

**验证：** Visual Studio 18 2026 x64 Debug/Release 全量构建成功；两种配置的 CTest 均 `22/22` 通过，包含旧 v3 journal 读取并迁移到 v4 的回归用例、重启状态持久化、重启后状态读回和禁止父驱动自动重放。Release CLI `self-test` 通过，`git diff --check` 通过；本批源码完成后已运行 `graphify update .`。本记录编写时 TEST_ONLY 包签名与设备级安装仍待执行；后续签名状态见 C2-4。

#### C2-4 执行记录：组件化 Win10 TEST_ONLY 包交付与设备门槛（2026-11-25）

- 基于 `e779b2c` 源码构建组件化 APO 包。WDK `InfVerif` 与 `Inf2Cat` 对 Win10 和 Win11 目标配置均通过；此结果是静态包检查，不代表 Win11 实机兼容或 APO 激活通过。
- 仅生成 Win10 x64 `TEST_ONLY` 签名包；签名证书指纹为 `19B10D644AB89D1A57DE9AB607CB08E2E740874C`。SignTool 验证管理器、APO DLL 和两个 CAT；目录成员验证覆盖 Extension INF、Component INF 和 DLL；离线包核验接受两份 INF。此测试签名不适用于生产分发。
- 本机 ZIP：`build-vs-verify/apo-test-signed/e779b2c-componentized-TEST_ONLY-20261125-r1.zip`，SHA-256 `758C48A89C944E5435A71E55F455F5216691C1DB7FB0F3D46B764BCDAD02A4A9`。复制到 `.14` `D:\TEMP\MNA-APO-e779b2c-Win10-TEST_ONLY.zip` 后再次计算的 SHA-256 一致。包内提升管理器本机与远端 SHA-256 均为 `257844CBC31417666ABCFDFB7A2FC9DF2366EE6543FA5EC2D5AECD67B0D4C2DE`。
- 安装前独立读回 `.14`：目标是 `耳机 (XinYi Stereo)`，Endpoint ID 为 `SWD\MMDEVAPI\{0.0.0.00000000}.{8DF32C08-20EB-4C49-BACA-64C1A9102CB7}`，PnP `Status=OK`。这只证明目标仍在线；该次记录没有执行安装或修改其 PnP/音频状态。
- **当前门槛：** 组件包已准备，XinYi 安装、组件节点创建、AudioDG 激活、非静音流回调、+6 dB 测量及精确恢复均未验证。下一步只在 `.14` 对该 XinYi 端点执行一次此哈希对应的 TEST_ONLY 安装；若出现待重启，则先持久化并复核 `AwaitingReboot`，按需要完成一次重启后只做读回续办，禁止重复基础驱动安装。观察到任何未知状态先保全证据并停止写入。`.14` 全链通过前不得操作 `.100`。

#### C2-5 执行记录：Extension INF 设备匹配安装修正（2026-11-25）

**卡点证据与原因。** `.14` 上一次组件化事务 `{CE1B68FC-AF4A-4CC9-A039-90F988340BFB}` 在父设备安装阶段停止。独立读回显示 `AudioDeviceExtension.inf` 与 `MeetingAudioNormalizerSystemGainAPO.inf` 已进入 Driver Store（当时发布名 `oem96.inf`、`oem97.inf`），但 XinYi 的父设备没有由产品 Extension INF 创建的 SoftwareComponent 子节点；父设备仍使用 Microsoft Bluetooth A2DP 基础驱动。旧实现筛选出当前基础驱动候选并对该候选调用 `DiInstallDevice`，其效果是重装/重新枚举基础驱动，不能证明 Extension INF 已按匹配硬件 ID 安装。包已暂存不等于扩展 INF 已应用，也不等于 APO 运行。

**本批实现。** 只读预检现在解析签名 Extension INF 当前 Windows 版本/架构实际适用的 Models 节，并读取目标父设备硬件 ID，优先选择 INF 与设备共同声明的最具体 ID。预检枚举在线 PnP 设备，只有该 ID 唯一匹配到事务绑定的父设备时才允许继续；无匹配、同 ID 多设备或 INF 模型不适用均在写设备前拒绝。正式操作改为以该确切硬件 ID 和包内 Extension INF 调用 `UpdateDriverForPlugAndPlayDevicesW`，不设置强制覆盖标志，保留 Windows 的包排名，并返回重启状态；事务既有的后置快照仍核验父设备基础驱动与已记录身份。实现依据是微软 Extension INF 的本机验证示例使用 `pnputil /add-driver <extension.inf> /install` 创建 SoftwareComponent 子节点，以及微软建议按已匹配设备安装驱动包的 PnP API 指引。API 按硬件 ID 扫描在线设备，因此预检遇到重复 ID 会拒绝；设备在预检后新接入的并发竞态仍需在实机验证中关注。

**离线验证。** Visual Studio 18 2026 x64 Debug 与 Release 全量构建通过；Debug 和 Release 全量 CTest 均 22/22 通过；Release `meeting_normalizer.exe self-test` 与 `git diff --check` 通过。代码图谱已更新，`graphify-out/` 为本地生成文件，不纳入提交。此验证不代表 Extension INF 已在任何设备成功安装。

**设备边界。** 旧事务 `{CE1B68FC-AF4A-4CC9-A039-90F988340BFB}` 不恢复、不重放；不卸载当前 Driver Store 中已有的 `oem96.inf`/`oem97.inf`，也不修改其他设备。`.14` 最近只读观察确认仍为 Windows 10 Enterprise LTSC build 19044，`TEMP` 仍指向 RAM disk `R:\Temp`；安装包和报告继续使用 `D:\TEMP` / `D:\Documents`。SetupAPI 是否因 RAM disk 产生限制尚无证据，不将其认定为此次原因。此记录完成时，新代码尚未在设备上运行；组件节点、AudioDG 加载、0 dB 回调、固定 +6 dB 响应、恢复差异为零均待验证。严格按顺序先 `.14` XinYi，全部通过后才准许 `.100`；Win11 仍只有静态兼容目标、没有实机验收。

**下一步门槛。** 先把本批源码、测试与记录提交并推送到 `codex/apo-device-gain-plan`，再从提交构建并重签一份 Win10 x64 TEST_ONLY 包。转移前后核验 ZIP、管理器、APO DLL、INF、CAT 与签名者摘要；`.14` 现场重新读取 XinYi Endpoint ID、父 PnP 实例、硬件 ID、当前基础 INF、服务和重启状态。全部一致且旧事务仍停止时，创建全新事务执行一次安装。若操作失败、得到冲突、设备重枚举、需重启或出现任何未预期 PnP 状态，先保留本次日志并按事务恢复门禁处理，禁止自动重试同一安装动作。`.14` 全链与逐值恢复通过后，才重新读 `.100` 并逐设备验收。

**微软参考：** [Storage Firmware Update Driver 中安装 Extension INF 并核验 SoftwareComponent 子节点的示例](https://learn.microsoft.com/en-ca/windows-hardware/drivers/sfu/storage-firmware-update-driver#install-the-extension-inf-to-create-new-software-hardware-identity)；[PnP 驱动安装 API 选择指引](https://learn.microsoft.com/en-us/windows-hardware/drivers/install/functions-that-simplify-driver-installation)；[UpdateDriverForPlugAndPlayDevicesW](https://learn.microsoft.com/en-us/windows/win32/api/newdev/nf-newdev-updatedriverforplugandplaydevicesw)。

#### C2-6 执行记录：`.14` Extension INF 安装、精确恢复与内存阻塞（2026-11-25）

**代码与离线验证。** 当前提交 `99d1d28e8eb3b6acab2e42eb20ae883e1f2c031c`（`Install APO extension by exact device ID`）修正了 C2-5 的组件安装路径：先把签名 Extension INF 的适用 Hardware ID 与目标父设备 ID 做唯一匹配，再通过 `UpdateDriverForPlugAndPlayDevicesW` 将该 INF 安装到确切父设备；不再对 Microsoft Bluetooth A2DP 基础驱动调用 `DiInstallDevice`。Visual Studio 18 2026 x64 Debug/Release 全量构建成功，CTest 均 `22/22`，Release CLI `self-test` 与 `git diff --check` 通过。该修复只在 `.14` 做了这一条设备结构验收，尚不足以证明其他硬件族、Windows 11 或 APO 实时行为均兼容。

**设备与安装证据。** `.14` 为 Windows 10 Enterprise LTSC x64 build `19044.7846`。目标是活动的 XinYi Stereo Bluetooth A2DP 播放端点，MMDevice ID 为 `{0.0.0.00000000}.{DB97E266-FD21-49E5-9936-6C18512389B7}`，Endpoint GUID `{DB97E266-FD21-49E5-9936-6C18512389B7}`。提交 `99d1d28` 对应的 Win10 x64 TEST_ONLY 包通过前置签名/摘要核验并送至 `.14` `D:\TEMP\MNA-APO-99d1d28-TEST_ONLY`。安装事务 `{B2C9EA47-DB10-4A29-A4E3-C8B03658A1DB}` 的受保护 endpoint journal SHA-256 为 `F8CF4071BC868D22B9C0327E276FD9CCE5962BF4742B823DD7E2B9E8314A39AC`，phase 为 `AppliedPendingValidation`，唯一 FxProperties 写操作已记为 `Applied`。安装后匿名基线 SHA-256 `28E6BA64E2642B477D5045907494DC3BA27CF3D966B849CB4DF73EC32144F726`（本机留存于 `build-vs-verify/remote-apo-99d1d28-postinstall-20261125-r2.json`）显示 P16 XinYi 为活动默认播放/通信端点，效果链共 8 项、`product_effect_referenced=true`，关联 `SWC\VEN_MAN&CID_SYSTEM_GAIN_APO` SoftwareComponent 状态 `READY`、`oem97.inf`、已启动。父设备仍由 `microsoft_bluetooth_a2dp_src.inf` 驱动。结论为 **PASS（Extension INF/SoftwareComponent/端点效果链安装结构）**，不等于 AudioDG 已加载 APO。

**运行探测结果。** 第一次 E2E 探测误用只有 GUID 的设备参数，WASAPI 报 `0x80070057`，探针在测试音与增益写入前安全退出；没有设备写入。随后改用上述完整 MMDevice ID 重试，`.14` 弹出应用无法启动 `0xC000012D`，Windows 同时提示设备内存不足，任务管理器显示内存约 90%。进程没有进入 `main`，没有开始发声、没有调用 APO、没有施加 `+6 dB`，也没有改变 Windows 主音量。修正后的运行日志为 `.14` `D:\Documents\apo-endpoint-gain-e2e-20261125-r2.log`。因此此项判定为 **INCONCLUSIVE / NOT RUN（环境提交额度阻止启动）**，不是 APO 激活失败，也不是增益错误。不要通过重复启动同一探针消耗剩余提交额度；不要因用户睡眠而关闭无关应用或强制终止浏览器来腾内存。

**恢复与当前设备状态。** 为保持实机可用，已用管理器 `--restore {DB97E266-FD21-49E5-9936-6C18512389B7}` 恢复该端点的 FxProperties。恢复事务 `{9F6A66EF-8DB9-4A5D-A099-1F4143C8C6FE}` 关联安装事务 `{B2C9EA47-DB10-4A29-A4E3-C8B03658A1DB}`；恢复 journal SHA-256 `AA3C90D8127DDF02167BCAF3DD77327D72E19DCE6A74567458D34507E8921DA6`，phase `Restored`，唯一恢复写操作 `Applied`，日志无错误。管理器明确报告端点已恢复到安装前记录的 FxProperties；组件与 Driver Store 包仍保留。本机根据仓库 journal 格式解码两份二进制日志并重放恢复操作，恢复后键状态、值名、类型和原始字节与安装 journal 的原始快照完全一致。

恢复后再次运行匿名、只读设备基线采集器，报告 SHA-256 `DACF77999E229233A2CA2C189645EE652E1D988AD2B33F3C1D4441AF4588B899`（`build-vs-verify/remote-apo-99d1d28-postrestore-20261125.json`），报告解析成功、30 个端点、warnings 为空。P16 XinYi 仍活动且为 Console/Communications 默认端点，FxProperties 键存在且恢复为 7 项，`product_effect_referenced=false`、`legacy_r6_referenced=false`；Bluetooth A2DP 父设备 present/started，产品 SoftwareComponent `READY` 且 started。`DisableProtectedAudioDG=1` 为只读观测到的既有策略值，本事务没有改动。`system_effects` 可读状态仍为 `unknown`。恢复门槛为 **PASS（journal 操作完整、重放精确匹配原始快照、独立后置基线未见产品 EFX 引用、端点仍活动）**。当前效果链已恢复；不要把保留的软件组件误报为端点仍在使用 APO。

**当前分层状态。**

| 门槛 | 结果 | 证据/限制 |
| --- | --- | --- |
| 本地构建/单元验证 | PASS | Debug/Release 构建成功；Debug/Release CTest 各 `22/22` |
| 管理器 TEST_ONLY 签名 | PASS | 新包 `build-vs-verify/apo-test-signed/local-ready-attach-TEST_ONLY-20261125-r1`；管理器 SHA-256 `90E2336FEE95F059211D1BAFE3FF2D6EEDE635E081D74286F7FFA2E1ADDCD8FA`；4 个签名文件 SignTool `/pa` 均通过 |
| Extension INF 唯一设备匹配 | PASS（XinYi 单端点） | 精确父硬件 ID 安装后创建 SoftwareComponent；不能推及其他配置 |
| 首轮 `.100` PnP 组件 | PASS（结构层） | PnP 日志完成，组件在 NVIDIA 父设备下为 `READY`；用户报告安装无错误 |
| 首轮 `.100` 端点 EFX | INCOMPLETE | 日志写入的是后来消失的 endpoint GUID；当时复查的新 endpoint 没有产品引用 |
| 当前 `.100` NVIDIA 目标 | BLOCKED_DEVICE_NOT_PRESENT | 最近 WASAPI 枚举状态为 `NOTPRESENT`；目前没有活动的非 Realtek 测试目标 |
| `.100` Realtek 旧 R6 引用清理 | PASS | 旧 `{743DBBC0-…}` 从 Composite EFX 移除，恢复为历史 OEM `{A29EB043-…}`；独立后置基线确认无 R6 引用 |
| 当前 `.100` Realtek 安装预检 | PASS（只读）/ PENDING（确认） | 管理器通过只读包与链路预检并显示安装确认框；尚未创建事务日志或写入设备。Equalizer APO legacy EFX/SFX 与 Realtek OEM Composite EFX 原值保持不变 |
| APO 被 AudioDG 激活/初始化 | NOT_RUN | Realtek 效果链顺序待验证，当前没有活动的非 Realtek 替代端点；尚未运行本机端点探针 |
| APO 连续回调、0 dB 透传、`+6 dB` 及限幅 | NOT_RUN | 没有测试音或样本测量 |
| 会话控制器 GUI E2E | NOT_RUN | 依赖 APO 回调/增益门槛先通过 |
| `.14` XinYi FxProperties 恢复 | PASS（历史证据） | journal 重放与独立 post-restore 基线匹配；当前阶段不操作 `.14` |
| `.100` 本机恢复 | NOT_RUN | 新的 EFX attach 尚未执行 |
| Windows 11 实机 | NOT_AVAILABLE | 只做过 Win10/Win11 INF 静态兼容检查 |

**当前执行顺序（已按用户最新要求改为本机优先；此前“先 `.14`”的顺序作废）。**

1. 只在本机 `.100` 推进。当前唯一 ACTIVE 的 Realtek 默认播放端点 P17 是测试目标；保留 Equalizer APO legacy EFX/SFX、Realtek OEM Composite EFX、默认设备和主音量。
2. 对按槽位保留并追加后的真实链路做可回退 TEST_ONLY 验收。安装后先核对事务、组件父设备和 FxProperties；随后验证 AudioDG 加载、Equalizer APO 与 OEM APO 仍在链、产品回调与实际增益。不能证明各效果同时工作时，停止并精确恢复安装前快照，不据此扩大设备支持范围。
3. 当前签名包为 `build-vs-verify/apo-test-signed/542e5b3-realtek-equalizer-coexist-TEST_ONLY-20261125-r2`。旧组件包 `oem26.inf` 已导出并按用户授权移除；安装器只读预检已通过，当前等待“是(Y)”确认。本机事务完成后再启动音频运行探针；NVIDIA 端点不是当前目标，`.14` 保持暂停。
4. 对通过门禁的单个端点执行安装，安装前持久化精确快照；写后独立核对 PnP/journal、父设备/组件身份、FxProperties 精确产品引用和服务状态。
5. 结构通过后，使用**实时完整 MMDevice endpoint ID**运行端点探针：证明 AudioDG 加载和回调推进，再验证 0 dB 透传、`+6 dB` 输出约 `1.9953×`、限幅峰值不超过 0.98、撤回至 unity、超时/旁路行为和 Windows 主音量不变。保存每阶段日志与摘要；失败即停。
6. 探针通过后，在 `.100` 完成 GUI controller E2E：会议会话先升至 100%，满足缺口条件后 APO 增益渐进；其他音源/路由不明时回退。随后用事务管理器恢复该端点、独立采集基线并逐值比较 FxProperties。安装、AudioDG、回调、增益、回退、GUI 与恢复全部通过后，才标记 `.100` 完整通过。
7. 只有 `.100` 本地闭环全部通过后，才恢复 `.14` 测试；先重新读取 `.14` 最新端点、父设备与内存基线。Win11 继续只做静态构建/INF 检查，除非取得 Win11 实机。

不同设备矩阵仍按 Realtek、HDMI、USB、Bluetooth A2DP/HFP、虚拟输出逐个积累证据；未完整验收的 profile 不进入“已支持”白名单。`.100` Realtek 安装结构尚未写入；安装器预检与包身份已通过，实际 AudioDG 顺序、共存和增益仍待实机验收。不得将 PnP 组件 `READY` 等同于端点已挂接或 APO 已运行。

**证据与交付边界。** 本轮源码尚未提交；当前代码与开发计划在 `codex/apo-device-gain-plan` 上有未提交改动。`.14` 安装结构/恢复属于历史证据，当前未操作；不能替代 `.100` 验收。`.100` 首轮 NVIDIA 组件 provisioning 属于历史结构证据；当前使用 Realtek P17、新的 r2 Win10 x64 TEST_ONLY 包。`build-vs-verify/` 中的签名包、基线、journal、旧包导出、日志和探针产物是本机审计副本，不加入 Git。后续结论继续区分源码构建、签名包、PnP/端点结构、AudioDG/回调、实际增益、GUI E2E 与恢复，不以较低层成功替代更高层验收。

#### C2-7 执行记录：`.100` Realtek R6 Composite 残留清理（2026-11-25）

**范围与基线。** 本机 `.100` 当前默认活动端点为 Realtek P17 `{A89D1151-AD5E-4B47-B21C-34B1FE5AF14D}`，PnP 音频父设备为 `HDAUDIO\FUNC_01&VEN_10EC&DEV_0298&SUBSYS_10280774&REV_1001\4&2e17cfb4&0&0001`，驱动为 Realtek Semiconductor Corp. `6.0.8816.1`、`oem74.inf`。旧 R6 受保护快照 `2026-11-14 01:11:26` 记录了同一父设备的 OEM Composite EFX 值 `{A29EB043-6CE2-4ee2-B38C-F58719E0D88F}`。旧版强制卸载审计已记录 `DriverPackagesPresentAfter=0`、`SoftwareComponentNodesPresentAfter=0`、移除旧 `{7BFB47E5-…}` COM 类；当前 HKLM COM/AudioEngine 中也不存在遗留 R6 `{743DBBC0-…}`。此前残留只在 Realtek Composite EFX 值中仍可见。

**单值恢复。** 管理员只读导出整个目标 FxProperties 键后，按同一父设备历史 OEM 基线，将 `{D04E05A6-594B-4FB6-A80D-01AF5EED7D1D},15` 从 `REG_MULTI_SZ [{743DBBC0-7F11-4AC0-9D8E-77841AC10A01}]` 恢复为 `REG_MULTI_SZ [{A29EB043-6CE2-4ee2-B38C-F58719E0D88F}]`。预写 `.reg` 备份 SHA-256 `F4D53FB9181B03C7DC186849589E056A02F26162380AF347D6DFDE5A7583475D`；完整写前快照 SHA-256 `825FD542D45241773C52C7B106CAB618807262D9269FC09392931DF5CFFDE6D5`；写后快照 SHA-256 `0979682E3FCA91D034E11B08A6207E9D323D9E3D3402C83480B3FABF32A1B7F3`，其余 179 个值逐项保持不变。Equalizer APO 的 legacy EFX `{EC1CC9CE-FAED-4822-828A-82A81A6F018F}` 与 PreMix `{EACD2258-FCAC-4FF4-B36D-419E924A6D79}` 未改。管理员 ACL 明确授予 `ReadKey|SetValue`；宽泛的 .NET `OpenSubKey(path, writable:true)` 因请求额外权限而失败，改用最小 `RegistryRights.ReadKey|SetValue` 后完成受控写入。

**后置检查与结论。** 独立 Release 设备基线 SHA-256 `8D7E1CCF791C75A767D0BE1F345ECFE0E439E442C1704D6088BBFD35D44FD547`（`build-vs-verify/local-100-baseline-20261125-r2-post-cleanup.json`）显示 Realtek 仍为活动默认端点，父设备 present/started，`legacy_r6_referenced=false`、`product_effect_referenced=false`，本项目组件为 `NOT_INSTALLED`；所有枚举端点中均无旧 R6 引用，`AudioEndpointBuilder` 与 `Audiosrv` 均 Running。清理解除旧 R6 专属门禁，但当前效果状态为 `EFFECT_CHAIN_UNVERIFIED`，原因是 Equalizer APO legacy EFX 与 Realtek OEM Composite EFX 两个槽同时存在、项目预检尚未验证其处理顺序。此结果为 **PASS（旧 R6 引用清理）**、**BLOCKED（Realtek APO 安装/运行验收仍需验证 EFX 共存顺序）**；没有安装新 APO、重启音频服务、运行 AudioDG/增益探针或操作 `.14`。原始快照、`.reg` 备份、回读和结果记录保存在 `build-vs-verify/local100-realtek-r6-cleanup-20261125/`，只作本机审计证据，不加入 Git。

**下一步。** 本节描述的 R6 残留清理是 C2-8 的前置历史；后续效果链共存验收与当前设备状态以文末 C2-8 为准。保持 Equalizer APO 注册原样；`.14` 仍按用户要求暂停。

#### C2-8 执行记录：`.100` Realtek 与 Equalizer APO 共存安装准备（2026-11-25）

**目标与当前设备。** 仅在本机 `.100` 验证 Realtek 播放端点 P17 `{A89D1151-AD5E-4B47-B21C-34B1FE5AF14D}`，父设备为 `HDAUDIO\FUNC_01&VEN_10EC&DEV_0298&SUBSYS_10280774&REV_1001\4&2e17cfb4&0&0001`，基础驱动为 Realtek `6.0.8816.1`。新鲜 FxProperties 回读确认 legacy EFX `{D04E05A6-594B-4FB6-A80D-01AF5EED7D1D},7` 仍为 Equalizer APO `{EC1CC9CE-FAED-4822-828A-82A81A6F018F}`，legacy SFX `...,5` 仍为 Equalizer APO `{EACD2258-FCAC-4FF4-B36D-419E924A6D79}`，Composite EFX `...,15` 仍为 Realtek OEM `{A29EB043-6CE2-4ee2-B38C-F58719E0D88F}`。对所有当前 Render FxProperties 的只读扫描未发现本产品 APO EFX 引用。

**包身份冲突及处置。** 上一版管理器在任何设备/注册表写入之前，因 Driver Store 中存在摘要不同的可信产品包而安全拒绝。扩展包 `oem20.inf` 同时适用于 Realtek 与 NVIDIA；其 Extension INF 字节与当前包完全一致，但重新生成的 CAT SHA-256 不同。已用 SignTool `/pa /v /c` 验证 Driver Store 中原 CAT 对当前精确 INF 的成员签名有效，因此 r2 包复用旧 CAT，SHA-256 `22A68CE022DBA36701B73EE0971897E4E1A9191208598F09CE7B9B0BB2F30440`，与当前安装的 `oem20` CAT 一致；未移除或改写该共享 Extension 包。旧组件 `oem26.inf` 的 INF 摘要相同，但 DLL 是旧构建（SHA-256 `FD238868D24FD7F80BB34D86396CAF76006D98456048F31C24696B3A5EB63357`），不能用于当前源码验收。只读 PnP 证据显示它只绑定至 NVIDIA 软件组件，父设备为 `HDAUDIO\\FUNC_01&VEN_10DE&DEV_0083&SUBSYS_102807C0...`，当前 NVIDIA/其他 Render 效果链均没有产品引用。按用户明确授权清理旧版残留，先通过 `pnputil /export-driver oem26.inf` 将 INF/CAT/DLL 及其 SHA-256 导出至 `build-vs-verify/local100-obsolete-oem26-export-20261125/`，再运行 `pnputil /delete-driver oem26.inf /uninstall`（未使用 `/force`）。卸载后旧 DriverStore 目录消失；NVIDIA 子设备回退至 Windows `c_swcomponent.inf` 通用组件驱动，Realtek Equalizer APO 与 OEM FxProperties 原值逐项不变。基础音频驱动和 `oem20.inf` 均保留。

**r2 包核验。** 包位于 `build-vs-verify/apo-test-signed/542e5b3-realtek-equalizer-coexist-TEST_ONLY-20261125-r2/`。Manager SHA-256 `D8B5F4CD7492FEFA1909931AD1BC7334BB9D0438FEE9C6370ADF95E29FC6B553`；Extension INF/CAT SHA-256 分别为 `16347159FD6429CEA8020496C63ED595FFA7184080F4E31DF34DC5DDB70EE770`、`22A68CE022DBA36701B73EE0971897E4E1A9191208598F09CE7B9B0BB2F30440`；Component INF/CAT/DLL SHA-256 分别为 `867368C266D417BBF74C6CF239F839EFAC3EC2C7D132A86917D8BFC3B0AACC71`、`9738F9F2CFF3202405FD41C595002185A20BB0A2F527DC54D5AD86EF1BC8513E`、`A04030ADA568D7A1D4C0CE4974381AE18BE37E87A2B8B8DE94D95E0B625A227A`。SignTool `/pa` 与 Extension/Component INF、APO DLL 的目录成员核验均通过；CAT 使用本机 TEST_ONLY 证书，不是生产签名。

**当前验收状态。** 新 r2 管理器对 Realtek GUID 的只读安装预检通过，并显示确认框：“将安装或关联 APO”，目标仅为 Realtek；确认内容说明将创建一个父设备事务，并可能重新安装对应音频驱动。本次 `RunInstallRequest` 先完成只读 `BuildInstallTransactions`、再等待确认，只有确认“是”后才创建受保护存储并保存写前事务，因此当前这次尝试仍未生成事务日志、安装 Extension/Component、改动 EFX 或重启音频服务。CUA 的鼠标与键盘输入未能发送给提升权限的管理器窗口，现需在本机 `.100` 点击“是(Y)”后继续；这是执行门槛，不是再次征求安装授权。完成后必须独立核对新事务与真实端点/父设备/组件、FxProperties 中 Equalizer APO 与 OEM 项保留且产品 EFX 正确追加，再检查 AudioDG 加载、回调、0 dB/`+6 dB`/限幅/恢复、GUI E2E 和精确 FxProperties 回退。若任一共存行为无法证实，立即按写前快照恢复；不操作 `.14`。

#### C2-9 执行记录：`.100` 安装卡点修复、Realtek 基线恢复与 EAPO 选择器权限阻塞（2026-11-26）

**当前范围。** 只操作本机 `.100`（`DESKTOP-P4KE07O`，`192.168.10.100`），不操作 `.14`。父设备仍是 `HDAUDIO\FUNC_01&VEN_10EC&DEV_0298&SUBSYS_10280774&REV_1001\4&2e17cfb4&0&0001`，Realtek `oem74.inf`、版本 `6.0.8816.1`。父设备 Extension 操作后，当前活动默认输出端点为 `{B165BB67-44BF-458A-8F63-EF0E33AEFE7D}`，PnP `OK`；原 EAPO 子 APO 记录仍指向重枚举前端点 `{A89D1151-AD5E-4B47-B21C-34B1FE5AF14D}`。Windows 为 10 Enterprise LTSC 21H2 build `19044.7846`。

**根因证据。** 首轮安装管理器把 `CommandLineToArgvW` 返回的参数字符串包装成 `std::wstring_view`，随后先 `LocalFree(rawArguments)` 再解析这些 view，构成确定的 use-after-free；用户看到的无效管理器请求与此一致。另一个失败点在父设备 Extension 安装后：驱动操作会触发端点/SoftwareComponent 重枚举，原 executor 只读一次快照便把暂时未出现的子设备状态当成最终失败。恢复逻辑还会覆盖当前目标和当前 FxProperties 基线，丢失事务最初要恢复的设备证据。这三个问题均在本轮源码中处理。

**代码修复与离线验证。** 管理器先把命令行参数复制到拥有所有权的 `std::wstring`，再释放系统分配数组并建立 view；父设备安装后增加有上限的只读等待，最多 30 次、每次最多 2 秒（总计 60 秒），等待期间不重复执行 PnP 安装；到期时保留持久化 Intent 并停止，若系统明确要求重启则立刻记录 AwaitingReboot。PnP journal 写为 v5，分开保存可更新的当前目标/基线和不可变的 `originalTargets` / `originalEndpointFxBaselines`；旧 v3/v4 journal 可读取并升级，后续保存写成 v5。覆盖了参数/transaction 相关测试、超时不重放、恢复基线不被 rebind 覆盖、v3/v4 升级与 v5 往返。Visual Studio 18 2026 x64 Debug/Release 全量构建成功，CTest Debug/Release 各 `22/22` 通过；`graphify update .` 成功。TEST_ONLY r3 包为 `build-vs-verify/apo-test-signed/542e5b3-realtek-equalizer-coexist-TEST_ONLY-20261126-r3/`，Manager SHA-256 `168CDC8A1851B0706BBE6B35BE47730CA7B7D80699AE84894245E7101CEFEC09`；管理器、APO DLL、两份 CAT 与 INF 成员签名核验通过，包内原有 INF/CAT/DLL 未被重建或替换。证书只供本地 TEST_ONLY，不代表生产签名。

**`.100` 安装前状态与 R6 清理。** 旧父事务 `{976716B6-63C6-43A9-B4D8-5A52D938914B}` 的原始 journal SHA-256 为 `58FCDC63F50E0F27BCB5F89A5EF4CA8973F0CDDDBDC47AE25E02BE2585ED65EF`，v4、revision 4、phase `Applying`；Stage Extension 与 Stage Component 是 `Applied`，`InstallParentExtension` 为 `IntentDurable`。M0 写前基线 `build-vs-verify/local100-m0-pre-recovery-20261126.json` SHA-256 `2421E344BB35E9D9558C76BA55A94D3AEEE9168267FA723770B54B13B3004814`。它精确锁定当前父驱动、活动端点、FX 属性、全部 10 个父设备接口 FX\0 键、原 EAPO child association 与 EAPO 配置哈希。当前 active endpoint Composite EFX 原为 R6 `{743DBBC0-7F11-4AC0-9D8E-77841AC10A01}`；10 个父设备 FX\0 接口也残留同一 R6 值，能被后续端点枚举重新带回。

在管理员写入前脚本核验 M0 与 pending journal SHA、父设备/端点 GUID、INF/驱动版本、EAPO 配置哈希、音频服务和 10 项目标集合；逐键导出 `.reg` 并写入完整 before 快照后，才删除这 10 项旧 Composite 值，并将活动 endpoint `{D04E05A6-594B-4FB6-A80D-01AF5EED7D1D},15` 恢复至 Realtek OEM `{A29EB043-6CE2-4ee2-B38C-F58719E0D88F}`。结果 `build-vs-verify/local100-realtek-fx0-r6-cleanup-20261126-r1/cleanup-result.json` 为 PASS：删除 10 项；其他 FX\0 值和 endpoint FxProperties 与写前快照逐项一致；legacy EFX 保留 OEM 值；EAPO `config.txt` SHA-256 `B39256892B46161943E8974B4F20B244336FA05E8682820B30EC54C083A38CE0` 未变；`Audiosrv`、`AudioEndpointBuilder` 仍 Running；端点和父设备仍 `OK`。写入期间 pending journal SHA 与 EAPO 配置哈希仍与基线相同。独立回读确认 10 项 R6 接口值剩余 0 项、活动端点 Composite 和 legacy EFX 均为 OEM 值。清理脚本在只读预检时发现 Windows Registry DWORD 高位符号转换溢出；已改用 BitConverter 保持 DWORD 原始 32 位模式，再预检通过，随后才执行清理。原始 M0、全部 `.reg` 备份、before/after 快照和结果均保存在上述本机审计目录，不加入 Git。

**Equalizer APO 共存门槛。** 本机 Equalizer APO 为 `1.4.2`，配置文件哈希保持上述值。重枚举后的 EAPO `Child APOs` 目前仍只有旧 endpoint `{A89D1151-AD5E-4B47-B21C-34B1FE5AF14D}`；当前默认 Realtek 端点 `{B165BB67-44BF-458A-8F63-EF0E33AEFE7D}` 在 Device Selector 中显示“可以安装 APO，默认设备”，尚未显示“已安装”。普通启动曾报 Qt 平台插件未初始化；设置进程级 `QT_QPA_PLATFORM_PLUGIN_PATH=C:\Program Files\EqualizerAPO\qt\platforms`、`QT_PLUGIN_PATH=C:\Program Files\EqualizerAPO\qt` 并把工作目录设为安装目录后，选择器可以打开。以 RunAsInvoker 打开的诊断副本选中过播放端 Realtek 后退出，但写后核验显示新端点 Child APO association 与 FxProperties 未变化，故判为未应用。随后以管理员权限成功显示同一选择器，但 CUA helper 为中完整性，不能点击高完整性窗口；未勾选任何设备，已关闭本轮诊断进程。初次启动时 EAPO 弹出“所需注册表值已更正，可能需要重启”的提示；事件中具体值未记录。当前 `DisableProtectedAudioDG=1`，且 EAPO 配置与已记录的 endpoint/父接口快照未改变；后续若再次启动 Selector，先审阅其自修复提示和结果，不把提示本身当作设备安装成功。Equalizer APO 的 Device Selector 是此设备选择的标准路径（安装器通过 `DeviceSelector.exe` 调用；见 [Equalizer APO 1.4.2 文件页](https://sourceforge.net/projects/equalizerapo/files/)）。

**当前分层判定。**

| 门槛 | 结果 | 证据与限制 |
| --- | --- | --- |
| 管理器参数解析 | PASS（源码修复） | `wstring_view` 不再引用 `LocalFree` 后的缓冲区 |
| 父设备安装后 PnP 枚举 | PASS（单测与实现） | 有界只读等待，不重放 PnP 操作，timeout 保留 Intent |
| Journal 原始恢复快照 | PASS（单测与实现） | v5 保存 original 快照，v3/v4 向后读取 |
| Debug/Release 与 CTest | PASS | 每种配置构建成功，CTest 均 `22/22` |
| TEST_ONLY r3 包身份 | PASS | Manager 和包成员 SignTool 核验通过；非生产证书 |
| Realtek R6 FX\0 残留清理 | PASS | 清除 10 项；Composite EFX 回到 OEM；其它值/config/services 未变 |
| EAPO 绑定到当前 `.100` 端点 | BLOCKED | 当前安装状态未变；高完整性 Device Selector 无法由现有 CUA helper 点击 |
| pending 父事务 `{976716B6-…}` | PENDING | phase `Applying`，最后操作 IntentDurable；未对 r3 运行 `--resume` |
| 自有 APO AudioDG/回调/实际增益 | NOT_RUN | 未在目标 endpoint 写入/恢复交易；未运行音频探针 |
| GUI E2E / 完整本机恢复 | NOT_RUN | 依赖上游音频运行门槛 |
| `.14` | PAUSED | 当前阶段完全未访问 |

**下一步可执行顺序。**

1. 在 `.100` 以管理员完整性运行 `DeviceSelector.exe`，工作目录固定为 `C:\Program Files\EqualizerAPO`，Qt 平台路径使用已核实的 `qt\platforms`。仅将当前默认播放端 Realtek Audio `{B165BB67-44BF-458A-8F63-EF0E33AEFE7D}` 选为已安装，不勾选录音设备或其它输出。若自动化仍受 Windows 完整性隔离，则由登录用户只完成该复选框与“确定”这一步；不要改用手工伪造 EAPO 注册表关联。
2. 关闭选择器后重新只读核验 EAPO `Child APOs\{B165BB67-44BF-458A-8F63-EF0E33AEFE7D}`、当前 endpoint FxProperties、原 EAPO 配置文件哈希、父设备和音频服务。只有确认当前 endpoint 关联有效且 OEM/EAPO 原有链保留后才继续。
3. 重新对父事务做只读核验：GUID、journal SHA/revision、parent hardware ID、当前 active endpoint、CAT/INF/DLL 哈希、R6 清理结果和服务状态均须符合本节记录。用修复后的 TEST_ONLY r3 manager 对原事务 `{976716B6-63C6-43A9-B4D8-5A52D938914B}` 执行一次 `--resume`；让其先观察当前组件状态，并仅在状态确定时续办。若状态 unknown，等待 60 秒后保留 Intent 并停止；不得重复调用 PnP 安装或新建同父设备事务。
4. 独立核对事务阶段、SoftwareComponent 的精确父设备/INF/状态、活动 endpoint GUID 与 Composite EFX。随后再验证 AudioDG 实际载入、回调序号、unity 透传、`+6 dB` 输出比约 `1.9953×`、限幅、撤回 unity 和 Windows 主音量不变。任一状态不确定时按本节 original 快照恢复，不宣称成功。
5. 音频探针通过后才跑 GUI controller E2E，验证会话音量先到上限、满足缺口条件后 APO 渐进增益、切换会话/端点时快速回退；再恢复目标端点并逐值比较 FxProperties。完整本机闭环通过后才重新评估 `.14`；本任务未授权提前恢复 `.14` 测试。

**交付边界。** 源码修复与测试已完成，设备验收仍在 EAPO 高完整性 UI 交互门槛处暂停。源文件和本开发文档提交至当前 `codex/apo-device-gain-plan` 分支；`build-vs-verify/` 下签名包、快照、事务导出、`.reg` 备份、脚本及操作报告是本机审计材料，不加入 Git。后续汇报继续区分软件实现、签名包、驱动/组件结构、端点效果链、AudioDG 回调、实际增益、GUI 和恢复证据。

#### C2-10 执行记录：EAPO 选择器完整性边界与当前验收基线（2026-11-26）

**选择器路径核查。** 本轮继续只操作本机 `.100`，`.14` 未访问。用官方 SourceForge 公开源码检查 Equalizer APO 的设备选择流程：`DeviceSelector/main.cpp` 对 `/u` 执行卸载，其余启动路径建立并运行设备选择对话框；`DeviceSelector.cpp::onDialogAccepted` 按勾选状态调用对应设备的 `install()` / `uninstall()` / `reinstall()`。安装脚本使用 `DeviceSelector.exe /i` 打开这段交互流程。公开实现没有按 endpoint GUID 静默安装的参数，因此不以手工伪造注册表值代替官方选择器。EAPO 开发文档说明它会保存被替换的原始 APO 值并继续调用原 APO，所以测试应通过选择器建立有效链路。参考：[DeviceSelector main.cpp](https://sourceforge.net/p/equalizerapo/code/ci/main/tree/DeviceSelector/main.cpp)、[DeviceSelector.cpp](https://sourceforge.net/p/equalizerapo/code/ci/main/tree/DeviceSelector/DeviceSelector.cpp)、[开发文档](https://sourceforge.net/p/equalizerapo/wiki/Developer%20documentation/)、[安装脚本](https://github.com/mirror/equalizerapo/blob/master/Setup/Setup.nsi)。

**权限隔离实测。** 原管理员 Device Selector PID `78280` 仍打开，默认播放端 Realtek P17 未勾选。受支持的窗口控制点击未改变选择。只读读取 Windows token integrity RID，当前 PowerShell/GUI 控制端为 `0x2000`（Medium），Device Selector 为 `0x3000`（High）；这个完整性级差符合 UIPI 输入隔离，当前控制端无法向该窗口提交有效输入。尝试从 Medium shell 直接启动同一程序，第二个 PID `31792` 也以 High 完整性运行；确认没有勾选或保存后，仅结束本轮新建的 PID，原窗口仍保留。未使用键盘注入、手工注册表关联或改变 Windows 安全设置。

**本轮独立回读。** Release 设备基线保存在本机忽略目录 `build-vs-verify/local100-eapo-selector-attempt-20261126.json`。Realtek P17 `{B165BB67-44BF-458A-8F63-EF0E33AEFE7D}` 仍是活动默认播放端，父设备 present/started，FX 状态 `EXISTING_EFX_CHAIN_CAN_BE_EXTENDED`，产品引用与旧 R6 引用均为 false。Composite EFX 和 legacy EFX 仍为 Realtek OEM `{A29EB043-6CE2-4ee2-B38C-F58719E0D88F}`，legacy SFX 仍为 Realtek OEM `{DA2C9ECE-7418-4906-B4FA-0A00B3EB88AA}`；EAPO `Child APOs` 只含旧 endpoint `{A89D1151-AD5E-4B47-B21C-34B1FE5AF14D}`。EAPO `config.txt` SHA-256 仍为 `B39256892B46161943E8974B4F20B244336FA05E8682820B30EC54C083A38CE0`；`Audiosrv` 与 `AudioEndpointBuilder` 均 Running。

旧父事务文件仍为 v4 原始恢复事务，长度 `22248` 字节，SHA-256 `58FCDC63F50E0F27BCB5F89A5EF4CA8973F0CDDDBDC47AE25E02BE2585ED65EF`，与 C2-9 的等待记录一致；r3 管理器尚未运行 `--resume`。本轮受保护目录清单和 journal 哈希回读留在 `build-vs-verify/local100-apo-transactions-20261126.json` 与 `build-vs-verify/local100-apo-journal-hash-20261126.json`，均不提交。

**当前门槛与后续。** 代码修复、Debug/Release 构建、CTest 和 TEST_ONLY r3 包核验继续保持 PASS；系统安装、当前端点 EAPO 绑定、AudioDG 回调、实际增益、GUI E2E 与精确恢复均未验收。由于当前唯一受支持的 EAPO 设备绑定路径是高完整性 Device Selector，而本机 GUI 控制代理低一完整性级，必须由已登录用户在 `.100` 已打开的选择器中仅勾选默认播放设备 Realtek Audio P17 并点击“确定”。这不是重新确认安装授权；这是当前自动化工具无法越过的 Windows 完整性边界。用户完成后应报告选择器最终结果（设备测试/重启提示或错误文本），再由管理器独立核对 EAPO Child APO、FxProperties、配置哈希、父事务和服务状态；所有检查通过后才允许一次性恢复父事务。`.14` 继续暂停。

#### C2-11 执行记录：`.100` EAPO 绑定核验通过，父事务等待继续确认（2026-11-27）

**EAPO 绑定结果。** 用户报告 Device Selector 操作后无错误提示。本机独立回读将该操作判为 PASS：默认播放端 P17 `{B165BB67-44BF-458A-8F63-EF0E33AEFE7D}` 仍 active/default-console，Realtek 父设备 `oem74.inf` present/started，组件状态 `READY`。当前端点 `FxProperties` legacy EFX `...,7` 与 legacy SFX `...,5` 分别指向 Equalizer APO `{EC1CC9CE-FAED-4822-828A-82A81A6F018F}` 和 `{EACD2258-FCAC-4FF4-B36D-419E924A6D79}`；Composite EFX `...,15` 保持 Realtek OEM `{A29EB043-6CE2-4ee2-B38C-F58719E0D88F}`。EAPO `Child APOs\{B165BB67-44BF-458A-8F63-EF0E33AEFE7D}` 已记录其原有 Realtek PreMix/PostMix APO 值，原旧 endpoint `{A89D1151-AD5E-4B47-B21C-34B1FE5AF14D}` 项仍保留。配置文件 SHA-256 仍为 `B39256892B46161943E8974B4F20B244336FA05E8682820B30EC54C083A38CE0`；`Audiosrv` 与 `AudioEndpointBuilder` 均 Running。匿名基线存于 `build-vs-verify/local100-eapo-post-select-20261127.json`，不提交。

**恢复前置核验。** r3 TEST_ONLY 包的 7 个 payload SHA-256 全部匹配 `SIGNING-REPORT.json`，管理器 SHA-256 为 `168CDC8A1851B0706BBE6B35BE47730CA7B7D80699AE84894245E7101CEFEC09`，Authenticode 状态 `Valid`；证书仅用于本机测试。原父事务 `{976716B6-63C6-43A9-B4D8-5A52D938914B}` 的 journal 仍为 `22248` 字节、SHA-256 `58FCDC63F50E0F27BCB5F89A5EF4CA8973F0CDDDBDC47AE25E02BE2585ED65EF`，两项音频服务运行正常。只按计划对该 GUID 启动一次 r3 `--resume`。管理器显示“从受保护事务日志恢复并继续执行已预检的 APO 操作。继续吗？”确认框；没有接受确认，因 GUI 控制端 Medium/manager High，点击尝试没有改变窗口。当前进程仍在该确认框等待，父事务后续写入、AudioDG 与音频探针尚未进行。

**当前状态与下一步。** EAPO 当前端点绑定与 EAPO/Realtek 原有链保留：PASS。管理器恢复确认：WAITING_FOR_USER（本机 `.100`）。用户需在标题为“Meeting Audio Normalizer APO 恢复”的窗口点击“是(Y)”以继续此前授权的父事务；管理器完成后先核对 journal 操作阶段、组件身份及端点 Composite EFX，再进入 AudioDG 回调、unity、`+6 dB`、限幅、回退和 GUI E2E 门禁。`.14` 继续暂停。

#### C2-12 执行记录：`.100` 安装结构通过，AudioDG 未激活（2026-11-27）

**用户反馈与独立安装核验。** 用户报告继续后管理器没有错误提示。随后只读基线 `build-vs-verify/local100-baseline-20261127-current.json` 确认默认 Realtek 播放端 `{B165BB67-44BF-458A-8F63-EF0E33AEFE7D}` 仍 active/default-console，系统效果启用；Realtek 父设备下的 Meeting Audio Normalizer SoftwareComponent 为 `OK/Started`，驱动 `oem26.inf`，设备相对 APO CLSID `{5942E524-E2ED-4EAB-A5B7-9B2587240838}` 已登记。当前 Composite EFX PID 15 包含 Realtek OEM APO 与产品 APO；Equalizer APO 的 legacy EFX/SFX 项及配置文件未被本轮诊断修改。该证据只判定 PnP/注册/端点链结构 PASS。

**运行探针结果：FAIL。** 在默认 Realtek 端点播放测试音时，探针收到 982 个 loopback 包，但未发现 `audiodg.exe` 加载产品 APO，也没有共享控制映射或端点回调；`OpenFileMappingW` 返回 Win32 错误 2，探针退出码为 1。AudioDG 未实际运行增益，因此本机增益、unity 透传、`+6 dB`、限幅和 GUI E2E 均不能判 PASS。探针在普通进程中直接 `CoCreateInstance` 返回 `0x80040154`，但该 CLSID 是设备相对注册，这个直接调用不等价于 AudioDG 按设备激活，不能据此单独归因。

**当前根因假设，不作为结论。** 实际注册值位于 SoftwareComponent 的设备相对类键 `HKLM\SYSTEM\CurrentControlSet\Control\Class\{5c4c3332-344d-483c-8739-259e934c9cc8}\0007`；全局 `HKLM\SOFTWARE\Classes\AudioEngine\AudioProcessingObjects\{5942E524-E2ED-4EAB-A5B7-9B2587240838}` 不存在。微软 Windows-driver-samples Issue [#491](https://github.com/microsoft/Windows-driver-samples/issues/491) 记录过相似的 HKR AudioEngine 注册未使 APO 加载、改用 HKCR 后加载的现象；当前微软 [APO 文档](https://learn.microsoft.com/en-us/windows-hardware/drivers/audio/implementing-audio-processing-objects) 又说明 Windows 10 1809 起支持 HKR APO 注册。两者存在实现/版本差异的可能，现有证据不足以决定把 Win10 包改成全局注册。

**ETW 状态与下一步。** 上一轮高权限 logman 会话启动后未找到 ETL；普通用户模式 ETW 明确返回 `Access is denied`。本轮以 `RunAs` 启动的采集子进程未留下管理员日志，桌面窗口清单也没有可操作的 UAC 对话框，因此这不算一次有效 ETW 采集。只读采集脚本 `build-vs-verify/run-local100-apo-runtime-etw-r4.ps1` 已准备好，需从提升权限的 PowerShell 运行；它会同时捕获 Audio、COMRuntime、User-Loader、CodeIntegrity 和产品 TraceLogging provider，再运行现有探针，不安装驱动、不写端点注册表、不改服务或系统策略。

1. 先取得有效 ETL/XML，按产品 TraceLogging 的 `DllGetClassObject`、`ApoInitialize` 阶段与 HRESULT 分层：无工厂事件表示 AudioDG 未发现/未尝试该类；有工厂而无初始化事件则查类激活；初始化失败则按事件中的端点集合、映射和 HRESULT 修正对应层。
2. 只有 ETW 确认缺少 AudioEngine 类发现时，才准备一个隔离的 TEST_ONLY Win10 注册变体，单独改变 AudioEngine 注册位置并重新签名；保持 CLSID、Realtek/EAPO 基线、端点链和其他变量不变。通过事务安装一次后立即重新采集 ETW/探针，失败按父事务原始快照恢复，不创建新 CLSID、不盲目重复 PnP 安装。
3. AudioDG 加载、初始化映射和端点回调均出现后，依次验 unity、`+6 dB`（输出线性幅度约 `1.9953×`）、限幅、停止后回零及 Windows 主音量不变；以上通过才运行 GUI controller E2E。

**当前分层判定。** 管理器无错误提示：用户观察；PnP SoftwareComponent、签名文件及端点 Composite EFX：PASS；AudioDG 加载/回调：FAIL；实际增益与 GUI E2E：NOT_RUN；根因 ETW：BLOCKED（提升权限采集尚未执行）。`.14` 保持暂停，Win11 仍无实机测试。本节不把结构安装成功描述成音频运行成功。

#### C2-13 执行记录：从安装成功转向音频接口效果关联（2026-11-27）

**用户反馈与当前基线。** 用户报告安装管理器完成且没有错误提示。该反馈只证明安装流程未显示错误，不代表 AudioDG 已加载 APO。`.100` 当前默认 Realtek 端点仍为 `{B165BB67-44BF-458A-8F63-EF0E33AEFE7D}`；MMDevices `FxProperties` 的 Composite EFX PID 15 为 `[Realtek {A29EB043-6CE2-4EE2-B38C-F58719E0D88F}, 产品组件化 CLSID {5942E524-E2ED-4EAB-A5B7-9B2587240838}]`，legacy EFX PID 7 为 Equalizer APO `{EC1CC9CE-FAED-4822-828A-82A81A6F018F}`。EFX 默认模式仍为 `AUDIO_SIGNALPROCESSINGMODE_DEFAULT`。音频服务运行；R9/R13/R14 探针没有产品映射、AudioDG 产品 DLL 或回调，故本机增益运行态仍 FAIL。

**新发现的注册层差异。** 当前 `AudioDeviceExtension.inf` 只把 APO SoftwareComponent 加到父设备；它没有注册任何 `KSCATEGORY_AUDIO`/Topology 接口的 `FX\0` 属性。当前安装事务写的是 MMDevices 端点 `FxProperties`。R14 虽在该端点的 PID 15 临时放入产品 CLSID，并重启两项音频服务，但没有触碰父设备的音频接口属性，结果仍未加载产品。恢复基线后，Realtek 接口 `FX\0` 的既有属性保留了 OEM Stream/Mode/EFX 与关联信息，但没有本产品 Composite EFX 引用。

**对照证据及根因假设。** `.100` 旧版 2026-10-30 Realtek E2E 曾通过：其 TEST_ONLY Realtek extension INF 用 `AddInterface` 对五个输出拓扑注册 `KSCATEGORY_AUDIO` 与 `KSCATEGORY_TOPOLOGY` 接口，在接口 `FX\0` 中把 Realtek EFX 与经典 APO CLSID `{7BFB47E5-40C2-4798-9DB5-A8CAB8BD746B}` 写入 Composite EFX PID 15；探针观察到 APO 回调，增益升至 `+1.17 dB`，Stop 后回到 `+0.27 dB`，Windows 主音量保持 `1.000000`。这证明当时的经典全局注册与接口关联路径在该设备可工作，但不证明当前组件化 CLSID 已工作。微软 APO 文档说明 Audio Endpoint Builder 通过音频接口的 `FX\0` 属性建立效果图，并允许经 INF 或运行时注册 `KSCATEGORY_AUDIO` 接口；Composite EFX PID 15 用于接口效果链多 APO 共存。基于当前缺失的接口级关联、R14 的端点级失败和旧版成功 INF，**最可能的阻塞点是只改了 MMDevices 端点效果值，没有把组件化 CLSID 关联进所选 Realtek 音频接口的 `FX\0` 效果属性存储**。该判断尚待受控 A/B 验证，不视为最终根因。[APO 注册与接口效果属性](https://learn.microsoft.com/en-us/windows-hardware/drivers/audio/implementing-audio-processing-objects) · [Composite EFX PID 15](https://learn.microsoft.com/en-us/windows-hardware/drivers/audio/pkey-compositefx-endpointeffectclsid) · [SetupAPI 设备接口属性](https://learn.microsoft.com/en-us/windows-hardware/drivers/install/accessing-the-properties-of-installed-device-interface-classes)

**下一步受控验证。** 不再重复 PnP 安装，不改 Equalizer APO 的 PID 7，也不动 `.14`。在 `.100` 现有组件化安装上，先对 Realtek 父设备的精确 10 个 audio/topology `FX\0` 属性键建立写前快照；只将已登记且签名核验通过的组件化 CLSID `{5942E524-E2ED-4EAB-A5B7-9B2587240838}` 追加到接口 Composite EFX，多 APO 链保留 Realtek OEM CLSID；随后重启音频服务并采集 ETW/运行探针。检查 AudioDG 加载、`ApoInitialize`、端点回调、共享映射及 Unity；无论通过或失败，都按快照逐项恢复接口属性并再次核对端点/EAPO 基线。若受控验证通过，再把接口属性读写、冲突检测、跨端点共享引用计数和崩溃恢复纳入安装管理器事务；若失败，按 ETW 的首个缺失层继续定位，不改用未经验证的全局注册作为正式实现。

**本节状态。** 安装无错误：用户观察；PnP/组件注册及端点 PID 15：PASS；当前组件化 APO AudioDG 加载/回调：FAIL；实际增益/GUI E2E：NOT_RUN；接口 `FX\0` 注册假设：待受控 A/B；文档外源码/设备状态：本节未修改。Win11 暂不做实机验收，`.14` 仍暂停。

#### C2-14 执行记录：R24 PnP 接口关联验证（2026-11-27，初始阶段曾被管理员权限阻塞）

**后续证据更正。** 本节最初写入时，R24 尚未执行，且把 `.100` 账户权限判断为阻塞。此后用户在本机授权并完成 UAC，R24 确实运行；实际结果及后续精确恢复记录见 C2-15。原“R24 PnP 安装与 AudioDG：WAITING_FOR_USER”仅代表当时状态，现已被 C2-15 的实测结果取代。

**用户观察。** 用户反馈安装完成且没有错误提示。该观察只记录为安装器 UI 未显示错误，不能证明本节准备的 R24 诊断包已安装，也不能替代 AudioDG/增益运行态证据。

**修正验证假设。** R23 已把组件化 CLSID 的全局 COM/AudioEngine 元数据与两条接口的 Composite EFX 值直接写入后重启音频服务；AudioDG 仍未加载 APO、回调为零，且全部值精确回滚。因此“接口属性缺少产品 CLSID”不足以解释失败，接下来必须区分“直接属性写入”和“通过匹配硬件的 Extension INF 触发 PnP 处理/重新枚举”。此前把 `{00000000-0000-0000-0000-000000000000}` 视为接口关联缺失的判断已撤回：它就是 `KSNODETYPE_ANY`，与历史 R32 INF 写入值相同。

**R24 诊断包准备结果。** 为 `.100` 当前 Realtek 父设备生成了仅匹配 `HDAUDIO\FUNC_01&VEN_10EC&DEV_0298&SUBSYS_10280774` 的 TEST_ONLY Extension INF；它使用实际 `SingleLineOutTopo` 接口引用，把 Realtek、Equalizer APO EFX 和产品组件 CLSID 按顺序写入 Composite EFX，保留端点现有 EAPO EFX/SFX 值。INF/CAT 构建、InfVerif、PowerShell 语法解析均通过；CAT Authenticode 状态为 Valid，签名者指纹与本机已安装 APO 组件一致。该包仅是 R24 单设备诊断制品，不是通用发布包。

**未执行原因及系统状态。** 运行器要求管理员令牌。当前 `.100` 的 `benzy` 账户是标准用户，本地 Administrators 组只列出内置 `Administrator`；直接运行在任何写入前被 `Run elevated` 拒绝。`Start-Process -Verb RunAs` 未生成 R24 写前快照或事务日志，也没有可见 UAC 确认窗口，父进程退出码为 1。只读复核显示候选包尚未发布到 Driver Store，Realtek 父设备仍选用基线扩展 `oem20.inf` 1.0.0.0，目标端点及两个音频服务仍在预期基线状态。R24 安装、探针、ETW 和回滚均为 `NOT_RUN`；没有把提权失败记作安装失败，也没有声称系统安装成功。

**下一步可执行步骤。** 用户在 `.100` 登录本地管理员，或手动启动管理员 PowerShell 并告知会话已准备好；不需要在聊天中发送密码。之后复用已签名 R24 包和 `build-vs-verify/run_local100_pnp_interface_r24.ps1`，先确认管理员令牌与写前快照生成，再按脚本完成单设备 PnP 安装、活动扩展 INF 核验、AudioDG 探针与 ETW，最后移除候选包、恢复 `oem20.inf` 并逐项核对端点 EFX、两条接口 `FX\0` 值及服务状态。只有同时满足候选包被选中、回调/映射证据有效、Equalizer APO 链保留和精确恢复，才接受该路径；失败则按首个缺失的运行层继续分析，不直接把 R24 改成产品默认安装路径。

**本节状态。** R24 制品静态签名/语法：PASS；基线只读核验：PASS；R24 PnP 安装与 AudioDG：WAITING_FOR_USER（本机需要管理员会话）；代码实现：尚未因该实验结果变更；`.14` 继续暂停，Win11 仍仅做兼容设计、不标记实测通过。

#### C2-15 执行记录：R24 失败证据、精确恢复与 Win10 迁移验收准备（2026-11-27）

**R24 实际结果。** `.100` 的 TEST_ONLY Extension 候选 `oem67.inf` 被 PnP 成功选中，随后候选包移除、基线 `oem20.inf` 重新生效。运行时探针成功播放测试音并收到 980 个 loopback 包，最响 RMS 为 `-26.76 dBFS`，但未检测到产品 APO 的 AudioDG 模块、控制映射或回调；因此安装结构 PASS、运行激活 FAIL、增益与 GUI E2E 未通过。该结果否定了“只缺接口 Composite EFX 关联”的单一原因解释：R24 已通过匹配父设备的 Extension INF 建立接口关联，但 AudioDG 仍未加载 APO。R23、R24 均不能单独确定首个缺失的 AudioDG 激活层。

**恢复与当前设备状态。** R24 试验的恢复曾由严格 GUID 守卫拒绝一次；之后按独立精确恢复流程核对原快照并完成恢复：候选包不在 Driver Store、`oem20.inf` 重新绑定、接口值与端点值恢复、两项音频服务运行。PnP 重枚举造成 Endpoint GUID 从旧值变化；当前只读回读的默认端点是 `{712BCB7A-9299-40E5-A8BC-CD6048F1AC57}`。其 Composite EFX PID 15 保留 Realtek OEM `{A29EB043-6CE2-4EE2-B38C-F58719E0D88F}` 与产品组件化 CLSID `{5942E524-E2ED-4EAB-A5B7-9B2587240838}`；Equalizer APO legacy EFX/SFX PID 7/5 分别仍为 `{EC1CC9CE-FAED-4822-828A-82A81A6F018F}`、`{EACD2258-FCAC-4FF4-B36D-419E924A6D79}`。经典全局 CLSID `{7BFB47E5-40C2-4798-9DB5-A8CAB8BD746B}` 当前尚未注册。以上基线来自本轮直接只读回读；用户“没有错误提示”仅作为 UI 观察，不作为运行成功证据。

**本轮源码实现。** 在端点预检层加入 `BuildClassicGlobalApoMigrationChain`：只接受效果链中恰好一个产品组件化 CLSID、且没有经典产品 CLSID 的情况；迁移时仅替换该一项，保留 OEM APO 和其它链项及顺序。Win10 build 19041–21999 的常规 `--install` 请求改走受保护事务化的经典全局 APO 路线；当端点已有产品组件化 CLSID 时，必须再次确认其组件身份、父设备、端点 GUID 和启动状态后才允许迁移。Win11 build 22000+ 保留组件化安装，低于 build 19041 时拒绝。Windows 10/11 的正式组件 INF 类要求不同，且微软文档说明 Win10 1809 起 APO 使用组件化音频驱动模型，所以该全局路线当前仅用于 `.100` 有回滚日志的受控兼容实验，不作为跨设备或发布级支持结论；迁移通过前不得把全局路径宣称为已验证通用方法。[微软 APO 注册模型](https://learn.microsoft.com/en-us/windows-hardware/drivers/audio/implementing-audio-processing-objects) · [Windows 10/11 APO INF 类别](https://learn.microsoft.com/en-us/windows-hardware/drivers/dashboard/deploying-audio-processing-objects)

**源码验证与 TEST_ONLY 包。** `apo_install_preflight_tests` 新增迁移保序、拒绝缺项/重复/混合产品 CLSID、只允许 16→64 的遗留 MaxInstances 升级用例；`apo_global_install_journal_tests` 以 180 项端点快照覆盖日志序列化与回读。Windows 10 `.100` Debug 与 Release 构建通过；Debug/Release CTest 均 `22/22`，CLI self-test 通过。最新源码包将在这一轮重建后重新签名和核验；先前签名包对应早期预检代码，不能用于后续安装。制品目录 `build-vs-verify/local100-global-migration-r25-20261127/` 属于本机测试产物，不提交。

**R25 只读预检发现与修复。** 首次预检发现无事务归属的经典 AudioEngine 元数据：12 项期望值存在、COM 类键缺失；预检未执行写入。核对签名 DLL 元数据后发现唯一版本差异为遗留 `MaxInstances=16`、当前制品 `MaxInstances=64`。代码只允许精确 16→64 升级，并把旧值作为事务前态；其它字段值、额外值或子键仍阻断。随后预检发现 `.100` 端点 `FxProperties` 有 180 个值，全量快照因被错误地套用了 128 项“操作数”上限而拒绝。该上限已拆分：事务操作仍最多 128 项，设备快照最多 1024 项，整体日志仍受 1 MiB 上限约束。180 项快照现在通过持久化/回读测试。上述三次预检均未达到安装确认框，端点 EFX、AudioEngine/COM 注册和两项音频服务均未被本轮修改。

**下一步与验收门禁。** 用最新 Release 二进制重建并同证书签名后，重新对 `.100` 默认 Realtek 端点 `{712BCB7A-9299-40E5-A8BC-CD6048F1AC57}` 做只读预检。只有显示该端点、精确的 16→64 元数据变更和事务回滚信息后，才继续一次安装；确认事务只触及该端点、全局 APO 注册和受保护 DLL，并逐项保留 Realtek OEM 与 Equalizer APO EFX/SFX。之后独立核验 AudioDG DLL 加载、`ApoInitialize`/控制映射/端点回调、Unity、`+6 dB`、限幅和停止回零。任一层失败时按新建事务 `--restore {endpoint-guid}` 回滚并逐值对照写前快照；不得盲目续办旧 GUID 日志、重复 PnP 安装或操作 `.14`。即便 `.100` 通过，仍需在其它 Win10 设备验证不同父驱动和端点；Win11 兼容只限静态/CI 证据，缺少 Win11 实机通过结论。

**当前分层判定。** R24 PnP 结构安装/回退：PASS；R24 AudioDG APO 激活：FAIL；R25 预检诊断与源码修复：PASS；当前 ClassicGlobal 迁移：设备安装 NOT_RUN；增益与 GUI E2E：NOT_RUN；组件化 APO 未加载根因仍未最终确定。`.14` 暂停，Win11 未实测。

#### C2-16 执行记录：Realtek 注册表值名大小写预检错误修复（2026-11-27）

**错误原因。** R25 的全局 APO 安装器已通过设备与签名包核验，但新事务计划在最终只读校验处被拒绝，界面错误为“传统 APO 事务日志包含无效操作字段”。受保护的全局事务目录没有待处理 `global-*.apo-journal`，所以不是旧事务损坏。对活动端点 `{712BCB7A-9299-40E5-A8BC-CD6048F1AC57}` 的只读注册表回读发现 180 个 FxProperties 值；PID 15、7、5 的真实名称以小写 `{d04e05a6-...}` 保存，而计划使用大写 `{D04E05A6-...}`。Windows 注册表值名不区分大小写，但事务验证与写前/恢复比较使用了区分大小写的字符串比较，导致正确的现有值被误判为无效。

**源码修复与回归覆盖。** 事务日志验证、预期/目标状态比较、同句柄写前检查及全局注册值比较，现统一按 Windows 注册表名称语义做大小写不敏感比较；注册表类型和原始数据字节仍严格匹配。新增回归用例：现值名称为小写、计划名称为大写时，日志通过校验且写前恢复计划允许执行。Debug/Release 全量构建通过，CTest 各 `22/22`，Release CLI self-test 通过，Graphify 图谱已更新。

**R26 TEST_ONLY 制品。** 从最新 Release 输出重建本机包并用本机 Local Test 证书签名；管理器和 APO DLL 的 Authenticode 均为 `Valid`，SignTool `/pa /all` 均通过。签名者指纹 `19B10D644AB89D1A57DE9AB607CB08E2E740874C`；管理器 SHA-256 `9738151FFB8AD1E103ECC1F45D12FC2405CF98F93D45CD2F2EB9721A36497727`；DLL SHA-256 `077DBFBBA1F8C1D8E51886DA1CFDA30176F5F1C806C05AD5FE3103DA948AFE6A`。该证书与包仅用于当前 Win10 `.100` 本机测试。

**当前设备预检与停止点。** 最新 R26 只读预检成功，显示目标为活动默认 Realtek Audio `{712BCB7A-9299-40E5-A8BC-CD6048F1AC57}`，DLL 摘要和 TEST_ONLY 签名者与包一致；确认文本说明只写全局 APO 注册并修改所选端点 EFX，主音量、默认设备及其他端点保持不变。高完整性确认框已显示，但 CUA 点击和按键没有作用，因此没有选择“是”、没有生成新的全局安装事务、没有设备或注册表写入。不要把这一结果记录为安装成功。当前可继续的门禁是由用户在已显示的确认框点击“是”；安装后仍须独立核对写前日志、全局注册、Realtek/EAPO 效果链、AudioDG DLL/回调，再运行 Unity、`+6 dB`、限幅、停止回零与主音量不变探针。全部运行层通过后才执行精确恢复并判定本机闭环。

**当前分层判定。** 值名根因定位：PASS；代码修复与 Debug/Release/CTest：PASS；TEST_ONLY 签名包：PASS；R26 只读设备预检：PASS；确认后写入/安装：WAITING_FOR_USER；AudioDG/回调、实际增益、GUI E2E 与精确恢复：NOT_RUN。`.14` 仍暂停，Win11 未实机测试。

#### C2-17 执行记录：全局 APO 事务冲突日志顺序错误修复与 `.100` 运行状态核对（2026-11-27）

**用户报告。** 本机 Realtek 端点 `{712BCB7A-9299-40E5-A8BC-CD6048F1AC57}` 弹出“全局 APO 事务检测到已完成值发生变化；事务日志操作顺序无效：未完成操作之后存在已完成操作”。这表示安装器发现已提交操作的当前状态与目标不同后，停止了后续写入；旧版冲突标记逻辑无法把实际执行顺序编码为合法日志。不能单凭此提示断定变化来自 Equalizer APO、驱动或其他外部程序。

**根因与源码修复。** 安装事务支持按操作写入并持久化进度；若较早的 `Applied` 操作后来发生变化，管理器会将该项标记为 `Conflict`。旧日志校验器只允许 `Applied` 前缀后接尚未执行的后缀，因此“`Applied` 前缀、一个 `Conflict`、后续已 `Applied` 项”的真实状态在保存时被错误拒绝，产生截图中的顺序错误。现在日志校验允许唯一冲突位于已完成前缀之后，并明确限定后缀必须全为 `Applied` 或全为 `Planned`；混合状态、多个冲突及不安全的中间状态仍拒绝。冲突标记先在副本上更新并验证，再整体提交，避免留下半修改内存状态。续办前重新读取冲突对象：状态必须精确匹配记录的写前值或目标值；若后续操作已经应用而冲突对象仍是写前值，则拒绝自动续办，避免重复或倒序写入；若对象已是目标值，可清除冲突后继续。管理器现在检查冲突标记与日志保存是否成功，并报告事务、操作号和值路径；遇到状态不一致即停止，不覆盖当前系统值。

**回归与构建。** 新增覆盖：较早操作已应用、后续操作也已应用时将较早项写为 Conflict；持久化后读回；在不匹配的写前值下拒绝恢复；目标值已在系统上的情况下安全解除冲突。Visual Studio x64 Debug/Release 构建均成功，CTest Debug/Release 各 `22/22` 通过；此前 R11 受控 APO 运行探针通过 unity、`+6 dB`、`-6 dB`、限幅、心跳超时 fail-safe、停止恢复至 unity，Windows 主音量保持不变。此探针覆盖 APO 核心运行行为，不等于主 GUI 全流程已验收。

**本机 `.100` 只读审计。** 受保护目录中最新安装事务 `{2397BC5A-D8AD-40CC-B9B4-22C4D37BC411}` 为 `AppliedPendingValidation`，20 项全部为 `Applied`，日志校验通过；关联端点仍为上述 GUID。端点 EFX 当前顺序包含 Realtek OEM `{A29EB043-6CE2-4EE2-B38C-F58719E0D88F}`、Equalizer APO `{EC1CC9CE-FAED-4822-828A-82A81A6F018F}`、Meeting Audio Normalizer ClassicGlobal `{7BFB47E5-40C2-4798-9DB5-A8CAB8BD746B}`。受保护 DLL 当前 SHA-256 `DA7134CCCEBF0987F1B2D623610FDCE4710D0AD88131F4D75352530F2CB75EDE` 与事务目标一致；只读 ACL 归一化比较也与事务目标一致。审计时未发现最新事务其他注册表项偏差。历史安装/恢复日志另有记录，不能混作当前事务。因截图未携带当时的对象路径和值快照，无法从事后回读证明是哪一个对象在弹窗时变化；当前所有 20 项匹配也不能追溯排除瞬态差异。

**GUI 端到端结果。** R16 临时 GUI 使用隔离副本和独立设置。自动交互期间 45 秒测试音到期，GUI 回到等待目标应用，目标会话消失；因此自动 APO 增益与 GUI 的联动为 **INCONCLUSIVE**，既不是通过也不是产品失败。原用户设置 SHA-256 未变化，AudioEndpointBuilder 和 Audiosrv 均运行。`.14` 未操作。

**下一步。** 先以时长大于 100 秒的受控测试音重跑隔离 GUI E2E，减少长时间 UI 操作间隔；记录开始/停止、会话音量、APO 增益、回调和主音量。若当前事务仍需验证或恢复，先运行只读事务与端点审计并保留操作号、对象路径、写前/目标/当前值，再按日志的明确状态机续办或恢复；若冲突再次出现，使用本次增强后的错误详情定位首个偏差，不重复安装、不盲目回滚。GUI 与恢复闭环通过后，仍需在第二种 Win10 设备验证驱动/端点差异；Win11 仅可保持静态兼容判断，直到有实机。

**当前分层判定。** 冲突日志状态机修复与 Debug/Release/CTest：PASS；`.100` 全局事务结构与当前只读回读：PASS；R11 APO 核心运行探针：PASS；R16 GUI E2E：INCONCLUSIVE；本机端点完整恢复闭环：待有证据地执行/核验；其他 Win10 设备与 Win11 实机：NOT_RUN。此记录不扩大支持范围，也不声称发布签名或跨设备兼容已通过。

#### C2-18 执行记录：冲突日志允许真实的部分完成尾段（2026-11-27）

**最新报告与证据边界。** 新截图显示端点 `{712BCB7A-9299-40E5-A8BC-CD6048F1AC57}` 的“已完成值发生变化 / 事务日志操作顺序无效”，但未显示事务 GUID、操作号、对象路径或管理器文件摘要。只读清单中最新全局日志为 `{2397BC5A-D8AD-40CC-B9B4-22C4D37BC411}`，SHA-256 `5BCD965202F6A536C7CD2E2B0F8F0A305A8D28BD92089330E9DD983B654E89F2`。本机当前打开的 R27 管理器路径为 `build-vs-verify/local100-global-migration-r27-20261127/meeting_normalizer_apo_manager.exe`，SHA-256 `FC9FFD4F14141666F5B7E54A562B41FA54358AAADB75A69B597CA86CC6EDD946`；其对同一事务显示“全局 APO 注册和端点 EFX 已按事务日志写入；实际增益仍待验证”。因此该截图未能证明最新 R27 执行仍失败，也无法仅凭截图认定它来自旧版；本轮没有再次运行安装或恢复事务。

**源码审计与修正。** C2-17 已修复已完成项冲突标记的日志顺序问题。本轮进一步发现，合法的中断尾段也可能含有“已完成项 → 一个 `IntentDurable` → `Planned` 项”；旧冲突状态机不能持久化这种已开始的部分尾段。这是额外发现的状态机边界，不足以证明它就是截图报错的来源。现在校验允许 `Conflict` 后按序保留连续已完成项、至多一个持久化意图和计划项；不允许计划项之后再有已完成项，也不允许多个意图。冲突对象读回为精确目标时才能恢复并继续；若仍是写前值，而后续含已开始操作，继续会被拒绝。管理器的两条冲突路径现在都检查冲突标记是否成功，避免忽略错误后保存原日志。

**回归与本机测试状态。** 新增混合尾段保存/重新读取、精确目标恢复以及写前值时阻止续办用例。Visual Studio x64 Debug/Release 全量构建成功，CTest 各 `22/22` 通过；Graphify 已更新。停止隔离 GUI 时目标音频会话已经消失，GUI 显示 APO 请求回到 `0 dB`，但无法恢复一个已消失会话；随后 GUI 窗口和测试进程已关闭，测试音进程不存在。未据此声称 GUI E2E 或会话恢复通过。

**继续步骤。** 不重复安装。最新事务当前显示注册和 EFX 写入完成、运行增益待验收；下一步先让受保护日志审计输出事务状态序列和差异操作，再继续 `.100` GUI 运行验收，并先查清 R18 中会话读数不可用导致控制器保持 `0 dB` 的原因。若截图错误在当前构建上重现，记录事务 GUID、操作号、对象路径与管理器 SHA-256 后再修复。`.14` 仍暂停。

#### C2-19 执行记录：`.100` R19 GUI 实际增益、动态响应与停止恢复验收（2026-11-27）

**范围与隔离。** 本轮只在本机 `.100` 验收，不操作 `.14`。目标为默认 Realtek Render 端点 `{0.0.0.00000000}.{712bcb7a-9299-40e5-a8bc-cd6048f1ac57}`。使用临时隔离 GUI `D:\TEMP\MNA-gui-e2e-r19-20261127\meeting_normalizer_gui.exe` 及独立设置副本；GUI Release 文件 SHA-256 `7EE6571CDB4AA9C3368C226E6BDD605888386380B1522A10ADDEBEB320010276`，补偿已启用、最大 APO 增益配置为 `6 dB`。测试音为 `meeting_tone_source`（PID 67684，440 Hz、幅度参数 `0.05`）；没有重新安装、迁移或写入 APO 注册/端点效果链。

**GUI 增益与闭环响应。** 目标进程被识别为一个活动播放会话，音量 `100%`；实时 RMS 约 `-29.0 dBFS`。检测目标并将目标设为 `-23.1 dBFS` 后，GUI 报告 APO 实际增益约 `+5.9 dB`，端点会话音量保持 `100%`。随后把目标降至 `-28.8 dBFS`（滑块值 70）：增益先降到 `+3.5 dB`，约 2.5 秒后回落到 `+0.0 dB`。这是本次运行内对控制器需求变化和回零的实测，不是合成单元测试。

**增益上限。** 保持输入 RMS 约 `-29.0 dBFS`，把目标调到 `-9.6 dBFS`（滑块值 90，缺口约 `19 dB`）。GUI 报告实际 APO 增益 `+6.0 dB`，与隔离设置的上限一致，没有越过配置上限。此测试证明 GUI 显示的实际增益遥测随控制请求变化并到达设定上限；本轮没有另行采集 AudioDG 模块枚举或 ETW，因此不把它们记为独立验证项。

**停止、设备共存与系统音量。** 点击“停止并恢复”后，GUI 显示“已停止，原始音量已恢复”。独立只读 SessionManager 探针在运行前与停止后均读到同一默认端点 master scalar `0.1801`；运行期间目标会话已是 `100%`，未被 GUI 改低。停止后测试音进程消失；隔离 GUI 窗口及进程均已关闭。最终探针只剩系统声音会话以及一个音量为 `1.0`、状态不活动的旧 GUI 音频会话记录，没有活动测试音或 GUI 进程。端点 FxProperties 的新鲜回读显示 Composite EFX 顺序仍为 Realtek OEM `{A29EB043-6CE2-4EE2-B38C-F58719E0D88F}`、Equalizer APO EFX `{EC1CC9CE-FAED-4822-828A-82A81A6F018F}`、本产品 ClassicGlobal `{7BFB47E5-40C2-4798-9DB5-A8CAB8BD746B}`；SFX PID 5 仍为 Equalizer APO `{EACD2258-FCAC-4FF4-B36D-419E924A6D79}`。本轮未改动这些值。这证明本次增益测试期间 EFX 注册链保留了 Realtek 与 Equalizer APO 项；没有独立听感或 Equalizer APO EQ 曲线 A/B，因此不把 EAPO 音效质量记为验收通过。

**分层判定。** `.100` Realtek 上的隔离 GUI 目标会话识别、会话音量封顶后的 APO 实际增益、目标变化后的平滑回零、`+6 dB` 上限与停止状态：**PASS**；停止后主音量基线未变：**PASS**；端点 Composite EFX 中 OEM/EAPO/本产品项均保留：**结构共存 PASS**；独立 AudioDG/ETW、物理回环声学增益、EAPO 曲线听感、长时稳定性、失去捕获/多会话故障注入、其他 Win10 驱动与设备、Win11 实机：**NOT_RUN**。因此当前可以确认 `.100` 的核心 GUI/APO 增益路径工作，但完整发布级验收尚未全部关闭，暂不推进 `.14`。

**下一步。** 先在 `.100` 补做捕获中断 fail-safe、多活动会话隔离和较长时稳定性检查，并用独立回环录音或受控探针确认端点实际输出幅度与遥测相符；期间保留当前 EAPO/OEM 链并继续比较停止前后值。上述门槛都通过后，再按用户指定顺序考虑 `.14`。Win11 仍不做实机通过声明。

#### C2-20 执行记录：`.100` 目标进程退出、新流恢复、多会话观察与清理（2026-11-28）

**范围与状态。** 按用户最新顺序，本轮只在本机 `.100` 的默认 Realtek Render 端点 `{0.0.0.00000000}.{712bcb7a-9299-40e5-a8bc-cd6048f1ac57}` 测试，未连接或操作 `.14`，未安装/卸载 APO，也未改注册表、端点 FxProperties 或用户正式设置。使用 C2-19 的隔离 GUI、隔离设置副本和短时测试音。此前 C2-19 的手动 GUI 结果继续有效：会话保持 `100%` 时，目标需求可使 APO 实际增益达到配置上限 `+6 dB`，降低目标后回到 `0 dB`。

**目标进程突然退出与后续音流。** 只读共享状态探针在测试音运行时读到 `enabled=true`、目标/实际增益均为 `+6.00 dB`、输入峰值 `0.04014`、输出峰值 `0.08009`，输入输出比约为 2 倍（约 `+6.02 dB`）。强制结束该测试目标后，GUI 检测到目标停止并将请求设为 `0 dB`；由于端点当时没有音频回调，探针观察到回调计数停止、共享状态的 `appliedGainDb` 仍为上次的 `+6 dB`。这表示无回调时处理器没有机会执行渐退，不能仅凭状态字段称为已完成静音/恢复。随后启动新的无关测试音流，回调继续后约 13 次回调内探针读到 `appliedGainDb=0 dB`，输入和输出峰值均约 `0.04003`，比值为 unity。判定：**新音流恢复 unity PASS**；**无回调期间增益状态的可观测收尾 INCONCLUSIVE**，需确认实现是否需要在下一次回调第一帧强制 unity，以及设备停流期间是否存在可感知的残留风险。

**多会话观察。** 保持基准测试音运行并启动第二个测试音时，GUI 报告“设备上还有其他活动声音”并保持 `0 dB`；第二个测试音停止后，GUI 再次显示约 `+3.7 dB` 的实际调整。该轮没有同步运行独立共享状态/输出幅度探针，且音频会话的混合行为可能影响 GUI 读数，因此只记为 **GUI 路径部分观察**，多会话的安全策略和实际输出仍 **INCONCLUSIVE**，不能作为完整通过。

**自动化探针差异。** R22 `--gui-controller-e2e` 辅助流程曾以退出码 1 超时：其日志记录增益前读数 `-33.29 dBFS`、回调序号 `7316`，但断言时共享状态为 `enabled=true`、目标/实际增益均 `0 dB`、输入输出峰值相同。手动 GUI 在相同默认 `-20 dBFS` 目标和低幅测试音下曾观察到约 `+5.9～+6.0 dB`。目前未定位两种流程的差异；记录为 **INCONCLUSIVE/需复现分析**，不推断为产品失败或辅助工具故障，也不把手动结果用于覆盖自动化失败。

**停止与本机清理。** CUA 实际观察到隔离 GUI 已处于停止态（“开始均衡”可用、“停止并恢复”禁用）。结束测试音、关闭隔离 GUI 窗口并终止其确切路径下的剩余进程后，独立只读音频探针读到默认 Realtek master scalar 仍为 `0.1801`，无测试音进程或活动测试音会话；最后只剩 Windows 系统声音会话。此轮结束时隔离 GUI 与测试音均已关闭。原型 APO 遥测共享状态探针为只读用途，没有安装和系统写入。

**本轮分层判定。** 新音流回调恢复后回到 unity：**PASS**；当前 GUI 停止态与测试进程清理：**PASS**；Realtek 主音量基线未变：**PASS**；突然失去目标时无回调区间的停止响应：**INCONCLUSIVE**；多会话隔离：**部分 GUI 观察 / INCONCLUSIVE**；R22 自动 GUI E2E：**INCONCLUSIVE**；物理回环/声学增益、持续运行稳定性、更多 Win10 驱动与设备仍 **NOT_RUN**。`.14` 按用户指示继续暂缓；Win11 无实机结论。

**后续本机步骤。** 先审查和修正/明确“无回调到新回调”的安全语义，再用可重复脚本复现并解释 R22 自动探针与手动 GUI 的差异；接着在同一 Realtek 端点对多会话并行/退出、目标应用突然结束/重启、静音和路由变化运行只读遥测与 loopback 输出记录。最后做至少 30 分钟持续运行、暂停/恢复与 GUI 异常退出检查，并核验停止后主音量和 EFX 链。只有本机所有门槛通过，才向用户汇报并讨论 `.14`；本轮不开始 `.14` 测试。

#### C2-21 执行记录：`.100` R22 多会话完整 E2E 与 30 分钟稳定性（2026-11-28）

**范围与隔离。** 仅在本机 `.100` 默认 Realtek Render 端点 `{0.0.0.00000000}.{712bcb7a-9299-40e5-a8bc-cd6048f1ac57}` 使用隔离 GUI `D:\TEMP\MNA-gui-e2e-r20-20261128\meeting_normalizer_gui.exe`、隔离设置副本和 `meeting_tone_source` 验收。没有安装/卸载 APO，没有更改注册表、端点 FxProperties、Equalizer APO/Realtek 效果链或正式用户设置；所有新增逻辑只在 `build-vs-verify` 下的忽略型临时探针源码中，未修改产品源代码。测试前后 Realtek 主音量均为 `0.180099`、未静音。

**短时稳定与 GUI 闭环。** 90 秒短验收记录了 APO 输入 RMS `-47.42 dBFS`，目标和实际增益均到达 `+6.00 dB`，无保护降益；保持低音量音流期间端点回调与测量序号持续更新。启动第二个较响音流后，混合输入上升至 `-16.77 dBFS`，GUI 自动降低目标；第二流仍运行时 APO 实际增益达到 unity，GUI 显示其他活动声音保持 unity。第二流停止后混合读数回到 `-47.42 dBFS`，目标恢复 `+6.00 dB`、实际达到 `+5.70 dB`。点击 Stop 后 `enabled=false`、目标 `0 dB`、实际 `0.33 dB`、无削波/限幅，主音量不变。后续移除并行 endpoint loopback 探针后再跑一次，完整 E2E 再次通过：混合输入 `-16.39 dBFS` 时在第二流持续期间达到 unity，停止后恢复 `+6 dB`（观测 `+5.67 dB`），Stop 实际 `0.18 dB`，主音量仍为 `0.180099`。判定：`.100` 双音流自动退让、持续 unity、停止后的增益恢复、Stop 回零及系统主音量不变：**PASS**。

**30 分钟稳定性。** 同一隔离 GUI、低幅测试音和 Realtek 端点在 APO `+6 dB` 下累计稳定运行 `1800` 秒；APO 输入 RMS 约 `-47.42 dBFS`，回调与测量序号全程持续递增，未检测到超时、限幅、主音量变化或外部保护事件（保护保持计数 `0`）。长测后同一次 E2E 再执行较响第二流：混合输入 `-17.53 dBFS`，目标由 `+6 dB` 下调；第二流持续期间降至 unity，停止后恢复到目标 `+6 dB`、实际 `+5.70 dB`；Stop 实际 `0.33 dB`，Realtek 主音量仍为 `0.180099`。判定：本机 30 分钟稳定性及长测后的多会话/停止闭环：**PASS**。本次稳定性期间没有外部会话触发保护保持，因此长测本身未验证保护暂停计时；两音流闭环单独覆盖了保护退让和恢复。

**目标进程突然退出与新流首帧。** 先在 `+6 dB` 结束旧目标进程，等 GUI 请求归 `0 dB` 且 APO 回调停止至少 `300 ms`；此时共享遥测的旧 `appliedGainDb` 仍为 `5.70 dB`。随后立即启动不同可执行文件名的非目标音流。新流第一个有声 APO 回调的目标/实际增益均为 `0 dB`，处理前后峰值差为 `0.00 dB`；新流开始后的 2 个回调内稳定确认 unity。主音量仍为 `0.180099`。判定：停流期间遥测残留旧值不等于旧增益已作用于下一个流；目标终止后的无回调间隔与新流第一批实际处理样本：**PASS**。

**GUI 异常终止与租约超时。** 在目标音流持续播放、实际 APO 增益 `+6 dB` 时强制结束隔离 GUI 进程，不点击 Stop。控制租约在 GUI 结束后 `1.46 s` 被检测为超时；APO 使能状态关闭，继续处理的目标音流于总计 `1.94 s` 内实际回到 unity，输入/输出峰值一致、无限幅，主音量仍为 `0.180099`。共享状态的原始 `targetGainDb` 仍显示最后请求的 `6 dB`，但 `enabled=false` 后 APO 使用有效目标 `0 dB`；验收以实际处理样本为准。首次运行的检查器错误地要求原始目标字段归零，修正为核验租约超时、APO 禁用、实际增益与输入/输出比后复测通过。判定：GUI 突然退出后的租约失效与 APO 安全回 unity：**PASS**。

**loopback 观察器尝试与归因。** 为直接测量端点输出，临时把 `LoopbackCapture::InitializeForEndpoint` 加到 GUI E2E 探针。WASAPI loopback capture 成功，unity 基线约 `-30.94 dBFS`；但 GUI 随后将 APO 目标/实际都保持在 `0 dB`，原因与端点检测到外部活动声音一致。撤掉并行捕获后，同一二音流 E2E 通过。GUI 的保护检查只忽略 GUI 自身 PID 和目标进程树，loopback 探针由另一个测试进程打开；因此测试探针被列为“其他活动会话”是最可能原因，但本次未保存活动会话 PID/状态明细，归因仍为 **LIKELY / 未证实**，不能记为产品回归或端点声学测量失败。微软文档说明 WASAPI endpoint loopback 是在 Render 端点上创建的捕获流，捕获 Audio Engine 播放的全局混音，且 loopback stream 按捕获会话处理：[Loopback Recording](https://learn.microsoft.com/en-us/windows/win32/coreaudio/loopback-recording)、[Audio Sessions](https://learn.microsoft.com/en-us/windows/win32/coreaudio/audio-sessions)。此结论仅说明下一次若需回环实测，应先设计不会触发目标应用“其他会话”保护门限的独立观测方案；不把该探针与产品功能并行运行的结果用于验收。

**最新分层判定与剩余本机步骤。** `.100` GUI/APO `+6 dB` 增益、配置上限、二音流退让到 unity、退让解除后恢复、Stop 近 unity、主音量不变、30 分钟运行、目标进程突然退出后的新流首帧 unity、GUI 异常终止后的租约超时回退：**PASS**。受控探针在 APO 内读取处理前/处理后峰值比，短测、多会话和异常恢复均确认实际处理样本变化；独立 WASAPI endpoint loopback 采集：**INCONCLUSIVE（观察器干扰保护策略，尚缺会话 PID 证据）**；真实扬声器/声学响度、EAPO 曲线听感：**NOT_RUN**；静音、默认输出路由变化、捕获流中断时的恢复和停止后状态：**NOT_RUN**。本机仅有一个活动 Realtek Render 端点，HDMI、虚拟设备和其它高保真端点为未连接或禁用，因此其他端点驱动配置需后续设备验证。核心功能及两个重要故障恢复路径达到受控 E2E PASS，但完整本机验收尚未结束；按用户要求继续只处理 `.100`，在本机所有剩余风险有证据关闭前不测试 `.14`，也不声称其他 Windows 10/11 配置已验收。

#### C2-22 执行记录：本机 Realtek APO 安装与 GUI 低音量增益复核（2026-11-28）

**范围与安装结果。** 本轮只在本机 .100 默认 Realtek Render 端点 {0.0.0.00000000}.{712bcb7a-9299-40e5-a8bc-cd6048f1ac57} 执行 TEST_ONLY ClassicGlobal APO 安装，事务 {A2E90ADA-5BCF-427E-9996-1499D475E9E1}。事务回读确认端点 EFX 链包含 Realtek OEM、Equalizer APO EFX 与产品 APO；Equalizer APO PreMix 保持原值。播放期间对 AudioDG 模块做只读枚举，确认已加载 RltkAPO64.dll、EqualizerAPO.dll 和 MeetingAudioNormalizerSystemGainAPO.dll。本轮未访问 .14。

**低音量 GUI 复核。** 使用短时低幅测试音 meeting_tone_source.exe 300 440 0.005，保持会话音量 100%。目标约为 -20 dBFS 时 GUI/APO 实际增益读数达到上限 +6.0 dB；把目标调至约 -49.1 dBFS、接近测试输入 RMS 后，实际增益回到 0 dB；随后恢复目标并再次运行时，GUI 再次报告 +6.0 dB。点击停止后界面显示“已停止，原始音量已恢复”。测试音进程已清理，最后检查未发现残留测试源。此证据验证的是 APO 内读数与 GUI 状态，未用独立麦克风或物理声学测量确认房间声压变化；目标回调中一次连续的 0 → +6 dB 反向调节未做成严格同步记录。

**本机软件验收与边界。** Visual Studio Release 全量构建成功；CTest 22/22 通过；CLI self-test 通过。安装与运行验收覆盖本机 Realtek 的 ClassicGlobal 路径，Equalizer APO 与 Realtek OEM 模块在 AudioDG 中均可见。组件化路径此前在本机没有被 AudioDG 实例化，不能记为通过。物理声学增益、静音及默认输出路由变化、其它本机端点和其它 Windows 设备仍未验收；不能据此声称跨设备兼容已完成。.14 继续暂缓。

**判定。** 本机 Realtek 安装事务与效果链回读：**PASS**；AudioDG 加载产品 APO 并与 Realtek/Equalizer APO 同进程共存：**PASS**；会话音量 100% 时受控达到 +6 dB、匹配较低目标时回到 unity、后续恢复目标再次达到 +6 dB：**PASS（GUI/APO 内部遥测）**；Stop 后界面恢复状态与测试源清理：**PASS**；独立物理声学测量及其他端点/驱动配置：**NOT_RUN**。

#### C2-23 诊断记录：组件化安装请求遇到已存在 ClassicGlobal EFX（2026-11-28）

**报告与只读现场状态。** 用户截图中的安装管理器显示“只读安装预检拒绝了请求；设备和注册表未修改”，并报告 Composite EFX 已有一份产品 APO、保留了其他端点 APO、组合运行仍属实验状态。本轮未重试安装、恢复或改写端点。只读回查的 Realtek Render 端点 {0.0.0.00000000}.{712bcb7a-9299-40e5-a8bc-cd6048f1ac57} 当前 Composite EFX 值为 {A29EB043-6CE2-4EE2-B38C-F58719E0D88F}（Realtek OEM）、{EC1CC9CE-FAED-4822-828A-82A81A6F018F}（Equalizer APO）和 {7BFB47E5-40C2-4798-9DB5-A8CAB8BD746B}（本产品 ClassicGlobal），产品 CLSID 恰好一份。组件化版本使用另一 CLSID {5942E524-E2ED-4EAB-A5B7-9B2587240838}。

**代码路径与原因。** 错误来自组件化 --install 的 RunInstallRequest → BuildInstallTransactions → CaptureApoPnpProvisionPreflight。ClassifyApoEndpointFxSnapshot 将“一份产品 CLSID 位于 Composite EFX”分类为 ProductApoReferenceFound；由于链中还存在 Realtek OEM 与 Equalizer APO，原因字符串正是“保留其他 APO、组合运行尚属实验”。当前产品引用是 ClassicGlobal CLSID，不是已就绪组件包的组件化 CLSID；组件化预检因此拒绝把第二种安装路径作为普通追加。此处是 fail-closed 的只读安全门，截图中的提示与现场状态吻合，不表示刚才的功能运行失败，也不表示产品 CLSID 重复。Global 安装请求是独立路径，不能用重复 --install-global 绕过该门禁。

**结论与推进顺序。** 当前本机有效安装仍是此前已运行验证的 ClassicGlobal EFX 路径；若目的是继续使用本机 Windows 10 音量增益，应停止重复安装请求，保留当前链并继续做运行验收。若未来确需改为组件化路径，应先改进设备选择器/安装器状态：识别“ClassicGlobal 已安装”，明确区分使用现有安装、修复和迁移，避免将“已安装但非本请求类型”显示成不明原因安装错误。只有组件化 Win10 运行路径自身已在隔离/可恢复条件下验证后，才设计显式迁移事务：核验唯一且匹配的 ClassicGlobal 安装日志；持久化写前端点链和包状态；按事务恢复 ClassicGlobal 原始链；逐项验证 Realtek OEM 与 Equalizer APO 回到原位置且只移除产品 CLSID；然后安装组件化包并验 AudioDG 实际加载。任何阶段失败都恢复原 ClassicGlobal 事务快照。当前这条正在使用的 Realtek 链不应直接被改写为迁移试验。

**判定。** 截图所示组件化安装预检拒绝且未写设备：**CONFIRMED**；端点当前为一份 ClassicGlobal 产品 CLSID 加 OEM/EAPO：**PASS（只读注册表快照）**；组件化安装或迁移：**NOT_RUN**；本轮设备和注册表写入：**NONE**。

#### C2-24 实现记录：识别并复用现有 ClassicGlobal 安装（2026-11-28）

**范围与安全行为。** 本轮针对 C2-23 截图中的拒绝提示修复状态识别，不重新运行安装器，不改端点效果链或注册表，也不迁移 ClassicGlobal 到组件化包。设备现场仍以 C2-23 的只读快照为准：默认 Realtek Composite EFX 中有一份 ClassicGlobal 产品 CLSID，同时保留 Realtek OEM 与 Equalizer APO；此前 C2-22 的本机运行验收对应的正是这条 ClassicGlobal 路径。

**实现。** 预检结果新增产品引用种类 `None / ClassicGlobal / Componentized`。增益设备选择只接受与实际可用安装路径相匹配的引用：ClassicGlobal 端点要求现有全局 APO 注册就绪；组件化端点要求对应 PnP 组件包就绪。组件安装只允许刷新已匹配且就绪的组件化引用；ClassicGlobal CLSID 永远不能被当作组件包刷新目标。设备选择器会直接标明“复用当前安装”或“未执行迁移”，所选设备已经有产品 APO 时不会再为重复安装启动管理器或申请管理员权限。安装管理器最终门禁使用同一分类，避免 GUI 与提升权限执行路径出现不同判断。

**验证。** 新增单元用例覆盖截图中的 Realtek OEM + Equalizer APO + ClassicGlobal CLSID 组合、两种产品 CLSID 的识别、ClassicGlobal 对组件化安装的拒绝，以及组件化刷新仅接受唯一匹配组件引用的条件。包含本轮代码变更的 Release 构建、CTest 22/22 和 CLI `self-test` 均通过。本次桌面窗口枚举没有返回可检查的 Meeting Audio Normalizer 窗口，因此新的设备选择器提示文案未做可视化实测；这不影响分类器测试结果。

**判定与剩余工作。** ClassicGlobal 与组件化安装的状态区分和安全门禁：**PASS（代码与单元测试）**；对已安装 ClassicGlobal 端点再次发起组件安装时的设备/注册表写入：**NONE**；本机 Realtek ClassicGlobal 增益运行结果：**沿用 C2-22 PASS**；新版设备选择器可视提示：**NOT_RUN**；ClassicGlobal 到组件化迁移：**NOT_RUN，须先具备已验证的组件化 Win10 运行路径与独立回滚事务**。本轮及下一步继续仅限本机 `.100`，`.14` 未操作。物理声学输出、静音/路由变化及其它真实端点仍未验收，不能据此宣称跨设备产品验收完成。

#### C2-25 实现与签名预检：旧组件包精确升级候选和 Win10 本机验证准备（2026-11-28）

**范围与现场边界。** 本轮仅更新安装状态识别、签名包版本和验证记录；没有对本机端点执行 PnP 更新、安装/恢复事务、FxProperties 写入或重启音频服务，也没有操作 `.14`。本机正在使用的 Realtek ClassicGlobal 效果链与 C2-22/C2-23 现场读数保持分开记录；本轮准备的 1.0.1.0 包不是“迁移成功”或“已安装”的证据。

**实现。** APO 组件包版本由 `1.0.0.0` 提升至 `1.0.1.0`，同步 Win10/Win11 INF 模板、包构建和清单校验。状态机只把 provider 精确为 `Meeting Audio Normalizer`、版本精确为 `1.0.0.0` 且 PnP 子设备处于 started 状态的既有产品包标记为 `PriorPackageUpdateCandidate`；未知版本、provider 或设备实例不匹配仍拒绝。该候选仅允许进入签名包及目标 INF/CAT 校验，再以精确设备子实例执行驱动更新；它不会提前启用增益，也不会把端点上的 ClassicGlobal CLSID 当成组件化包的刷新目标。ClassicGlobal 继续复用 C2-24 已识别的现有路径；跨安装日志的 Global→组件化迁移仍不在当前实现能力内，必须先设计并验证独立、可恢复的迁移事务。

**验证。** Release 构建成功，CTest **22/22** 通过，CLI `self-test` 通过；组件包 InfVerif/Inf2Cat 无错误或警告。Win10 TEST_ONLY 候选包的管理器、APO DLL、扩展 CAT 和组件 CAT 均通过 SignTool 验证，INF/CAT 成员关系及扩展 INF 与已信任 Driver Store CAT 的精确匹配已验证。SetupAPI 使用完整 SDK `SP_INF_SIGNER_INFO_V2_W` 结构读回 `0xE0000241`（可信发布者 Authenticode 结果），由产品签名分类器作为可继续执行精确 INF/CAT 身份校验的状态接受；曾出现的 `0xE000023E` 来自本地一次性 PowerShell 验证器结构少了 `SignerScore`，不是本轮 INF 或签名包错误。签名报告里的 `result` 文本曾因该临时报告脚本的有符号十六进制比较而误写为 `Rejected`；在用于后续操作前已修正为与 `0xE0000241` 和产品分类器一致的结果。以上签名验证均不等于 SetupAPI 对设备完成更新，也不等于 AudioDG 加载或实际增益。

**下一步可执行顺序。** (1) 使用当前 Release GUI（二进制须来自 `build-vs-verify`）打开 APO 设备选择器，只读确认 Realtek 设备显示“复用当前 ClassicGlobal 安装/已安装”，而不是启动 `--install` 或管理员事务；如果当前选择器状态不匹配，先修 UI/预检并增加设备现场夹具测试；(2) 确认主窗口仍能绑定当前 Realtek 端点、显示现有 APO 状态，并在不改写 EFX 链的条件下完成受控音频检查；与 C2-22 已完成的增益 E2E 对照，重新验证进程/GUI状态、停止恢复和主音量不变；(3) 把现存 Realtek `oem67.inf` 1.0.0.0 组件包暂按历史组件化安装残留处理，不在 ClassicGlobal 正在工作的端点上直接更新，不移除 `oem67.inf`，也不触发全局安装；若以后决定迁移，先实现跨 Global/PnP 日志的统一父事务：保存完整 EFX 与包状态、对 Global 解绑和组件包绑定做有序提交、每步持久化、故障时按快照回滚，并为每个崩溃点增加可重放测试；(4) 迁移实现通过模拟器/故障注入、构建与 CTest 后，再在可恢复窗口设计一次 TEST_ONLY 迁移；(5) 本机迁移前后分别核对端点链、Realtek/EAPO 顺序、PnP 子设备、AudioDG模块及实际增益；只有正向和回滚路径均有证据后，才评估其它设备族或 `.14`。任何现场变化或前置状态不符都停止，保存 attempt ID、日志和快照，不重复盲试。

**判定。** 本轮代码状态分类及自动化回归：**PASS**；Win10 TEST_ONLY 签名候选包准备及签名/清单/INF 静态验证：**PASS**；本机 1.0.1.0 目标设备更新：**NOT_RUN**；本机新版 GUI 可视预检、PnP 更新结果、AudioDG 加载及更新后增益运行：**NOT_RUN**；ClassicGlobal 迁移：**NOT_RUN / 当前未实现安全迁移事务**；`.14`、Win11 和其它端点未操作/未验收。当前可主张的是本机先前验证过的 ClassicGlobal 功能及这轮针对旧组件包候选状态的代码验证，不能主张本机组件化安装或“产品完成”。

#### C2-26 只读现场复核：Realtek Global 与残留组件包的关系（2026-11-28）

**现场证据。** 本轮只读复核本机 DESKTOP-P4KE07O / Windows 10 build 19044。活动播放端点仍为 `SWD\MMDEVAPI\{0.0.0.00000000}.{712BCB7A-9299-40E5-A8BC-CD6048F1AC57}`，扬声器/听筒 Realtek Audio，状态 OK。其 FxProperties 的 Endpoint Effects 多字符串 `{D04E05A6-594B-4FB6-A80D-01AF5EED7D1D},15` 包含 Realtek OEM `{A29EB043-6CE2-4EE2-B38C-F58719E0D88F}`、Equalizer APO `{EC1CC9CE-FAED-4822-828A-82A81A6F018F}` 与产品 ClassicGlobal `{7BFB47E5-40C2-4798-9DB5-A8CAB8BD746B}`；未找到组件化 CLSID `{5942E524-E2ED-4EAB-A5B7-9B2587240838}`。此结果确认设备当前通过此前验收的 Global 链运行。

PnP 查询将产品 SoftwareComponent `SWD\DRIVERENUM\{58CA9A72-4A5A-4A5A-AF0E-47F580A7E729}#SYSTEMGAINAPO&5&D0A51B8&0` 的 parent 精确映射到 Realtek HDAUDIO 父设备 `HDAUDIO\FUNC_01&VEN_10EC&DEV_0298&SUBSYS_10280774&REV_1001\4&2e17cfb4&0&0001`；`pnputil /enum-devices ... /drivers` 显示状态 Started、当前最佳/已装 `oem67.inf`、provider `Meeting Audio Normalizer`、版本 `1.0.0.0`，hardware ID 为 `SWC\VEN_MAN&CID_SYSTEM_GAIN_APO`。同一设备列表中的 `oem26.inf` 为 outranked；PnP 属性只读映射证明它的组件实例 parent 是 Intel HDMI `HDAUDIO\FUNC_01&VEN_8086&DEV_280B...`，不是 Realtek 目标。只读复核没有改变设备、注册表或音频服务。

**处理决定。** 这个 PnP 子组件存在并处于 Started，不代表它当前承载端点效果：当前端点实际链为 ClassicGlobal，组件化 CLSID 不在 Endpoint Effects 列表中。故 `oem67.inf` 的 1.0.1.0 候选更新不是当前增益功能的必要步骤，也不能用来测试“复用现有 ClassicGlobal”。本机保持原状；先核验新版 GUI 对 Global 已安装状态的提示并重复可控运行检查。组件包更新/Global→组件化迁移必须等统一恢复事务具备并通过故障注入，再另行安排。未操作 `.14`。

**判定。** 活动端点与当前 Global/EAPO/OEM 效果链：**PASS（只读现场快照）**；Realtek 旧版 PnP 子组件身份、provider、版本、启动状态及 parent：**PASS（只读 PnP 核对）**；Intel HDMI `oem26.inf` 与 Realtek 目标区分：**PASS**；PnP 更新、端点 FxProperties 写入、音频服务重启：**NONE**；组件化迁移：**NOT_RUN**。

#### C2-27 修复记录：受保护 DLL 路径识别与运行时探测门禁（2026-11-28）

**根因。** 新 Release GUI 初次仍把当前 ClassicGlobal APO 锁定。只读 Win32 复核显示，普通用户对安装器保护目录中的 `MeetingAudioNormalizerSystemGainAPO.dll` 调用 `GetFileAttributesW` 返回 `ERROR_ACCESS_DENIED (5)`；HKLM COM 与 AudioEngine 注册值完整，端点 Composite EFX 仍有唯一 ClassicGlobal CLSID。采集器原先把“无权查询文件属性”折叠成“文件不存在”，导致 `ClassifyApoGlobalRegistrationSnapshot` 返回 `RegistrationIncomplete`。同时，旧 GUI 又要求 `DisableProtectedAudioDG=1`，把测试策略误当作运行可用性的硬条件。微软文档将该值描述为测试开关，并指出具体 APO 实现仍须满足受保护环境要求；本轮没有改动该系统策略。[微软 APO 实现与加载要求](https://learn.microsoft.com/en-us/windows-hardware/drivers/audio/implementing-audio-processing-objects)

**实现。** 全局注册快照现在区分“DLL 可见”“DLL 查询被拒”和“DLL 明确缺失”。严格的安装分类仍只接受实际可见文件；新增 `CanAttemptApoGlobalRuntimeProbe` 供 GUI 复用已有 ClassicGlobal 引用：注册元数据完整且文件存在或因保护 ACL 无法查询时允许开始零增益运行探测。安装管理器继续使用严格分类，组件化安装仍拒绝把 ClassicGlobal CLSID 当成可更新组件。运行循环已有的实时 APO 回调与端点测量新鲜度检查仍是正增益前置条件；缺失回调时目标保持 `0 dB`。状态文字现在说明 DLL 路径受保护，并明确正增益等待运行时回调和测量。

**自动化验证。** Release 与 Debug 全量构建通过；两种配置下 CTest 均 **22/22** 通过。新增用例覆盖默认策略下完整注册可进入运行探测、受保护 DLL 与明确缺失 DLL 的区分；`DisableProtectedAudioDG` 不作为运行探测门槛。安装分类和组件化写入门禁没有放宽。CLI `self-test` 结果及 GUI 现场测试记录见 C2-28。

#### C2-28 `.100` 运行验收：实时 APO 回调门禁恢复（2026-11-28）

**测试范围。** 仅在本机 `.100` 当前默认 Realtek Render 端点进行 440 Hz、低幅 `0.005` 的短时测试音；未操作 `.14`。没有重新安装/迁移 APO，没有写入 Endpoint FxProperties、PnP 或注册表，也没有更改 `DisableProtectedAudioDG`。第一次 40 秒音流在准备期间结束，GUI 按预期进入“等待目标进程重新启动”、暂停音量控制并请求 APO 回到 `0 dB`；停止后界面报告原始音量已恢复。该次记作 **INCONCLUSIVE**，没有拿来作通过依据。

**通过的运行观察。** 使用持续音流重新执行：GUI/APO 输入约 `-49.0 dBFS`、目标 `-20.0 dBFS`；会话音量由控制器升至 `100%` 后仍低于目标，GUI 先报告 APO 实际增益约 `+5.7 dB`，随后稳定报告 `+6.0 dB`。这证明当前受保护 DLL 路径在本机仍能产生新 APO 回调和端点测量，测试策略键缺失不应阻止用户选择已经存在的 ClassicGlobal 路径。点击停止后界面报告“已停止，原始音量已恢复”；关闭补偿选项后状态显示 APO 补偿已关闭，测试源进程已结束。没有点击“保存设置”，测试选项未作为用户偏好保存。

**判定与边界。** 受保护 DLL 目录下的 ClassicGlobal 注册识别：**PASS**；正增益前等待实际回调/测量：**PASS**；`.100` Realtek 在会话音量到顶后的内部遥测增益 `+6.0 dB`：**PASS**；停止、音量恢复提示、补偿关闭及测试源清理：**PASS**。本轮未作独立扬声器声压或回环录音测量；组件化 Win10 APO 的实时加载及 ClassicGlobal→组件化迁移仍 **NOT_RUN**，不得据此宣称组件化路径、其它 Windows 设备或 Win11 已支持。先保持当前 ClassicGlobal 链，不在这台正在工作的 Realtek 端点上重试组件安装。

#### C2-29 `.100` ClassicGlobal→组件化迁移与 APO 增益闭环验收（2026-11-28）

**范围。** 仅在本机 `.100` Windows 10 21H2 / build 19044 的默认 Realtek 播放端点 `{0.0.0.00000000}.{712bcb7a-9299-40e5-a8bc-cd6048f1ac57}` 操作；未访问 `.14`，未测试 Win11。安装管理器完成父事务 `{D40EC609-7E87-4D62-9071-F6260737D78D}`，结果窗口报告安装日志已完成，待后续 AudioDG、回调与增益验证；以下运行检查均在同一事务完成后进行。一次短测试音在增益检查启动前结束，界面按安全策略等待会话重启并保持 APO `0 dB`，该次记为 **INCONCLUSIVE**；后续改用较长测试音完成闭环。安装包使用本机 TEST_ONLY 测试签名，不能当作生产签名或面向普通用户的正式驱动包。

**迁移后结构核验。** 端点快照 `build-vs-apo-acceptance-20261128/local100-baseline-post-migration-D40EC609.json` 的 SHA-256 为 `40E5D07713C08408CF33E81F3E55810B27F54DCF38F50609D91E8B7CB92062D4`。P11 仍为默认活动 Realtek Render 端点，Realtek 父驱动 `oem74.inf` / `6.0.8816.1` 保持 Started；产品 SoftwareComponent 为 `oem73.inf` / `1.0.1.0`，状态 Started；端点分类为 `PRODUCT_APO_REFERENCE_FOUND`。只读复核 Endpoint FxProperties `{D04E05A6-594B-4FB6-A80D-01AF5EED7D1D},15` 的顺序仍为 Realtek OEM `{A29EB043-6CE2-4EE2-B38C-F58719E0D88F}`、Equalizer APO `{EC1CC9CE-FAED-4822-828A-82A81A6F018F}`、产品组件化 APO `{5942E524-E2ED-4EAB-A5B7-9B2587240838}`。因此本机本次迁移保留了 Equalizer APO 条目和相对顺序；联合 APO 的声学听感与其它设备驱动组合仍需单独验证。未改变 Realtek 父驱动。

**低音量 GUI 闭环。** 使用与本次 Release 源码一致的隔离 GUI 验收副本（只替换测试副本的单实例互斥体名称）和 440 Hz、幅度 `0.05` 的低幅持续测试音。显式把 `meeting_tone_source` 会话音量设为 `50%`，启用“会话到顶后补偿”，目标设为 `-20.0 dBFS`，然后启动均衡。界面先观察到会话音量到 `100%` 且声音仍低于目标，再显示 APO 实际增益从约 `+3.0 dB` 上升至配置上限 `+6.0 dB`，同时仍因低幅信号低于目标而保留该增益。点击“停止并恢复”后，界面报告“已停止，原始音量已恢复”，目标会话音量回到 `50%`；测试音结束后未保留测试音进程。该轮证明 `.100` 当前组件化 APO 能被 AudioDG 调用，并在会话音量到顶后实际提供正增益及停止恢复。

**回调与自动化检查。** 停止补偿后运行 8 秒只读 APO 探针，退出码为 0；探针记录 Endpoint callback count 从 `44384` 增至 `45180`，measurement sequence 增至 `45180`，说明测试音仍在播放、补偿关闭后回调/测量继续刷新。Release 与 Debug 全量构建均通过；Release CTest **22/22**、Debug CTest **22/22**。本轮没有并行启动 WASAPI loopback 录音器，以免把观察器自身注册为“其它活动会话”并触发保护策略；GUI 的 +6 dB 证据来自产品 APO 实际增益遥测，不代表独立声压测量。

**判定与未覆盖项。** `.100` Global→组件化迁移事务完成、PnP 组件 Started、产品 CLSID 在端点 EFX、Equalizer APO 与 Realtek EFX 条目保留、低音量补偿达到 `+6.0 dB`、停止后会话音量恢复到 `50%`、AudioDG 回调与测量继续更新、Debug/Release 自动化：**PASS**。本机功能验收已覆盖组件化运行路径；仍未验证生产签名与正式分发、卸载/恢复的完整现场路径、真实声压听感、USB/HDMI/蓝牙/虚拟端点和不同 Win10 配置，以及 Win11。按用户要求，`.14` 继续暂缓，只有 `.100` 当前门槛完成后才讨论下一台设备。

#### C2-30 `.100` 收尾：恢复事务修复、生产签名与 SPL/卸载门禁（2026-11-29）

**本轮代码修复。** `.100` 之前有一个被遗弃的 Prepared 端点计划挡住后续已完成迁移的恢复选择。恢复日志选择器现在只跳过已校验为全 Planned、因而未写 FxProperties 的 Prepared 计划；Applying 等不完整阶段仍 fail-closed，并输出端点事务、父事务及可执行的 `--resume` 命令。另区分“没有该端点的已完成安装日志”和“日志损坏/歧义”，并调整恢复次序：先恢复组件化端点 FxProperties，再恢复对应 Global 注册，保持两套事务使用各自写前基线。新增的恢复日志选择测试覆盖 Prepared 清理计划、Applying 阻断、父事务提示及干净的无记录结果。当前 Release/Debug 全量构建及 CTest **22/22** 均通过，Graphify 已更新；这些自动化结果不代表现场恢复已完成。

**本机现场状态与人工门禁。** 仅检查 `.100`，没有操作 `.14`。目标为默认 Realtek Render 端点 `{0.0.0.00000000}.{712BCB7A-9299-40E5-A8BC-CD6048F1AC57}`。本轮只读回读的 Endpoint Composite EFX 顺序仍为 Realtek OEM `{A29EB043-6CE2-4EE2-B38C-F58719E0D88F}`、Equalizer APO `{EC1CC9CE-FAED-4822-828A-82A81A6F018F}`、产品组件化 APO `{5942E524-E2ED-4EAB-A5B7-9B2587240838}`；音频服务状态为 Running，端点状态为 OK。恢复管理器已启动并显示对该精确端点恢复安装前 FxProperties 的确认框。两种桌面自动化入口及提权窗口激活均未让确认框前进，因此确认框本身没有执行恢复，不能把“基线已恢复”或“未卸载”改记为 PASS。

**驱动包与测试证书清单。** `pnputil /enum-drivers` 只读核验到本产品 TEST_ONLY 包：`oem20.inf`（AudioDeviceExtension）、`oem73.inf`（SoftwareComponent 1.0.1.0）、`oem67.inf` 与 `oem26.inf`（同一 SoftwareComponent INF 的旧版本）。PnP 只读属性将 `oem73.inf` 子设备精确关联到 Realtek `{VEN_10EC&DEV_0298&SUBSYS_10280774}`，将 `oem26.inf` 关联到 Intel Display Audio `{VEN_8086&DEV_280B}`；NVIDIA 对应的同名 SoftwareComponent 使用 Microsoft inbox `c_swcomponent.inf`。Realtek 厂商父驱动 `oem74.inf` 不是本产品包，必须保留。未删除任何包。TEST_ONLY 证书 `CN=Meeting Audio Normalizer APO Local Test`、指纹 `19B10D644AB89D1A57DE9AB607CB08E2E740874C`、到期 `2026-12-23` 仍位于 CurrentUser\My 与 LocalMachine\Root；它不是生产证书，尚未移除。

`oem20.inf` 的 DriverStore INF SHA-256 为 `16347159FD6429CEA8020496C63ED595FFA7184080F4E31DF34DC5DDB70EE770`，与当前源 INF 相同；其 CAT SHA-256 为 `22A68CE022DBA36701B73EE0971897E4E1A9191208598F09CE7B9B0BB2F30440`。`signtool verify /pa /v /all` 找到一个有效主签名，签名者是上述 Local Test 证书且没有时间戳。因此此包确为 TEST_ONLY，没有 Microsoft 生产签名。当前组件包由 APO 用户态 DLL 和 INF/CAT 构成，未发现 `.sys` 或 `ServiceBinary`；驱动包 CAT 签名与管理器 EXE 的 Authenticode 签名是两项不同工作。

**生产签名结论与可执行路线。** 先前“Partner Center EV 是唯一生产签名路径”的说法过于绝对，现更正如下。微软 PnP 公开发布规则允许用 WHQL 签名或第三方商业发行证书/SPC 对驱动包 CAT 签名；第三方签名只证明发布者身份和文件完整性，不代表微软兼容性认证。未知发布者的签名包可能要求管理员确认；微软说明把发布证书预先放入 Trusted Publishers 以静默安装仅适用于组织内测试，不应作为公开分发的做法。当前包没有内核 `.sys`，所以不需要为它生成内核驱动二进制签名；PnP 包签名要求仍然适用。

这个 APO INF 还明确请求 `SignatureAttributes.PETrust`。微软文档指出，PETrust 等额外签名属性只有在相应 HCK/HLK 提交包含必要特性并通过测试时才会应用。因此不能仅凭商业证书的 CAT 签名就认定该 APO 的 PETrust 要求也满足；必须检查最终签名包中的 DLL/CAT 属性并在受支持的 Windows 安全设置下安装验收。微软 Attestation Signing 支持 Windows 10 Desktop 及以后版本，能处理 PETrust 文件级签名，但它不等于 Windows 认证，也不能发布到面向零售用户的 Windows Update。若目标是兼容性认证或 Windows Update，应使用 HLK/WHCP 路线。

**WHQL INF 门槛实测。** 使用本机 WDK `10.0.26100.0` 对本次离线包复核：`InfVerif /w /rulever 10.0.17763` 检查 Win10 两份 INF 退出码为 0；但 `/h /v`（当前 26200 规则）以及 `/h /v /rulever 10.0.19041` 都在 Win10 APO INF 第 26 行报 `ERROR(2661)`：只有 `AudioProcessingObject` 类设备可写 `AudioEngine\AudioProcessingObjects` 子键。Win11 两份 INF 的 `/h /v` 退出码为 0。微软 APO 部署要求 Win10 组件 INF 使用 `SoftwareComponent`，而 Win11 21H2+ 使用 `AudioProcessingObject`；当前 Win10 包因此存在“平台部署类要求”与“当前 WHQL `/h` 检查”之间待解决的冲突。包构建器目前运行 `/w` 而不运行 `/h`，所以它生成的 `UnsignedCandidate` 不能当作 WHQL 合格证据。此 `2661` 结果直接阻止当前 Win10 INF 通过已测 WHQL 检查；Attestation 和商业 SPC 发行路径还需分别预检，不应把它们与 WHQL 路径混为一谈。不得只改 INF 类名或降低验证规则来伪造发布就绪。

目前只核验到上述 Local Test 自签证书；本机没有可用于签署的商业发行证书，也未提供 Hardware Dev Center/Partner Center EV 证书和账户凭据，故现在无法生成任何真实生产签名。可选推进路径是：(A) 取得商业发行 SPC 后，对最终 CAT 按微软 PnP 公开发布规则签名，并验证正常 Windows 信任链、首次发布者确认、PETrust 属性和干净安装；(B) 取得 EV 证书并关联 Hardware Dev Center 后，先确认当前 Win10 `/h` 冲突对 Attestation 提交的适用规则，再提交最终驱动包，逐项验证微软下载包、签名属性、哈希、SetupAPI 实际选用 INF、AudioDG 加载及实机回退；若要 Windows Update/兼容性认证则先解决 `/h` 冲突并走 HLK/WHCP。管理器/安装程序 EXE 另用发行渠道认可的 Authenticode 证书签名和可信时间戳。测试证书不能转换、伪装或替代上述凭据。[PnP Device Installation Signing Requirements](https://learn.microsoft.com/en-us/windows-hardware/drivers/install/pnp-device-installation-signing-requirements--windows-vista-and-later-) · [Trusted Publishers Certificate Store](https://learn.microsoft.com/en-us/windows-hardware/drivers/install/trusted-publishers-certificate-store) · [INF SignatureAttributes / PETrust](https://learn.microsoft.com/en-us/windows-hardware/drivers/install/inf-signatureattributes-section) · [Driver Code Signing Requirements](https://learn.microsoft.com/en-us/windows-hardware/drivers/dashboard/code-signing-reqs) · [Attestation signing](https://learn.microsoft.com/en-us/windows-hardware/drivers/dashboard/code-signing-attestation) · [Driver Signing Options](https://learn.microsoft.com/en-us/windows-hardware/drivers/dashboard/driver-signing-offerings)

**真实声压测量结论。** C2-29 的 `+6.0 dB` 是 APO/GUI 内部增益遥测，不能替代声压级 dB SPL。本轮没有校准声级计或“测量麦克风 + 声校准器”的设备证据，故真实 SPL 与失真测量仍 **NOT_RUN**。该测量必须安排在恢复/卸载之前：使用符合 IEC 61672-1 的 Class 2（或更高等级）声级计；若用分体测量麦克风，使用与其匹配、符合 IEC 60942 的声校准器，并记录仪器校准状态。把校准仪器固定在听音位置（记录距离、方位及房间），使用固定主音量、固定端点和可重复语音/宽带测试片段，分别测 APO 0 dB 与已知增益下的 `LAeq`/峰值并记录仪器型号、校准日期、播放电平与环境；对比声压变化是否与 APO 增益一致，同时检查削波、噪声和失真。没有校准设备时只能把 SPL 留作外部硬件验收，不能用手机分贝应用或 dBFS 推算绝对声压。[IEC 61672-1 sound level meter specifications](https://webstore.iec.ch/en/publication/5708) · [IEC 60942:2017 sound calibrators](https://webstore.iec.ch/en/publication/30045)

**完整恢复与卸载执行顺序。** (1) 先完成声压实测；若没有校准器材，记录为待硬件项，再确认可接受跳过后续 SPL 门槛。 (2) 在本机恢复提示中确认继续；管理器先恢复组件化端点链，再按父事务恢复 Global APO。独立回读必须确认 Endpoint Composite EFX 只剩 Realtek OEM + Equalizer APO（无产品 CLSID），AudioEngine/COM 与兼容策略回到相应写前快照；恢复日志应显示完成。 (3) 仅在这些条件通过后，逐个无 `/force` 删除精确产品包：先 `oem20.inf` extension，再 `oem73.inf`、`oem26.inf`、`oem67.inf` software-component 包；每删除一项即重新枚举 Driver Store、PnP 子设备与 Endpoint FxProperties。遇到“正在使用”、冲突或要求重启时，停下读回现场后再处理；绝不删除 Realtek `oem74.inf`、Equalizer APO、Intel/NVIDIA 厂商包或 Microsoft `c_swcomponent.inf`。 (4) 只在所有产品包/设备均消失后，按精确指纹删除 TEST_ONLY 证书的 CurrentUser\My 和 LocalMachine\Root 副本。 (5) 最终核验无产品 Endpoint CLSID、全局注册、PnP SoftwareComponent、Driver Store 包、产品 DLL/服务及测试证书；确认 Realtek/EAPO 基线仍在、端点为 OK、AudioSrv 为 Running 且实际播放正常。保留受保护恢复日志和开发构建，不做宽泛清理。

**C2-30 记录时的状态（后续结果见 C2-31）。** 源码恢复选择与事务顺序修复、Debug/Release 构建和自动化测试：**PASS**；本机恢复提示仍打开且自动化输入未生效：**WAITING_FOR_USER**；SPL：**WAITING_FOR_CALIBRATED_HARDWARE**；生产签名：**WAITING_FOR_RELEASE_CERTIFICATE（商业 SPC 直接发行路径）或 EV_CERTIFICATE_AND_PARTNER_CENTER（微软签名路径）**；WHQL 路径另有已复现的 Win10 `InfVerif /h` 2661 阻断和 PETrust 资格核验；驱动包/证书卸载：**NOT_RUN（须待恢复和 SPL 决策）**。现场未写入、未卸载；`.14` 未操作。

#### C2-31 修复 Win10 `/h` 2661 并强化签名前检查（2026-11-29）

**根因与 INF 修正。** 前一轮 Win10 APO `SoftwareComponent` INF 只有 `NTamd64.10.0...19041` 模型段，该最低版本装饰没有把 Win11 排除；当前 WHQL `/h` 验证器因此继续按 22000+ 规则检查此模型，并发现它写 `AudioEngine\AudioProcessingObjects` 与 Win11 的 `AudioProcessingObject` 类要求冲突。微软 INF 规则允许用一个空 Models 段显式排除某个 OS 版本。现在 Win10 Manufacturer 行列出 `19041` 和 `22000` 两个目标版本，22000 段保持空白；Windows 10 仍选 `SoftwareComponent` INF，Windows 11 由独立 `AudioProcessingObject` INF 安装。包源校验器也锁定这条边界及空段，防止以后重新扩大 Win10 包的适用范围。[INF Manufacturer 与 OS 装饰](https://learn.microsoft.com/en-us/windows-hardware/drivers/install/inf-manufacturer-section) · [按 OS 版本选择 Models 段](https://learn.microsoft.com/en-us/windows-hardware/drivers/install/combining-platform-extensions-with-operating-system-versions)

**签名前工具门禁。** `tools/build_apo_component_package.ps1` 现在对每个目标 INF 同时运行 `InfVerif /w` 和面向 Hardware Dev Center 的 `InfVerif /h /v`，任何非零结果都停止包生成；删除了过去将 Win10 2661 视为可继续 TEST_ONLY 打包的例外。`packaging/system_gain_apo/README.md` 说明需要支持 `/h` 的 WDK。使用本机 WDK `10.0.26100.0` 重建离线包 `build-vs/apo-component-packages/win10-infverif-h-fix-20261129/`：包源一致性检查通过；Win10/Win11 各自 `/w` 与 `/h` 退出码均为 0（`/h` 使用规则 build `10.0.26200`）；两份包的 Inf2Cat signability 检查均为零错误、零警告；包清单哈希检查通过。该结果关闭了当前静态 WHQL INF 门槛，但输出仍标为 `UnsignedCandidate`：未签名、未安装、未测 AudioDG，也未做 HLK 实机认证。

**剩余验收。** `.100` 现有安装未改动，当前恢复确认框仍未执行；真实 dB SPL 仍需校准声级计或匹配的测量麦克风/声校准器；生产签名仍需要实际商业发行证书，或 EV 证书及 Hardware Dev Center 账户。Win10 WHQL `/h` 现已静态通过，但 PETrust 属性仍须随正式签名提交验证，硬件兼容性与 HLK 认证也未完成。完整端点恢复、逐包卸载和测试证书清除仍待声压测量及恢复确认后执行。此补丁没有运行在 `.14` 或 Windows 11 实机上。

#### C2-32 `.100` 管理器结果回执修复与收尾门槛复核（2026-11-29）

**本轮范围。** 只处理 APO 管理器结果反馈、自动化回归和收尾状态记录。设备范围保持本机 `.100`，未访问 `.14`，未更改 Realtek/EAPO 效果链、驱动包或证书；没有确认端点恢复、删除包或清理信任证书。当前迁移后安装继续保留，以便在具备校准器材时先完成声压测量。

**实现。** 管理器结果图标按退出码分类：正常完成、用户取消及等待运行验证显示信息图标；事务暂停显示警告；参数错误、预检拒绝和执行失败显示错误。GUI 为每次管理员操作生成随机请求 GUID，并将当前交互用户 SID 一并传入，兼容 UAC 以另一管理员账户提升的情况。管理员管理器在最终结果窗口出现前，将退出码、逐端点状态、错误文本和恢复事务 GUID 序列化为二进制回执，通过临时文件、刷新和原子重命名写入 `ProgramData/MeetingAudioNormalizerApoResults/<用户 SID>`。系统和 Administrators 拥有写权限，请求用户仅获读取权限；路径和文件检查拒绝重解析点，过期七天的精确 GUID 回执会被清理。GUI 校验回执中的请求号、用户 SID 和端点列表，再重新枚举端点及读取 `FxProperties`，最后才更新并保存设备选择。回执本身不作为设备状态或授权依据。

**自动化验证。** 新增请求 GUID 与 SID 参数校验、路径注入拒绝、回执序列化往返、尾随数据拒绝、图标映射和逐端点恢复结果用例。Debug 与 Release 构建通过，CTest 两种配置均 **22/22**，CLI `self-test` 通过。只读假端点集成验证使用不存在的 `{DEADBEEF-DEAD-4BAD-9BAD-000000000001}`，管理器按预期以退出码 3 拒绝，未触碰设备；它写出的回执为 450 字节，包含本次请求 GUID、目标用户 SID、单端点失败状态和与窗口一致的具体原因。回执 ACL 为 System/Administrators 完全控制、当前请求用户读取和执行。该拒绝场景确认了提升进程到 GUI 账户的结果交接，不等于端点恢复路径已通过。

**GUI 现场核验与阻塞。** 新版 Release GUI 显示默认 Realtek 端点中本产品 APO 已关联，设备选择器将其标记为已安装。为核对取消结果，本轮从选择器发起该端点的恢复请求；管理员窗口显示将恢复安装前 `FxProperties` 的确认框。没有点击“是”，因此该请求尚未写端点。窗口属于提升后的 High Integrity 管理器；桌面控制通道处于 Medium Integrity，鼠标、键盘及关闭窗口输入均未能送达该提升窗口。GUI 取消回执及操作结束后的 `FxProperties` 二次读取因此仍 **NOT_RUN**，不能把只读假端点回执测试替代成真实 GUI 取消测试。当前应在提升窗口选择“否”以结束这次未执行的测试请求，再确认 GUI 收到退出码 4、Realtek 产品 APO 引用仍在、已保存设备选择未被错误清除。此前为调试假端点打开的管理员结果框也尚未由该控制通道关闭。

**收尾依赖与状态。** `.100` Realtek 软件增益和会话音量恢复仍沿用 C2-29 的 `+6.0 dB` 内部遥测证据；本轮没有校准声级计或耳模拟器，真实声压级 **WAITING_FOR_CALIBRATED_HARDWARE**。本机只找到 Local Test 证书；管理器与 APO 尚无商业发行签名，驱动包和 PETrust 的正式签名验收 **WAITING_FOR_RELEASE_IDENTITY_AND_SIGNING_CHANNEL**。由于 SPL 必须先于卸载采集、当前恢复请求仍停在未确认窗口，完整效果链恢复、共享产品包逐个卸载、测试证书清理及恢复后真实播放均 **NOT_RUN**。下一步先结束当前取消测试并核对 GUI 回执；取得校准设备后按三轮 `0 → +6 → 0 dB` 测量；再恢复端点链、逐包检查并卸载产品包、按精确指纹清除测试信任，最后复核 Equalizer APO 共存和实际播放。生产签名需获得实际发行证书或 EV/Hardware Dev Center 路线后独立完成。`.14` 继续暂停；Win11 仅保留静态兼容结果，不记录实机通过。

#### C2-33 `.100` 音频端点重枚举与恢复事务状态（2026-11-30）

**故障与恢复。** 继续先前已获授权的 Realtek 恢复事务时，管理器回执 `{544E02CD-836A-4C66-95EF-5A12A69E4513}` 记为安全暂停（退出码 5），恢复事务 `{9D00AC2E-E9A0-4CA6-A585-F98D362AA932}`；失败原因为 `MMDevice` 无法按 endpoint ID 找到绑定（`0x80070490`）。失败时 Realtek 父设备仍处于 Started，`AudioEndpointBuilder` 与 `AudioSrv` 均在运行，但 PnP 没有任何已连接 AudioEndpoint，WASAPI 默认端点查询也返回 `0x80070490`。为恢复系统枚举，按此前对 `.100` 的授权安排了一次常规重启；重启后 Realtek Render 端点 `{712BCB7A-9299-40E5-A8BC-CD6048F1AC57}` 重新以 PnP `OK` 状态出现，音频 API 又能列举会话。`.14` 未访问。

**写入边界核验。** 暂停前后两份 Realtek `FxProperties` `.reg` 导出均为 29,424 字节，SHA-256 同为 `F62E58306676C675E77889B806F53D2A9D779AE0B8F89EF90FC4E5946F770BCE`，且与已安装快照一致。顺序仍为 Realtek OEM `{A29EB043-6CE2-4EE2-B38C-F58719E0D88F}`、Equalizer APO `{EC1CC9CE-FAED-4822-828A-82A81A6F018F}`、产品组件 APO `{5942E524-E2ED-4EAB-A5B7-9B2587240838}`。这证实前次恢复在端点读取阶段暂停，没有改变该效果链；重启也没有卸载或移除产品组件。重启后 Release CLI 的 `sessions` 查询成功并列出系统声音会话，但当前没有会议应用播放会话，所以这不是实时音频回调、播放或声压验收证据。

**GUI 取消回归结果。** 首次 GUI 取消请求已由用户选择“否”结束。新回执 `{954D7AA5-B3C8-45CE-9EC8-4FB8547DD886}` 与本次请求和端点匹配，退出码为 4，端点状态为 `Cancelled`，消息明确记录用户取消了恢复事务继续操作。管理器退出后 Realtek 端点仍被枚举，仍显示产品 APO 已关联且设备已选择。取消前后 `FxProperties` 导出 SHA-256 均为 `F62E58306676C675E77889B806F53D2A9D779AE0B8F89EF90FC4E5946F770BCE`，没有效果链写入。GUI 的主状态随后回到默认“等待选择会议应用”，尽管回执及设备状态核验已完成；这定位出回执提示被周期性 UI 刷新覆盖的问题，详见 C2-34。

**本机收尾门禁。** 当前安装仍保留，等待校准 SPL 测量；没有校准声级计/匹配测量麦克风与校准器，也没有正式发行证书、EV 证书或 Hardware Dev Center 提交身份。故物理声压 **WAITING_FOR_CALIBRATED_HARDWARE**、生产签名 **WAITING_FOR_RELEASE_IDENTITY_AND_SIGNING_CHANNEL**、完整效果链恢复/逐包卸载/测试信任清理及卸载后实际播放 **NOT_RUN**。应先结束上述 GUI 取消验证；保持产品安装进行既定 `0 → +6 → 0 dB` 三轮声压测量；取得正式签名身份并完成受保护 APO 的 Microsoft 签名路线；满足测量与签名验收门槛后，再用对应事务 GUID 恢复安装前效果链，逐个核验和卸载产品共享包、清理精确指纹测试证书，最终验证 Realtek 默认播放与 Equalizer APO 共存。若校准测量或签名身份无法取得，应分别如实登记为未完成，不能用内部遥测、TEST_ONLY 包或重启后端点枚举替代通过结论。`.14` 与 Win11 实机验收仍未开始。

#### C2-34 管理器回执状态保持修复与新版 GUI 回归（2026-11-30）

**问题与修复。** C2-33 的有效取消回执已到达 GUI，端点核验也完成，但 100 ms 定时器触发 `UpdateUi()` 后用 `UiSnapshot::state` 再次写入状态栏，覆盖管理员回执。`src/gui_main.cpp` 现在把管理员回执作为独立的显示状态保存；周期性刷新只重绘该状态，不清除它。后续明确的 `SetStatus()` 用户操作会清除回执显示并展示新状态。修改仅作用于 GUI 提示，不改变安装管理器事务、回执校验、设备选择、补偿开关或效果链写入。

**自动化验证。** 当前功能分支 Visual Studio 18 2026 x64 Debug 与 Release 构建均通过；Debug CTest **22/22**、Release CTest **22/22**；Release CLI `self-test` 通过；`git diff --check` 通过。按仓库规则运行 `graphify update .`，源码图谱重建完成。Release 第一次链接时 GUI 进程占用输出文件；确认该进程位于本分支 `build-vs/Release` 后关闭本次测试 GUI，重跑构建通过。

**新版 GUI 回归。** 新版 Release GUI 的 Realtek 默认端点显示为已选择且产品 APO 已关联。点击“恢复”后，管理器显示既有暂停事务 `{9D00AC2E-E9A0-4CA6-A585-F98D362AA932}` 的继续确认；未选择“是”。用户选择“否”后，本次回执文件 `{AC9A72D4-CA13-4986-8598-256BAC073909}.mnar`（418 字节，schema 1）记录同一请求 ID、当前用户 SID、退出码 4、端点 `{712BCB7A-9299-40E5-A8BC-CD6048F1AC57}` 状态 `Cancelled` / 端点退出码 4、无恢复事务 GUID、无尾随数据；消息为用户取消恢复事务继续操作。GUI 主状态显示完整退出码、取消消息及“仍关联本产品 APO”，等待 1.5 秒并跨过多个 UI 刷新周期后内容仍在。取消后的 `FxProperties` 导出为 29,424 字节，SHA-256 `F62E58306676C675E77889B806F53D2A9D779AE0B8F89EF90FC4E5946F770BCE`，与安装快照一致；Realtek / Equalizer APO / 产品 APO 效果链未因本次确认发生变化。新版 GUI 管理器结果持久显示：**PASS**；新版 GUI 用户取消回执和端点回读一致：**PASS**。

**继续门槛。** APO 安装和 Realtek/EAPO/产品效果链保持用于 SPL 测量。校准声压测量、商业/EV 发行身份与 Hardware Dev Center 签名、最终效果链恢复、逐包卸载、测试证书清理和卸载后播放均未完成。`.14` 与 Win11 实机仍按用户决定暂缓。

#### C2-35 恢复回读分类保护与签名候选包冻结（2026-11-30）

**修复范围。** C2-34 的 GUI 在恢复结束后重读 FxProperties，但把所有非 `ProductApoReferenceFound` 状态一律显示为“未发现本产品 APO”，并从已保存选择中移除设备。这样 `InvalidFxProperties`、`ExistingEffectChainNeedsValidation` 或 `LegacyR6ReferenceNeedsRecovery` 等状态会被错误当成“已卸载”。现在只有 `ReadyForPackage`、`ExistingEfxChainCanBeExtended` 和 `FxPropertiesMissing` 能证明本产品引用确定不存在，GUI 仅在这些状态下移除选择；分类异常或含旧版引用时显示“无法确认”、保留当前选择并附带分类器原因。设备枚举失败、目标设备未出现和 FxProperties 读取失败继续保留选择。已关联本产品的状态仍显示关联并保留选择。

**自动化验证。** `apo_install_preflight_tests` 覆盖确定不存在的三种状态，以及产品已关联、旧版引用、模糊链和无效 FxProperties 四种必须保留的状态。Visual Studio 18 2026 x64 Debug / Release 全量构建通过，Debug CTest **22/22**、Release CTest **22/22**，Release CLI `self-test` 通过，`git diff --check` 通过；`graphify update .` 已完成。原 `build-vs\Release` 中存在一个没有可见主窗口的测试 GUI 进程，未强制终止；本轮改用同源 `build-vs-verify` 完成验证。

**未签名候选包。** 以当前已发布的 APO 驱动版本 **1.0.1.0** 构建候选包；本次改动仅涉及 GUI 恢复状态显示，不改变 APO DLL，因此没有为相同驱动二进制虚增 DriverVer。生成目录为 `build-vs-apo-closeout-20261130\apo-component-candidate-1.0.1.0\`，Win10 与 Win11 各有独立 INF/CAT/manifest。两套包的 `InfVerif /w`、`InfVerif /h /v` 与 `Inf2Cat` 均通过，Inf2Cat 报告无错误、无警告；两个包目录的 manifest 完整性复核通过。Win10 manifest SHA-256：`769F7206AEC007D6211D636475A1F005AD81460E4780BA8CDFE207CED5BD688D`；Win11 manifest SHA-256：`F55A79E9A27527D45881C5BB07E3AC4EF0D1C3A28126EFBF19EDF1A9D34F929A`；两套相同的 `MeetingAudioNormalizerSystemGainAPO.dll` SHA-256：`E0ED23F0270AE78687F8D08CA0567FCA9E412ECA1854538E37BDB304920F70A6`。包状态保持 `UnsignedCandidate`；DLL 与 CAT 均未签名、未安装，也没有进行 AudioDG 运行验收。Win11 结果只代表静态包验证。

**现场边界与剩余门禁。** 本轮没有修改端点 FxProperties、PnP 包、注册表、证书或音频服务，没有启动安装/恢复事务，也没有操作 `.14`。代码分类回归通过；GUI 对真实模糊/无效效果链的交互验收 **NOT_RUN**，因为不应为制造异常而改写本机正在使用的效果链。现有本机安装继续保留，等待至 2026-12-18 的声压设备决策点。真实声压 **WAITING_FOR_CALIBRATED_HARDWARE**；商业/EV 身份、HLK/Hardware Dev Center 提交和微软返回的受信任包 **WAITING_FOR_RELEASE_IDENTITY_AND_SIGNING_CHANNEL**；最终恢复、共享驱动包逐一卸载、TEST_ONLY 信任清理和卸载后实际播放 **NOT_RUN**。若正式签名资源在恢复门禁前仍未到位，可交付的软件状态仍须标为测试签名/未签名；不得将其表述为已生产发布。

**下一阶段顺序。** (1) 若校准设备可用，在保留当前安装时按已定义的三轮 `0 → +6 → 0 dB` 方案采集 LAeq；若 12 月 18 日前仍不可用，记录为未测并按期准备恢复；(2) 收到正式发行/EV 与 Hardware Dev Center 资源后，单独完成 EXE Authenticode 与 APO WHCP/HLK 提交并复核签名包，否则保留未签名边界；(3) 到本机恢复窗口后，使用对应事务写前日志，逐阶段恢复 Realtek 与 Equalizer APO 的原效果链并检查回读；(4) 重新枚举当天 Driver Store，按精确 INF、版本、哈希和所有者逐个卸载本产品扩展/组件包，保留 Realtek 厂商包及 Microsoft inbox 包；(5) 仅按确切指纹清除 TEST_ONLY 证书和信任副本；(6) 重启或重枚举后确认默认 Realtek 可播放、Equalizer APO 生效，记录所有包、证书和策略复原结果；(7) `.100` 收尾通过后再恢复 `.14`，Win11 仍需真实设备单独验收。

#### C2-36 `.100` GUI 取消与受保护事务日志交叉核验（2026-11-30）

**取消操作复核。** 用户在新版 GUI 对恢复事务 `{9D00AC2E-E9A0-4CA6-A585-F98D362AA932}` 选择“否”。本次 GUI 回执 `{AC9A72D4-CA13-4986-8598-256BAC073909}.mnar` 记录退出码 4、端点状态 `Cancelled`、没有恢复事务 GUID；端点 FxProperties SHA-256 仍为 `F62E58306676C675E77889B806F53D2A9D779AE0B8F89EF90FC4E5946F770BCE`，与 C2-34 记录的安装快照相同。GUI 的取消反馈与端点回读一致，没有因本次取消改变效果链。

**受保护日志只读审计。** 使用仓库现有 journal loader 对 `C:\ProgramData\MeetingAudioNormalizerApoTransactions` 中的 14 个 `.apo-journal` 文件进行只读解析，14 个均通过结构与校验，0 个无效。恢复日志 `{9D00AC2E-E9A0-4CA6-A585-F98D362AA932}` 关联安装事务 `{5A871756-7FE8-4B0C-A2BA-68CDFAB2FA8D}`，状态为 `RestorePending`；其 1 项操作仍是 `Planned`，`IntentDurable`、`Applied` 和 `Conflict` 均为 0。代码契约要求对应写入意图先成功持久化，调用方才可修改系统状态（`include/meeting_audio/apo_install_journal.h`）；因此这次被取消的继续请求没有进入端点写入阶段。其余历史安装与全局日志仍保留，本轮未删除、恢复或改写任何日志。

**现场与发布边界。** 本轮只读审计没有触碰端点、驱动包、注册表、证书、音频服务或其他设备。Realtek、Equalizer APO 与产品 APO 的安装继续保留，供计划中的声压测量使用。声压校准器材是否已具备、正式发行/EV 身份和 Hardware Dev Center 提交条件是否已具备，仍待确认；没有用数字遥测代替声压结论，也没有用 TEST_ONLY 包代替生产签名。最终恢复、逐包卸载、精确清理测试信任及卸载后播放验收仍未开始。

**下一步门禁。** (1) 在 2026-12-18 决策点之前保留当前安装；如有合适的校准声级计与匹配耳模拟器/校准器，先执行 C2-30 定义的 `0 → +6 → 0 dB` 三轮 LAeq 实测；(2) 并行取得发行 Authenticode/EV 与 Hardware Dev Center/HLK 条件，分别完成程序签名和 Microsoft 受信任 APO 包签名；(3) 到恢复窗口后，先再读当前 FxProperties 与目标写前日志，确认它们仍匹配，再按实际恢复事务 GUID 处理；若预检或快照冲突，停止而不强行覆盖；(4) 分包核对并卸载本产品扩展和组件包，再按精确指纹移除 TEST_ONLY 信任；(5) 完成设备枚举/必要重启后，实播验证 Realtek 与 Equalizer APO，并记录完整基线差异。若测量设备或生产签名条件在决策点仍缺失，分别记录未完成原因，不把它们标为通过；`.14` 与 Win11 设备测试仍排在 `.100` 收尾之后。

#### C2-37 `.100` APO 保留安装的当前设备与驱动基线（2026-11-30）

**只读基线。** 使用 Release `meeting_audio_device_baseline.exe` 生成匿名快照 `build-vs-apo-closeout-20261130/local100-baseline-20261130.json`，大小 34,630 字节，SHA-256 `74D1CB7E057CC62B7910E064D1291D50710C21ABC11BED7234960CA7C6A272AB`。系统为 Windows 10 x64 build 19044。端点 `{712BCB7A-9299-40E5-A8BC-CD6048F1AC57}` 仍是活动的默认播放及通信端点，Realtek 父设备 `oem74.inf` Started，48 kHz / 32-bit float / 立体声；`AudioEndpointBuilder` 与 `Audiosrv` 均在运行。FxProperties 共 180 项，状态 `PRODUCT_APO_REFERENCE_FOUND`，产品引用一次；Composite EFX 顺序为 Realtek OEM `{A29EB043-6CE2-4EE2-B38C-F58719E0D88F}` → Equalizer APO `{EC1CC9CE-FAED-4822-828A-82A81A6F018F}` → 本产品 `{5942E524-E2ED-4EAB-A5B7-9B2587240838}`。本产品 SoftwareComponent `oem73.inf` 版本 1.0.1.0 状态 `READY/Started`。

**待卸载对象基线。** Driver Store 中仍有本产品扩展包 `oem20.inf`（`audiodeviceextension.inf`，版本 1.0.0.0）、组件包 `oem73.inf`（1.0.1.0）、旧组件包 `oem67.inf` 与 `oem26.inf`（均为 1.0.0.0）。旧包的实际使用者须在卸载当日重新枚举；本次只确认包仍在 Driver Store，没有卸载任何一包。精确指纹 `19B10D644AB89D1A57DE9AB607CB08E2E740874C` 的 TEST_ONLY 证书仍存在于 `CurrentUser\My`、`LocalMachine\Root` 与 `LocalMachine\TrustedPublisher`，到期日为 2026-12-23；本次没有清理信任。

**结论。** 本快照证明安装仍适合按原方案保留并进行声压测量，同时提供卸载前最新可比较基线；它不证明实际声压、生产签名、所有音频模式的处理效果或安装卸载完整性。后续恢复前再次读取端点和事务日志，并与本快照及写前日志核对；遇到设备、效果链或包所有者变化时，先重建基线再继续。

#### C2-38 `.100` 扩展包实际绑定范围与未纳入事务的 Intel 组件（2026-11-30）

**实际绑定核对。** `pnputil /enum-devices /drivers` 显示产品扩展 `oem20.inf` 同时安装在 Realtek HDAUDIO `{10EC:0298, SUBSYS 10280774}` 和 Intel Display Audio HDAUDIO `{8086:280B, SUBSYS 80860101}` 上；它们各自的原厂基础包分别是 Realtek `oem74.inf` 与 Intel `oem16.inf`。`Get-PnpDeviceProperty DEVPKEY_Device_Parent` 进一步确认产品组件 `SWD\DRIVERENUM\{58CA9A72-4A5A-4A5A-AF0E-47F580A7E729}#SYSTEMGAINAPO&5&D0A51B8&0` 由 `oem73.inf` 绑定到 Realtek 父设备；另一个同产品组件实例 `...#SYSTEMGAINAPO&5&30A581E7&0` 由 `oem26.inf` 绑定到 Intel 父设备。两组件状态均为 Started/OK。`oem67.inf` 当前未发现 `Win32_PnPSignedDriver` 设备绑定，但仍在 Driver Store。扫描所有 Render FxProperties 的文本/多字符串值，本产品 CLSID 只在已记录的 Realtek端点 Composite EFX 值中发现；Intel HDMI 当前没有活动端点快照。

**事务覆盖缺口。** `C:\Windows\INF\setupapi.dev.log` 记录 2026-11-27 07:23 对 `oem20.inf` 执行过 `pnputil /add-driver C:\Windows\INF\oem20.inf /install`，其后 SetupAPI 将扩展节点应用到 Intel HDAUDIO 父设备。当前有效 PnP provision journals 的目标父设备只有 Realtek 与 NVIDIA，没有 Intel 父设备的本产品写前记录；因此 Intel 的 `oem26.inf` 子组件属于本机产品遗留状态，但现存日志不能证明它的初始状态，也不能由 Realtek 的端点恢复事务代替处理。该设备没有活动 HDMI 端点及相应 FxProperties 运行快照，故不推断其 APO 当前正在处理音频。

**管理器与包级命令的区别。** 当前源码的安装路径通过 `ResolveUniqueApoExtensionHardwareId` 选出最具体匹配 ID，枚举在线设备并要求它只对应 journal 中的目标父实例，否则返回错误；重复设备拒绝用例已在 `apo_pnp_provision_executor_tests` 覆盖。只有通过这一唯一性门禁后才调用 `UpdateDriverForPlugAndPlayDevicesW`。微软文档说明该 API 会更新匹配所给硬件 ID 的设备；SetupAPI 日志中的命令则是直接对整个 INF 使用 `/install`，两者范围不同。仓库当前安装源码和工具脚本没有调用该 `pnputil` 命令，因此不能把日志中的命令归因于当前 GUI 安装器；日志本身未记录其启动者。[Microsoft API 文档](https://learn.microsoft.com/en-us/windows/win32/api/newdev/nf-newdev-updatedriverforplugandplaydevicesa)

**卸载约束。** 保留 Realtek `oem74.inf`、Intel `oem16.inf` 和 Microsoft `c_swcomponent.inf`。在最终清理前重新枚举两台父设备、各自的产品 SoftwareComponent 子设备、所有 Render 端点与 FxProperties、扩展/组件 INF 与 CAT 哈希及所有包使用者；先确认 Intel 子组件只属于本产品，再单独移除该产品组件及扩展绑定。不得用 `pnputil /add-driver ... /install` 这种会作用于所有匹配设备的包级安装来验证单个选择端点，也不能把 Realtek 的端点日志当作 Intel 的原始基线；遇到状态或写前值不符时停止并保存证据。当前 Realtek 安装继续保留供声压测量，本轮没有执行任何设备或驱动包改动。

#### C2-39 当前分支 APO 设备定向安装路径回归（2026-11-30）

**源码路径复核。** 当前管理器读取 Extension INF 的模型硬件 ID，从目标父设备硬件 ID 列表优先选择最具体的匹配项，再枚举在线 PnP 设备，要求匹配实例唯一且与事务目标父实例相同；通过门禁后才调用 `UpdateDriverForPlugAndPlayDevicesW`。Extension INF 同时包含厂商/子系统专用行和通用 `HDAUDIO\FUNC_01`、`INTELAUDIO\FUNC_01` 行，因此唯一匹配检查仍是安装前置条件。现有 `apo_pnp_provision_executor_tests` 覆盖最具体匹配、无匹配以及重复/错误目标拒绝。

**当前代码回归。** 使用 Visual Studio 18 2026 x64 的 `build-vs-verify`：Debug 和 Release 构建均通过；Debug CTest **22/22**、Release CTest **22/22**；Release `meeting_normalizer.exe self-test` 通过。当前代码与工具脚本没有发现 C2-38 SetupAPI 日志所记 `pnputil /add-driver ... /install` 命令的调用点，日志没有记录该命令的启动者，故不归因于 GUI 管理器。本次未修改源码、端点、驱动包、注册表、证书或音频服务。

**验收边界。** 本记录提高了当前源码及自动化设备定向门禁的可信度，但未运行签名候选包，也未观察实际 SetupAPI 对所选端点和非目标 Intel 设备的安装结果。正式包安装仍须在清理旧 TEST_ONLY 状态后验证目标绑定；如发现 Intel 被新安装意外关联，需停止并修复包/安装范围后重新构建、验证及签名。声压测量、生产签名、完整恢复/卸载与播放验收仍未完成，`.14` 和 Win11 实机继续暂缓。

#### C2-40 `.100` 最新基线与本机发行证书检查（2026-11-30）

**当前基线复核。** 使用 Release `meeting_audio_device_baseline.exe` 再次生成只读匿名快照 `build-vs-verify/local100-followup-20261130-201859.json`，大小 34,630 字节，SHA-256 `74D1CB7E057CC62B7910E064D1291D50710C21ABC11BED7234960CA7C6A272AB`，与 C2-37 快照逐字节一致。这说明本次源码测试没有造成可见的音频设备基线变化；该结果仍是安装后的状态，不能代替恢复写前快照。

**本机证书库检查。** 精确指纹 `19B10D644AB89D1A57DE9AB607CB08E2E740874C` 的 Meeting Audio Normalizer APO Local Test 证书仍在 `CurrentUser\My`、`LocalMachine\Root`、`LocalMachine\TrustedPublisher`；只有 CurrentUser\My 副本持有私钥。检查 `CurrentUser\My` 与 `LocalMachine\My` 后，没有发现当前有效且带私钥、含 Code Signing EKU 的发行证书。本机证书检查无法排除硬件令牌或远程签名服务，也不能证明 Partner Center/HLK 账户状态；这些资源仍须另行确认。没有清理证书。

**本轮边界。** 基线采集和证书检查均为只读，未改动端点、包、注册表、证书或服务。当前产品安装仍保留供计划中的声压测量；声压器材状态没有通过本轮检查得到确认。正式签名、声压、全量恢复/卸载和卸载后播放仍未完成，`.14` 与 Win11 实机继续暂缓。

#### C2-41 `.100` 恢复事务只读重审（2026-11-30）

**日志审计。** 以提升权限运行仓库 journal loader 的只读审计副本，成功读取 `C:\ProgramData\MeetingAudioNormalizerApoTransactions`：14 个事务日志有效，0 个无效。当前 Realtek 恢复日志 `{9D00AC2E-E9A0-4CA6-A585-F98D362AA932}` 关联安装事务 `{5A871756-7FE8-4B0C-A2BA-68CDFAB2FA8D}`，状态仍为 `RestorePending`、revision 1；唯一操作为 `Planned`，`IntentDurable=0`、`Applied=0`、`Conflict=0`，写前 FxProperties 快照有 180 个值。关联安装端点日志仍是 `AppliedPendingValidation`，Realtek PnP 配置事务 `{D40EC609-7E87-4D62-9071-F6260737D78D}` 目标仅为 Realtek，三项操作均已应用。由此确认此前 GUI 选择“否”后恢复仍未进入系统写入阶段。

**执行边界。** 审计结果写入忽略目录 `build-vs-apo-closeout-20261130/local100-journal-audit-elevated-20261130.txt`。本次只读了受保护日志，没有继续/恢复事务，也没有改动端点、驱动、注册表、证书或音频服务。声压测量完成之前继续保留安装；真正恢复前仍需重读日志和 FxProperties，并使用当时有效的事务状态做预检。

#### C2-42 `.100` 内置麦克风相对声学测量与 APO 未加载诊断（2026-12-01）

**范围与方法。** 本轮只使用本机 `.100` 默认 Realtek Render 端点 `{0.0.0.00000000}.{712bcb7a-9299-40e5-a8bc-cd6048f1ac57}`，没有访问 `.14`。按用户指定使用机内 Realtek 麦克风，以 FFmpeg 单声道 48 kHz PCM 采集测试音的相对声学电平。机内麦克风可用于同位置、同音量条件的相对比较，但不能替代校准声级计或匹配耦合器来报告绝对 dB SPL。采集和诊断文件保存在忽略型目录 `build-vs-verify/mic_acoustic_20261201/` 与 `build-vs-verify/mic_diagnostic_20261201-015500/`，未纳入 Git。

**测量结果。** `mic-relative-0-6-0.wav` 与 `mic-relative-triples.wav` 是尝试采集的对照/增益序列；但补偿阶段 GUI 明确显示“APO 控制不可用，保持 0 dB”。当时目标会话音量为 100%、输入读数约 `-29 dBFS`、控制目标 `-20 dBFS`，仍没有 APO 增益。只读探针 `mic_apo_probe.exe 0 4` 返回 `OpenFileMappingW` Win32 错误 2。因为录音期间未确认处理器应用了 `+6 dB`，这些 WAV 不能用于计算 APO 声学增量，也不纳入验收。声学增益判定：**INCONCLUSIVE / 未测定**，既不是通过也不是失败。

**AudioDG 运行时诊断。** 测试音播放期间，AudioDG 模块清单只有 `AUDIODG.EXE`、`AudioSes.dll`、`audioeng.dll` 和 `audiokse.dll`，没有 `MeetingAudioNormalizerSystemGainAPO.dll`。当次读取的 Code Integrity 与 Audio Operational 日志未发现匹配本产品 APO 的拒绝事件。另一个 ETW 解析尝试因 `tracerpt` 找不到输入文件而失败；该 ETW 产物不作为结论证据。由此可以确认本次检查时 APO DLL 未加载，但根因仍未定位。

**临时策略复原。** 为检查保护进程策略是否相关，先记录到 `HKLM\SOFTWARE\Microsoft\Windows\CurrentVersion\Audio\DisableProtectedAudioDG` 测试前不存在，再临时设 DWORD 1 并重启 AudioSrv；APO 仍未加载。恢复脚本回执 `restore.policy.log` 为 `result=PASS`、`value=absent`、AudioSrv `Running`。策略已返回测试前状态，没有把该诊断设置留在系统中。

**代码验证与卸载前基线。** Visual Studio x64 Debug 和 Release 构建均通过；Debug 与 Release CTest 各 **22/22**，Release CLI `self-test` 通过。测试音已结束；AudioSrv 与 AudioEndpointBuilder 正在运行；GUI 显示停止态且未保存补偿设置。匿名快照 `D:\TEMP\mna-c2-42-before-restore.json` SHA-256 为 `1516B1A5EA6370A54EE09FC397646C88CDC7ECF0B1D81FCC9427F847DD236904`。当天枚举确认 `oem73.inf`（1.0.1.0）绑定 Realtek，`oem26.inf`（1.0.0.0）绑定 Intel Display Audio；`oem20.inf` 扩展包仍在 Driver Store，`oem67.inf` 仍在 Driver Store 且当前设备绑定枚举没有使用者。TEST_ONLY 证书指纹 `19B10D644AB89D1A57DE9AB607CB08E2E740874C` 仍分别存在于 `CurrentUser\My`、`LocalMachine\Root` 和 `LocalMachine\TrustedPublisher`。写入本记录时尚未开始端点恢复或移除驱动包/证书。

**收尾顺序与边界。** 下一步先重读恢复日志 `{9D00AC2E-E9A0-4CA6-A585-F98D362AA932}` 与当前 Realtek FxProperties，确认仍符合写前值后恢复端点链；然后复核扩展/组件 INF 的哈希和全部设备所有者，逐包卸载本产品的 `oem20.inf`、`oem73.inf`、`oem67.inf`、`oem26.inf`，保留 Realtek `oem74.inf`、Intel `oem16.inf`、Equalizer APO 以及 Microsoft inbox `c_swcomponent.inf`。清除包和设备引用后，才按精确指纹移除 TEST_ONLY 证书副本。最后重枚举设备并验证默认 Realtek 播放、Equalizer APO 仍可用、系统策略恢复。声学 `+6 dB` 实测与生产签名/微软签名包往返仍未完成，不据此宣称通过；`.14` 与 Win11 实机继续暂缓。

**恢复请求状态更新。** 提升权限的本分支管理器已读取并显示该端点现有恢复事务 `{9D00AC2E-E9A0-4CA6-A585-F98D362AA932}` 的继续确认。当前对话框仍等待“是/否”；桌面自动化的点击和键盘输入没有被该提升权限窗口接收，因此尚未开始事务写入，也没有声称端点已恢复。下一步需在该窗口确认继续，或在确认输入可用后重试同一日志事务；不得新建事务或直接改写 FxProperties。

#### C2-43 `.100` 卸载包哈希与生产签名身份复核（2026-12-01）

**Driver Store 精确清单。** 重新枚举当前产品包并从 FileRepository 直接计算 SHA-256。扩展包 `oem20.inf` / `AudioDeviceExtension.inf`，DriverVer `1.0.0.0`：INF `16347159FD6429CEA8020496C63ED595FFA7184080F4E31DF34DC5DDB70EE770`，CAT `22A68CE022DBA36701B73EE0971897E4E1A9191208598F09CE7B9B0BB2F30440`。组件包 `oem26.inf`（Intel 父设备，`1.0.0.0`）：INF `867368C266D417BBF74C6CF239F839EFAC3EC2C7D132A86917D8BFC3B0AACC71`，CAT `9738F9F2CFF3202405FD41C595002185A20BB0A2F527DC54D5AD86EF1BC8513E`，DLL `A04030ADA568D7A1D4C0CE4974381AE18BE37E87A2B8B8DE94D95E0B625A227A`。组件包 `oem73.inf`（Realtek 父设备，`1.0.1.0`）：INF `DCCF35A019B6E9D63DA9A84D80CD061DC224CB00A3F4EA05942CBE2F74F817C9`，CAT `CEA207CAAB42E1979DFBBD18A0AAB2780636A6076BEE8444D298D9BBE79F42E0`，DLL `42BBF87A0578AD3C105985A4D5177C079EADFDFA26ED94951E1E97D4D6A38258`。旧组件包 `oem67.inf`（当前无设备绑定，`1.0.0.0`）：INF `440C11FA0ADBF47056ACD098D7634BC878CBF049A85C742BC57AE16C108663CF`，CAT `DAA545456C49509E0F81D3681A01F170E19250D63E1A4B92B382D54F93409471`，DLL `45EC691802FC24D15C0762EDB93AB28E3C2B2271AACBAD009FB0B908B79B015B`。这些哈希只标识本轮读取的本机包副本；卸载当日仍须重算并复查全部使用者。

**签名身份。** 重新检查 `CurrentUser\\My` 与 `LocalMachine\\My`。唯一持有私钥且标注“代码签名”的证书是 Meeting Audio Normalizer APO Local Test，指纹 `19B10D644AB89D1A57DE9AB607CB08E2E740874C`，有效期至 2026-12-23；它是 TEST_ONLY 证书，不是生产发行身份。未发现其它本机生产签名私钥；本地检查不能排除未连接的硬件令牌或远程签名服务，也不证明 Hardware Dev Center/HLK 账户资格。本机生产签名与微软返回的受信任驱动包因此仍 **WAITING_FOR_RELEASE_IDENTITY_AND_SIGNING_CHANNEL**，不以重新生成自签证书替代。

**当前门禁。** 恢复管理器仍等待现有事务 `{9D00AC2E-E9A0-4CA6-A585-F98D362AA932}` 的确认，端点链未恢复，以上四个产品包和三处测试证书副本均未清理。完成恢复前不得删除任何包；恢复成功后按上述基线重算哈希、逐包卸载并重新枚举，再清理测试信任。Realtek `oem74.inf`、Intel `oem16.inf`、Equalizer APO 与 Microsoft `c_swcomponent.inf` 必须保留。

#### C2-44 受保护 AudioDG APO 加载失败的包级缺陷修复（2026-12-01）

**已确认缺陷。** 对照微软[APO 实现与受保护环境说明](https://learn.microsoft.com/en-us/windows-hardware/drivers/audio/implementing-audio-processing-objects)，检查本分支 Release APO DLL 的 RT_MANIFEST 资源。修复前的 `MeetingAudioNormalizerSystemGainAPO.dll` 确实嵌入了 `asInvoker` manifest；微软文档明确指出嵌入式 manifest 会触发受保护 APO 环境禁用的 API，可能造成 AudioDG 不加载 APO。与 C2-42 记录的“测试音播放期间 AudioDG 没有该 DLL、控制映射打不开、APO 保持 0 dB”相吻合。这是确定的二进制缺陷和最强根因，但仍需在更新包实际安装后用 AudioDG 加载、APO 回调及增益完成运行时确认；不得把静态修复写成实机验收通过。

**修复。** `meeting_audio_system_apo` 的 MSVC 链接增加 `/MANIFEST:NO`，仅作用于 APO DLL，不改变 GUI、CLI、管理器的 manifest。组件包构建脚本现在调用 x64 Windows SDK `mt.exe` 检查 RT_MANIFEST：检测到资源或无法确认资源缺失都会中止打包，避免回归。Release APO 已重新生成；`mt.exe -inputresource:<DLL>;#2` 返回 `c101008c`（DLL 不含资源区域），确认嵌入资源缺失。候选目录为 `build-vs-verify/apo-component-packages/20261201-032153/`；Win10 与 Win11 包内 DLL SHA-256 均为 `160A5B187DAD183BCA6B3C32CE97310087BDE1818ECD8B9BBD1A22005A30624C`。两者仍是 `UnsignedCandidate`，不代表签名或 AudioDG 兼容已验收。

**自动化与静态包验证。** 更新后的 Release APO 目标和 Debug/Release APO 测试目标均构建通过；Debug、Release CTest 各 **22/22** 通过，Release CLI `self-test` 通过。新的 Win10 `SoftwareComponent` 与 Win11 `AudioProcessingObject` 候选包均通过 `InfVerif /w`、`InfVerif /h /v` 和 `Inf2Cat`，无错误、无警告；包脚本中的无 manifest 门禁已在两套包生成中执行通过。

**尚未进行的实机步骤。** 安装/恢复管理器 PID 2860 当前仍显示“Meeting Audio Normalizer APO 恢复”并等待事务 `{9D00AC2E-E9A0-4CA6-A585-F98D362AA932}` 的确认。该提升权限窗口不接收桌面自动化输入，故本轮没有继续恢复、没有安装更新 DLL、没有写设备或注册表，也没有卸载任何驱动包或证书。下一步须先在管理器窗口完成该既有事务并核验 Realtek 写前 FxProperties 基线；随后重新生成并本机 TEST_ONLY 签名 Win10 包，在默认受保护音频策略下安装/验证 AudioDG DLL、APO 初始化与处理回调、映射连接和会话到顶后的目标增益；若加载失败，先保留事件和事务证据定位，不改用全局安全策略绕过。APO 实机通过后再按 C2-43 顺序完成内置麦克风相对电平取证、完整卸载恢复、Equalizer APO 与默认播放验收。声学绝对 SPL 仍需校准声级计；生产签名仍等待发行身份及 Microsoft WHCP/HLK 渠道。`.14` 和 Win11 真机均未纳入本轮。

#### C2-45 修复包版本推进与静态重建（2026-12-01）

**版本门禁。** C2-43 确认当前 Realtek 上已安装的产品组件为 `1.0.1.0`。若修复 DLL 继续使用同一 DriverVer，PnP 可能保留已暂存的旧组件，令“新 DLL 已构建”与“新 DLL 实际生效”无法区分。因此 Win10/Win11 组件 INF 与包验证器、清单生成器及 `kSystemGainApoComponentDriverVersion` 一并推进到 `1.0.2.0`；INF DriverVer 日期设为 `11/30/2026`，以满足本机 Inf2Cat 按 UTC 拒绝未来日期的检查。

**候选包。** 最终未签名输出位于 `build-vs-verify/apo-component-packages/20261201-033133/`。Win10 `SoftwareComponent` INF/CAT/DLL SHA-256 分别为 `B06DB6552F02A3DC32E9AC16815BD4C1B38BDECA0CF383E20AE1D1F58B082948`、`94EC30A0B34D887CB239ABF5E909D2D70848345154D31C5603D010EE24B3D98B`、`BC27650C4FFBC55685FC66B78A47D11630564C717AC186777B885250E98DC889`。Win11 `AudioProcessingObject` INF/CAT 也分别生成并核验；两包 DLL 相同。候选清单标注 `UnsignedCandidate`，以上哈希只标识本次输出，不是签名或实机验收结论。

**验证。** `build_apo_component_package.ps1` 的 manifest 门禁、两套 INF 的 `InfVerif /w`、`InfVerif /h /v`、`Inf2Cat` 和包清单核验均通过，无错误或警告。版本常量变更后重新构建 CTest 目标，Debug 与 Release 各 **22/22** 通过；Release CLI `self-test` 通过。Win11 仍只完成静态验证。

**当前门禁。** 事务 `{9D00AC2E-E9A0-4CA6-A585-F98D362AA932}` 已回报完成，但它保留 APO 软件组件和 Driver Store 包；Realtek 仍绑定 1.0.1.0。初次 1.0.2 TEST_ONLY 安装预检在写入前拒绝该版本。原因与修复、测试和新的安全门禁见 C2-46。在核对 FxProperties 从 180 到 181 的值级差异前，不发起新设备写入；不恢复/卸载其它共享包，也不清理测试证书。

#### C2-46 `.100` 恢复回执核验与 1.0.1→1.0.2 升级预检修复（2026-12-01）

**恢复事务结果。** 使用本分支 TEST_ONLY 管理器继续原事务 `{9D00AC2E-E9A0-4CA6-A585-F98D362AA932}`。管理员结果窗口明确显示“该恢复事务已完成；APO 软件组件和 Driver Store 包仍保留。”这证明该恢复日志已处于完成阶段，不代表产品卸载。回读 Realtek `{712BCB7A-9299-40E5-A8BC-CD6048F1AC57}` 仍为活动播放端点；Composite EFX 中 Realtek OEM、Equalizer APO、本产品 APO 的顺序仍在；Realtek 子组件仍绑定 `oem73.inf` 版本 `1.0.1.0`。因此旧 APO 仍在链中，尚未安装修复 DLL。

**发现的预检缺陷。** 用当时已签名的 1.0.2 TEST_ONLY 包仅对 Realtek 端点 `{712BCB7A-9299-40E5-A8BC-CD6048F1AC57}` 发起安装。管理器在创建设备事务前显示“只读安装预检拒绝了请求；设备和注册表未修改。”源码对照发现：组件版本已升至 `1.0.2.0`，但旧包候选常量只列 `1.0.0.0`；本机已安装 `1.0.1.0` 遂落入未知/不匹配状态。NVIDIA Microsoft inbox 子组件和 Intel `oem26.inf` 都没有作为本次安装目标。

**修复与回归。** 将已知旧版精确白名单扩为 `1.0.1.0`、`1.0.0.0`，分类器和 PnP Driver Store 身份门禁统一调用同一判定；其它版本和非本产品 provider 继续拒绝。预检测试遍历两种可升级版本，并保留未知版本及错误 provider 的负向用例。Debug 与 Release 全量构建通过；CTest Debug、Release 各 **22/22**；Release CLI `self-test` 通过。`graphify update .` 已完成。当前源码修复尚未重签进本地 TEST_ONLY 包，也尚未再次运行设备安装预检。

**FxProperties 差异门禁。** 恢复前摘要快照 `D:\TEMP\mna-c2-42-before-restore.json` 的 C2-42 端点计数为 180；当前只读注册表枚举为 181。两次读数的产品引用与 Composite EFX 顺序一致，但摘要快照没有逐项值，因此还不能确定新增值名称、类型和值。后续先只读解析原恢复写前日志并与现场逐值比较；只要差异涉及日志目标值或存在第三方冲突，就停止，不重试写入、不手工改注册表。只有确认额外值与恢复操作无关，或通过事务化修复解释清楚后，才重新打包并安装 1.0.2。

**后续顺序。** (1) 只读核对原恢复日志、当前 181 项 FxProperties 与写前快照差异；(2) 从已验证 Release 重新生成并签本机 TEST_ONLY 包，运行只针对 Realtek 的预检和升级，核对最终 INF、DLL 哈希及签名；(3) 在默认受保护音频策略下确认 AudioDG 加载 DLL、映射与 APO 回调活动，以及会话音量到 100% 后的增益/停止恢复；(4) 固定系统主音量、会话音量、扬声器和本机内置麦克风位置，按 `0 → +6 → 0 dB` 三轮采集并比较同一麦克风的相对 dBFS/频带电平。内置麦克风结果只代表相对声学证据，不报告校准 dB SPL；(5) 增益证据采完后按各安装事务逐项恢复端点链，检查 Realtek 与 Equalizer APO 顺序，按当前 Driver Store 使用者逐包卸载产品组件/扩展并清理 TEST_ONLY 信任，最后实播验收；(6) 生产签名仍需真实发行身份和 Microsoft WHCP/HLK 签名流程，不能由本地 TEST_ONLY 证书替代。`.14` 与 Win11 实机测试保持暂缓。

#### C2-47 `.100` 恢复事务值级核对与 1.0.2 TEST_ONLY 包准备（2026-12-01）

**180→181 项差异已解释。** 只读导出 Realtek `{712BCB7A-9299-40E5-A8BC-CD6048F1AC57}` 当前 `FxProperties` 共 181 项。使用只读副本解析组件恢复日志 `{9D00AC2E-E9A0-4CA6-A585-F98D362AA932}`、关联组件安装日志 `{5A871756-7FE8-4B0C-A2BA-68CDFAB2FA8D}`，以及全局安装/恢复日志 `{A2E90ADA-5BCF-427E-9996-1499D475E9E1}` / `{AC029F1F-02FA-4E21-87DB-36D48C654115}`；文件长度、格式版本与 CRC 均验证通过。组件恢复先把 Composite EFX 从 Realtek OEM、Equalizer APO、组件 APO `{5942E524-...}` 改回 ClassicGlobal `{7BFB47E5-...}`；随后全局恢复按其写前快照把 Composite EFX 恢复为 Realtek OEM、组件 APO，并将 Equalizer APO `{EC1CC9CE-...}` 放回独立 `{D04E05A6-...},7` 槽。当前 `{D04E05A6-...},15`、`,7` 与最后全局恢复事务的目标值完全相符；多出的一项正是已记录的 `,7` 字符串值，不是未解释的外部写入。组件及全局恢复事务均已完成，但这条恢复链保留了在全局安装写前基线中已存在的组件 APO 引用，所以不能据此判定产品已完整卸载。

**1.0.2 测试包与验证。** 使用当前提交 `117dc8e0537621b6f26b365d1427c3bbec3e27a5` 重建 Release；Release CTest **22/22**、CLI `self-test` 通过。`build_apo_component_package.ps1` 为 Win10 与 Win11 输出分别完成 `InfVerif /w`、`InfVerif /h /v`、`Inf2Cat` 和无嵌入 RT_MANIFEST 检查。仅为本机 Win10 准备测试包 `build-vs-verify/apo-test-signed/local100-manifest-fix-1.0.2-TEST_ONLY-20261201-r2/`；本机 TEST_ONLY 证书对管理器、APO DLL 和组件 CAT 的签名验证，以及 CAT 对 INF/DLL 的目录成员验证均通过。扩展 INF/CAT 与已安装扩展包逐字节复用。包仍是本地 TEST_ONLY、无时间戳，不是生产签名。随后使用该包执行的只读预检在设备写入前拒绝；拒绝原因和修复见 C2-48。旧组件仍留在设备上。

#### C2-48 `.100` 恢复回执独立核验与 Win10 升级预检修复（2026-12-01）

**恢复结果核验。** 用户报告恢复管理器显示成功，但原文无法复制。直接运行只读设备基线工具核验默认端点：P11「扬声器/听筒 (Realtek Audio)」仍为活动默认播放端点，`FxProperties` 181 项并包含产品 APO 引用；子组件仍为 `oem73.inf`、版本 `1.0.1.0`。因此，该恢复事务完成只代表它按事务自己的历史基线结束，不代表产品 APO 已从当前链卸载；目前没有根据这条“成功”提示启动设备写入。

**1.0.2 只读预检拒绝的原因。** r2 管理器在设备写入前拒绝升级。代码路径要求已安装旧组件先被识别为受信兼容包，才保留现有 EFX 产品引用；旧包 `C:\Windows\INF\oem73.inf` 与目标 Win10 INF 去除 `DriverVer` 后，非注释有效行的差异只有 Win11 排除保护：目标包的 `[Manufacturer]` 行增加 `NTamd64.10.0...22000`，并新增只含注释的空 `[ApoComponents.NTamd64.10.0...22000]`。原兼容比较要求除 `DriverVer` 外字节完全相同，故把此项必要的 Win10/Win11 区隔误判为不兼容，预检继而拒绝保留当前产品 EFX 引用。预检在设备/注册表写入前退出。

**修复与回归。** 新增 INF 内容兼容比较器：忽略注释/空行，仅规范化“Manufacturer 同时列出 Win10 与 Win11、且对应 Win11 区段完全为空”的明确排除形式；其它设备模型变化、非空 Win11 区段、不完整/重复配置或任何安装指令变化继续拒绝。测试覆盖该已知差异应允许，以及非空区段和其它安装内容修改应拒绝。Debug 与 Release 构建成功，Debug/Release CTest 均 22/22，Release CLI `self-test` 通过。Graphify 已按源码更新。

**r3 测试包与预检。** 由提交 `589ff7d` 构建 Win10 1.0.2.0 独立 TEST_ONLY 包，签名证书指纹 `19B10D644AB89D1A57DE9AB607CB08E2E740874C`；管理器、DLL、组件 CAT、扩展 CAT 验签通过，组件 INF/DLL 与扩展 INF 的目录成员验证通过。包无时间戳，仍非生产签名。扩展 INF SHA-256 `16347159FD6429CEA8020496C63ED595FFA7184080F4E31DF34DC5DDB70EE770` 与当前 `oem20.inf` 一致；扩展 CAT SHA-256 `22A68CE022DBA36701B73EE0971897E4E1A9191208598F09CE7B9B0BB2F30440` 与 Driver Store 当前 CAT 一致并验签通过。`--install {712BCB7A-9299-40E5-A8BC-CD6048F1AC57}` 的新只读预检已通过，显示将创建 1 个父设备事务，等待安装确认。

**当前设备门禁与下一步。** 在安装确认窗口仍打开时再次读取基线：P11 Realtek 仍为活动默认输出，FxProperties 181 项且含产品引用，组件仍是 `oem73.inf 1.0.1.0`；这说明尚未执行新事务写入。自动化输入无法控制该提升权限确认窗口。请在 `.100` 当前「Meeting Audio Normalizer APO 安装」窗口选择“是(Y)”继续已授权的 Realtek 更新，或选择“否(N)”取消；确认后再核对 SetupAPI、组件 INF/DLL 哈希、AudioDG 加载与回调、音量顶格增益和停止恢复。其后按计划用内置麦克风比较相对 dBFS、完整恢复并清理产品包/测试信任。绝对 SPL 仍需要校准仪器；生产签名仍依赖正式发行身份与 Microsoft 流程；`.14` 与 Win11 实机保持暂缓。

#### C2-49 `.100` 安装确认重核与内置麦克风采集可用性（2026-12-01）

**安装确认现状。** 续跑时通过桌面截图直接读取到同一「Meeting Audio Normalizer APO 安装」确认框，目标仍为默认 Realtek 输出端点 `{712BCB7A-9299-40E5-A8BC-CD6048F1AC57}`，内容为创建一个父设备事务并可能重新安装当前音频驱动。管理器进程 PID `3376` 仍在运行；鼠标点按及 `Alt+Y` 未被提升权限窗口接收。确认框没有消失，当前不能把安装或驱动更新记为已执行。无需用户复制窗口原文；后续由屏幕和事务回执读取结果。不要用其它输入通道绕过 Windows 完整性隔离。

**运行补偿门禁。** 启动本分支 Release GUI 后，默认 Realtek 仍显示产品 APO 已关联，但“会话到顶后补偿”呈禁用状态；GUI 明示检测到上一版产品包，待安装器核验签名与 INF 兼容性后才能更新。这说明当前安装的 `1.0.1.0` 不能直接承担新版本的补偿验收，声学测量应等 `1.0.2.0` 更新和 AudioDG 运行链核验通过后再开始，避免测到未确认的旧组件状态。

**内置麦克风采集可用性。** 本机存在活动的 Realtek 录音端点 `{34FDE2EB-9E40-45BD-AB0A-C9EC44858335}`；另一个活动端点为 DroidCam 虚拟麦克风，本次没有使用它。FFmpeg 8.1.2 通过 DirectShow 对 `麦克风 (Realtek Audio)` 做了 3 秒汇总电平读取，输出直接丢弃到 `NUL`，未保存录音。该环境段的整体 RMS 为 `-67.6965 dBFS`，峰值为 `-50.3960 dBFS`。它只证明采集链可用并给出当时环境声底的初始参考；没有播放测试音，不是 `0 → +6 → 0 dB` 增益测量，也不能换算为声压级。

**下一步门槛。** 先在该确认框选择“是(Y)”继续已授权的 Realtek 更新；无须复制提示文字。随后以事务日志、PnP 绑定、FxProperties 和 SetupAPI 证明升级结果，检查 AudioDG 激活与处理回调，并确认 GUI 补偿已解锁。只有这些证据通过，才固定系统音量、会话音量及机身/扬声器位置，用 Realtek 内置麦克风采集三个 `0 → +6 → 0 dB` 序列并保留相对 dBFS 分析；之后完成按事务恢复、逐包卸载、测试证书精确清理及 Equalizer APO 播放验收。正式发行签名仍待外部发行身份/WHQL 渠道；`.14` 与 Win11 实机测试继续暂缓。

#### C2-50 `.100` 更新确认取消与设备无变更核验（2026-12-01）

**管理器结果。** 目标重新激活后，原安装管理器进程已结束；持有的原进程会话返回 `Manager exit code: 4`（用户取消路径），桌面不再显示该安装确认框。没有把该结果当作安装完成，也没有复用此前的确认授权绕过本次确认。

**独立现场快照。** 使用 Release 只读工具 `meeting_audio_device_baseline.exe` 生成匿名报告 `D:\TEMP\mna_c2_50_after_cancel.json`。SHA-256 为 `1687AB4B3588C1DE401B37F36D21094531F0F7E5B4574526937475F4D985A8CC`，Windows 10 x64 build `19044`，采集告警为 0。与 C2-49 等待确认快照逐项对比后，P11 Realtek 仍活动且为默认播放端点，FxProperties 仍为 181 项、状态 `PRODUCT_APO_REFERENCE_FOUND`、产品引用一次；父驱动仍为 `oem74.inf`，产品组件仍为 `oem73.inf` `1.0.1.0` 且 Started。C06 Realtek 内置麦克风仍活动并同时为默认录音和默认通信输入。未发现该次安装继续写入的证据；效果链和驱动包维持原状态。

**当前执行状态。** 旧包令 Release GUI 的 APO 补偿保持锁定，因此没有开始 `0 → +6 → 0 dB` 声学采样。当前已验证麦克风采集可用和环境电平读取；尚无测试音下的相对 dBFS 增益证据、AudioDG 新 DLL 加载证据、完整卸载恢复或生产签名。若重新启动 1.0.2.0 安装，必须再次在该轮安装器确认框作出明确继续选择；之后仍须核对 PnP、FxProperties、SetupAPI 与事务日志，再进入增益测量和收尾。`.14` 与 Win11 实机仍暂缓。

#### C2-51 `.100` 1.0.2 TEST_ONLY 预检重启与当前确认门禁（2026-12-01）

在 C2-50 退出码 4 与设备基线未变化后，重新核对固定 r3 包：管理器 SHA-256 `C6DF0BC2CB98EC8AFA10ED073C6F45BCB01574F0C9513C34E61930C63EA5E8D2`；SignTool 对管理器、APO DLL、两份 CAT，以及组件 INF/DLL 和扩展 INF 的目录成员验证均通过。签名者仍为本机 Local Test 证书，时间戳为 None，包状态仍是 `LocalTestSigned`，不属于发行签名。

再次对默认 Realtek `{712BCB7A-9299-40E5-A8BC-CD6048F1AC57}` 执行 `--install` 后，管理器通过只读预检并显示确认安装/关联 APO 的窗口；提示目标只有 Realtek，会创建一个父设备事务，并可能重新安装音频驱动。当前调用会话为 `23882`，管理器进程 PID `16708` 仍运行。窗口提到前台后，CUA 点击“是(Y)”仍未被提升权限窗口接收；确认页保持不变。当前没有观察到安装结果，不能继续声学测试。

**恢复条件。** 当前确认框需要在本机选择“是(Y)”后，才能继续查看本次事务、PnP 和 AudioDG 结果；不需要复制窗口原文。操作成功后再核对 SetupAPI 选中的版本、组件绑定、FxProperties 与结果回执。随后先验证 GUI 补偿解锁及 `+6 dB` 处理，再进行内置麦克风相对 dBFS 测量；完成后恢复设备链并清理产品包与本地测试信任。若窗口再次取消，保持基线并记录退出码，不将其作为安装或回归通过。

#### C2-52 `.100` 事务化移除遗留产品 EFX 引用（2026-12-02）

**恢复结果独立核验。** 用户报告在恢复提示中选择“是”，但无法复制结果原文。使用管理员只读快照 `D:\TEMP\mna_c2_57_admin_snapshot.json`（`2026-12-01T16:09:55Z`，`is_admin=true`，采集错误 0）核验：Realtek `{712BCB7A-9299-40E5-A8BC-CD6048F1AC57}` 的 `FxProperties` 仍有 181 项，Composite EFX 仍含 Realtek OEM APO `{A29EB043-6CE2-4EE2-B38C-F58719E0D88F}` 与本产品组件 APO `{5942E524-E2ED-4EAB-A5B7-9B2587240838}`；Equalizer APO `{EC1CC9CE-FAED-4822-828A-82A81A6F018F}` 仍位于独立槽位 `{D04E05A6-594B-4FB6-A80D-01AF5EED7D1D},7`。快照所复制的四个结果回执最新仍是 2026-11-30，未发现本次“是”操作的新回执。因此只记录了用户所见结果，未把它当作效果链已恢复的证据。该快照同时确认 TEST_ONLY 产品组件包 `oem93.inf 1.0.2.0` 仍绑定；旧组件 `oem26.inf 1.0.0.0` 也仍在 Driver Store，不能开始证书/包清理。

**事务化修复。** 新增只接受一个播放端点 GUID 的 `--remove-product-reference` 管理器请求。管理器要求受保护事务目录和该端点关联的既有安装日志，重新读取当前 `FxProperties` 后，创建独立的 `RestorePending` 写前日志，再调用现有逐项恢复执行器。快照变换只移除本产品已知的 ClassicGlobal、组件化及旧 R6 CLSID，且只允许这些引用位于端点 EFX 槽；保留 Realtek、Equalizer APO、其它厂商效果、非 EFX 属性和原有顺序。值类型/格式异常、非 EFX 槽出现产品引用、写前状态变化或日志冲突均失败关闭。该步骤不触碰 Driver Store、PnP 组件、COM 全局注册、测试证书或 Protected Audio 策略；这些仍须分别核验后处理。

**自动验证。** 为请求解析、正常移除与保留其它 EFX 成员、ClassicGlobal 单值清理、非端点槽拒绝增加回归覆盖。Visual Studio 18 2026 x64 Debug 与 Release 均构建成功；Debug / Release CTest 各 **22/22**，Release CLI `self-test` 通过；`git diff --check` 与 `graphify update .` 完成。本机尚未运行新清理事务；当前效果链、PnP、证书和音频服务未因本次代码工作改变。

**现场后续与限制。** 下一步用新 Release 管理器对上述 Realtek GUID 执行一次精确清理，核验新事务回执、日志每个写入步骤及效果链回读；只有确认产品 CLSID 从所有当前端点 EFX 中消失，才逐个复核并卸载本产品组件/扩展包和精确指纹测试证书，最后验证 Realtek 默认播放与 Equalizer APO。此前 AudioDG ETW 未加载本产品 APO DLL，探针也未建立共享映射；因此内置麦克风的测试音前后 dBFS 差异目前不能归因于 APO，增益测量须等回调确实活动后再做，否则应记录为 INCONCLUSIVE。生产签名仍等待真实发行身份及 Microsoft WHCP/HLK 通道；`.14` 和 Win11 实机仍暂缓。

#### C2-53 `.100` 产品引用完整清理与 Equalizer APO 当前链路复核（2026-12-02）

**用户确认与端点恢复。** 用户确认继续产品引用清理。请求 `{BEA48A56-C010-4960-B0F5-89BD9E57CC34}` 的管理器回执文件为 `D:\TEMP\mna_c2_57_journals\receipts\{BEA48A56-C010-4960-B0F5-89BD9E57CC34}.mnar`，SHA-256 `574D0131ED743901C0C369CA61B61169E64467F5BB06E3DB166144D0460E541B`，退出码 0。回执说明原 FxProperties 已恢复；该操作只恢复端点效果链，产品组件和 Driver Store 包需要分别清理。

**PnP 与测试信任清理。** 本轮确认并移除了本产品扩展/组件包 `oem20.inf`、`oem26.inf`、`oem67.inf`、`oem73.inf`、`oem93.inf`，未使用 `/force`；PnPUtil 逐包成功日志保存在 `D:\TEMP\mna_c2_58_remove_*.log`，组件删除记录在 `mna_c2_58_remove_stale_components.log`。三个精确软件组件设备实例均已 `pnputil /remove-device` 成功。之后按精确指纹 `19B10D644AB89D1A57DE9AB607CB08E2E740874C` 从 `LocalMachine\Root`、`LocalMachine\TrustedPublisher`、`CurrentUser\My` 移除 TEST_ONLY 证书；`mna_c2_58_remove_test_cert.log` 记录 `VerifiedAbsent=3`。Realtek 父驱动 `oem74.inf`、Intel/NVIDIA 厂商驱动及 Microsoft `c_swcomponent.inf` 保留。

**清理后只读基线。** 新快照 `D:\TEMP\mna_c2_59_live_baseline.json` 于本机时间 `2026-12-02 01:54:04 +08:00` 生成，SHA-256 `1A3FBB1DCB970668B74298626CF5DB15C37A10BDF8A26AC99CB72A878A9ABA18`；Windows 10 x64 build `19044`，18 个播放端点、13 个录音端点，告警 0。默认播放仍是 Realtek「扬声器/听筒」，当前端点 `{D62D8B23-4605-4842-87D7-D44840227C60}` 活动，父驱动 `oem74.inf` 版本 `6.0.8816.1` 正常启动。该端点 EFX 快照有 180 项、3 个已引用效果；产品 APO 引用为 0，产品软件组件/驱动包均为 0。对当前可枚举的 Render FxProperties 键扫描未发现本产品 APO 或 Equalizer APO 的 CLSID 引用。三处 TEST_ONLY 证书存储精确指纹均缺失，AudioEndpointBuilder 与 Audiosrv 正在运行。旧端点 GUID `{712BCB7A-9299-40E5-A8BC-CD6048F1AC57}` 已因设备重枚举不再对应当前端点。

**Equalizer APO 弹窗与共存结论。** 用户截图中的 Qt platform plugin 错误属于 DeviceSelector 启动环境问题，不是音频 APO 效果冲突；同组截图随后显示 DeviceSelector 已打开。注册表提示只说明 Equalizer APO 检测到其所需值不正确并已更正，提示本身没有列出具体值。只读核验显示 `DisableProtectedAudioDG=1`，且该值在这组截图之前已如此；其写入者和恢复基线仍未查明，本轮没有修改。选择器画面将 Realtek 勾选为“将安装 APO”，所以该截图只能证明待安装选择，不能证明 Equalizer APO 已绑定。当前新 Realtek FxProperties 中，`{D04E05A6-594B-4FB6-A80D-01AF5EED7D1D},7` 指向 Realtek OEM APO `{A29EB043-6CE2-4EE2-B38C-F58719E0D88F}`，未看到 Equalizer APO CLSID `{EC1CC9CE-FAED-4822-828A-82A81A6F018F}`。因此，现有证据不支持“两个程序已发生冲突”；但联合运行也尚未验收，因为本产品现已卸载，而 Equalizer APO 当前未绑定到重枚举后的 Realtek 端点。联合运行时仍需验证两者 EFX 顺序与实际 AudioDG 回调。

**剩余验收与安全边界。** 本产品移除后不能在当前状态测量 APO 增益。本机内置麦克风之前只验证过采集可用和环境电平，未完成产品回调活动时的 `0 → +6 → 0 dB` 相对 dBFS 试验；也不能据此报告绝对声压 SPL。若继续测量，先通过 Equalizer APO DeviceSelector 恢复其在新 Realtek GUID 的绑定并确认系统策略来源，再签发临时本机 TEST_ONLY 包、安装经验证的新组件并确认 AudioDG 回调，之后测量，最后按事务恢复本产品引用、卸载产品包/临时证书并再次核验 Equalizer APO 播放。生产发行身份与 Microsoft WHCP/HLK 签名渠道仍未具备，正式签名包往返未完成。`.14` 与 Win11 实机均未操作。

#### C2-54 `.100` Equalizer APO 设备选择器实时状态与交互门禁（2026-12-02）

通过 Windows Computer Use 从已安装路径打开 `C:\Program Files\EqualizerAPO\DeviceSelector.exe`。本次启动成功，实时窗口标题为 `Equalizer APO 1.4.2 Device Selector`，没有出现 Qt 插件错误或注册表修复弹窗。与用户先前截图不同，当前窗口的默认 Realtek 播放设备未勾选，状态为“可以安装 APO，默认设备”；“确定”按钮为禁用状态。按新鲜截图坐标点按一次并尝试 Tab 导航后，窗口状态和焦点均未改变；为避免盲目重复，停止输入，未执行 EAPO 安装，也未修改设备链。

紧随界面检查后生成只读快照 `D:\TEMP\mna_c2_60_post_selector.json`，时间 `2026-12-02 02:02:10 +08:00`，SHA-256 与 C2-59 快照相同：`1A3FBB1DCB970668B74298626CF5DB15C37A10BDF8A26AC99CB72A878A9ABA18`。默认 Realtek 仍活动，FxProperties 180 项，产品 APO 引用为 0，`DisableProtectedAudioDG=1`，两个音频服务运行。没有观察到这次只读查看或未生效点按对系统造成状态变化。

**当前门禁。** 实时 GUI 自动化无法改变该 DeviceSelector 勾选项，因此 Equalizer APO 尚未安装到当前重新枚举的 Realtek 端点，共存验收不能开始。要继续时需在 DeviceSelector 中手动勾选播放设备列表里的「扬声器/听筒 (Realtek Audio)」，再按“确定”；如程序提示重启，记录提示并在重启后重新采集设备基线。只有回读确认 Equalizer APO CLSID 已在当前端点效果链中，才重新安装本产品 TEST_ONLY 组件并验证 AudioDG 回调、增益和内置麦克风相对 dBFS。生产签名与校准 SPL 仍是独立未完成项。

#### C2-55 `.100` Equalizer APO 设备绑定经重启核验（2026-12-02）

用户报告 Equalizer APO DeviceSelector 提示需要重启并已完成重启。随后只读设备基线 `D:\TEMP\mna_c2_61_post_reboot.json` 于 `2026-12-02 02:11:13 +08:00` 生成，Windows build `19044`，告警 0；默认播放端点仍是 Realtek `{D62D8B23-4605-4842-87D7-D44840227C60}`，活动且父驱动 `oem74.inf` 正常。针对该端点实时读取 `FxProperties`，确认 `{D04E05A6-594B-4FB6-A80D-01AF5EED7D1D},7 = {EC1CC9CE-FAED-4822-828A-82A81A6F018F}`；Equalizer APO `Child APOs` 下也出现与当前端点同 GUID 的子键。产品 APO 引用仍为 0，产品驱动包仍未安装。`DisableProtectedAudioDG=1`、AudioEndpointBuilder 与 Audiosrv 运行。

**验收范围。** 标记为 **PASS：Equalizer APO 已在新 Realtek 端点登记并经重启后保留**。这证明设备级注册完成，不证明 APO DLL 已由 AudioDG 实际加载，也不证明本产品与 Equalizer APO 同时运行无冲突。下一步需用有效 TEST_ONLY 产品包在保留当前 Equalizer APO 引用的状态下执行 Realtek 预检/安装，核对 EFX 注册顺序、AudioDG 的两个 APO 加载/回调和会话顶格增益；之后才进行内置麦克风相对 dBFS 采集，并按事务卸载本产品，保留 Equalizer APO。正式签名仍等待发行身份与 Microsoft WHCP/HLK 渠道。

#### C2-56 `.100` 1.0.2 APO 运行状态与 Equalizer APO 选择器门禁（2026-12-03）

**点击及重启核验。** 用户报告点击后没有出现 UAC 或重启提示。当前系统启动时间仍为 `2026-12-02 03:29:06 +08:00`，`Audiosrv` 为 Running；因此该次点击没有触发本机重启。临时诊断值 `HKLM\SOFTWARE\Microsoft\Windows\CurrentVersion\Audio\DisableProtectedAudioDG` 已恢复为原状态（不存在），回滚状态文件记录 `RESTORED absent service=Running`。此前在测试值为 `1` 时，产品 APO 仍未建立共享控制映射；该测试没有证明 Protected AudioDG 是唯一阻断原因。

**当前产品与端点状态。** 默认 Realtek Render 端点现为 `{FB469886-06C9-4FAD-9ED0-3C454E8DDA30}`。其 `FxProperties` 当前有 180 项，`{D04E05A6-594B-4FB6-A80D-01AF5EED7D1D},15` 类型为 `REG_MULTI_SZ`，顺序为 Realtek OEM APO `{A29EB043-6CE2-4EE2-B38C-F58719E0D88F}`、本产品 `{5942E524-E2ED-4EAB-A5B7-9B2587240838}`；没有 Equalizer APO `{EC1CC9CE-FAED-4822-828A-82A81A6F018F}`。本产品 SoftwareComponent `SWD\DRIVERENUM\{58CA9A72-4A5A-4A5A-AF0E-47F580A7E729}#SYSTEMGAINAPO&5&D0A51B8&0` 状态 OK，父设备为 Realtek HDAUDIO，绑定 `oem26.inf` 1.0.2.0。Class-relative APO/COM 注册和 Driver Store DLL 路径存在，DLL 验签为本机 Local Test 证书。以上只证明 PnP 与注册表配置，不证明 AudioDG 已激活本产品；运行测试时产品 DLL 未出现在 AudioDG 模块列表，共享控制映射也不存在，GUI 因此报告 APO 控制不可用。真实增益及内置麦克风声学测量尚未通过。

**Equalizer APO 选择器状态。** 已安装 Equalizer APO 1.4.2。此次使用进程级 `QT_QPA_PLATFORM_PLUGIN_PATH=C:\Program Files\EqualizerAPO\qt\platforms` 和 `QT_PLUGIN_PATH=C:\Program Files\EqualizerAPO\qt` 后，Device Selector 能正常显示；这只证明本次启动环境可加载 Qt 平台插件，不能据此确认此前 Qt 错误的唯一原因。当前选择器里默认 Realtek 播放设备未勾选，状态为“可以安装 APO，默认设备”，确认按钮禁用。端点效果链仍无 Equalizer APO CLSID；未完成绑定。

**人工交互门禁。** DeviceSelector 嵌入清单要求 `requireAdministrator`，其进程为高完整性；当前 CUA 控制进程为中完整性。对选择器的鼠标点按和按键都未改变界面，未产生设备或注册表写入；无 UAC 或重启窗口待处理。依 Windows 完整性隔离规则，不再重复无效输入，也不使用其它输入通道绕过隔离。此项记为 `WAITING_FOR_USER`：请在当前 Device Selector 中勾选“扬声器/听筒 — Realtek Audio”，按“确定”，并回报随后界面结果。用户此前已授权本机 Realtek APO 操作，此处不是重新征求授权；在得到实际结果前，不把 Equalizer APO 绑定或共存验收记为通过。

**后续顺序。** 先核验 Equalizer APO 在当前端点的 EFX 子键和值；若提示重启，按实际提示重启并重新读取启动时间、端点 GUID 与 FxProperties。随后在保留 Equalizer APO 的情况下核验本产品 DLL 的 AudioDG 加载、初始化事件、共享控制映射和 +6 dB 处理；运行回调通过后才用本机 Realtek 麦克风完成相对 dBFS 测试。最后按事务恢复效果链，逐个卸载本产品包并清理精确指纹 TEST_ONLY 证书，复核 Equalizer APO 与 Realtek 实际播放。生产签名和绝对 SPL 仍分别等待发行身份/签名渠道与校准器材；`.14` 和 Win11 实机继续暂缓。

#### C2-57 `.100` Equalizer APO 设备测试、legacy EFX 冲突与合并修复（2026-12-03）

**Equalizer APO 设备测试。** 用户提交的 DeviceSelector 测试窗口显示当前扬声器/听筒（Realtek Audio）的“预混合”和“混合后”两列均为绿色，日志显示音频服务重新启动后“检查完成，未发现任何问题”。判定为 **PASS：Equalizer APO 自身的端点安装/测试检查通过**。该图不能证明 Meeting Audio Normalizer APO 已由 AudioDG 加载或回调，也不能单独证明两个 APO 同时生效。

**当前端点回读。** 本机 Windows 10 build 19044 的默认 Realtek Render 端点为 `{FB469886-06C9-4FAD-9ED0-3C454E8DDA30}`，状态 OK，Audiosrv 为 Running。只读读取其 FxProperties：`{D04E05A6-594B-4FB6-A80D-01AF5EED7D1D},7` 是 `REG_SZ`，值为 Equalizer APO CLSID `{EC1CC9CE-FAED-4822-828A-82A81A6F018F}`；`,15` 是 `REG_MULTI_SZ`，顺序为 Realtek OEM APO `{A29EB043-6CE2-4EE2-B38C-F58719E0D88F}`、本产品 `{5942E524-E2ED-4EAB-A5B7-9B2587240838}`。因此当前 EAPO 与产品引用位于不同 EFX 属性槽。产品仍只证明注册存在；AudioDG 加载、回调和有效增益没有通过。

**旧恢复事务拒绝原因。** 对该端点尝试原 `--restore` 时，管理器返回“当前 FxProperties 与可恢复的安装状态不匹配；没有修改设备 / A value changed after this product's write; no restore values may be applied”。这与安装事务日志的精确后写状态门禁一致：Equalizer APO 的 EFX 改动发生在该产品写入之后，不能用旧写前快照覆盖。此结果是 **PASS：冲突保护拒绝覆盖第三方变化**；不是恢复完成。只读复核确认端点仍活动、音频服务运行、两条 EFX 值仍在当前状态。

**代码修复与自动化验证。** 本分支修改 `BuildApoInstallJournalForEndpoint`：当 legacy EFX 与 Composite EFX 同时存在时，解析 legacy 链，将缺失的 CLSID 按顺序合并到 Composite 链、放在已存在的产品 CLSID 之前，并以受保护事务删除旧 legacy 槽；原 FxProperties 快照仍完整记录，失败可逐项回滚。产品引用已存在的重新应用场景同样执行合并。更新测试覆盖双槽合并、现有产品重新应用以及两个原值的精确回滚。Visual Studio x64 Debug 与 Release 构建通过；两种配置的 CTest 各 **22/22**，Release CLI `self-test` 通过。此修复尚未应用到当前端点。

**安全清理门禁与等待项。** 已通过 staged manager 启动 `--remove-product-reference {FB469886-06C9-4FAD-9ED0-3C454E8DDA30}`。它显示新事务确认，明确只删除本产品 CLSID、保留 Realtek、Equalizer APO、其他 APO 和其余 FxProperties，并为当前状态建立新的受保护恢复日志。确认框属于提升权限窗口；本轮计算机控制接口可以读取界面，但鼠标/键盘动作未送达。到记录时确认仍待用户点击“是(Y)”，该清理事务尚未执行，未对设备做新写入。

**后续可执行步骤。** 用户确认后立即回读本端点并核对产品 CLSID 已移除、Equalizer APO 与 Realtek 值未变；若结果不一致则停止。然后用此分支的新管理器和与 Driver Store 完全同哈希的已安装包，以 `--install` 生成新基线并实测 legacy 到 Composite 的迁移，避免复用已被 EAPO 改动的旧恢复快照。先看 AudioDG 模块加载与初始化事件，再用共享映射及回调探针确认处理器运行；通过后再做会话顶格增益和用户指定的机内麦克风相对 dBFS 对照。最后按新安装事务卸载本产品端点引用和专属软件组件/包，保留 Equalizer APO、Realtek OEM 包与其他设备绑定，逐项复核声音播放及证书。声学绝对 SPL、正式签名及正式包往返仍未完成；`.14` 与 Win11 实机继续暂缓。

#### C2-58 `.100` 产品引用清理成功与新安装预检（2026-12-03）

**人工操作结果与回读。** 用户点击 `--remove-product-reference` 确认后，管理器结果窗显示事务 `{0AA60DB0-89C6-44D6-9492-A37C68391C57}` 已恢复所选端点安装前的 FxProperties；本次只恢复端点效果链，软件组件和 Driver Store 包保留。另一张同时存在的“当前 FxProperties 与可恢复状态不匹配”是早先旧 `--restore` 的独立结果，不是该清理事务的结果。只读复核确认 Realtek 端点 `{FB469886-06C9-4FAD-9ED0-3C454E8DDA30}` 仍为 OK、Audiosrv 为 Running，产品 CLSID `{5942E524-E2ED-4EAB-A5B7-9B2587240838}` 已不存在；Equalizer APO CLSID `{EC1CC9CE-FAED-4822-828A-82A81A6F018F}` 仍在 legacy EFX 槽，Realtek OEM CLSID `{A29EB043-6CE2-4EE2-B38C-F58719E0D88F}` 仍在 Composite EFX 槽。由此判定：**PASS：产品端点引用安全移除，Equalizer APO 与 Realtek 链保留**。驱动包和证书尚未清理。

**新安装包预检。** `D:\TEMP\MNA-APO-CompositeEfxFix-20261203-r1\apo-packages` 内 5 个 INF/CAT/DLL 分别与当前 Driver Store 源文件 SHA-256 全部匹配（扩展 INF/CAT，组件 INF/CAT/DLL）。使用本分支构建的管理器对上述 Realtek GUID 启动新 `--install`，只读预检识别 1 个父设备事务、当前精确组件已安装并启动，计划只追加端点 EFX、不重装父驱动。提升权限确认窗标题为“Meeting Audio Normalizer APO 安装”。

**当前门禁。** 该新安装确认仍打开；计算机控制输入对提升权限窗口没有生效，至本记录时尚未点击“是(Y)”并且没有新安装写入。状态为 `WAITING_FOR_USER`。待确认并收到本次安装结果后，先回读产品/Equalizer APO/Realtek EFX 顺序与事务回执，再检查 AudioDG 实际 DLL 加载、处理器回调和有效增益。随后才进行内置麦克风相对 dBFS 对照、事务卸载和完整清理。生产签名、绝对 SPL、`.14` 与 Win11 实机仍未完成或暂缓。

#### C2-59 `.100` APO 映射权限诊断及运行时失败（2026-12-03）

**安装配置回读。** 默认 Realtek Render 端点 `{FB469886-06C9-4FAD-9ED0-3C454E8DDA30}` 仍为活动设备，`Audiosrv` 正在运行。其 Composite EFX `REG_MULTI_SZ` 顺序为 Realtek OEM `{A29EB043-6CE2-4EE2-B38C-F58719E0D88F}`、Equalizer APO `{EC1CC9CE-FAED-4822-828A-82A81A6F018F}`、本产品 `{5942E524-E2ED-4EAB-A5B7-9B2587240838}`；旧 legacy 槽已合并移除。产品 SoftwareComponent 为 `oem26.inf` / `1.0.2.0`、状态 `OK`，类内 APO 与 COM 注册、Driver Store DLL 均存在；DLL 映射名为 `Global\MeetingAudioNormalizer.SystemGain.v9`。这些是已安装配置证据，不代表 AudioDG 已激活 APO。

**真实音频复测。** 使用 Release 测试音 `440 Hz / 0.02`，目标会话起始音量 `50%`。启动补偿后，GUI 将会话推到 `100%`，显示 `APO 控制不可用，保持 0 dB（CreateFileMappingW failed with Win32 error 5）`；未证实任何 APO 增益。停止后界面显示原始会话音量已恢复，音量回到 `50%`。本轮判定：**PASS：停止恢复；FAIL：APO 增益运行时控制**。随后测试音进程已退出。

**错误根因与适用边界。** GUI 在 Windows Session 1（PID `15376`），测试音期间的 `audiodg.exe` 在 Session 0（PID `21012`）。当前普通 GUI token 为 Medium integrity，`whoami /priv` 未列出 `SeCreateGlobalPrivilege`。GUI 先打开 `Global\...v9` 映射；对象不存在时再尝试自行创建，系统返回 Win32 5。微软文档说明，从非 Session 0 创建 `Global\` 文件映射需要启用 `SeCreateGlobalPrivilege`；跨会话映射仍是这里必要的设计，不能改成仅 Session-local，也不应给普通用户添加该特权。[Kernel object namespaces](https://learn.microsoft.com/windows/win32/termserv/kernel-object-namespaces)。正常情况下应由 AudioDG 中的 APO 初始化创建该全局映射，再由 GUI 打开。因而本次 Win32 5 是“AudioDG 尚未提供映射”时 GUI 的次级失败；它不能单独区分 APO 未加载、发现模式初始化或 APO 初始化失败，激活根因仍待事件证据定位。

**此前证据修正。** C2-42 使用的忽略型 `mic_apo_probe.exe` 将旧端点 `{712BCB7A-9299-40E5-A8BC-CD6048F1AC57}` 硬编码在探针中；本轮活动端点已是 `{FB469886-06C9-4FAD-9ED0-3C454E8DDA30}`。因此旧探针的 `OpenFileMappingW` 错误 2 不再作为当前端点结论。用户提供的 Equalizer APO 预混合/混合后绿色测试只证明 Equalizer APO 自身检查通过；它不证明本产品 APO 被实例化或两者已联合生效。

**软件诊断改进与自动验证。** GUI 在 `apoControlReady` 为 false 时现在附加已有的 `apoControlError`，不再隐藏具体 Win32 失败原因。Visual Studio 18 x64 Debug 与 Release 全量构建通过，CTest 两种配置各 **22/22**，Release CLI `self-test` 通过；`graphify update .` 已完成。当前分支修改只有该 GUI 诊断和本记录，`graphify-out/` 保持未跟踪，不纳入提交。

**仍需的根因跟踪。** 在 Medium integrity 命令行尝试启动 `MeetingAudioNormalizer.SystemGainApo` TraceLogging ETW 时被系统拒绝（`logman` Access Denied）；Windows Audio Operational / Code Integrity 最近 12 小时无匹配 APO 事件。下一步须在提升权限的 ETW 会话中捕获 `GetRegistrationProperties`、`Initialize`（特别是 `ControlChannelReady` 的映射/端点字段）、格式协商和 `LockForProcess` 阶段；按结果分别修正组件激活/注册、初始化上下文或格式契约，再部署新包复测。测试没有改动设备注册、签名信任、`DisableProtectedAudioDG`、驱动包或音频服务；Equalizer APO 与 Realtek 配置保持原样。生产签名、有效内置麦克风相对测量和完整卸载恢复仍未完成，`.14` 继续暂缓。

#### C2-60 `.100` 两笔 APO 恢复事务辨析与端点恢复完成（2026-12-03）

**两个结果窗属于不同事务。** 对受保护日志的只读审计确认：清理成功事务 `{0AA60DB0-89C6-44D6-9492-A37C68391C57}` 关联旧安装 `{BF10FDEF-476B-4AC8-92DC-FDE2DB31506A}`，事务阶段为 `Restored`。它只把当时的 Composite EFX 从 Realtek OEM + 产品 APO 恢复为 Realtek OEM，按提示保留产品组件和 Driver Store 包。截图中的 FxProperties 不匹配错误来自另一笔恢复尝试，不能覆盖或否定该清理成功结果。

**当前活动安装事务与设备值。** 随后写入的最新端点事务 `{A3001414-E5F7-416A-BAC5-1E7556F008D6}` 关联父 PnP 事务 `{094A2D6A-B7BB-42AD-A7DC-4A3F5EF44C81}`，阶段 `AppliedPendingValidation`，组件包为 `oem26.inf 1.0.2.0`。事务将 legacy EFX 槽 `{D04E05A6-594B-4FB6-A80D-01AF5EED7D1D},7` 迁移并写入 Composite 槽 `,15`。当前活动 Realtek `,15` 的精确顺序为 Realtek OEM、Equalizer APO、本产品，且与该最新事务的目标值一致。AudioEndpoint 状态仍为 `OK`。这不支持“两个 APO 已发生运行时冲突”的结论；实际 AudioDG 加载、回调及有效增益仍未验收。

**恢复结果与当前实时基线。** 用户在 `.100` 确认恢复后，管理器先显示旧事务 `{0AA60DB0-89C6-44D6-9492-A37C68391C57}` 清理完成，随后显示端点 `{FB469886-06C9-4FAD-9ED0-3C454E8DDA30}` 已恢复安装前的 FxProperties。两张结果窗对应不同事务；旧的 FxProperties 冲突窗属于先前失败尝试，不能覆盖这次成功结果。恢复后独立读取当前注册表，确认 Composite EFX 槽 `,15` 只含 Realtek OEM `{A29EB043-6CE2-4EE2-B38C-F58719E0D88F}`，Equalizer APO `{EC1CC9CE-FAED-4822-828A-82A81A6F018F}` 回到 legacy 槽 `,7`，产品 CLSID `{5942E524-E2ED-4EAB-A5B7-9B2587240838}` 已不在端点效果链。AudioEndpoint 仍为 `OK`，AudioSrv 与 AudioEndpointBuilder 均为 `Running`。这与最新安装事务 `{A3001414-E5F7-416A-BAC5-1E7556F008D6}` 写前布局相符。普通权限进程读取受保护事务目录时收到 Access Denied；所以本次独立证据是管理器成功结果窗加实时 FxProperties/服务回读，尚未重新核对恢复日志文件的最终阶段。

**恢复范围边界。** 当前只确认端点效果链已回到写前布局；管理器结果明确说明 APO 软件组件与 Driver Store 包仍保留。产品 SoftwareComponent、Extension/组件驱动包和 Local Test 证书尚未清理，不能称为完整卸载。前次 18:44 生成的事务审计报告早于这次恢复，只能说明恢复前的安装事务与目标值，不能用作恢复后的日志证据。

**下一步顺序。** 先在 `.100` 用已验证的 Release 管理器对同一端点执行受控 `--reapply`，只恢复测试 APO 效果链；开启提升权限的 `MeetingAudioNormalizer.SystemGainApo` ETW，按 `Initialize/ControlChannelReady`、格式协商和 `LockForProcessCompleted` 定位映射或激活故障。只有 APO 回调与实际增益路径明确后，才用内置麦克风做固定位置、固定麦克风增益的相对 dBFS 测量，并将自动增益/噪声处理作为有效性检查。软件结果回执与图标映射已在当前分支实现；本次 Release 构建成功，CTest `22/22` 通过。取证和测量后再按最新事务执行最终 `--restore`，逐一核对、移除产品专属 SoftwareComponent/Extension 包及精确指纹测试证书，并验证默认 Realtek 播放、Equalizer APO 加载和其它端点。生产签名仍需发行签名身份/Partner Center 渠道；`.14` 继续暂缓。

#### C2-61 APO 控制映射缺失时的运行语义与诊断门禁（2026-12-03）

**源码路径核对。** `SystemGainApo::Initialize` 仅在非 Discovery 初始化且 `pDeviceCollection` 可用时调用 `OpenProcessControl`；失败时通过 TraceLogging 的 `ControlChannelReady` 事件记录 `mappingOpened=false`、Win32 错误和细节，但仍设置 `initialized_=true` 并返回 `S_OK`，以避免控制通道故障中断播放。`APOProcess` 在 `control_` 为空、端点槽无效或控制未启用时将目标增益置为 `0 dB`。因此即使 APO 已加载且进入处理回调，也可能保持原始音量；GUI 侧 `CreateFileMappingW` 错误 5 只说明 GUI 不能创建 Global 映射，不能单独判定 APO DLL 是否实例化。

**诊断门禁。** 下一次实时取证要在当前安装状态下，从提升权限的 ETW 会话采集 `MeetingAudioNormalizer.SystemGainApo`，并覆盖 `DllGetClassObject`、`GetRegistrationPropertiesCompleted`、`ApoInitialize/ControlChannelReady`、格式协商和 `LockForProcessCompleted`。锁定成功可证明 Audio Engine 已纳入此 APO；映射可用时再核对共享 `apoProcessCount`。若映射不可用，当前代码没有逐次 `APOProcess` ETW 事件，所以不能从共享计数缺失反推“没有处理回调”。若没有激活事件，再查 AudioDG 模块加载、COM/INF 注册和受保护音频策略；若有 `ControlChannelReady` 失败，则按该事件中的错误修复跨进程映射/ACL。**在这组区分证据前不修改映射作用域、ACL、端点注册或保护音频策略。** 这是源码级诊断结论，不是运行时通过证据；未改源代码、设备配置或驱动，也未运行音频测试。

#### C2-62 `.100` 测试 APO 重新应用与缺少配套包目录（2026-12-03）

**第一次重新应用失败原因。** 使用 `build-vs-verify\Release\meeting_normalizer_apo_manager.exe --reapply {FB469886-06C9-4FAD-9ED0-3C454E8DDA30}` 时，管理器显示“已安装组件、签名包或端点基线未通过重新应用预检；未修改设备。打开驱动包文件失败：Win32 error 3”。源码中的 `RunReapplyRequest` 将包根目录固定为管理器 EXE 同级的 `apo-packages`；当前 Release 输出未包含该目录，所以失败发生在只读包预检，不表示签名、设备基线或 APO 运行时冲突。实时 FxProperties 仍为恢复基线：Composite `,15` 仅 Realtek OEM，Equalizer APO 在 legacy `,7`，产品 APO 未关联；SoftwareComponent 仍为 `OK`。

**包来源与哈希核验。** 已有候选包位于 `D:\TEMP\MNA-APO-CompositeEfxFix-20261203-r1\apo-packages`。其中 Extension INF/CAT 与当前 Driver Store `audiodeviceextension.inf` 对应文件的 SHA-256 相同；组件 INF/CAT/DLL 与当前 `meetingaudionormalizersystemgainapo.inf` Driver Store 文件的 SHA-256 也全部相同。将这 5 个已逐文件核验的文件复制到 `build-vs-verify\Release\apo-packages`；复制后再核对的 5 个 SHA-256 均与来源相同。这只是本地 Release 测试目录的文件准备，没有修改设备、端点注册或驱动包。

**当前状态与门禁。** 使用同一 Release 管理器重新预检后，管理器显示已核验组件、签名包及写前 FxProperties，并打开“重新应用”确认框；文字明确表示只向已恢复的 Realtek 播放端点追加产品 APO、不重新安装父驱动、写入新的恢复日志，后续仍须验收 AudioDG、回调和增益。普通权限 Computer Use 的点击和 `Alt+Y` 未被高完整性确认框接收；因此本次 `--reapply` 尚未确认，也没有产生设备写入。当前要继续 ETW/麦克风测量，需在本机点击该窗口的“是(Y)”；确认结果后先查新事务回执与实时 FxProperties，再启动 ETW。若取消，保持当前已恢复基线并暂停依赖步骤。

#### C2-63 `.100` 恢复结果核验与重新应用确认自动化（2026-12-03）

**两窗口结果与实时基线。** 用户上传的结果图中，清理事务 `{0AA60DB0-89C6-44D6-9492-A37C68391C57}` 报告已恢复端点安装前的 FxProperties，并明确 APO 软件组件及 Driver Store 包仍保留；同批另一窗口针对 Realtek 端点 `{FB469886-06C9-4FAD-9ED0-3C454E8DDA30}` 报告当前值与另一笔事务的恢复快照不一致，因此拒绝写入恢复值。独立实时读取确认该端点仍处于安装前效果链：Composite EFX `,15` 为单项 `REG_MULTI_SZ [{A29EB043-6CE2-4EE2-B38C-F58719E0D88F}]`（Realtek OEM），Equalizer APO `{EC1CC9CE-FAED-4822-828A-82A81A6F018F}` 在 legacy EFX `,7`，产品 CLSID `{5942E524-E2ED-4EAB-A5B7-9B2587240838}` 不存在。端点 PnP 为 `OK`，`AudioSrv` 与 `AudioEndpointBuilder` 均为 `Running`。所以当前基线可判定为 PASS；第二窗口是旧恢复快照的冲突保护，不应再让它覆盖当前链。普通权限不能读取受保护事务目录，本记录不声称重新验证了那两笔日志的最终 phase。

**重新应用确认入口修复。** 高完整性确认框未接收普通权限桌面输入，导致测试在只读预检后停住。管理器新增单端点语法 `--reapply {endpoint-guid} --confirm-reapply`，用显式命令确认替代这一条重新应用消息框；不改变提升权限检查，也不跳过驱动包身份/签名、端点基线、PnP 预检或新写前恢复日志。该选项不能用于安装、恢复或其它操作，位置错误和额外参数均被拒绝。结果信息会注明使用了该显式选项。用户此前对 `.100` 本机 APO 验收及相关窗口操作的授权覆盖此项重应用。

**验证结果。** 修改涉及请求结构、CLI 解析器、重新应用执行路径及解析器测试。独立目录 `build-vs-apo-confirm` 的 Visual Studio 18 2026 x64 Release 配置与构建通过，CTest **22/22**，Release CLI `self-test` 通过，`graphify update .` 与 `git diff --check` 通过。原 `build-vs-verify\Release` 中 GUI 和管理器仍在运行，直接链接失败是文件占用；未终止用户进程，改用独立构建目录完成验证。

**继续顺序。** 当前仍未重新应用产品 APO，且未取得本轮 AudioDG/回调、实际增益或内置麦克风相对 dBFS 证据。下一步把五个已验哈希的候选 INF/CAT/DLL 配套文件复制到 `build-vs-apo-confirm\Release\apo-packages`，复核 SHA-256 后，以 `--reapply ... --confirm-reapply` 从管理员进程运行；随后核对新事务、实时 EFX 顺序、PnP 和 AudioDG ETW。只有 APO 已加载且回调推进，才开始固定系统音量和麦克风增益的测试音采集。测量后按新事务恢复效果链、清理仅属于产品的 PnP 包与测试证书，再验证 Realtek 默认播放及 Equalizer APO 保留。生产签名和绝对声压 SPL 仍需外部发行身份/渠道与校准声级计；本机麦克风只可用于相对 dBFS，不能替代声压计。`.14` 与 Win11 实机继续暂缓。
#### C2-64 .100 产品 APO 未进入 AudioDG：激活路径取证（2026-12-03）

**本轮范围。** 只对当前 .100 状态做只读诊断，没有执行安装器重试、注册表写入或端点恢复。Windows 为 Windows 10 Enterprise LTSC 21H2 build 19044；目标 Realtek 播放端点 {FB469886-06C9-4FAD-9ED0-3C454E8DDA30}，组件 {58CA9A72-4A5A-4A5A-AF0E-47F580A7E729}，PnP 状态 OK，驱动 oem26.inf 版本 1.0.2.0，父设备为 Realtek HDAUDIO。

**安装状态已核实。** 端点 FxProperties 的 Composite EFX REG_MULTI_SZ 当前依次含 Realtek {A29EB043-6CE2-4EE2-B38C-F58719E0D88F}、Equalizer APO {EC1CC9CE-FAED-4822-828A-82A81A6F018F}、产品 {5942E524-E2ED-4EAB-A5B7-9B2587240838}。组件 INF 对应的设备相对 Classes\CLSID 和 AudioEngine\AudioProcessingObjects 均存在，InProcServer32 指向 Driver Store 内实际 DLL，接口为 IAudioProcessingObject。软件组件与 Realtek 父设备的关系也已被 PnP 读取到。由此可判定管理器写链及 PnP 安装已完成，不能据此判定 APO 已运行。

**运行验证失败。** 使用共享模式 440 Hz / 0.03 测试音触发目标端点。AudioDG PID 25832 的模块列表只有 EqualizerAPO.dll；没有 MeetingAudioNormalizerSystemGainAPO.dll。另外对产品 TraceLogging provider {E591D539-47D8-4C8B-AF72-0E743711A2C4} 的独立 ETW 采集只有 provider metadata，没有产品 DLL 的 DllGetClassObject、Initialize 或处理回调事件。DisableProtectedAudioDG=1，且 GetProcessInformation(ProcessProtectionLevelInfo) 返回 0xFFFFFFFE（PROTECTION_LEVEL_NONE），所以本次不支持“AudioDG 保护级别阻止了测试 DLL”这一解释。440 Hz 探针只用于激活路径，不是增益或声压测量；内置麦克风尚未启动。

**日志解释修正。** Microsoft-Windows-Audio ETW Event 50 的模板明确为“System effect initialized”。前次仅凭 Event 50 未出现产品 CLSID，不能推断该事件枚举了所有第三方 APO。本轮的产品模块列表和产品自有 TraceLogging provider 才是针对本 DLL 的直接运行证据。

**较可能的实现缺口，尚待受控验证。** Realtek 的 KSCATEGORY_AUDIO 设备接口下存在多个 Device Parameters\FX\0 属性存储，包含接口级 PKEY_FX_Association 及 Realtek 的 FX CLSID。当前 AudioDeviceExtension.inf 只通过 AddComponent 创建 APO 软件组件，没有像 [Microsoft SYSVAD extension INF 示例](https://github.com/microsoft/Windows-driver-samples/blob/main/audio/sysvad/TabletAudioSample/ComponentizedAudioSampleExtension.inx) 那样为音频接口声明 APO AddInterface / FX 属性。现有管理器把组件化 CLSID 写进 MMDevices 端点 FxProperties；Equalizer APO 的全局 COM 类可加载，但产品使用的是 HKR 设备相对 COM 类且未被 AudioDG 激活。微软文档说明 APO 在音频设备接口属性存储中注册，并按匹配的接口效果属性存储来构图；组件化 APO 还必须是音频设备的 PnP 子项。[APO 注册和属性存储匹配规则](https://learn.microsoft.com/en-us/windows-hardware/drivers/audio/implementing-audio-processing-objects) · [Composite EFX 属性](https://learn.microsoft.com/en-us/windows-hardware/drivers/audio/pkey-compositefx-endpointeffectclsid)

以上事实使“组件化 CLSID 没有关联到目标 KSCATEGORY_AUDIO 接口属性存储”成为当前优先验证假设，但尚未通过修改和重装证明，不能写成已确认根因。

**下一步实施顺序。**

1. 为所选 MMDevice 端点解析其真实的 KSCATEGORY_AUDIO 接口和 PnP 父设备；不能仅凭友好名称或同一 HDAUDIO 父设备猜接口。覆盖共享父设备上的多个播放端点、USB / HDMI / 蓝牙端点、拔除设备及默认端点切换。
2. 为匹配到的接口级 FX\0 Composite EFX 值建立事务化快照、目标值和恢复日志。只追加产品 CLSID，保留 Realtek、Equalizer APO 及其它第三方效果的原顺序；预检、安装、恢复和冲突保护均使用同一接口路径。不得手工直接修改现场注册表，也不以全局 COM 注册作为组件化 APO 的最终绕过方案。
3. 先写可注入测试覆盖接口映射多结果、无关联、设备消失、并发变化、现有 EFX 链合并和事务恢复；Debug/Release 构建与全套 CTest 通过后，生成新的 TEST_ONLY 包。
4. 在 .100 用受管事务恢复本轮 {1D1C7850-F1E2-48F0-A042-E3EC76023686} 的端点效果链到写前状态，然后按修订后的安装器重新安装。通过产品 DLL 模块加载、产品自有 ETW 初始化及回调、会话达到 100% 后的数值增益验证，才进行内置麦克风相对 dBFS 对照测量。
5. 验收后用安装事务恢复端点/接口属性存储，再移除仅属于产品的组件、扩展包和测试证书，回读 Realtek、Equalizer APO、默认播放端点及其它绑定。当前现场仍处于“TEST_ONLY 包已绑定、产品 EFX CLSID 已写入、但 DLL 未加载”的失败验收态；不开始麦克风测量或完整卸载，直至接口关联修复通过。

**尚未完成。** 本轮没有提交软件修复；没有 APO 实时增益、麦克风相对电平、完整卸载恢复或生产签名证据。.14 和 Win11 实机仍按既定边界暂缓。

#### C2-65 `.100` APO 接口级效果注册事务实现与自动化回归（2026-12-03）

**用户提供的结果窗。** 安装管理器截图显示清理事务 `{0AA60DB0-89C6-44D6-9492-A37C68391C57}` 已恢复所选端点安装前的 `FxProperties`，并明确说明 APO 软件组件及 Driver Store 包仍保留；另一窗口针对 Realtek `{FB469886-06C9-4FAD-9ED0-3C454E8DDA30}` 报告较早事务的当前值与恢复快照冲突，并且没有修改设备。截图证明该次端点引用清理已完成及旧事务按冲突策略拒写；它不证明组件/驱动包已卸载，也不单独说明之后是否又有新事务写入。下一次设备写入前必须重新读取当前端点值和最新事务。

**根因假设的范围。** C2-64 已确认本产品 DLL 未出现在目标 `AudioDG` 模块列表，产品自有初始化 ETW 也没有激活事件；endpoint `FxProperties` 与 PnP 子组件都存在。优先假设仍是组件 APO 未通过目标音频接口的效果属性存储进入构图。这一假设尚未由本轮真实设备运行验证证明。微软文档说明 APO 可在安装 INF 或运行时向 `KSCATEGORY_AUDIO` 接口注册效果属性，并按接口/端点属性存储匹配构图；`PKEY_CompositeFX_EndpointEffectClsid` 是 `REG_MULTI_SZ` 形式的端点效果列表。[Implementing APOs](https://learn.microsoft.com/en-us/windows-hardware/drivers/audio/implementing-audio-processing-objects) · [Composite EFX property](https://learn.microsoft.com/en-us/windows-hardware/drivers/audio/pkey-compositefx-endpointeffectclsid)

**本轮代码实现。** `Win32ApoInstallJournalDeviceStore::Capture` 现在通过 `IMMDevice` / `IDeviceTopology` 解析所选端点，使用 SetupAPI 将连接器标识精确对应到一个 `KSCATEGORY_AUDIO` 接口及 PnP 父设备，并通过 `SetupDiOpenDeviceInterfaceRegKey` 读取该接口的 `FX\0`。零个或多个匹配、接口消失或读值失败都不会猜测写目标。schema 2 日志新增接口路径、pin category、`PKEY_FX_Association` 和完整原始值；操作标明写入 Endpoint Fx 或 Audio Interface Fx。安装/迁移先持久化接口级 Composite EFX 操作，再持久化 endpoint 操作；恢复和产品引用清理按同一日志、同一精确接口逐步回放，任何第三方值偏离原值/目标值时仍进入冲突保护。schema 1 端点日志保持可读且仍可按旧单存储恢复。

**自动验证。** 新增用例覆盖双存储安装步骤与回滚、接口不可映射时拒绝生成新安装事务，以及 schema 1 恢复日志兼容。工作流存储测试现覆盖先接口、后 endpoint 的两次持久化执行。Visual Studio 18 2026 x64 Release 与 Debug 全量构建通过；每种配置的 CTest 为 **22/22**；Release CLI `self-test` 通过；`graphify update .` 与 `git diff --check` 通过。此处是代码和模拟设备存储证据，不能替代 SetupAPI 现场映射或 AudioDG 实测。

**当前仍待完成的实机步骤。** 尚未在 `.100` 用新管理器实际运行 `Capture` 读出接口映射，也尚未向设备写接口级属性。先只读核对当前 Realtek `FxProperties`、组件包哈希、接口匹配结果和此前冲突事务；确认截图中的旧事务不是当前待恢复事务后，才用原 TEST_ONLY 包启动本次双存储写前日志。首轮成功判据为：接口和 endpoint 两层值均符合本次日志，AudioDG 模块加载产品 DLL，产品 TraceLogging 显示 `Initialize` / `ControlChannelReady` / `LockForProcessCompleted`，且 Equalizer APO、Realtek 顺序不变。若匹配到接口同时服务其它活动端点，先核实 endpoint-only 引用是否保证未选端点不激活本产品；未证实前停止。

运行时通过后再做固定输入、固定系统音量的测试音增益及用户指定的内置麦克风 `0 → +6 → 0 dB` 相对 dBFS 测量；内置麦克风不能提供校准的绝对 SPL。最后通过新安装事务恢复 endpoint 与接口效果属性、逐包核查并移除仅属于产品的组件/扩展包及 TEST_ONLY 证书，验证 Realtek 与 Equalizer APO 播放。生产签名仍需发行身份和 Microsoft 签名渠道；`.14` 与 Win11 实机继续暂缓。

#### C2-66 最新现场状态、接口存储限制与恢复阻塞（2026-12-03）

**截图与现场状态分开记录。** 用户提供的恢复结果窗中，事务 `{0AA60DB0-89C6-44D6-9492-A37C68391C57}` 报告其目标端点已恢复写前 FxProperties，并明确 APO 软件组件和 Driver Store 包仍保留；另一个恢复事务针对端点 `{FB469886-06C9-4FAD-9ED0-3C454E8DDA30}` 报告写入后值发生变化，拒绝应用恢复值。截图未显示前一事务的 endpoint ID，不能据此认定两个窗口针对同一端点。

**本机实时只读回读（22:44 +08:00）。** `{FB469886-06C9-4FAD-9ED0-3C454E8DDA30}` 的 Composite EFX `,15` 仍包含 Realtek `{A29EB043-6CE2-4EE2-B38C-F58719E0D88F}`、Equalizer APO `{EC1CC9CE-FAED-4822-828A-82A81A6F018F}` 和产品 `{5942E524-E2ED-4EAB-A5B7-9B2587240838}`。产品 SoftwareComponent `oem26.inf`、版本 `1.0.2.0` 状态为 OK。测试证书指纹 `19B10D644AB89D1A57DE9AB607CB08E2E740874C` 仍在 LocalMachine Root 与 TrustedPublisher。完整卸载因此尚未完成；前一条 C2-65 的恢复结论是更早时点的状态，不能代替本次回读。

**恢复证据限制。** 当前进程是 Medium 完整性；受保护目录 `C:\ProgramData\MeetingAudioNormalizerApoTransactions` 返回 Access Denied。桌面上仍有由管理员启动的安装管理器窗口，Computer Use 辅助进程读不到其内容。没有再次提交安装、恢复或卸载请求，也没有对这些窗口盲目点击。当前不能核验最新事务日志最终阶段或确认旧窗口是否仍待处理。

**接口实现审查。** 新代码只在唯一映射到的 `KSCATEGORY_AUDIO` 接口已有 `FX\0` 且含有效 `PKEY_FX_Association` 时构造接口级 Composite EFX 写入；未解析或不匹配时拒绝新事务。当前 `SetupDiOpenDeviceInterfaceRegKey` 打开既有接口参数键，随后只读打开 `FX\0`；它没有创建缺失的效果子键或补充 Association。Microsoft 文档说明接口可以没有效果属性存储，且 `SetupDiOpenDeviceInterfaceRegKey` 用于打开既有键（[APO 注册模型](https://learn.microsoft.com/en-us/windows-hardware/drivers/audio/implementing-audio-processing-objects)、[设备接口存储访问规则](https://learn.microsoft.com/en-us/windows-hardware/drivers/install/accessing-the-properties-of-installed-device-interface-classes)、[SetupDiOpenDeviceInterfaceRegKey](https://learn.microsoft.com/en-us/windows/win32/api/setupapi/nf-setupapi-setupdiopendeviceinterfaceregkey)）。因此这是一项明确的兼容边界：没有有效接口效果存储的设备目前会被安全拒绝，不能宣称通用设备覆盖已完成。需要在 `.100` 的只读映射证据确认目标 Realtek 是否属于支持范围后，再决定是否实现带事务回滚的子键创建。

**软件验证与待办。** 当前分支新增的两层写前日志、回滚和 schema 1 兼容测试已在 Debug/Release 通过 22/22，Release CLI `self-test` 通过；这些是模拟存储和构建证据，仍不是实机接口映射或 AudioDG 运行证据。下一步先处理管理员窗口/事务证据门槛，再对同一 Realtek 做接口映射只读检查；确认有效映射后才运行一次受控安装，采集 AudioDG DLL 加载、ETW 初始化与 `LockForProcess`、Equalizer APO 共存及未选端点影响。运行路径通过后才用内置麦克风做固定位置相对 dBFS `0 → +6 → 0` 测量，随后完整恢复和清包/清证书。

**旧内置麦克风录音复核。** `build-vs-verify/mic_acoustic_20261201` 中的两份 WAV 已按 5 秒窗重新读取：有效后续窗约为 `-62.3` 至 `-62.8 dBFS`，没有显示 `0 → +6 → 0 dB` 增量；首窗为启动瞬态，不能纳入计算。同目录 ETW 的 `eventLines=0`，运行诊断因 `tracerpt` 找不到文件而失败，控制映射记录 `OpenFileMappingW` Win32 错误 2，AudioDG 模块清单没有产品 APO DLL。因此这批录音记为 **INCONCLUSIVE**，不是本轮安装效果的测量结果，也不作为通过证据。

**签名边界。** 三个源 INF 的 `InfVerif /w /v` 与 `/h /v` 均通过；隔离到 `D:\TEMP` 的 Win10 包 `Inf2Cat /os:10_VB_X64` 无错误、无警告；包源清单检查通过。这些只证明 INF/包可通过静态签名资格检查。当前候选 CAT 的 `signtool verify /kp /v` 明确失败，原因是本地测试证书不链到 Microsoft Root；没有受生产信任的驱动包签名。本机只读证据未发现可用于生产发布的签名私钥，测试证书信任项仍存在。正式发行签名与 Microsoft WHCP/Partner Center 提交需要发行身份和外部提交通道，无法由本地生成一张测试证书替代。`.14` 和 Win11 实机继续暂缓。

#### C2-67 `.100` 重应用结果、控制映射诊断与桌面控制恢复（2026-12-04）

**用户提供的四个管理器窗口。** 第一窗报告重应用预检未通过且未修改设备，失败点是打开驱动包目录时 Win32 error 3；第二窗是针对 Realtek 播放端点的重应用确认；第三窗中事务 `{C0F385CB-FEB4-47BD-80D4-278E04FE1A89}` 因当前值、操作前状态和目标状态不匹配而暂停，没有自动覆盖；第四窗报告事务 `{1D1C7850-F1E2-48F0-A042-E3EC76023686}` 已完成。第四窗同时把 AudioDG 加载、回调和实际增益列为后续验证项。不同事务的暂停与完成结果分别保留，不能把第三窗当作第四窗失败，也不能把第四窗当作运行时增益通过。

**桌面控制恢复。** 本轮重新初始化 `mcp__cua_repl` 后，`cua.getState()` 成功返回本机桌面应用和浏览器清单，证明当前 Computer Use 桥接能够读取普通桌面状态。现场没有残留 APO 管理器窗口或 UAC 提示。此检查不证明桥接可以向更高完整性窗口注入输入；管理员窗口仍受 Windows UIPI/安全桌面边界限制。后续若需要管理员确认，应通过受控管理器流程完成，不能把普通桌面可读等同于 UAC 可自动点击。

**当前只读设备状态。** 默认 Realtek Render 端点 `{FB469886-06C9-4FAD-9ED0-3C454E8DDA30}` 的 Composite EFX 当前仍按 Realtek OEM `{A29EB043-6CE2-4EE2-B38C-F58719E0D88F}`、Equalizer APO `{EC1CC9CE-FAED-4822-828A-82A81A6F018F}`、本产品 `{5942E524-E2ED-4EAB-A5B7-9B2587240838}` 的顺序保留。产品 SoftwareComponent `oem26.inf` / `1.0.2.0` 状态为 OK；`AudioSrv` 和 `AudioEndpointBuilder` 正在运行。当前 PowerShell 会话为 Session 1，普通用户完整性。

**控制映射错误的源码诊断。** 控制对象名为 `Global\MeetingAudioNormalizer.SystemGain.v9`。GUI 与 APO 初始化当前都调用 `SystemGainControl::Open(..., createIfMissing=true)`；当 GUI 的 `OpenFileMappingW` 找不到对象时，会继续尝试 `CreateFileMappingW`。当前 GUI 位于 Session 1，而微软说明从非零会话创建 Global 文件映射需要 `SeCreateGlobalPrivilege`；因此既有 `CreateFileMappingW failed with Win32 error 5` 与 GUI 无法创建该全局对象相符。这个错误说明映射此前不存在或不可打开，不足以证明 APO 初始化成功或失败。微软还说明 `Local\` 对象属于各自会话的命名空间；本轮探测到活动 `audiodg.exe` 的 SessionId 为 0，而 GUI 为 Session 1，因此不能简单把映射改成 `Local\`，否则两端可能看不到同一个对象。[Kernel object namespaces](https://learn.microsoft.com/windows/win32/termserv/kernel-object-namespaces)

**新运行探针结论。** 为触发音频图，仅播放了 8 秒、440 Hz、幅度 0.001 的低幅测试音，没有改系统/会话音量、设备注册表或安装包。AudioDG PID 1436 在 Session 0 可见，两个音频服务保持 Running；普通完整性 PowerShell 的 `Get-Process.Modules` 返回模块数 0，不能据此判定产品 DLL 是否加载。测试音已结束且进程退出。本次模块检查为 **INCONCLUSIVE**。结合 C2-64 的提升权限模块/ETW 记录（当时未见产品 DLL 或产品初始化事件），实机仍未证明本产品 APO 已进入 AudioDG，也未通过运行时增益。

**内置麦克风测试结果。** 本轮增益尝试前，系统音量固定在 100%、测试会话设为 100%、APO 控制关闭；440 Hz / 振幅 0.05 的基线录音为 48 kHz 单声道、7.988 秒，麦克风采样 RMS `-49.71 dBFS`、峰值 `-34.35 dBFS`。启用补偿后 GUI 报告 `APO 控制不可用，保持 0 dB（CreateFileMappingW failed with Win32 error 5）`，没有形成 `0 → +6 → 0 dB` 对照，因此该录音只能作为基线，声学增益验收为 **INCONCLUSIVE**，控制通道为 **FAIL**。停止后会话音量恢复；测试音与 GUI 已关闭，设置文件已从原始备份恢复且 SHA-256 一致，系统音量保持 100%。内置麦克风只能支持固定摆位下的相对 dBFS 比较，不能替代校准声级计的绝对 SPL。

**下一步开发与验收顺序。**

1. GUI 改为只打开 APO 创建的共享映射（`createIfMissing=false`），将缺失映射显示为“APO 控制通道尚未建立”，不再由普通会话 GUI 创建 `Global\\` 对象。保留 AudioDG 初始化路径的详细错误与产品 TraceLogging 事件。
2. 在不重写设备效果链的前提下，用当前已完成的重应用状态触发一次短音流；通过提升权限的 AudioDG 模块枚举及产品 ETW 验证 `DllGetClassObject`、`Initialize`、`ControlChannelReady`、格式协商、`LockForProcess` 和端点槽注册。若仍未加载，按日志分别核对接口级/端点级 Composite EFX、INF 服务/COM 注册、CAT/DLL 签名属性与 SetupAPI 选包结果；一次只修复已由证据定位的加载条件。
3. Debug/Release 构建和 CTest 通过后再生成新 TEST_ONLY 包。只有产品 DLL 和回调证据通过，才重做固定系统音量、固定测试会话的内置麦克风 `0 → +6 → 0 dB` 相对 dBFS 测量。
4. 通过增益验收后，使用对应事务恢复 Realtek 与 Equalizer APO 的写前效果链，再逐项移除产品组件、扩展包和 TEST_ONLY 证书，回读播放和共存基线。生产签名仍等待发行身份及微软签名通道；`.14` 与 Win11 实机继续暂缓。

#### C2-68 `.100` GUI 控制通道恢复、拓扑映射修复与权限受阻的运行取证（2026-12-05）

**代码修复。** GUI 不再尝试创建 APO 所属的 `Global\MeetingAudioNormalizer.SystemGain.v9` 映射，只打开 APO 已创建对象；活动目标音流期间每秒重试。缺失映射、拒绝访问、ABI 版本错误和端点控制租约冲突分别显示状态。切换端点、会话停止、失去控制租约或读写失败时先把增益设回 `0 dB`，释放旧端点控制权。正增益仍要求该端点的 AudioDG 回调计数与测量序号确实产生新值。共享映射 API 现在保留 Win32 错误码，自动化覆盖缺失对象不创建、ABI 不匹配及另一控制者占用。

**接口选择根因及修复。** `.100` 当前拓扑 `IConnector::GetDeviceIdConnectedTo` 返回 `{2}.\\?\hdaudio#...\singlelineouttopo`，而同一 `KSCATEGORY_AUDIO` 接口的 SetupAPI 路径为 `\\?\hdaudio#...\singlelineouttopo`。旧比较要求整个字符串逐字相等，因此拒绝这个唯一匹配。新增的纯字符串匹配只在前缀符合 `{数字}.` 时去除该连接器索引，再执行不区分大小写的完整路径比较；父 PnP 实例仍须一致，最终仍须恰好匹配一个接口。新增回归用例覆盖 `{2}.`、无前缀、非数字前缀和不同路径。只读报告会记录拓扑返回值、接口候选列表、选中项与每项 `FX\<n>` 节点；此候选清单只供诊断，安装目标仍必须通过唯一拓扑匹配。

**诊断工具与当前现场快照。** 新增开发者只读 CLI `meeting_apo_runtime_diagnostic.exe <report.json> [install-directory]`，将运行端点、默认 Console 端点、测试音进程及会话、AudioDG PID/会话/已加载模块路径、指定安装目录的 GUI 设置、APO 设备选择、管理器/包 SHA-256、端点 `FxProperties`、组件/父设备绑定、拓扑接口及所有候选 `FX\<n>`、共享映射遥测和最近事务日志写入一份私有 JSON。报告路径为 `D:\TEMP\MNA-APO-runtime-diagnostic-20261205-023739.json`，SHA-256 `795303DABE04C46DE848F1CF367D14843B837E1D9FE554A7643B3BB664054492`。本次指定的配置目录是 `build-vs-verify\Release`，其中管理器 SHA-256 为 `a8c8d86616fc67c341d68e8584a4d3e3b9796c71a88e19422f0e45beed695650`；这是该候选目录的设置，不表示本次有 GUI 进程正在运行。

现场为 Windows 10 19044。当前默认 Realtek 端点 `{FB469886-06C9-4FAD-9ED0-3C454E8DDA30}`；被测候选目录保存的 GUI 输出仍是旧端点 `{712BCB7A-9299-40E5-A8BC-CD6048F1AC57}`，APO 选择则为当前 `{FB469886-06C9-4FAD-9ED0-3C454E8DDA30}`，报告因此标记 `no_active_test_tone_settings_mismatch`。本次没有 GUI/测试音进程；AudioDG 进程枚举可读但结果为空，因此没有 DLL 模块路径。尚不能确认已运行 GUI 实际采用哪个配置。端点 FxProperties 含产品 APO CLSID；PnP 子组件为 `oem26.inf` / `1.0.2.0`，父驱动为 `oem74.inf` / `6.0.8816.1`。拓扑唯一选中 `singlelineouttopo`，Pin Category `{DFF21CE1-F70F-11D0-B917-00A0C9223196}`；同父设备共枚举到 8 个接口，其中包括采集路径。当前 Medium 权限打开接口参数键仍返回 Win32 5；受保护事务目录 `C:\ProgramData\MeetingAudioNormalizerApoTransactions` 也不可枚举。控制映射对象不存在（Win32 2），现场未运行 AudioDG，故端点注册残留不能证明 APO 已加载。

**ETW 门禁。** `wpr -start Audio -filemode` 返回 `0xC5585011`（无法启用系统性能跟踪策略）；另以 `logman` 启动 `Microsoft-Windows-Audio` 提供程序也返回 Access Denied。按计划在跟踪无法启动时停止本次播放试验，没有播放测试音，也未改效果链、音量、服务或驱动。AudioDG DLL 加载与 APO 初始化本轮记 **INCONCLUSIVE**。这与微软文档所述 AudioDG 承载共享模式 APO 的模型相符，但只有实际模块/事件和回调证据才可判定加载情况（[Windows Audio Architecture](https://learn.microsoft.com/windows-hardware/drivers/audio/windows-audio-architecture)、[Audio measures](https://learn.microsoft.com/en-us/windows-hardware/drivers/dashboard/audio-measures)）。

**软件验证。** Visual Studio 18 2026 x64 Debug、Release 全量构建均成功；两种配置 CTest 各 **22/22** 通过；Release CLI `self-test` 与 APO 安装日志专项测试通过；诊断 CLI 正常生成并解析 JSON；`graphify update .` 与 `git diff --check` 通过。图谱文件仍未暂存，避免把生成图谱作为代码提交的副作用。

**Computer Use 状态。** CUA 重置后可返回本机桌面应用/浏览器清单；本次桌面没有 APO 管理器或 UAC 窗口。普通桌面状态可读，但当前 Medium PowerShell 令牌是 `Administrators` 的 deny-only 成员，不能启用 WPR、枚举管理员保护的事务/接口注册表或查看 AudioDG 模块。Computer Use 的可读性不能视为可自动操作安全桌面。

**下一步按证据推进。** (1) 使用管理员提升的诊断会话运行本 CLI，读取目标 `singlelineouttopo` 的全部 FX 节点与最新真实事务日志；不安装或恢复，先对照日志写前值和当前值。(2) 在同一提升会话启动一次短 Audio ETW（仅在确认可正常停止时），播放低幅测试音，并同时记录 AudioDG 的产品 DLL 路径、APO 初始化/`LockForProcess`、实时回调/测量序号；若仍不可加载，依第一条失败 HRESULT 定位修复。(3) 用当前真实 GUI 配置重新对齐 `.100` 的端点 ID，再复测 GUI 启动早于 APO、映射出现后自动连接和失败归零；在通过前不开始 `0 → +6 → 0 dB` 麦克风采样。(4) 运行时通过后固定系统与会话音量，按三轮内置麦克风相对 dBFS 判据测量；随后按本次确切事务完整恢复接口/端点链、逐包清除产品包与 TEST_ONLY 证书并验证 Equalizer APO 播放。生产签名仍须发行身份/Microsoft 渠道；`.14` 与 Win11 实机保持暂缓。

#### C2-69 `.100` 当前端点对齐、映射缺失与签名阻塞证据（2026-12-05）

**本轮代码与安全恢复改进。** 冲突事务只有在端点身份和当前 FxProperties 与事务日志目标值逐项完全相符时，才允许把事务日志标记为已应用；该路径只更新事务日志，不写设备注册表。任一值不符、仅部分相符或回到写前状态时均保留冲突并拒绝覆盖。新增测试覆盖完整目标匹配、部分不匹配、恢复侧状态及“只改日志、不改设备”。运行时诊断工具也补充了父 PnP 设备、子组件、接口候选、包/管理器哈希、端点及控制映射信息。这些是软件和模拟存储验证；本轮没有执行实机效果链写入或恢复。

**`.100` 受控播放诊断。** 使用当前默认 Realtek `{0.0.0.00000000}.{FB469886-06C9-4FAD-9ED0-3C454E8DDA30}` 播放共享模式 440 Hz、幅度 0.001 测试音。诊断报告 `D:\TEMP\MNA-APO-runtime-etw-20261205.json` 中，GUI 设置端点、默认 Console 端点和测试音会话端点均为该 Realtek，报告标记 `test_target_match`；Realtek `FxProperties` 仍包含产品 APO CLSID。测试期间 AudioDG PID 23000 存在，但模块枚举返回 Access Denied（Win32 5）；`Global\MeetingAudioNormalizer.SystemGain.v9` 映射打开失败（Win32 2）。GUI 因此持续等待音频引擎，保持 APO `0 dB`。另一次 GUI 运行观察到测试会话从 50% 提升至 100%、相对初始音量读数增加约 12 dB，但控制映射仍缺失且 APO 增益保持 `0 dB`；该变化来自会话音量路径，不能记作 APO 增益通过。停止时 GUI 报告恢复原会话音量。声学增益验收尚未开始。

**已排除的包版本差异。** 现装 DLL 与固定候选目录中的 DLL SHA-256 均为 `EFD6A8543B6FCAC6DFB4FEC31D3A3539AA4783A9E7BBBD869E3193F7F670BA82`；安装包 CAT SHA-256 为 `E85B41645B988FD9C706B15661ACFE821DF4C48B8C1D49125A93CE710DC4AEBB`。系统 COM 注册指向该 Driver Store DLL，`ThreadingModel=Both`。DLL 与 CAT 的 Authenticode 状态均为 `Valid`，签名者是本机 `Meeting Audio Normalizer APO Local Test`，不是微软发行/WHCP 签名。故当前没有证据表明系统装载了与候选包不同的 DLL。

**签名是高优先级假设，尚非已证实根因。** APO INF 为 DLL 请求 `PETrust=true`。微软文档说明额外 PETrust 签名只有在 HCK/HLK 包包含对应特性并通过测试后才会签发；音频引擎也把“受保护图中的 APO 签名不合规”列为 `CoCreateInstance` 失败的原因（[INF SignatureAttributes / PETrust](https://learn.microsoft.com/en-us/windows-hardware/drivers/install/inf-signatureattributes-section)、[Implementing Audio Processing Objects](https://learn.microsoft.com/en-us/windows-hardware/drivers/audio/implementing-audio-processing-objects)）。结合本机只有 Local Test 签名、AudioDG 模块访问受限、产品映射未出现，生产 PETrust 签名是最优先验证项；但本轮 ETW 无效，仍不能确认 AudioDG 没有加载 DLL 的直接原因就是 PETrust。

**ETW 取证无效。** 本轮启动的通用 `Audio.Verbose.File` 跟踪实际产生 9,313,452,032 字节（约 8.67 GiB）的 ETL；`tracerpt` 汇总仅处理 1 个事件并报告丢失 873,546 个事件，覆盖时间 323 秒。此跟踪不能支持“产品 DLL 已加载/未加载”或 APO 初始化结论。不得再次盲目启动同一宽泛配置。本轮另尝试以用户态 `logman` 创建仅含产品 provider 的 16 MB 限量会话，但创建阶段返回 Access Denied；没有创建采集器、ETL 或启动测试音。下一轮需在获准的提升诊断会话中改为仅启用产品 TraceLogging GUID `{E591D539-47D8-4C8B-AF72-0E743711A2C4}` 与必要的 `Microsoft-Windows-Audio` 事件类别，限制缓冲区和文件大小，跟踪时间限制在短测试音窗口；丢失事件必须为 0，否则本轮仍记为 INCONCLUSIVE。如果产品 provider 无事件，仍需结合受保护进程可用的映像加载事件或 HLK/签名证据解释。

**Computer Use 的边界。** 本轮 Computer Use 能读取普通桌面窗口，但无法向高完整性 APO 管理器发送点击或按键；探测显示管理器完整性级别高于控制端（RID 12288 对 RID 8192），符合 UIPI 的输入隔离行为。该现象不是普通桌面桥接整体失效，也不能通过重复点击或 PowerShell 模拟输入解决。后续验收界面应提供非提升权限的事务状态/结果读取面；UAC 安全桌面仍由 Windows 管理，不能以 GUI 可见等同于可自动确认。

**软件验证及剩余门槛。** 本轮冲突日志安全对账、设备诊断信息和测试已纳入工作树；Visual Studio BuildTools 18 x64 Debug、Release 构建成功；两种配置 CTest 各 **22/22** 通过；Release CLI `self-test` 和 `git diff --check` 均通过。产品正增益、回调/测量序号、麦克风相对 dBFS、完整卸载恢复均未通过现场验收。下一步按顺序：(1) 完成窄带、限量 ETW 与一次短低幅播放，明确 APO provider 是否初始化；(2) 若没有产品加载/初始化证据，优先取得带 PETrust 属性的正式 WHCP 包或用合规预生产签名安排验证，再做干净安装；(3) 映射建立并且回调递增后，验证会话顶格后的 +6 dB、停止回退与 Equalizer APO 共存；(4) 再做三轮内置麦克风相对 dBFS 测量；(5) 使用确切安装事务恢复 Realtek/Equalizer APO 写前链并逐包验收完整卸载。发行证书/微软签名提交通道和校准条件仍是外部依赖，`.14` 保持暂缓。

#### C2-70 `.100` 父事务续跑被子事务身份门禁拦截（2026-12-05）

**用户提供的两张当前窗口截图。** 用户点击父事务 `{C0F385CB-FEB4-47BD-80D4-278E04FE1A89}` 的“是”后，管理器显示“事务已停止，未自动越过冲突或恢复门禁”，并报告端点效果链事务与父设备 provisioning 事务身份不匹配。第一张窗的文案是从受保护日志继续已预检 APO 操作；结合代码入口，这属于父安装/续跑工作流的确认，不能视为 `--resume-restore` 的成功结果，也没有证据说明已完成端点恢复。

**源码定位。** `ExecuteNextApoInstallWorkflowStep` 在应用端点效果链操作前，要求端点日志与父 PnP 日志的父事务 ID、端点身份、父设备实例、Windows build 和组件 INF/CAT 身份匹配，并要求端点日志处于 `Prepared`、`Applying` 或 `AppliedPendingValidation`。此前代码把任何一个身份不符和非安装阶段都显示成同一句“身份不匹配”。因此截图不能单独确定实际失败字段；`RestorePending`、`Restoring`、`Restored` 或 `Conflict` 阶段也会触发该泛化错误。这个门禁在端点写入前阻止效果链步骤，必须保留。

**本轮代码修复。** 安装续跑现在区分并列出具体身份字段差异；如果身份匹配但日志处于恢复/冲突阶段，则显示实际阶段及“请使用对应恢复事务入口”。新增回归测试覆盖父事务 ID 差异与 `RestorePending` 阶段，并断言设备存储写入次数仍为 0。没有将旧日志强行改绑，也没有再次运行 `.100` 安装或恢复请求。

**事务文件与 ETL 清理状态。** 诊断运行确认 WPR 未录制、没有活动 `logman` ETW 会话。无效 ETL `D:\TEMP\MNA-APO-audio-runtime-20261205.etl` 的实测长度是 9,313,452,032 字节；单文件精确清理请求被本机执行策略拒绝，文件仍在，不能宣称已释放空间。新的窄带 `logman` 创建尝试同样因当前会话 Access Denied 而未产生采集器或新文件。后续需在管理员诊断会话中只读导出父/端点事务 ID、阶段、目标 endpoint GUID、包身份和各操作状态；核实前不得重试父事务或恢复事务。

**提交与验证。** 前一批诊断/安全对账代码和 C2-69 已提交并推送为 `25a9d86`；本次错误细分修复和 C2-70 已提交并推送为 `a4b4811`，GitHub 分支已回读确认。Visual Studio BuildTools 18 x64 Debug 与 Release 全量构建成功；两套 CTest 均 **22/22**，Release CLI `self-test` 通过，差异检查通过。当前产品正增益、AudioDG 控制映射、声学测量与完整卸载均未完成验收；签名与管理员 ETW 仍是后续门槛。

#### C2-71 `.100` 冲突事务安全对账与续跑状态（2026-12-05）

**截图与旧错误定位。** 用户点击父事务 `{C0F385CB-FEB4-47BD-80D4-278E04FE1A89}` 的“是”后，旧版管理器误报端点事务与父 provisioning 事务身份不匹配。提升权限只读报告已证明父事务 `{C0F385CB-...}` 与子事务 `{FDC6B2CF-...}` 的父 ID、端点 GUID `{FB469886-06C9-4FAD-9ED0-3C454E8DDA30}`、Realtek 父设备实例、Windows build 19044 及组件包身份一致；真正阻断条件是子日志处于 `Conflict` 阶段，而工作流此前只放行安装阶段。

**安全修复。** `ExecuteNextApoInstallWorkflowStep` 在身份和写前基线校验仍通过后，允许 `Conflict` 日志到达已有冲突对账执行器。执行器必须重新读取端点、验证组件包，并要求每个效果存储当前值都精确匹配事务最终目标；完全匹配时只把日志写为 `AppliedPendingValidation`，绝不写设备；只要有一项不匹配则维持冲突并拒写。新增回归覆盖完整目标的日志专用对账、部分目标拒绝、设备写入计数为零，以及父事务身份门禁。

**确认方式。** Computer Use 能读到提升权限管理器的确认窗口，但点击“是”和 Y 键均未送达。为使经明确授权的自动化续跑不依赖 UIPI 输入，增加 `--confirm-resume`：默认 `--resume` 仍显示原确认框；只有用户显式提供该标记才跳过这一个框。该标记不跳过管理员提升、GUID 绑定、包签名校验、端点当前状态检查或冲突门禁；`--resume-restore` 不接受此标记。参数解析测试验证仅 `--resume` 可以使用该标记，并拒绝其它动作或未知强制标记。

**本机续跑结果。** 用新版 Release 管理器执行 `--resume {C0F385CB-DEB8-430B-96BD-65AE5A7C733B} --confirm-resume`。管理器窗口显示“安装日志已完成；APO 仍待 AudioDG 加载、回调与实际增益验证”。续跑后新的管理员只读报告确认子日志 `{FDC6B2CF-388D-45F2-A125-D60B23883B32}` 阶段为 `applied_pending_validation`，删除 `,7` 和写入 Composite EFX `,15` 两项均记为 `applied`；当前链仍为 Realtek `{A29EB043-...}` → Equalizer APO `{EC1CC9CE-...}` → 产品 `{5942E524-...}`，默认 Realtek 端点活动。该次操作没有改变 FxProperties；仅持久化了事务对账结果。

**仍阻断完整验收的现场事实。** 同一端点现有四个父事务关联的子安装日志均为 `applied_pending_validation`（C0F、1D1C、094A、A233）。通用安装事务选择器因此报告“同一端点存在多个已完成 APO 安装日志，恢复目标不唯一”。当前报告没有活动 AudioDG 进程，`Global\MeetingAudioNormalizer.SystemGain.v9` 映射不存在；所选 `KSCATEGORY_AUDIO` 接口已由拓扑唯一解析为 `singlelineouttopo`，但打开接口参数时仍拒绝访问。此快照没有活动测试音，所以不能由“无 AudioDG 进程/映射”推断 DLL 已加载失败；也不能宣称增益通过。C2-71 后续必须先只读比较四份日志的目标、写前快照和写后值，确认唯一可恢复的安装基线，再决定具体恢复事务；保持 Equalizer APO 现场，不执行宽泛恢复或卸载。

**构建与自动验证。** Visual Studio BuildTools 18 x64 Debug 与 Release 全量构建均通过；两种配置的 CTest 均 **22/22**；Release CLI `self-test` 通过；`git diff --check` 与 `graphify update .` 通过。构建目录为 `build-vs` 与 `build-vs-verify`。本轮没有启动测试音、没有执行增益测试、麦克风测量、驱动卸载或恢复写入。下一步按序进行：1) 比较同端点四份事务日志，设计并测试安全的明确事务选择规则；2) 只对确切父事务续跑/恢复，保留写前快照与 Equalizer APO 顺序；3) 在活动的低幅共享音流下使用限量 ETW 记录产品 APO 初始化、控制映射和回调；4) 只有映射和回调已持续变化才测会话到顶后的 `+6 dB` 及停止回退；5) 再用内置麦克风测相对 dBFS；6) 最后依据唯一安装事务做完整卸载回放。签名和绝对 SPL 是外部依赖，`.14` 仍暂缓。

#### C2-72 `.100` 活动 Realtek 端点运行诊断与 APO 未加载问题（2026-12-05）

**执行范围与目标一致性。** 本次使用 `build-vs-verify\Release\meeting_normalizer_gui.exe`（SHA-256 `F9C9AFA66AF1EFC0ABA18480491AAD40451F752E8CCBB991F053D1AC691D85DD`），不再使用之前仍驻留托盘的 `build-vs\Release` 旧实例。测试设置备份保存在 `D:\TEMP\MNA-settings-before-alignment-20261205.txt`；测试目录设置的 `output_endpoint_id` 与 `apo_selected_render_endpoint_id` 均为 `{0.0.0.00000000}.{FB469886-06C9-4FAD-9ED0-3C454E8DDA30}`。以 `meeting_tone_source.exe` 播放 440 Hz、幅度 0.01 的低幅共享音流。管理员只读报告 `D:\TEMP\MNA-APO-admin-runtime-20261205-active-gui-test2.json`（生成时间 `2026-12-05T07:46:34Z`）确认：默认控制台端点、测试音端点和所选 Realtek `{FB469886-...}` 一致，测试 PID `26308` 正在该端点播放；报告 `endpointConsistency=test_target_match`。

**现场结果。** GUI 能枚举并跟踪测试会话，音量到顶显示为 100%。启动均衡后状态反复为“等待音频引擎建立 APO 控制通道”，原始错误为 `OpenFileMappingW failed with Win32 error 2`（系统映射不存在）；停止后 GUI 回到“已停止，原始音量已恢复”。因此会话调节链工作，但这轮不能把 GUI 中的期望修正量当作 APO 已输出的增益。管理员报告同时确认 Realtek 当前 `FxProperties` 的 Composite EFX `,15` 为 Realtek OEM `{A29EB043-...}` → Equalizer APO `{EC1CC9CE-...}` → 产品 `{5942E524-...}`。默认端点仍活动，没有对效果链、注册表、驱动包或证书执行写入。

**安装注册核验。** Realtek 子组件 `SWD\DRIVERENUM\{58CA9A72-...}#SYSTEMGAINAPO...` 由 `oem26.inf` 提供，版本 `1.0.2.0`、状态 Started，并与当前 Realtek 父设备匹配。类实例 `HKLM\SYSTEM\CurrentControlSet\Control\Class\{5c4c3332-344d-483c-8739-259e934c9cc8}\0006` 下存在产品 CLSID 的隔离 `Classes\CLSID\...\InProcServer32`，同时存在 `AudioEngine\AudioProcessingObjects\...` 注册。注册指向 Driver Store 中的 `MeetingAudioNormalizerSystemGainAPO.dll`，该文件 SHA-256 `EFD6A8543B6FCAC6DFB4FEC31D3A3539AA4783A9E7BBBD869E3193F7F670BA82` 与本次候选包完全一致；CAT 验签为 `Valid`，签名者是 `CN=Meeting Audio Normalizer APO Local Test`。所以这轮没有发现错误 CLSID、错误 DLL 路径或文件哈希偏差。AudioDG PID `29976` 的模块枚举返回拒绝访问（Win32 5），无法用模块列表独立确认是否加载。

**失败定位边界。** 先前对产品 TraceLogging provider 的限量 ETW 采集没有丢事件，但仅含 ETW 头记录，没有产品 APO activation/initialize 事件；当时端点音流走当前默认 Realtek，不过旧 GUI 配置字段尚未对齐，因此作为线索保留，不当作本轮目标一致的决定性证据。最近 6 小时的 Code Integrity/Application 日志筛查未发现指向本产品 DLL 或 CLSID 的事件；Audio Operational 最近记录只有 MMDevice 状态变化，不能据此排除加载失败。管理器/GUI 当前已有“每秒重试打开映射”的路径，实测报错是映射不存在而非访问拒绝；因此当前主要问题已从 GUI 连接时序转向 AudioDG 为何没有创建 APO 控制通道。

**签名假设与安全边界。** 安装包 INF 声明 APO DLL 需要 `PETrust=true`，但本机候选包只由本地 TEST 证书签名。微软 APO 文档说明，受保护内容场景下不正确签名可能导致 `CoCreateInstance` 失败，也列出未注册或映像变更等其他可能原因；微软进一步说明 PETrust 附加签名须由具备相应测试项的 HCK/HLK 包申请。因此“本地 TEST 证书未满足目标音频图的信任要求”是合理假设，但当前 ETW/模块证据不足以定为根因。不得修改 `DisableProtectedAudioDG` 或降低系统音频保护；也不得为试错移除 Equalizer APO、替换当前链或重放宽泛恢复事务。相关依据：[微软 APO 加载失败与注册说明](https://learn.microsoft.com/en-us/windows-hardware/drivers/audio/implementing-audio-processing-objects)、[PETrust 签名属性](https://learn.microsoft.com/en-us/windows-hardware/drivers/install/inf-signatureattributes-section)。微软文档确认 Windows 10 支持 Composite EFX 的多 APO 列表，单纯“列表包含三个 CLSID”不足以认定冲突：[Audio Processing Object Architecture](https://learn.microsoft.com/en-us/windows-hardware/drivers/audio/audio-processing-object-architecture)、[CompositeFX 多效果属性](https://learn.microsoft.com/en-us/windows-hardware/drivers/audio/pkey-compositefx-streameffectclsid)。

**下一步可执行顺序。** 1) 在不改设备配置的前提下，修正并保留一次可复查的 `Microsoft-Windows-Audio` 与产品 provider 同步 ETW，要求采集器配置/ETL 存在且 `Events Lost=0`；若得到 CoCreate/格式协商/`LockForProcess` HRESULT，按第一个失败点修复。2) 从微软发行渠道取得能满足 `PETrust` 声明的包（发行身份与 HLK/WHCP 提交资格仍待解决），在 `.100` 默认受保护音频策略下验证 DLL 激活、初始化、映射、回调计数和测量序号；此项之前不执行设备链写入。3) 只有满足上述运行门槛后，用同一 Realtek 端点和会话做数字增益及停止回退，再使用内置麦克风测相对 dBFS。4) 最后按明确唯一事务恢复端点链和产品包，保留 Equalizer APO 并验收实际播放。`.14` 暂不测试。

**本轮状态复核。** 低幅测试音已结束，GUI 已停止且报告原始音量恢复；APO 仍安装并在 FxProperties 中引用，实际增益未通过。未做声压测量、驱动包卸载、证书清理或生产签名测试。C2-71 的 Debug/Release 构建、CTest 22/22 和 CLI `self-test` 结果仍适用于其代码改动；本节为现场诊断与文档更新，没有新源码改动。

#### C2-73 用户点击父事务确认后的截图与事务编号核对（2026-12-05）

**截图和日志父子关系。** 用户截图中的父事务是 `{C0F385CB-FEB4-47BD-80D4-278E04FE1A89}`。提升权限报告确认其父 PnP 日志阶段为 `ComponentReady`，对应子日志 `{FDC6B2CF-388D-45F2-A125-D60B23883B32}` 的 `relatedTransactionId` 正是该父 GUID；端点 GUID `{FB469886-06C9-4FAD-9ED0-3C454E8DDA30}`、Realtek 父设备实例、组件实例、INF 名称及版本 `1.0.2.0` 匹配。C2-71 将子日志 FDC 记在父 `{C0F385CB-DEB8-430B-96BD-65AE5A7C733B}` 下，与当前持久化父子关系冲突。缺少旧回执，无法确定是当时命令 GUID 还是报告关联抄录错误；保留这项历史记录不一致，不推定其原因。

**版本与根因边界。** 当前源码在身份不匹配时会列出具体字段名；身份匹配但阶段不允许安装续跑时会报告实际日志阶段。截图中的泛化文案与当前源码路径不一致，提示需要核验该次操作实际启动的管理器路径与 SHA-256，但截图本身不足以证明运行了哪个二进制。本轮本地 Release 诊断所用管理器 SHA-256 为 `F21490EDA8F7588C2BFBC8D90105DD955D5BA3995FA20FC0DC5431292DFAB245`，仅作为比对基准，不代表截图窗口实际运行的文件。不能据此把另一 GUID 的子日志改绑或执行恢复写入。

**普通权限只读报告。** `build-vs-verify\Release\meeting_apo_runtime_diagnostic.exe` 导出的 `D:\TEMP\MNA-APO-runtime-final-20261205.json`（`2026-12-05T08:04:45Z`）确认 Realtek 是默认端点、没有活动测试音，映射以 Win32 error 2 不存在；普通权限枚举受保护事务目录返回 Win32 5。随后使用提升权限生成 `D:\TEMP\MNA-APO-runtime-admin-final-20261205.json`（`2026-12-05T08:19:00Z`），成功读取父/子日志和四份同端点已完成日志。

**精确父事务续跑与回执。** 使用 Release 管理器 SHA-256 `F21490EDA8F7588C2BFBC8D90105DD955D5BA3995FA20FC0DC5431292DFAB245`，对截图中的精确 GUID 执行 `--resume {C0F385CB-FEB4-47BD-80D4-278E04FE1A89} --confirm-resume`。通过受保护结果回执取得退出码 `6`，原文为“安装日志已完成；APO 仍待 AudioDG 加载、回调与实际增益验证。”当前管理器没有复现身份不匹配。

**续跑后只读复核。** `D:\TEMP\MNA-APO-runtime-admin-after-resume-20261205.json`（`2026-12-05T08:24:23Z`）与操作前快照比较：Composite EFX `,15` 类型及 236 字节内容完全相同；产品 `,7` 仍不存在；子日志 revision 仍为 3、阶段仍为 `AppliedPendingValidation`；父日志仍为 `ComponentReady`。确认此次续跑没有改写端点效果链或事务日志。四个同端点子日志均为 `AppliedPendingValidation`，因此按端点自动选择恢复目标仍不唯一；精确父 GUID 续跑能定位其中一个事务。

**下一步。** 继续 C2-72 的运行时诊断，取得 AudioDG 加载/产品 APO 初始化 HRESULT；必要时推进满足 PETrust 的签名包。只有映射、回调和测量序号增长后，才验收实际 `+6 dB`、内置麦克风相对 dBFS、Equalizer APO 共存，再按明确唯一事务做完整卸载。当前未对设备、FxProperties、驱动包或证书执行写入，`.14` 仍暂缓。

#### C2-74 `.100` APO 动态 UCRT 候选与 PETrust 签名门槛（2026-12-05）

**本轮修复。** Windows 10 APO DLL 及其私有增益支持代码现在使用动态 UCRT（Release `/MD`、Debug `/MDd`）。为避免改动桌面程序运行库，将 APO 支持代码放入独立静态目标 `meeting_audio_system_gain_apo_runtime`；GUI、CLI 和安装管理器仍沿用项目原有静态运行库。APO 仍关闭内嵌 manifest。这个调整针对微软 Windows 10 APO 开发指引中的运行库要求，但尚未由目标 AudioDG 的成功加载证明为本机未加载根因。[微软 APO 实现指引](https://learn.microsoft.com/en-us/windows-hardware/drivers/audio/implementing-audio-processing-objects)

包版本升至 `1.0.2.1`，同步更新 Win10/Win11 INF、包生成器、源 INF 校验器和 manifest 校验器。首次生成被 `verify_apo_component_package.ps1` 中遗漏的旧版本断言拦截；同步该断言后重建成功，没有产生设备操作。候选目录为 `D:\TEMP\MNA-APO-candidate-1.0.2.1-20261205`。Win10/Win11 两个包的 InfVerif 均报告 INF valid；Inf2Cat signability 均为 Errors None、Warnings None；两个 manifest 完整性校验通过。Win10 APO DLL SHA-256 为 `E7DAEE0353EC62270314E31CA77CF75C517FF6E9494DE64A9137A39AE7F41EC7`。这两套仍是 **UnsignedCandidate**；静态 Win11 包结果不代表 Win11 实机兼容或运行通过。

**自动化验证。** Visual Studio 18 2026 x64 Debug、Release 全量构建成功；Debug 与 Release CTest 各 **22/22**；Release CLI `self-test` 通过；Win10/Win11 包 manifest 校验及 `git diff --check` 通过。APO DLL 链接现依赖动态 UCRT，但 DLL/管理器当前构建本身未签名，候选包也未安装。

**签名门槛核实。** 本机旧 `CN=Meeting Audio Normalizer APO Local Test` 证书只在 Root/TrustedPublisher 中留下公开证书副本，`CurrentUser\My` 和 `LocalMachine\My` 没有对应私钥。新 Release 管理器与 APO DLL 的 Authenticode 状态都是 `NotSigned`，所以管理器的同签名者预检会拒绝该候选。更关键的是 Win10 INF 请求 `SignatureAttributes.PETrust` / `PETrust=true`；微软说明此附加属性只有包含对应 HCK/HLK 特性且通过测试后才会签发。新建自签证书只能供本机 TEST_ONLY 文件身份检查，不能满足受保护 AudioDG 所需的 PETrust；因此本轮没有生成自签证书、修改信任存储、安装或重应用设备包，也没有降低受保护音频策略。[微软 PETrust INF 属性](https://learn.microsoft.com/en-us/windows-hardware/drivers/install/inf-signatureattributes-section)

**当前设备验收状态。** 本轮仅构建软件与静态包，没有访问或写入 `.100` 的端点效果链、驱动包、证书或 AudioDG 配置；不把上一节日志续跑回执当作 APO 激活。C2-73 的现场快照仍表明产品 CLSID 位于 Realtek Composite EFX，但 AudioDG 控制映射、产品初始化/回调及实际增益未证实。Equalizer APO 共存、`+6 dB` 数字增益、内置麦克风相对 dBFS、完整卸载恢复与生产签名均未验收。

**下一步执行顺序。** 1) 取得可提交 WHCP/HLK 包的 Partner Center 发行身份与 EV 证书，并准备包含 PETrust 所需测试项的签名流程；仅有本机自签或一般 Authenticode CAT 不够。2) 使用该流程返回的正式 PETrust 包，按包清单、INF/CAT/DLL 哈希、签名身份与目标 Windows build 做只读验证；同时确保管理器与 DLL 的应用签名策略满足其同签名者预检。3) 由提升权限会话对 `.100` 当前明确唯一目标和事务基线做只读核对后，才安装/重应用一次 Win10 包；不得重放身份不明或多事务自动选择。4) 在默认受保护音频策略下取得产品 DLL 加载、APO 初始化/`LockForProcess`、共享映射及回调递增证据，再测会话到顶后的数字增益、停止回退、Equalizer APO 共存和三轮内置麦克风相对 dBFS。5) 依据唯一安装事务恢复接口/端点写前状态、清理产品包与测试证书并做实际播放验收。此后才能评估 `.14`；本轮未测试 `.14` 或 Win11 实机。
