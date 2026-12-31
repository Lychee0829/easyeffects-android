# EasyEffects Android 移植 — 进度与交接文档

最后更新：2026-12-31 傍晚（界面配色修复 + 响度自动补偿与安全限幅，真机验证）

## 目标

将 https://github.com/Lychee0829/easyeffects-android （上游 EasyEffects 8.3.3 的 fork）以
**原生系统级方案** 移植到 LG G8（LM-G820N，Android 12，已 root，SELinux permissive/关闭）。
要求 README 中列出的全部 32 个功能/效果器都可用。用户要求所有项目操作使用 GitHub CLI 完成。

## 当前状态：已在 LG G8 真机部署并验证

### 2026-12-31 傍晚 界面配色与响度补偿（已在 LG G8 真机验证）
- 界面配色：原先 `colorPrimary` 指向深绿色，深色模式下多处文字（章节标题、按钮文字等）不可读。改为完整的 Material 3 浅色/深色两套颜色角色（新增 `values/colors.xml` 与 `values-night/colors.xml`，`themes.xml` 全面引用 `md_*` 角色、状态栏/导航栏跟随系统深浅），并新增 `values/bools.xml` 控制浅色状态栏。Light/Dark 主界面、均衡器参数页截图确认可读（`.tools/tmp/ui_theme_light.png`、`ui_theme_dark3.png`、`ui_theme_effect_dark.png`）。
- 响度补偿（用户反馈“连接耳机后同样的增益明显较正常响度更低”）：HAL master 端的 `applyMasterStage()`（`android/fx/src/ee_hal.cpp`）汇总所有已启用效果器的静态增益（params 的 `inputGain`/`outputGain` + 槽位 `inputGainDb()/outputGainDb()`），仅对衰减做反相补偿，`clamp(-sumDb, 0, +24 dB)`，30 ms 平滑；同时 master 输出常驻前视 2 ms 的联动单调队列安全限幅（峰值上限 0.97、attack 0.5 ms、release 50 ms）。不改状态文件格式、不加 UI 开关；全关闭时补偿为 0 dB。
- 影响与说明：各效果器的“输入/输出增益”滑块现在实质是余量/削波点调节，整体响度改由系统媒体音量控制（已在 README 说明）。
- 验证：`android/fx/tests/hal_test.cpp` 新增两用例（均衡器 inputGain -12 dB 低电平正弦 → ratio 1.0000；+12 dB 提升 → 限幅峰值 ratio 3.8800），`ee_hal_test` 全部通过；`./android/build.sh` rc=0、`./android/deploy.sh --magisk --skip-build` rc=0。真机新 HAL（pid 12164）：
  - 状态仅 gate+limiter（limiter inputGain -2 dB）：测试音 `processed rms in=0.034095 out=0.033878`，随后音乐播放多个 2 s 窗口 in/out ≈ 0.059086/0.058721、0.035736/0.035767、0.033221/0.033265、0.038353/0.038363（修复前同状态约 0.8×）。
  - 启用 gate+equalizer（inputGain -14.06）+limiter（inputGain -2）后测试音：`processed rms in≈0.0170 out≈0.0257–0.0263`（EQ 曲线在 440/660 Hz 有约 +3.5 dB 提升，补偿后未衰减且无削波）。
  - 主题在 `cmd uimode night yes/no` 下分别截图确认，测试后已恢复系统夜间模式。
- 未覆盖：不同蓝牙/有线耳机的系统绝对音量标定差异；若补偿后仍偏小，可用系统媒体音量微调（应用不按设备区分增益）。

### 2026-12-31 下午 播放杂音修复（已在 LG G8 真机 PCM 对比验证）
- 定位并修复的确定性 DSP 缺陷（commit `3fa0bf7a4`）：
  - `equalizer`：未开启声道分离时左右声道共用滤波状态（串扰/声场异常）→ 每声道独立滤波器状态（`android/native/src/effects/equalizer.cpp`）。
  - `multiband_compressor/gate`：第二声道处理结果覆盖第一声道；`compressorMode` 0/1/2 未区分（向上模式未生效）；门开关 attack/release 反置 → 修复（`android/native/src/effects/multiband.cpp`）。
  - `crystalizer`：每次 process 末尾把不足 64 样本的块零填充并错位发射，块大小变化时产生故障音 → 改为固定 64 样本块 FIFO（固定 63 样本延迟），自适应强度按声道独立（`android/native/src/effects/misc.cpp`）。
  - `dynamics`：压缩器改用 LSP 双膝曲线（`CompressorCurve`）、`SidechainDetector`（Peak/RMS/LPF/SMA + reactivity 窗口）、`DynamicsEnvelope`（attack/release/hold/releaseThreshold）；向上压缩最大提升按 T/B/ratio 计算（truemusic 预设约 +40 dB）；消除启动增益尖峰（`android/native/src/effects/dynamics.cpp/.h`）。
  - 新增主机回归测试：声道隔离、block-size 不变性、向上压缩启动峰值、limiter 峰值（`android/native/tests/test_engine.cpp`）；host ctest 3/3 通过。
