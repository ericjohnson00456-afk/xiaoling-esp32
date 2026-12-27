# 微雪 ESP32-S3-Touch-AMOLED-1.75C

[1.75C](https://www.waveshare.com/esp32-s3-touch-amoled-1.75c.htm) 配备 466 × 466 圆形 AMOLED 屏、CST9217 触控和 ES8311 / ES7210 音频电路。它与 [1.75](../esp32-s3-touch-amoled-1.75/) 共用初始化代码，但以下信号接线不同。编译和升级时请按板上型号选择固件。

| 信号 | 1.75C | 1.75 |
| --- | --- | --- |
| I²S MCLK | GPIO16 | GPIO42 |
| 屏幕复位 | GPIO1 | GPIO39 |
| 触控复位 | GPIO2 | GPIO40 |

引脚可对照[微雪官方 BSP](https://components.espressif.com/components/waveshare/esp32_s3_touch_amoled_1_75c/versions/3.0.0/readme)。

## 编译与烧录

按[项目说明](../../../../README.md)准备 ESP-IDF 6.1.1，在仓库根目录执行以下命令。烧录时将 PORT 换成实际串口。

```sh
python scripts/build.py waveshare/esp32-s3-touch-amoled-1.75c
idf.py -p PORT flash monitor
```

固件标识为 `waveshare-s3-touch-amoled-1.75c`，沿用 ESP32-S3 默认的 16 MB 分区布局和八线 PSRAM 配置。启动时单击 BOOT 进入配网，正常运行时单击可切换对话状态。

## 显示与语音

配网码显示为 264 × 264 像素，状态栏和字幕向圆心收进。小应用可读取圆屏标识。
启用 PSRAM 时，网络语音合成（TTS）使用 64 KiB 起播缓冲，在收到首块 PCM 后最多等待 2 秒。分块到达不均时可减少中途停顿，首句可能稍晚出声。本地提示音仍从首块开始播放。
