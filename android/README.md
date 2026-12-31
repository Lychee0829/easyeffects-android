# EasyEffects for Android（原生系统级移植）

把 [EasyEffects](https://github.com/wwmm/easyeffects) 的 32 个音频效果器以**原生系统级**方式移植到已 root 的 Android 设备（目标设备：LG G8 / LM-G820N，Android 12，SELinux 关闭/permissive）。

方案不依赖 Qt/KF6/LV2：把上游效果器的参数语义与 DSP 用可移植的 C++20 重写为独立引擎，再通过 Android 的 AudioEffect HAL 接入系统音频输出链，由一个普通 APK 控制。

```
应用输出/系统混音
  └─ AudioPolicy/AudioFlinger（系统音频服务）
       └─ libeasyeffects_hal.so  （legacy AudioEffect HAL，进程内运行 ee 引擎）
            └─ 32 个效果器槽位（顺序、开关、旁路、每槽输入/输出增益）
                 ▲                         │
                 │ 每 100 ms 检查 state.json │ 每 ~500 ms 写 meters.json
        /data/local/tmp/easyeffects/state.json  /data/local/tmp/easyeffects/meters.json
                 ▲                         ▼
          EasyEffects App（su 写入）   EasyEffects App（电平表实时读数）
```

## 功能

- 上游 README 列出的全部 32 个效果器（见下表），每个都有完整参数界面与实时 DSP
- 参数与上游 `kcfg` 全量对齐：538 个参数标签、全部枚举项、文本参数（如 sidechain 输入设备、卷积内核、RNNoise 模型路径）；均衡器支持每频段 Width/Type/Mode/Slope/Mute/Solo 与左右声道独立
- 全新界面：主列表（开关、↑/↓ 排序、点击进入**全屏参数页**）与预设页（AndroidX + Material 3），效果设置不再使用对话框
- 32 个效果可自由排序、开关、旁路；每槽独立输入/输出增益
- **界面语言**：跟随系统 / English / 简体中文，记住选择；覆盖效果器名称、描述、全部参数标签与枚举值、所有界面文案
- **导入上游 EasyEffects 预设**（如 `truemusic.json`）：读取 `output` 段，按上游键名/枚举标签映射到本机参数（同名多实例保留第一个并提示），立即应用到当前状态，同时保留原 JSON 到本地预设列表
- **上游效果器导入功能**：
  - 均衡器：APO 参数预设与 GraphicEQ 文本（含 `Channel:`、`Include:`、全部滤波器类型；Include 文件放在 `/data/local/tmp/easyeffects/apo/`），支持粘贴或文件选择
  - 卷积混响：WAV/IRS 脉冲响应（仅支持 WAV 容器，含 8/16/24/32 位 PCM 与 32/64 位浮点；单声道/立体声/4 声道 true-stereo）与 SOFA HRTF（libmysofa；目标方位/仰角/半径、方向性测量选择）
  - 降噪：RNNoise 模型（真正接入 RNNoise 引擎，支持 `.rnnn` 模型导入，默认内置模型）
- 本地预设保存/加载/删除（JSON 保存在 `/data/local/tmp/easyeffects/presets/`）
- `level_meter` 的 6 个电平表（Peak/RMS L/R dB、Momentary/Integrated LUFS）由 HAL 实时计算，App 参数页每 500 ms 刷新显示
- 可选的 Magisk 模块：开机自动绑定挂载 `audio_effects.xml` 与 `soundfx` 目录，重启后效果链仍在
- 不修改 vendor 分区：使用 bind mount 覆盖系统读取的配置文件和 `soundfx` 目录
- **界面配色**：完整的 Material 3 深色/浅色配色（跟随系统深色模式），修复原先深绿文字在深色背景上对比度不足的问题
- **响度自动补偿与安全限幅**：见下文“响度补偿与安全限幅”

| # | 效果器 | # | 效果器 |
|---:|---|---:|---|
| 1 | autogain | 17 | expander |
| 2 | autotune | 18 | filter |
| 3 | bass_enhancer | 19 | gate |
| 4 | bass_loudness | 20 | harmonizer |
| 5 | compressor | 21 | level_meter |
| 6 | convolver | 22 | limiter |
| 7 | crossfeed | 23 | loudness |
| 8 | crosstalk_canceller | 24 | maximizer |
| 9 | crusher | 25 | multiband_compressor |
| 10 | crystalizer | 26 | multiband_gate |
| 11 | deesser | 27 | noise_reduction |
| 12 | delay | 28 | pitch_shift |
| 13 | deep_noise_remover | 29 | reverb |
| 14 | echo_canceller | 30 | speech_processor |
| 15 | equalizer | 31 | stereo_tools |
| 16 | exciter | 32 | voice_suppressor |

## 目录结构

```
android/
  native/    可移植 DSP 引擎（C++20 + 内嵌 nlohmann/json）
    include/ee/  effect.h effect_base.h engine.h
    src/         engine.cpp registry.cpp effects/*.cpp
    tests/       主机单元测试（CTest）
    tools/       ee_meta.cpp（生成 App 用的 metadata.json）
  fx/        Android AudioEffect HAL 库（NDK 编译，arm64-v8a + armeabi-v7a）
    include/ae_abi.h  精简的 vendor AudioEffect ABI
    src/ee_hal.cpp    导出 AELI / get_audio_effect_library()
    src/ee_uuids.h    32 个效果 + master 的 UUIDv5
    tests/hal_test.cpp  主机仿真测试（不依赖 Android 设备）
  app/       控制 App（Java，Gradle 8.7 + AndroidX AppCompat/RecyclerView + Material 3）
  tools/     merge_audio_effects.py：把 EasyEffects 条目合并进厂商 audio_effects.xml
  build.sh   一键构建（引擎测试 + HAL + APK）
  deploy.sh  一键部署（推送、合并 XML、soundfx overlay、bind mount、重启音频服务、安装 APK、可选 Magisk）
  PROGRESS.md 进度与交接文档
```

## 构建

需要：Linux 主机、CMake ≥ 3.22、C++20 编译器、JDK 17、Gradle 8.7、Android SDK（platform android-34、build-tools 34.0.0）、NDK 27.2.12479018（或相近 r27）。本仓库把工具链放在 `.tools/`（不提交；新机器可运行 `.tools/bootstrap.sh` 或自行安装；Gradle 8.7 解压到 `.tools/gradle/gradle-8.7`）：

```bash
export ANDROID_HOME=$PWD/.tools/android-sdk
export JAVA_HOME=$PWD/.tools/jdk17
export PATH=$JAVA_HOME/bin:$ANDROID_HOME/build-tools/34.0.0:$ANDROID_HOME/platform-tools:$PATH
```

然后：

```bash
./android/build.sh
```

脚本会依次：

1. 用 CMake 构建引擎并运行 CTest（`All tests passed.`）
2. 构建并运行 HAL 主机仿真测试（`All HAL tests passed.`）
3. 生成 `android/app/assets/metadata.json`
4. 用 NDK 交叉编译 `android/build-android/libeasyeffects_hal.so`（arm64-v8a）
5. 用 NDK 交叉编译 `android/build-android32/libeasyeffects_hal.so`（armeabi-v7a，LG G8 的 32 位音频 HAL 需要）
6. 用 Gradle 8.7 + Android Gradle Plugin 8.5.2 构建 `android/app`（脚本步骤 4/4），并把 `android/app/build/outputs/apk/release/easyeffects-release.apk` 复制为 `android/build-app/easyeffects.apk`（两个 build type 都用 `.tools/keys/debug.keystore` 签名，缺省时自动生成）

首次构建需要联网下载 Gradle/AGP/AndroidX 依赖，缓存位于 `.tools/gradle-home`（约 0.5 GB）。之后 `build.sh` 自动带 `--offline` 构建；改动依赖后设置 `GRADLE_ONLINE=1 ./android/build.sh` 强制联网刷新缓存。单独调试 App 可运行：

```bash
export HOME=$PWD/.tools/home GRADLE_USER_HOME=$PWD/.tools/gradle-home
export JAVA_HOME=$PWD/.tools/jdk17 ANDROID_HOME=$PWD/.tools/android-sdk ANDROID_SDK_ROOT=$PWD/.tools/android-sdk
.tools/gradle/gradle-8.7/bin/gradle -p android/app assembleRelease --offline --no-daemon
```

## 部署（需要设备已连接并授权 ADB，且系统内有 su）

```bash
# 确保 adb 能工作（本机登录 HOME 只读时）
export HOME=$PWD/.tools/home
.tools/platform-tools/adb devices

./android/deploy.sh --magisk
```

脚本执行内容：

1. 等待设备并检查 `su -c id` 为 uid=0
2. 在 `/vendor/etc`、`/odm/etc`、`/system/etc`、`/product/etc`、`/system_ext/etc` 中查找 `audio_effects.xml`
3. 拉取原文件 → 用 `merge_audio_effects.py` 加入：
   - `<library name="easyeffects" path="libeasyeffects_hal.so"/>`
   - master + 32 个 `<effect>`（UUID 与 HAL 中一致）
   - `<postprocess>` 下各流的 `<apply effect="easyeffects_master"/>`
4. 检测音频 HAL 位数（`android.hardware.audio.service` 映射 `/lib64/` 或 `/lib/`），选择 64 位（`android/build-android`）或 32 位（`android/build-android32`）SO 与 `soundfx` 目录（`/vendor/lib64/soundfx` 或 `/vendor/lib/soundfx`）
5. 推送 HAL、合并后的 XML、默认 `state.json` 到 `/data/local/tmp/easyeffects`，预建 `meters.json`（0666）
6. 在 `/data/local/tmp/easyeffects/soundfx` 复制原 `soundfx` 目录内容并放入 `libeasyeffects_hal.so`，bind mount 覆盖 `/vendor/lib(64)/soundfx`（修改前先 `umount -l` 旧挂载）
7. 修正权限（目录 755、HAL/XML/state 644、meters 666，确保 audioserver 能 dlopen、读取状态并写电平）
8. `mount -o bind` 覆盖厂商 `audio_effects.xml`（不写 vendor 分区），校验后重启 `vendor.audio-hal` 与 `audioserver`
9. `adb install -r` 安装控制 App（失败则用 `su pm install` 兜底）
10. `--magisk` 时写入 `/data/adb/modules/easyeffects/`：`post-fs-data.sh` 负责开机早期绑定挂载，
    `service.sh` 在未挂载时兜底重试并重启音频服务

使用 `--magisk` 后，设备重启无需重新执行部署脚本；否则重启后需要重新执行 `deploy.sh`。

### 手工部署要点

```bash
adb shell su -c 'cat /vendor/etc/audio_effects.xml' > orig.xml
python3 android/tools/merge_audio_effects.py orig.xml merged.xml --uuids android/fx/src/ee_uuids.h
adb push android/build-android32/libeasyeffects_hal.so /data/local/tmp/easyeffects/
adb push merged.xml /data/local/tmp/easyeffects/audio_effects.xml
# soundfx overlay：保留厂商原有 .so，追加我们的库
adb shell su -c 'mkdir -p /data/local/tmp/easyeffects/soundfx; cp /vendor/lib/soundfx/* /data/local/tmp/easyeffects/soundfx/'
adb shell su -c 'cp /data/local/tmp/easyeffects/libeasyeffects_hal.so /data/local/tmp/easyeffects/soundfx/'
adb shell su -c 'chmod 755 /data/local/tmp/easyeffects /data/local/tmp/easyeffects/soundfx; chmod 644 /data/local/tmp/easyeffects/soundfx/*'
adb shell su -c 'umount -l /vendor/lib/soundfx; mount -o bind /data/local/tmp/easyeffects/soundfx /vendor/lib/soundfx'
adb shell su -c 'umount -l /vendor/etc/audio_effects.xml; mount -o bind /data/local/tmp/easyeffects/audio_effects.xml /vendor/etc/audio_effects.xml'
adb shell su -c 'setprop ctl.restart vendor.audio-hal; setprop ctl.restart audioserver'
```

## 使用

打开 **EasyEffects** App：

- 主列表：每个效果一张卡片，左侧开关启用/停用，↑/↓ 调整顺序，点击卡片进入**全屏参数页**
- 顶部按钮：重新加载、全部关闭、测试音、预设（打开预设页）
- 右上角 ⋮ → 语言：跟随系统 / English / 简体中文（立即生效并记住）
- 全屏参数页：启用/旁通开关、按“通用/各频段”分组的全部参数（滑块 + 数值输入框、开关、下拉、文本），导入按钮（均衡器 APO/GraphicEQ、卷积混响 IR/SOFA、RNNoise 模型），电平表效果在此实时显示 6 个表值
- 预设页：导入上游预设（文件或粘贴 JSON）、保存当前状态、从本地预设列表加载/删除；上游预设导入成功后保留原始 JSON 以便再次加载
- 修改后自动写回 `state.json`（350 ms 去抖），HAL 在 100 ms 内拉取生效
- 默认所有效果关闭，未启用时 master 为直通（bit-exact），不会改变系统音频
- 夜间或安静环境请注意音量，测试音会以当前媒体音量播放 3 秒

上游预设/导入示例：

- 上游 EasyEffects 预设（`{"output":{"effects":{...},"plugins_order":[...]}}`）：在预设页“导入上游预设”选择文件或粘贴 JSON。`input` 段会被忽略；同名多实例（如 `equalizer#1`）只取第一个并给出警告；未知噪声/未识别键会在警告对话框中列出
- 均衡器 APO：参数页“导入 APO/GraphicEQ”选择 `.txt` 或粘贴文本；`Include:` 相对文件在 `/data/local/tmp/easyeffects/apo/` 下查找
- 卷积混响：参数页导入 `.wav`/`.irs`/`.sofa`；SOFA 通过目标方位/仰角/半径选择测量
- RNNoise：参数页导入 `.rnnn`（版本需与内置 RNNoise 兼容）

状态文件格式：

```json
{
  "order": ["equalizer", "limiter"],
  "effects": {
    "equalizer": {
      "enabled": true,
      "bypass": false,
      "params": {"numBands": 32, "band0Gain": 3.0, "band0Frequency": 31.25},
      "texts": {"kernelName": ""}
    }
  }
}
```

可用环境变量 `EE_STATE_FILE` 覆盖 HAL 的状态文件路径（仅测试/HAL 进程环境使用）；`meters.json` 总是写在状态文件同目录。

### 响度补偿与安全限幅

- 上游预设（例如 `truemusic.json` 的均衡器预放大 `input-gain: -14.06`）会整体压低响度。HAL 的 master 输出端现会自动补偿：汇总**已启用且未旁通（bypass=false）**效果器的静态增益（效果参数 `inputGain`/`outputGain` 与槽位增益）之和，若为衰减则把相反数加到输出（最多 +24 dB）。全关闭、旁通或静态增益之和为正（提升）时不补偿。
- 补偿在 master 内做 30 ms 平滑，不改变效果器内部参数与状态文件；对蓝牙耳机、有线耳机、外放以及所有已配置的音频流同样生效。
- master 输出端常驻前视 2 ms 的安全限幅器（双声道联动、峰值上限 0.97、attack 0.5 ms / release 50 ms），即使均衡器提升或补偿增益较大也不会削波。
- **注意**：由于存在上述补偿，“输入增益 / 输出增益”滑块（包括各效果器槽位增益）现在主要用来调节余量/削波点和相对平衡，不再直接改变整体响度；整体响度请用系统媒体音量控制。若更换输出设备后仍感觉音量标定不同，那是 Android 各输出设备的音量映射差异，本应用不区分设备单独调整。
- 验证：主机 HAL 测试 `ee_hal_test` 新增用例（均衡器 `inputGain=-12 dB` 时 1 kHz 低电平正弦输出/输入比≈1.0；`+12 dB` 提升时峰值被限到 0.97 ≈ 3.88 倍）通过；LG G8 真机测试音与音乐播放日志（`EasyEffectsHAL: processed rms in=... out=...`）显示补偿后输入输出 RMS 基本一致，见 `android/PROGRESS.md`。

### 算法对齐说明（LSP / 上游实现）

- `compressor`、`expander`、`gate`：按 LSP 的包络（peak/hold、release-threshold、tau 公式）、Downward/Upward/Boosting 两膝 hermite 曲线、sidechain 检测（Peak/RMS/Low-pass/SMA、reactivity 时间窗、HPF/LPF、输入/联锁预混矩阵、lookahead 延迟补偿）、dry/wet/makeup 混合顺序、gate 滞回曲线实现；在主机测试中与独立编写的 LSP 参考管线对比最大误差 ≤ 3.2e-5，块长 64..1920 位一致。有意差异：upward/boosting 包络初值取 1.0（unity）以避免上游 LSP 初值 0 导致的启动爆音；外部 sidechain 输入设备与 Link 共享总线在 Android 上按内部 sidechain 处理。
- `multiband_compressor`、`multiband_gate`：分频移植自 LSP Crossover（6/12/18 dB 用 BT RLC 级联，24/48/72 dB 用 LRX，band 路径为 LPF+后续拆分点 APF 链、HPF 链，dry 相位补偿链按 `get_allpass`）；Modern 模式为动态 shelf/ladder 滤波（6/12/18 用 RLC，24/48 用 LRX）；Linear Phase 模式以 Classic LRX 链近似（未移植 FFT 分频，因此无 FFT 延迟）。另实现 envelope boost（None/Pink/Brown × BT/MT）、每段曲线/滞回/保持、侧链源与联锁、solo/mute。幅度响应复验（20 Hz–140 kHz 扫频）6 种斜率 × 3 模式偏差 ≤ 0.002 dB。
- `crystalizer`：按上游 EasyEffects 的 13 段几何分带 FIR 实现（Blackman 窗 sinc kernel、互补 LP 折叠、FFT 分区卷积、2x 半带重采样、按 0.4 s/3.0 s 时间常数的自适应强度统计、fixedQuantum），重采样使用 Kaiser 窗近似（非 libsamplerate 逐位一致），稳态延迟 1824/1864 样本。
- `filter` 等其余效果器仍为 clean-room 近似；参数名、默认值、范围、枚举与上游 kcfg 对齐。Linear Phase 为近似、外部 sidechain 无输入，是已知的与桌面版的差距。

## 验证

```bash
adb logcat -d -s EasyEffectsHAL
# 期望看到: created effect equalizer (session=..)
#           apply state ... enabled_slots=N
#           processed rms in=... out=... （播放时每 200000 帧打印一次）
adb shell su -c 'dumpsys media.audio_flinger | grep -i -C2 easyeffects'
adb shell su -c 'cat /data/local/tmp/easyeffects/state.json'
adb shell cat /data/local/tmp/easyeffects/meters.json   # 启用 level_meter 播放时每 500ms 更新
```

在 App 中启用 `equalizer` 并把某个频段增益拉到 +6 dB 或启用 `bass_enhancer`，听感应立即变化；关闭后应恢复。若日志显示 `apply state` 的 `enabled_slots=0`，说明 state.json 中对应效果未启用或 JSON 未被识别。

本仓库还带一个不需要额外依赖的真机逐效果验证脚本（Python 3 + `adb`）：

```bash
python3 android/tools/verify_all.py   # 需要已部署；会以媒体音量 1 播放 3 秒测试音，日志写入 .tools/tmp/verify_all.log
```

它从 metadata 生成每个效果器的非中性测试状态，逐个启用、播放 3 秒测试音，解析 HAL 日志中的 `created effect` / `processed rms in=.. out=..`，并检查输出相对输入发生变化。2026-12-31 在 LG G8 上复验结果：32/32 created+processed。

## 故障排查

| 现象 | 处理 |
|---|---|
| `adb devices` 为空/unauthorized | 开启 USB 调试，解锁手机并在弹窗中允许此电脑；必要时撤销 USB 调试授权后重新插拔 |
| deploy 脚本提示找不到 `audio_effects.xml` | 该 ROM 可能仍用 `audio_effects.conf`；先 `adb shell su -c 'ls /vendor/etc/*audio_effect*'` 确认，再按实际格式调整 `deploy.sh` 与合并脚本 |
| `dumpsys media.audio_flinger` 显示 Libraries NOT loaded 或 `Could not dlopen` | 确认用了正确的位数（32 位设备要用 `soundfx` 32 位库覆盖）；库的 `DT_NEEDED` 只应依赖 `libc/libm/libdl/liblog`（`llvm-readelf -d` 检查）；`/data/local/tmp` 对 other 需有执行权限；SELinux 需 permissive；查看 `adb logcat -d | grep -iE "easyeffects|Could not dlopen|audio_effects"` |
| 重启音频服务后效果不加载/找不到配置 | 重启 `vendor.audio-hal`（不是只重启 audioserver）并检查 `adb shell su -c 'getprop | grep -i audio'`；检查 XML 合并是否把 library/effect 放进了正确的 `<libraries>/<effects>` 段 |
| bind mount 目标已挂载导致失败（EBUSY/ENOENT） | 先 `umount -l` 再 bind mount；不要 `rm -rf` 已挂载目录（会删除原 `soundfx` 文件），意外删除时先 `umount -l` 再从 `/data/adb/modules/easyeffects/orig_soundfx` 或重新拷贝原厂文件恢复 |
| 开机后效果消失 | 重新执行 `deploy.sh --magisk` 安装 Magisk 模块 |
| 效果参数改了但听不出变化 | 检查 App 是否启用了该效果（`enabled: true`）；有些效果（如 level_meter 只测电平时不改变声音，voice_suppressor 对纯正弦可能无明显作用） |
| 听不到声音或声音很小 | 检查媒体音量（`cmd media_session volume --stream 3 --set 5`），以及是否启用了限幅/门限/压缩类效果（会把小信号压低） |
| convolver 加载脉冲响应失败 | 确认文件是 WAV 容器（`.wav`/`.irs`，8/16/24/32 位 PCM 或 32/64 位浮点，单声道/立体声/4 声道）或有效 SOFA；App 导入时会保存到 `/data/local/tmp/easyeffects/ir/` 并把完整路径写入 `kernelName` |
| 导入上游预设失败/有警告 | 仅支持上游预设 `output` 段；`input` 段忽略；同名多实例保留第一个；详细警告见弹窗，或查看 App 日志 |
| 均衡器 APO `Include:` 找不到文件 | 把被包含的 `.txt` 放到 `/data/local/tmp/easyeffects/apo/`（App 导入/粘贴时会自动保存主文件到该目录） |
| RNNoise 模型导入后无声/报错 | 模型需为 RNNoise `.rnnn` 格式；默认无需导入，内置模型即可工作 |
| 上游预设能导入但部分参数未生效 | 本项目仅实现上游 32 个效果器；预设里的其它效果（如 `input` 段效果、Mid/Side Equalizer、Speex 以外的未列效果）会被忽略并提示 |

## 已知限制与说明

- 目标为 Android 12 及以下（HIDL legacy AudioEffect HAL）。Android 13/14+ 使用 AIDL AudioEffect HAL，需另行适配
- 效果算法为 clean-room 移植，不保证与桌面版逐样本一致；参数语义、默认值、范围、枚举与上游 kcfg 对齐。动力学与晶体增强的 LSP/上游对齐程度见上文“算法对齐说明”
- `noise_reduction` 接入真实 RNNoise 引擎（支持 `.rnnn` 导入）；`convolver` 使用 zita-convolver 风格分区卷积 + libmysofa；`deep_noise_remover`、`echo_canceller`（WebRTC 风格）、`speech_processor`（Speex 风格）仍为近似实现；`pitch_shift`、`autotune`、`harmonizer` 使用 WSOLA/相位声码近似
- `multiband_compressor`/`multiband_gate` 的 Linear Phase 模式为 Classic LRX 近似（无 FFT 分频/延迟）；Modern 模式为静态滤波器+逐样本增益；`compressor`/`expander`/`gate` 的外部 sidechain 与 Link 总线按内部 sidechain 处理
- 外部 sidechain 输入设备（`sidechainInputDevice`）仅接受参数并保存，Android 上无对应设备输入，实际仍使用内部 sidechain
- 仅支持 Android 12 及以下的 legacy AudioEffect HAL
- 需要 SELinux permissive/关闭与 su 权限
- 启用效果后对所有配置的流（music/ring/alarm/notification/voice_call）生效；未启用任何效果时 master 直通（bit-exact，且不做补偿）
- 响度补偿基于静态增益之和，不跟随效果器内部动态处理（压缩/限幅等）变化；补偿上限 +24 dB
- `.tools/` 工具链不随仓库提交（见 `.git/info/exclude`）；构建机器需自备工具链