- 真机验证（2026-12-31 17:4x，媒体音量 8）：
  - HAL 内置 PCM 捕获（`/data/local/tmp/easyeffects/pcm_dump_on` 存在时把 master 输入/输出写入同目录 `pcm_in.f32`/`pcm_out.f32`，上限 15 s，文件需预建 0666）；与宿主 `render_raw4` 960 帧块渲染对比：
    - 6 效果链（gate/compressor/multiband_compressor/crystalizer/equalizer/limiter）：设备输出 vs 宿主 corr 0.99997，diff rms 4.1e-4；无削波、无 NaN、无爆点（二阶差分 >300×MAD 为 0）。
    - 3 效果链（gate/compressor/multiband_compressor）：corr 0.99988；仅前 100 ms（960 帧激活 ramp）有差异，之后逐样本一致（diff ~1e-5）。
  - 连续 22 s 播放期间 `AudioOut_15` FIFO underruns 计数不变（n=4）；audio service 整机 top 约 66%（6 效果）/28%（全关闭）。早期 10 s 内新增 1 次 underrun 发生在 audioserver/audio-hal 重启后的效果链重建瞬间。
  - HAL host 测试：修正 master 禁用用例（同时禁用 compressor，避免部分状态更新保留旧启用状态）；`./android/build.sh` 成功。
- 未覆盖：分钟级长时间播放、自动重启后 Magisk 恢复、各效果主观听感；如仍有杂音请给出具体效果组合/片段。

### 2026-12-31 播放爆音/卡顿修复（已在 LG G8 真机复验）
- Android 侧 HAL/引擎此前按 CMake 默认无优化编译（`-O0`），已为 `android/native` 与 `android/fx` 默认设 `CMAKE_BUILD_TYPE=Release`（`-O3 -DNDEBUG`）；NDK 编译确认 flags 含 `-O3`。
- 修复向上压缩器在效果实例创建/静音启动时的巨大增益尖峰：`upwardCompressorGainDb` 钳位到 [0, 30] dB（`android/native/src/effects/dynamics.h`）。
- 重写 `limiter` 为带前瞻延迟与单调队列窗口最小增益的砖墙限幅，保证输出峰值不超过阈值（`android/native/src/effects/limiter.cpp`）。
- 修正 `gate` 的 attack/release 语义（开门用 attack、关门用 release，`android/native/src/effects/dynamics.cpp`）。
- 新增主机回归测试 `testDynamicsAndLimiterRegression`（向上压缩启动峰值 < 1、limiter 峰值 ≤ 阈值）；`ee_tests` 全部通过；`./android/build.sh` 全量构建成功。
- 主机 Release 基准（6 效果链）：4 s 音频处理约 250 ms（≈6.25% 单核），修复前 `-O0` 2 s 约 357 ms（≈17.8%）；solo 主要开销 crystalizer/multiband_compressor。
- 真机复验（truemusic 6 效果链，媒体音量 8）：
  - `./android/deploy.sh --magisk --skip-build` 部署成功；连续 4 次测试音（每次新 session）日志均为 `created effect master` + `processed rms in=0.011877 out=0.007522`，无启动爆音/削波。
  - linmusic 连续播放 20 s：HAL 进程 CPU 约 6.4%（636 ticks/10 s），输出 RMS 0.018–0.023（修复前出现 2.1 尖峰）；`dumpsys media.audio_flinger` 的 AudioOut_15 FIFO underruns 计数不变、Thread throttle 保持 37 ms。
  - 3 次暂停/继续循环仅新增 1 次 underrun（n=2→3，重起效果链瞬间）；连续播放期间无新增 underrun。
  - 32 位设备基准 bench_arm32：4 s 音频处理 541 ms（≈13.5% 单核，512 帧块平均 1443 µs）。

