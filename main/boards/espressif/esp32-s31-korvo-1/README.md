# ESP32-S31-Korvo-1 显示与按键对话

适用于带 4.3 英寸 SUB3 屏幕、16 MiB Flash 和 Octal PSRAM 的 ESP32-S31-Korvo-1。使用 ES8389 和板载麦克风，播放需要接好扬声器。本配置关闭语音唤醒和 AEC。

## 显示与触摸

- 采用乐鑫 `esp32_s31_korvo_1` BSP 1.0.0~1 的 800×480 RGB565 时序，像素时钟为 18 MHz。GPIO40 输出像素时钟，GPIO38 控制显示使能。GPIO61 用作 BOOT 功能键。屏幕没有独立的 PWM 背光控制。
- 小聆的 LVGL 界面使用一个 PSRAM 帧缓冲和一个 40 行的 DMA 绘制缓冲。启动时串口应出现 `RGB565 LCD ready: 800x480` 和 `UI manager ready, panel 800x480, lvgl=yes`。
- GT1151 触摸控制器和 ES8389 共用 GPIO0、GPIO1 上的 I²C 总线。未检测到 GT1151 时仍可显示画面和使用 BOOT 键。

## 摄像头

启动时自动探测 OV3660 或 SC101IOT 摄像头，使用 8 位 DVP，SCCB 与音频和触摸共用 I²C 总线。

采集前按传感器型号设置方向。OV3660 开启水平和垂直翻转，SC101IOT 关闭两项翻转。读取型号失败或型号未知时，保留传感器默认方向。

## 双麦采集与播放

- I²S 1 使用 16 kHz、16 位、双声道 Philips 格式。GPIO3、4、5、6 分别连接 BCLK、WS、DOUT、DIN，GPIO7 控制功放。ES8389 使用 BCLK 作为时钟源，先启动 I²S 收发，再初始化 ES8389 并依次打开播放、采集。播放空闲时关闭功放，保持 TX 时钟。
- 麦克风增益设为 24 dB，关闭 DAC 回采。采集左右声道交错的 PCM，语音上行取左声道。单声道提示音和语音回复在送入硬件时复制到左右声道。
- 此板型将 TCP MSS 设为 960 字节。若更改网络参数，请复测设备激活、资源获取和多轮按键对话。

## 构建与烧录

在已加载 ESP-IDF 6.1.1 的仓库根目录执行。首次构建前确保 Git LFS 资源已下载。

```sh
python scripts/build.py espressif/esp32-s31-korvo-1 --build-dir build-s31-611
```

使用 USB 转 UART 接口，按实际串口设置 `PORT`。从其他固件迁入时，先备份并核对旧分区表。此配置使用 `partitions/v2/16m.csv`，NVS 位于 0x9000 且大小为 16 KiB，0xd000 起的 8 KiB 用于 OTA 状态。原有 NVS 若跨越该边界，需要先迁移或在确认备份后重新初始化，再重新配网。常规升级保留已有小聆 NVS 和小应用，避免整片擦除。

```sh
idf.py -B build-s31-611 -p "$PORT" -b 230400 flash
idf.py -B build-s31-611 -p "$PORT" monitor
```

## 配网与对话

1. 未保存 Wi-Fi 时，扫描屏幕上的配网二维码，或打开微信「小聆AI」小程序，选「ESP32 → 蓝牙配网」，连接附近的 `Xiaoling-XXXX`。已有 Wi-Fi 配置时设备会直接尝试联网。
2. 在手机上填写 Wi-Fi 信息并完成确认。设备自动重启，按小程序提示完成绑定。串口提示「小聆连接和语音模块已就绪」后可以开始对话。
3. 短按一次 BOOT 并松开，听到提示音后说话，停顿等待回复。不要按住 BOOT 复位。连续按五次会清除保存的 Wi-Fi 并重新配网。

参见[蓝牙配网](../../../../docs/blufi.md)和[乐鑫硬件说明](https://docs.espressif.com/projects/esp-dev-kits/en/latest/esp32s31/esp32-s31-korvo-1/user_guide.html)。
