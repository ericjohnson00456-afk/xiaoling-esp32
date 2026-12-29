# 产品链接

[微雪电子 ESP32-S3-ePaper-1.54](https://www.waveshare.net/shop/ESP32-S3-ePaper-1.54.htm)

# 选择硬件版本

可用 `esptool flash-id` 查看 Flash 容量。两个版本的 PSRAM 模式和分区布局不同。

| 版本 | Flash | PSRAM | 构建命令 |
| --- | --- | --- | --- |
| V1 | 4 MB | 2 MB Quad | `python scripts/build.py waveshare/esp32-s3-epaper-1.54 --name esp32-s3-epaper-1.54-v1` |
| V2 | 8 MB | 8 MB Octal | `python scripts/build.py waveshare/esp32-s3-epaper-1.54 --name waveshare-s3-epaper-1.54` |

V1 使用按键唤醒和单应用分区，不支持小应用和双分区 OTA。