### 仓库与分支
- 工作目录：`/home/lychee0829/Documents/easyeffects-android`
- 分支：`feature/android-system-port`（基于 upstream master `8b70798c8`）
- `.tools/`（约 3.7 GB 工具链，含 SDK/NDK/JDK/keys/tmp 日志）在 `.git/info/exclude`，不提交
- 所有 Android 移植代码位于 `android/` 目录，不影响上游 C++/Qt 代码

### 原生 C++20 DSP 引擎（`android/native/`）— 32 个效果器全部实现
- 仅 C++20 标准库 + 内嵌 nlohmann/json（`third_party/nlohmann`）
- `include/ee/effect.h`：`Effect` 接口、`ParamDesc`（Float/Bool/Int/Enum）、文本参数、meter 读数
- `include/ee/effect_base.h`：线程安全参数存储；`include/ee/engine.h`、`src/engine.cpp`：32 槽、顺序处理、
  每槽输入/输出增益、bypass、状态 JSON 导入导出、metadata JSON
- `src/registry.cpp`：32 效果注册表（README 顺序）；`tools/ee_meta.cpp`：生成 App metadata
- 效果源文件：`equalizer/filter/dynamics/limiter/maximizer/level_meter/tone/delay/reverb/spatial/pitch/cleanup/multiband/misc.cpp`
- 参数默认值/范围来自上游 `src/contents/kcfg/easyeffects_db_*.kcfg`
- 主机测试 `android/build-host/ee_tests`：`All tests passed.`；arm64 真机运行 `ee_tests` 同样 `All tests passed.`

### Android AudioEffect HAL（`android/fx/`）— 真机加载并运行
- `src/ee_hal.cpp`：legacy AudioEffect HAL（`AELI` / `get_audio_effect_library()`）
- 描述符 flags：`TYPE_INSERT | INSERT_LAST`；UUIDv5 namespace `6f2b3e1a-9c4d-5e7f-8a0b-1c2d3e4f5a6b`
- 1 个 master 实例（按 state.json 执行全部 32 槽）+ 32 个单效果实例（按 targetId 只处理自身）
- 支持 float/int16、WRITE/ACCUMULATE、`SET_CONFIG`（含 float 在 44100/48000 Hz）；`SET_PARAM/GET_PARAM` 最小实现
- 后台线程每 100 ms 轮询 `/data/local/tmp/easyeffects/state.json`（`EE_STATE_FILE` 可覆盖），变化即重载到全部实例
- 每 500 ms 把 master 的 6 个 meter 写入同目录 `meters.json`（HAL 以 audioserver 运行，文件由 deploy 预建为 0666）
- 日志 tag：`EasyEffectsHAL`（`created effect ...`、`apply state ... enabled_slots=N`、`processed rms in=.. out=.. frames=192000`）
- 主机仿真测试 `android/build-fx-host/ee_hal_test`：`All HAL tests passed.`
- **关键设备事实**：LG G8 的音频 HAL `android.hardware.audio.service` 是 32 位进程，加载
  `/vendor/lib/soundfx`（`/lib` 映射），因此必须部署 **armeabi-v7a** 版 `libeasyeffects_hal.so`
  （`android/build-android32/`），路径用 `libeasyeffects_hal.so`（audio HAL 的 vendor 命名空间禁止 dlopen `/data/local/tmp`）。
  部署方式：在 `/data/local/tmp/easyeffects/soundfx` 放置厂商原 19 个 .so + 我们的库（共 20 个），
  先 `umount -l` 再 `mount -o bind` 覆盖 `/vendor/lib/soundfx`；XML 同样 bind mount 覆盖 `/vendor/etc/audio_effects.xml`。
  注意：不要把 `rm -rf` 作用在已 bind mount 的目录上，否则会删掉源目录内容；必须先 `umount -l`。

