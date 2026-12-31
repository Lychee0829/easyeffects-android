# NOTICE / 第三方组件与来源声明

本项目（EasyEffects for Android）以 GPL-3.0-or-later 发布，完整许可证文本见根目录 [LICENSE](LICENSE)。

Copyright (C) 2026 Lychee0829 and contributors.

## 上游来源与派生说明

本项目的部分实现参考、派生或移植自以下项目。原始版权归各项目作者所有；派生部分在本项目中按 GPL-3.0-or-later 发布。

- **EasyEffects** — Copyright (C) Wellington Wallace and contributors；GPL-3.0-or-later；<https://github.com/wwmm/easyeffects>。
  涉及：晶体增强（Crystalizer）算法与卷积实现、均衡器与 Equalizer APO 解析/参数语义、预设格式与导入逻辑、效果器参数定义（kcfg 参数表与标签）、部分翻译与界面术语等。
- **LSP Plugins** — Copyright (C) Vladimir Sadovnikov and contributors；LGPL-3.0-or-later（LGPL-3.0 兼容 GPL-3.0）；<https://github.com/sadko4u/lsp-plugins>。
  涉及：Compressor、Expander、Gate、Limiter、Multiband Compressor/Gate 等效果的动态曲线、包络、侧链和分频器算法语义与实现参考。

## 随仓库分发的第三方组件

### RNNoise

- 位置：`android/native/third_party/rnnoise/`
- 版权：Copyright (c) 2017-2021 Jean-Marc Valin and contributors / Xiph.Org Foundation 等
- 许可证：BSD-3-Clause，完整文本见 `android/native/third_party/rnnoise/LICENSE`

### libmysofa

- 位置：`android/native/third_party/libmysofa/`
- 版权：Copyright (c) German Research Center for Artificial Intelligence (DFKI) / Christian Hoene and contributors 等
- 许可证：BSD-3-Clause，完整文本见 `android/native/third_party/libmysofa/LICENSE`（目录内同时包含其内置组件如 Speex 重采样器等的 BSD 许可声明）

### nlohmann/json

- 位置：`android/native/third_party/nlohmann/`
- 版权：Copyright (c) 2013-2022 Niels Lohmann
- 许可证：MIT
- 完整文本：

```
MIT License

Copyright (c) 2013-2022 Niels Lohmann

Permission is hereby granted, free of charge, to any person obtaining a copy
of this software and associated documentation files (the "Software"), to deal
in the Software without restriction, including without limitation the rights
to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
copies of the Software, and to permit persons to whom the Software is
furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in all
copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
SOFTWARE.
```

### Android 音频效果 ABI 定义

- 位置：`android/fx/include/ae_abi.h`
- 来源：Android Open Source Project 公开头文件 `audio_effect.h` / `audio.h` 中的最小 ABI 定义
- 版权：Copyright (C) The Android Open Source Project
- 许可证：Apache-2.0，<http://www.apache.org/licenses/LICENSE-2.0>
- 说明：该文件仅保留本项目旧版 AudioEffect HAL 所需的类型、常量与结构体定义。

## 构建时依赖（不随仓库分发）

- AndroidX / Material Components 等 Gradle 依赖：Apache-2.0，由构建脚本从 Maven 仓库解析。

## 其他

- 项目中各源文件头部若另有版权或 SPDX 许可证标识，以该标识为准。
- 本声明经合理努力整理，不构成法律意见；如对具体使用场景有疑问，请咨询专业人士。
