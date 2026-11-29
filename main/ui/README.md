# UI 架构

`main/ui` 按职责分层。依赖方向从上到下，底层不得反向依赖页面或业务模块。

```text
Application / Board / Cloud
            |
        Ui 命名空间
            |
       UI 命令队列
            |
         UI 专用任务
            |
       presenters
            |
          views
            |
        display backend
            |
        LVGL / esp_lcd

  resources ---------> views
```

## 目录职责

- UI 顶层：`ui.h` 是业务模块的唯一入口，提供 `Ui::Initialize()` 和线程安全的 `Ui::XXX()` 接口。
- `UiManager`：仅供 UI 内部使用，保存显示设备、导航栈，以及 UI 专用任务的 FIFO 命令队列。
- `screens/`：每个页面由 Presenter 保存外部推送的状态，View 创建并直接绘制 LVGL 控件。
- `display/`：显示后端。它负责 panel 句柄、`lvgl_port`、flush、缓冲区、锁和显示能力。
- `themes/`：主题、字体和主题资源选择。
- `utils/`：图片、字体、表情资源和动画等 UI 基础工具。

`display/panels/` 中的 LCD/OLED 类正在从旧版兼容实现迁移为纯面板后端。页面控件应放在
`screens/` 或 `widgets/`；新增代码不得在面板类中增加聊天、业务状态或页面导航逻辑。

所有 LVGL API 必须在 UI 任务或持有显示锁的上下文中调用。网络、音频和闹钟等业务代码只能
调用 `Ui::XXX()`；不得直接访问 `UiManager`、Presenter、View 或 LVGL 控件。尚未迁移的旧板型
代码由兼容层转发，新增板型代码应直接调用 `Ui::XXX()`。

LCD 与 SD 共用 SPI 的板型会把一次完整 LVGL 刷新的全部分段视为同一总线事务，
只允许 SD 在两次刷新之间插入命令，避免动画帧被读卡事务切成可见条带。

支持面板开关的 SPI/i80 LCD 在首帧像素传输完成后开启输出，
避免启动时显示未初始化的画面。

ESP32-S3 的 SPI 显示使用两块 20 行 RGB565 DMA 缓冲，在传输当前块时绘制
下一块；总绘制内存仍为屏幕宽度×40×2 字节。LCD 任务优先级为 7，与 TTS 解码
同级轮转，低于实时 AFE/编码和唤醒。通过 `lv_display_set_flush_wait_cb()`
和 DMA 完成信号量阻塞等待，替代 LVGL 默认的 `while (flushing)` 忙等。
完成 ISR 只发送令牌，等待回调返回后由 LVGL 清除在途标志，避免跨块误就绪。
非 ESP32-S3 的板型保留原来的缓冲和任务优先级。
TTS PCM 低于 8 KiB 时解码优先级临时提升为 8，并缩短连续运行预算为 10 ms；
补到 16 KiB 后退回 7，避免渲染改善后挤压音频的连续供给。

S3 SPI LCD 每 5 秒输出「渲染统计」，只计真实绘制帧，不把空刷新计入 FPS。`avg/max`
是绘制周期的墙钟耗时，包含任务抢占和 DMA 等待；`gap_max` 是相邻绘制起点
的最大间隔，静止界面天然会较大；最后一块 DMA 可能在绘制返回后才结束。
这些指标用于对比相同动画、TTS 和上报负载，不代表显示器物理刷新率。

UI 初始化完成后，`UiManager` 创建一个专用任务。外部调用会把命令放进同一个 FIFO 队列，
UI 任务按顺序更新 Presenter 和 View。UI 不借用 `Application` 主任务，也不需要业务层注入调度器。

小聆黑底样式在加载 `emoji.json` 时，将离线 PNG 帧一次解码、合成黑底，
以无透明度的 RGB565 像素常驻 PSRAM，播放只切换图片描述，不在绘制时解压 PNG
或混合逐像素透明度。当前 105 帧（200×104）共占 4,368,000 字节，约 4.17 MiB。
预解码绕过 LVGL 图片缓存，临时 BGRA 解码缓冲在逐帧转换后立即释放；共享帧引用
保证资源仓库替换时，正在播放的动画快照仍持有有效像素。启动阶段先初始化 LVGL
再加载帧，运行时重载持有显示锁。无足够 PSRAM 的帧保留原 PNG 路径，预留至少
3 MiB PSRAM 给后续音频和网络分配；加载日志报告预解码帧数、像素字节数及回退数。
资源热重载先安装新仓库，再利用旧仓库释放的 PSRAM 补充预解码回退帧，避免新旧
整套像素同时驻留时把本可解码的帧长期留在 PNG 绘制路径中。

业务命令只在 `ui.cc` 入队一次；Presenter 默认已经运行在 UI 任务中，直接更新状态和 View。
只有定时器、资源下载、事件总线等异步回调需要重新投递到 UI 任务。

`compat/legacy_display_adapter` 仅用于尚未迁移的旧板型代码，将 `Display::SetXXX()` 转成
`Ui::XXX()`；新代码不得继续增加对旧 Display 业务接口的调用。