### Android 控制 App（`android/app/`）— 2026-12-31 重构
- Java，包名 `com.lychee0829.easyeffects`，minSdk 31 / targetSdk 34；Gradle 8.7 + AGP 8.5.2 + AndroidX AppCompat/RecyclerView/Activity + Material 3；APK ~10.2 MB，离线构建（依赖缓存于 `.tools/gradle-home`，Gradle 8.7 于 `.tools/gradle/gradle-8.7`）
- 界面：MainActivity 主列表（效果卡片：开关、↑/↓ 排序、点击进入全屏 EffectActivity）；EffectActivity 全屏参数页（MaterialToolbar + 分组 RecyclerView：group sections + float 滑块/输入框、int、bool、enum 下拉、text 输入、电平表）；PresetsActivity 预设页（导入上游预设、粘贴、保存、列表加载/删除）；LanguageDialog 语言切换（跟随系统/English/简体中文，SharedPreferences 记忆）
- 全部文案/效果名/描述/538 个参数标签/171 个枚举标签中英双语（assets/i18n_zh.json，915 键，Tr.t 查表，未知键回退英文），覆盖所有参数选项
- 全部 32 效果参数与上游 kcfg 对齐（含 sidechain 路由参数、均衡器 Width/ViewLeftChannel、maximizer/filter 输入输出增益等），metadata.json 由 native `ee_meta` 重新生成
- 上游预设导入（PresetImporter）：解析 `output` 段，kebab→camel、嵌套 band/sidechain 映射、枚举标签→索引、同名多实例保留第一个并警告；StateRepository.applyUpstreamPreset 立即应用并把原始 JSON 存入预设目录（文件导入与粘贴均保留）；`input` 段忽略
- 均衡器 APO/GraphicEQ 导入（ApoImporter）：上游全量滤波器类型、Channel、Include（文件存 `/data/local/tmp/easyeffects/apo/`）、粘贴与文件选择
- 卷积混响导入：WAV/IRS（仅 WAV 容器）+ SOFA（libmysofa v1.3.2），保存到 `/data/local/tmp/easyeffects/ir/` 并写入 kernelName；真立体声/目标方位仰角半径/方向性测量
- RNNoise：真正接入 RNNoise 引擎（内置模型），支持导入 `.rnnn`（保存到 `/data/local/tmp/easyeffects/models/` 并写入 modelName）
- state.json 写入：StateRepository 用 su 原子替换（.tmp + chmod 644 + mv），350 ms 去抖；meters.json 每 500 ms 轮询
- 测试：`android/app/tests/PresetImporterTest.java`（206 断言）+ JVM 导入测试（真实 truemusic.json）；host ctest 3/3（ee_tests、ee_rnnoise_tests、test_convolver）；Android 32 位 HAL 重新编译通过

### 构建、部署与验证脚本
- `android/build.sh`：host 引擎 CTest → HAL host 测试 → metadata → arm64 HAL → armeabi-v7a HAL → Gradle APK（离线；`GRADLE_ONLINE=1` 刷新依赖缓存；debug 密钥 `.tools/keys/debug.keystore`；当前 `build complete.`）
- `android/tools/merge_audio_effects.py`：合并 EasyEffects library / master+32 effect / postprocess 五流 apply
- `android/deploy.sh`：检测 HAL 位数 → 推库/XML/state/meters → soundfx overlay 构建与 bind mount →
  XML bind mount（先 `umount -l`）→ 重启 `vendor.audio-hal` 与 `audioserver` → 安装 APK → `--magisk` 写入
  `/data/adb/modules/easyeffects`（post-fs-data.sh 负责开机早期挂载并 setenforce 0，service.sh 兜底）
  - 支持 `--skip-build`；部署日志在 `android/build-deploy/`
- `android/tools/verify_all.py`：真机逐效果冒烟验证脚本（媒体音量 1、逐个启用非中性参数、播放 3 秒测试音、
  解析 HAL 日志 `created effect` / `processed rms in=.. out=..`，结果写入 `.tools/tmp/verify_all.log` 与
  `verify_all_results.json`）
- `android/README.md`：构建/部署/使用/故障排查说明（已按真机实际行为更新）
- 工具链 `.tools/`：JDK17 `.tools/jdk17`、Android SDK `.tools/android-sdk`（platform android-34、build-tools 34.0.0、
  NDK 27.2.12479018、CMake 3.22.1、platform-tools/adb 37.0.3）。本机登录 HOME 只读，adb/build/deploy 都通过
  `HOME=$PWD/.tools/home` 工作（脚本已内置）。
- `gh` 已登录 Lychee0829（repo/workflow）；所有 GitHub 操作（clone、commit、push）均使用 gh 完成。

## 2026-12-31 增量（上游导入/UI/语言）

