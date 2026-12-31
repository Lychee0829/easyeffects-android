# EasyEffects for Android

> 项目介绍、功能、截图、构建与安装、使用方法等主体内容由项目作者撰写，请在此处补充。

## 许可证

本项目以 **GNU General Public License v3.0 or later（GPL-3.0-or-later）** 发布。完整许可证文本见 [LICENSE](LICENSE)。

```
本程序是自由软件：您可以依据自由软件基金会发布的 GNU 通用公共许可证
（第 3 版或您选择的任何更高版本）条款重新分发和/或修改它。

本程序分发时希望其有用，但不提供任何担保，甚至不包括对适销性或
特定用途适用性的默示担保。详细信息请参阅 GNU 通用公共许可证。

您应当已收到本程序的 GNU 通用公共许可证副本。如果没有，请参阅
<https://www.gnu.org/licenses/>。
```

## 版权与来源声明

Copyright (C) 2026 Lychee0829 and contributors.

本项目是一个独立的 Android 系统级移植项目，**不是** [wwmm/EasyEffects](https://github.com/wwmm/easyeffects) 的 GitHub fork，也不与其共享 Git 提交历史。项目中以下部分参考、派生或移植自上游项目，并依据其许可证发布：

- **EasyEffects**（<https://github.com/wwmm/easyeffects>，GPL-3.0-or-later）：晶体增强（Crystalizer）算法与实现、均衡器及 Equalizer APO 预设解析与参数语义、预设格式与导入逻辑、效果器参数定义（kcfg 参数表与标签）、部分翻译与界面术语等。
- **LSP Plugins**（<https://github.com/sadko4u/lsp-plugins>，LGPL-3.0-or-later）：Compressor、Expander、Gate、Limiter、Multiband Compressor/Gate 等效果的曲线、包络、侧链与分频器算法语义及实现参考。

上述派生代码在本项目中按 GPL-3.0-or-later 发布；其原始版权归各自作者所有。详见 [NOTICE.md](NOTICE.md)。

## 第三方组件

| 组件 | 位置 | 许可证 |
| --- | --- | --- |
| RNNoise | `android/native/third_party/rnnoise/` | BSD-3-Clause，见该目录 `LICENSE` |
| libmysofa（含内置重采样组件） | `android/native/third_party/libmysofa/` | BSD-3-Clause，见该目录 `LICENSE` |
| nlohmann/json | `android/native/third_party/nlohmann/` | MIT |
| Android 音频效果 ABI 定义（AOSP `audio_effect.h` / `audio.h`） | `android/fx/include/ae_abi.h` | Apache-2.0 |
| AndroidX / Material Components | 构建时由 Gradle 解析，不随仓库分发 | Apache-2.0 |

各第三方组件的版权与完整许可证文本归其原作者所有；具体声明见 [NOTICE.md](NOTICE.md) 与各组件自带的许可证文件。
