# 小喵掌机（Xiaomiao / 学而思）

ESP32-WROVER-B（4MB Flash、8MB Quad PSRAM）+ ST7735 Black Tab 160x128 横屏，
6 键、MicroSD、无源蜂鸣器、I2C 上的 GD32F350 与 MPU6050。

## 当前形态：按键小应用终端

- 开机直接进入“小喵终端”，不进入小聆语音助手，不依赖麦克风和扬声器。
- 6 个低有效按键：UP=2、DOWN=13、LEFT=27、RIGHT=35、A=34、B=12；GPIO34/35 关闭内部上拉。
- 桌面上下键选择应用，A 启动/确认，B 返回；小应用内方向键与 A/B 透传给 Lua，长按 A 3 秒退出小应用回终端桌面。
- 设置菜单包含：重新配网（蓝牙 BluFi 二维码）、设备信息、固件更新入口、管理应用（A 删除）、返回桌面。
- 首次启动自动安装两个离线内置小应用：计时器（A 开始/暂停，上键清零）与贪吃蛇（方向键移动，A 结束后重开）。
- 可通过现有 USB 串口安装脚本安装其它 Lua 小应用；新分区提供 8 个物理槽（7 个可用应用 + 1 个原子更新备用槽），每个应用源最大 64KB，重启后保留。
- 不启用 GD32 LED/电机、MPU6050、SD 卡与音频播放；无麦克风/扬声器。

## 分区与烧录

专用分区表 `partitions/v2/4m_xiaomiao_terminal.csv`：
- `ota_0` 0x10000，大小 0x2f0000；
- `miniapp_src` 0x300000，大小 0x88000（替代原 tone/emoji/wake_word 区域）；
- `respak` 0x388000，大小 0x78000（仅打包界面资源，不生成 tone/emoji/wake_word 镜像）。

首次切换到该布局需要整片烧录 bootloader、分区表、应用与 respak，保留 NVS 时可继续使用已保存网络；完整烧录会覆盖 NVS 并重新配网。生成物在 `releases/` 与 `build/` 下：

```powershell
# 在 xiaoling-esp32/ 根目录，先加载 ESP-IDF 6.1.1 环境
python scripts/build.py --list-boards
python scripts/build.py xiaomiao/xiaomiao
```

## 验证

- 目标构建：核对 `build/sdkconfig` 选中 `CONFIG_BOARD_TYPE_XIAOMIAO_ESP32`、`CONFIG_IDF_TARGET="esp32"`、4MB Flash、Quad PSRAM 与新分区表，确认 `flash_args` 只包含 respak。
- 主机测试：`tests/miniapp/run_host_tests.sh`（含旧双槽与终端多应用存储）。
- 真机：检查终端桌面、6 键导航、内置应用启动/退出、多应用持久化/删除、蓝牙配网、设置与服务状态；报告分开写主机测试、目标构建与真机结果。