- 真机临时以 `showWhenLocked` 构建在锁屏上验证 UI（锁屏有密码不能解开）：主界面、全屏均衡器参数页、语言切换（中/英，修复 LanguageDialog 值顺序 bug）、预设页粘贴导入上游 `truemusic.json`（状态立即应用 + 原始 JSON 保存到 `presets/pasted-*.json` + 列表 Load 显示 Preset loaded）。SAF 文件选择器在锁屏下会被 keyguard 挡住，未能真机点选；文件导入路径与粘贴路径共用解析函数
- 导入上游 truemusic.json 后，state 经 HAL 真机播放测试音验证：`processed rms in=0.000437 out=0.009103`（导入的 gate/compressor/crystalizer/equalizer/limiter 链生效）
- 最终构建已还原临时 `showWhenLocked` 清单并移除测试 hook，重新全量 build 并部署；再次运行 verify_all.py 复验：**32/32 created+processed**（日志 `.tools/tmp/verify_final.log`，全部输出相对输入变化，如 noise_reduction 0.007、equalizer 53.2、limiter 2358、convolver 0.627）
- 夜间音量约束：仍保持媒体音量 1/15

## 2026-12-31 后续增量（响度补偿、界面主题与 DSP 对齐）

- 界面可读性：Material3 明/暗两套完整调色板（`values/colors.xml` 与 `values-night/colors.xml`、`bools.xml`），状态栏/导航栏与背景一致；真机截图确认暗色（`ui_theme_dark3.png`）与亮色（`ui_theme_light.png`）下按钮、标签、状态栏文字均清晰可读；系统夜间模式已还原为开启。
- 响度补偿（e89c149a8 引入，7ea136170 修正）：HAL 的 master 输出端汇总**已启用且未旁通**效果器的静态增益（效果参数 `inputGain`/`outputGain` 与槽位增益），衰减时补偿（上限 +24 dB，30 ms 平滑，仅衰减补偿），并带 2 ms 前视安全限幅（上限 0.97）。此前把 bypass=true 的效果器也计入补偿，但旁通时其内部输入增益并未生效，导致输出被额外放大；现在旁通与未启用效果都不参与补偿。真机验证：6 效果链（含均衡器 `inputGain=-14.06`）日志 `loudness compensation 16.06 dB`；蓝牙连接下 gate+equalizer+limiter 测试音 in/out RMS ≈1.13（补偿生效），全部关闭时 ratio=1.000。预设的 EQ 预放大衰减由补偿抵消，蓝牙耳机与关闭效果时响度基本一致。
- 播放杂音修复（3fa0bf7a4、550c978ef、7563ff8e0）：均衡器每声道独立滤波状态（修复关闭“分离声道”时的立体声串扰/异常）；多段压缩器右声道覆盖与处理器初始化修复；crystalizer 改为按 64 样本整块处理并保留末尾队列（修复块边界台阶）；-O3 Release 构建；upward 启动增益钳制；前瞻限幅器重写（单调队列滑窗最大值）；HAL 可选 PCM 抓取（`/data/local/tmp/easyeffects/pcm_dump_on` → `pcm_in.f32`/`pcm_out.f32`）。
- DSP 对齐上游/LSP（7ea136170 及后续 multiband 重写）：
  - compressor/expander/gate 移植 LSP 包络（peak/hold、release-threshold、tau 公式）、Downward/Upward/Boosting 两膝 hermite 曲线、sidechain 检测（Peak/RMS/Low-pass/SMA、reactivity 时间窗、HPF/LPF、输入/联锁预混）、gate 滞回/攻击释放方向、lookahead、dry/wet/makeup、in/out gain 包裹顺序；与独立 LSP 参考管线误差 ≤3.2e-5，块长 64..1920 位一致，process 无分配。
  - crystalizer 按上游 EasyEffects 13 段 FIR（Blackman 窗 sinc、互补 LP 折叠、FFT 分区卷积）+ 2x 半带重采样 + 0.4 s/3.0 s 自适应统计 + fixedQuantum；延迟 1824（os off）/1864（os on）样本，块长不变，吞吐 os off 18.1×、os on 8.5× 实时（主机），全 bypass 为延迟恒等。
  - multiband_compressor/multiband_gate 重写为 LSP Crossover（6/12/18 dB 用 BT RLC，24/48/72 dB 用 LRX；band 路径 LPF+APF 链与 HPF 链；dry allpass 相位补偿）、Modern 动态 shelf/ladder 滤波、Linear Phase 以 Classic LRX 近似（无 FFT 分频）、envelope boost、每段曲线与滞回、侧链源与联锁、solo/mute；幅度响应复验 3 模式 × 6 斜率偏差 ≤0.002 dB，块长不变，192 kHz 极端参数无 NaN。
