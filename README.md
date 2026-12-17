<h1 align="center">PrismBloom · 棱镜万花</h1>

<p align="center">
  <i>A miniature pixel world blooming through a prism.</i>
  <br>
  一方棱镜，万千世界。
</p>

<p align="center">
  <img src="https://img.shields.io/badge/ESP32-C6-E7352C?style=flat-square&logo=espressif">
  <img src="https://img.shields.io/badge/ESP--IDF-5.5.6-blue?style=flat-square">
  <img src="https://img.shields.io/badge/Scenes-14-8B5CF6?style=flat-square">
  <img src="https://img.shields.io/badge/OTA-Supported-22C55E?style=flat-square">
  <img src="https://img.shields.io/badge/License-MIT-orange?style=flat-square">
</p>

<p align="center">
  <img src="docs/images/prism-sunset-birds.png" width="32%" alt="落日飞鸟">
  <img src="docs/images/prism-aquarium.png" width="32%" alt="赛博鱼缸">
  <img src="docs/images/prism-city.png" width="32%" alt="落日城市">
  <br>
  <img src="docs/images/prism-windmills.png" width="32%" alt="月夜风车">
  <img src="docs/images/prism-autumn.png" width="32%" alt="秋叶庭院">
  <img src="docs/images/prism-fireworks.png" width="32%" alt="绚丽烟花">
</p>

<p align="center">
  <sub>设备实拍效果</sub>
</p>

#### 本项目为Vibe Coding辅助开发，在此大力感谢GPT6.2 Sol的支持

PrismBloom uses a small screen and a prism to make pixel art appear to float above your desk. Watch fish swim through waving plants, follow a train into the night, or light up the sky with fireworks. Use your phone to explore 14 scenes and draw your own pixel animations.

棱镜万花是一款基于微雪 ESP32-C6-LCD-1.3 的桌面像素动画装置。透过分光棱镜，可以看鱼群穿过水草、列车驶入夜色，或在城市上空点亮烟花。用手机连上设备热点，就能切换 14 个场景、绘制贴图和制作逐帧动画。

[**MIT License**](LICENSE) · **ESP-IDF v5.5.6** · **240 × 240 LCD** · **14 个场景** · **离线网页** · **Windows 远控** · **签名 OTA**

[功能与玩法](docs/FEATURES.md) · [项目结构与引脚](docs/STRUCTURE.md) · [编译与烧录](docs/BUILD.md) · [后台部署](server/DEPLOY.md) · [版本记录](CHANGELOG.md)

![天空、草原风车和落日城市的雨天像素效果](docs/images/rain.png)

*项目渲染示意图。未绘制区域输出纯黑，适合分光棱镜。实际反射效果与屏幕背光、棱镜角度和外壳有关。*

## 选择使用方式

| 目标 | 准备 | 入口 |
| --- | --- | --- |
| 首次点亮新板 | USB 数据线，匹配的 4 MB 分区方案 | [烧录完整镜像](docs/BUILD.md#首次烧录) |
| 给已配对设备升级 | 相同签名体系和双 OTA 分区 | [上传应用固件](docs/BUILD.md#远程升级) |
| 使用本地遥控 | 已运行固件的开发板和手机 | 连接设备热点，访问 [192.168.4.1](http://192.168.4.1/) |
| 保存动画、播放节目单 | FAT32 TF 卡 | [TF 卡工作室](docs/FEATURES.md#tf-卡工作室) |
| 在电脑上跨网络控制 | Python 3.10+，设备能访问的服务器 | [Windows 后台](server/DEPLOY.md) |

## 第一次连接

1. 连接 `PrismFish-XXXX`，发布版初始热点密码为 `prismfish`。手机若提示无法上网，选择保持连接。
2. 打开 [机内网页](http://192.168.4.1/)。在 **棱镜校准** 中显示方向标记，检查倒置、左右镜像和上下偏移。默认上移 26 像素，调好后点击 **保存偏移**。
3. 在 **场景遥控** 里选择鱼缸，点按投喂，或在 **自绘贴图** 中导入 PNG。点击 **保存设置** 记住场景参数。
4. 需要远控时再配置 **联网与远程控制**。设备可同时开启热点并接入 2.4 GHz 路由器。新设备的服务器地址默认为空。

## 玩法概览

- **12 个内置场景** 可离线运行。从鱼缸到极光雪山、海岸灯塔和环星航行，各有互动控件。六个场景支持约一分钟的昼夜循环。
- **实时鱼缸** 由开发板联网获取公开鱼图，在 TF 卡缓存，每 15 分钟刷新，可分别调整同步和展示数量。使用前请阅读[第三方服务说明](NOTICE.md)。
- **自定义** 允许绘制或导入最多 60 帧的整屏动画，支持独立播放、背景叠加、主题和定时节目单。
- **双端网页** 共用 [main/web](main/web/) 的 HTML、CSS 和 JavaScript。机内页配置网络，远控页提供登录和固件上传。

<details>
<summary>查看机内网页和 Windows 遥控页</summary>

下图使用模拟设备数据，展示同一场景的两种控制方式。示例中的偏移值已手动调整。

| 机内网页 | Windows 遥控页 |
| --- | --- |
| ![本地配网与实时鱼缸](docs/images/hotspot.png) | ![远控与固件升级](docs/images/remote.png) |

</details>

## 3D打印外壳

见目录Outer.stl，选择螺丝为M2内六角螺丝（紫铜最好），长度6mm。
<p align="left">
  <img src="docs/images/screw.png" width="30%" alt="底部为四颗M6*6内六角螺丝">
</p>

## 开发与发布

仓库根目录可直接用 ESP-IDF 打开。先按[构建指南](docs/BUILD.md)准备自己的签名密钥。每次更新网页都应重新编译固件并打包后台。GitHub 仓库保留源码和文档，编译好的镜像和独立后台放到 Releases。

发布版热点使用公开默认密码，连接者可控制设备。私人部署请在构建时修改密码，并阅读[安全说明](SECURITY.md)与[来源及授权说明](NOTICE.md)。

## 参与开发

提交改动前请阅读[贡献指南](CONTRIBUTING.md)。反馈显示问题时，请附上板型、固件版本、场景和复现步骤。涉及密钥或联网配置的问题请参考[安全说明](SECURITY.md)。

## 许可证

棱镜万花 原创代码和文档采用 [MIT License](LICENSE)，允许修改、商用和再分发。分发副本或实质性部分时，请保留版权声明和许可声明。第三方组件、在线鱼图与用户作品的授权范围见 [NOTICE.md](NOTICE.md)。
