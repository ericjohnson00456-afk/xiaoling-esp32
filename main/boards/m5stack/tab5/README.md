# 使用说明 

* [M5Stack Tab5 docs](https://docs.m5stack.com/zh_CN/core/Tab5)

## 快速体验

到 [M5Burner](https://docs.m5stack.com/zh_CN/uiflow/m5burner/intro) 选择 Tab5 搜索小智下载固件

## 基础使用

根据 ESP32-P4 的芯片修订号选择固件。显示屏型号由固件自动识别，
支持 ILI9881C + GT911、ST7121 和 ST7123。ST7121 和 ST7123
使用相同的触摸控制器地址，固件通过触摸固件版本区分两者。

使用 ESP-IDF 6.1.1，在仓库根目录选择一条命令构建。

```shell
# ESP32-P4 Rev 0.1–1.99
python scripts/build.py m5stack/tab5 --name m5stack-tab5

# ESP32-P4 Rev 3.0–3.99
python scripts/build.py m5stack/tab5 --name m5stack-tab5-p4x
```

构建完成后烧录。

```shell
idf.py flash monitor
```

> [!NOTE]
> 进入下载模式时长按电源键，待内部绿色 LED 快速闪烁后松开按键。


## log

@2025/05/17 测试问题

1. listening... 需要等几秒才能获取语音输入???
2. 亮度调节不对
3. 音量调节不对
 
## TODO
