# 板型与资源构建边界

版型目录只描述真实的硬件差异：驱动、组件依赖、源文件和确实只属于某个硬件的资源预处理。资源包的容量策略由公共构建流程读取最终的 `sdkconfig` 后统一决定，因此新增版型不需要复制一份“紧凑资源”脚本。

| 配置入口 | 用途 |
| --- | --- |
| `common/sdkconfig.defaults` 及目标芯片后缀文件 | 同系列硬件共享的分区和基础资源布局 |
| `<board>/sdkconfig.defaults` | 硬件默认值，例如 Flash、PSRAM 模式和外设开关 |
| `<board>/config*.json` | 发布变体设置，通过发布脚本写入最终构建配置 |
| `<board>/board.cmake` | 版型组件依赖、源文件设置，以及确实特殊的资源输入 |
| `common/resource_options.cmake` | 根据最终 Flash/PSRAM 配置选择资源包，并接收少量版型特殊输入 |
| `common/qemu/matrix.cmake` | 仅矩阵测试启用的调试信息与构建并发设置 |

无 PSRAM 或 Flash 为 4 MB 时，系统使用 14px、1bpp 的 `font_puhui_14_1`。
有 PSRAM 且 Flash 为 8 MB 时使用精简的 `font_puhui_16_4`，容量更大的设备
使用完整字库。打包和运行时按相同的配置选择字体。

使用 `partitions/v2/4m_voice_lcd.csv` 的板型由 `scripts/prepare_compact_emoji.py`
对各阶段的动画每三帧保留一帧，并合并帧间隔以保持播放时长。
其他布局默认打包原始表情资源。

4 MB 的 `4m_voice.csv` 和 `4m_voice_lcd.csv` 均为提示音预留 364 KiB，
表情分区分别为 496 KiB 和 224 KiB。使用旧版 332 KiB 提示音分区的设备
需要一并烧录新分区表、提示音和表情镜像，才能使用新的分区边界。
在线更新时，提示音、表情或唤醒词包超出设备当前分区容量，会保留该分区
原有内容并继续检查其他资源。

分区 CSV 保持在项目既有的 `partitions/v2` 目录；布局由芯片系列默认值和最终
`sdkconfig` 共同决定。版型文件不应再通过 include 选择字体或资源容量档位。

## 公共修复单独维护

以下问题属于公共模块本身，修复保留在对应模块，建议与版型配置分开提交：

- `components/image_codec`：依赖展开阶段正确识别目标芯片及声明 JPEG 驱动依赖。
- `main/audio/opus_encoder`：无 PSRAM 时推迟工作区分配，保留启动和 TLS 所需内存。
- `main/led`：兼容缺少 fade-stop API 的 ESP32。
- `main/ui`：无 LVGL 显示时仍启动 UI 命令处理。
- 语言与字体脚本：隔离构建生成物，修正语言回退和字体注释解析。

`scripts/qemu_matrix.py`、`scripts/collect_qemu_matrix.py` 是项目级构建及审计工具，
不参与正常固件运行；模拟器适配实现位于本目录的 `qemu/` 中。
