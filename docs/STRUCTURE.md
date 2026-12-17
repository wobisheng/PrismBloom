# 项目结构

[项目首页](../README.md) · [功能指南](FEATURES.md) · [远程部署](../server/DEPLOY.md)

仓库根目录是 ESP-IDF 工程。

| 路径 | 用途 |
| --- | --- |
| [CMakeLists.txt](../CMakeLists.txt)、[main/CMakeLists.txt](../main/CMakeLists.txt) | 定义项目和版本，注册固件源文件、组件依赖和网页资源 |
| [sdkconfig.defaults](../sdkconfig.defaults)、[partitions.csv](../partitions.csv) | 构建默认配置和 Flash 分区布局 |
| [main/Kconfig.projbuild](../main/Kconfig.projbuild) | 在 `idf.py menuconfig` 的 **棱镜万花** 菜单配置热点密码 |
| [main/](../main/)、[main/web/](../main/web/) | 设备固件和共享网页 |
| [server/](../server/) | Windows 遥控后台及部署说明 |
| `tools/`、`tests/`、`.github/workflows/` | 辅助脚本、自动化测试和持续集成 |
| [docs/](./) | 功能指南与项目结构 |

## 固件

| 入口 | 职责 |
| --- | --- |
| [main.c](../main/main.c) | 启动外设与任务，处理 BOOT 键，读取设置快照并驱动渲染循环 |
| [aquarium.c](../main/aquarium.c)、[pixel_draw.h](../main/pixel_draw.h) | 基础绘图、鱼群及场景动画、图层合成和昼夜过渡 |
| [landscapes.c](../main/landscapes.c) | 极光、水母、列车、灯塔、庭院和环星航行的绘制与交互 |
| [display.c](../main/display.c) | LCD 初始化、镜像与偏移、背光和分条 DMA 传输 |
| [control.c](../main/control.c) | 机内 HTTP 服务、指令校验、设置快照与 NVS 持久化 |
| [remote.c](../main/remote.c) | 路由器连接、TCP 通信、HMAC 验证及状态同步 |
| [ota.c](../main/ota.c) | 分块写入备用分区、镜像校验、重启确认与回滚 |
| [studio.c](../main/studio.c) | TF 卡挂载、素材绑定、节目调度和动画背景 |
| [community_sync.c](../main/community_sync.c)、[community_png.c](../main/community_png.c)、[community.c](../main/community.c) | 在线鱼图同步、缓存、PNG 解码、像素化及游动模拟 |

## 网页和后台

- [main/web/](../main/web/) 是两端共用的页面源码。`index.html` 定义布局，`app.css` 与 `theme.css` 定义样式，`app.js` 负责通用控制，`landscapes.js` 和 `studio.js` 分别处理扩展场景与 TF 卡工作室。
- [server/run.py](../server/run.py) 启动 Waitress 和设备 TCP 服务。[app.py](../server/app.py) 提供登录、网页接口和命令队列，[ota.py](../server/ota.py) 管理固件上传和升级进度。
- 网页变更后需重新编译固件并更新服务器网页。新增静态资源时，检查组件的 `EMBED_FILES`、机内 HTTP 路由和 Flask 路由。变更场景编号或二进制指令时，同步检查固件、网页、后台及存量节目单的兼容性。

## 硬件映射

Waveshare ESP32-C6-LCD-1.3 的 LCD 与 TF 卡共用 SPI2 总线，各自使用独立片选。引脚编号来自 [display.c](../main/display.c)、[display.h](../main/display.h) 和 [studio.c](../main/studio.c)。

| 信号 | GPIO |
| --- | --- |
| SPI SCLK / MOSI / MISO | 7 / 6 / 5 |
| LCD CS / DC / RESET / 背光 | 14 / 15 / 21 / 22 |
| TF 卡 CS | 4 |
| BOOT 键，低电平按下 | 9 |

每帧先准备 120 × 120 的 RGB565 画面，绘制背景动画和主场景，再放大至 240 × 240 输出。LCD 时钟 12 MHz，TF 卡时钟上限 10 MHz，目标帧率 12 FPS。

## 数据存放

| 位置 | 内容 |
| --- | --- |
| 设备 NVS | 联网配置、已保存参数、屏幕偏移与自绘贴图 |
| 设备 `ota_0`、`ota_1`、`otadata` | 双应用分区和启动选择信息 |
| TF 卡 `PRISM/` | 作品、主题、节目单及绑定关系，子目录 `LIVE/` 保存在线鱼图缓存 |
| Windows 后台 `run.py` 所在目录 | 本地生成的 `prismfish-keys.json`，请勿提交或随包发布 |