- 主机与真机回归：`./android/build.sh` 全量构建成功；`ctest` 3/3 通过；部署后 `python3 android/tools/verify_all.py` 复跑 **32/32 created+processed**（`.tools/tmp/verify_all4.log`；一次 31/32 的 filter 失败为等待窗口抖动，单独重测正常）。当前设备状态为全部效果关闭、媒体音量 1/15。
- 已知差距：multiband Linear Phase 无 FFT 分频延迟；Modern 为静态滤波+逐样本增益近似；crystalizer 重采样非 libsamplerate 逐位一致；外部 sidechain 输入与 Link 共享总线在 Android 上按内部 sidechain 处理；`speech_processor`、`deep_noise_remover`、`echo_canceller`、`pitch_shift`、`autotune`、`harmonizer` 仍为近似实现。

## 真机验证结果（2026-12-30）

- 设备：`<DEVICE_SERIAL>`（LG LM-G820N，Android 12），ADB 已授权，Magisk su 可用（已授予 ADB shell root）
- 部署状态：`/vendor/etc/audio_effects.xml` 已 bind mount 为合并后的 XML（10230 字节，33 个 EasyEffects effect：
  master + 32）；`/vendor/lib/soundfx` 已 bind mount 为含 `libeasyeffects_hal.so` 的 overlay（20 个 .so）；
  `dumpsys media.audio_flinger` 的 Libraries loaded 中显示 `easyeffects path: /vendor/lib/soundfx/libeasyeffects_hal.so`；
  日志 `created effect master`、`apply state target=master ... enabled_slots=N`、`processed rms in=... out=...` 正常
- 设置变化实时生效：App 内开关与参数写入 state.json 后 HAL 100 ms 内重载（测试时 `enabled_slots` 从 0→1 等）
- 音量 1（1/15）安静测试下逐效果验证：**32/32 全部 created=True processed=True 且输出相对输入发生变化**，
  无失败项（明细见 `.tools/tmp/verify_all.log`；例如 equalizer ratio≈1.68、bass_enhancer≈7.44、limiter≈250、
  multiband_gate≈0.037、convolver≈0.63、pitch_shift≈0.86、level_meter 输出≈输入 0.995）
- `level_meter`：启用后播放测试音，`meters.json` 由 HAL 持续更新（读到 Peak L/R ≈ -64.17 dB、RMS L/R ≈ -67.18 dB、
  Momentary ≈ -96.1 LUFS、Integrated 0.0），App 参数页轮询读取显示
- 夜间音量限制：用户要求夜晚不要开大音量，验证全程媒体音量固定在 1/15；App 已移除自动调最大音量逻辑

## 已知限制 / 后续可改进
- 目标为 Android 12 及以下（HIDL legacy AudioEffect HAL）；Android 13+ 的 AIDL AudioEffect HAL 需另行适配
- 效果算法为 clean-room 实现，部分为简化近似（noise_reduction/deep_noise_remover/speech_processor/echo_canceller
  为简化实现；pitch/autotune/harmonizer 为 WSOLA/相位声码近似），不保证与桌面版逐样本一致；参数名/默认值/范围取自 kcfg
- 需要 SELinux permissive/关闭与 su 权限；`deploy.sh` 与 Magisk 模块都会 `setenforce 0`
- 上游预设仅支持 `output` 段，未知/非 32 效果器内容忽略并警告；同名多实例保留第一个
- `sidechainInputDevice` 等外部设备参数仅保存，Android 上无外接 sidechain
- convolver 的 IR 通过文本参数 `kernelName` 指定绝对路径（App 导入时保存到 `/data/local/tmp/easyeffects/ir/`，HAL 进程需可读）
- APO `Include:` 文件必须放在 `/data/local/tmp/easyeffects/apo/`
- App `播放测试音` 固定 3 秒 440/660 Hz，音量跟随系统媒体音量
- 重启后由 Magisk 模块自动恢复 bind mount；若模块未生效需重新执行 `./android/deploy.sh --magisk --skip-build`
- 测试音日志里的 `processed rms` 依赖 `frames=192000` 的累计帧数，平静环境/无播放时不会打印

## 关键命令速查
```bash
cd /home/lychee0829/Documents/easyeffects-android
./android/build.sh                                  # 全量构建（测试 + 两种 ABI HAL + APK）
./android/deploy.sh --magisk --skip-build           # 部署到已连接设备
python3 android/tools/verify_all.py                 # 逐效果冒烟验证（音量 1）
HOME=$PWD/.tools/home .tools/platform-tools/adb devices
HOME=$PWD/.tools/home .tools/platform-tools/adb logcat -d -s EasyEffectsHAL
HOME=$PWD/.tools/home .tools/platform-tools/adb shell cat /data/local/tmp/easyeffects/meters.json
git status && git branch --show-current
```
