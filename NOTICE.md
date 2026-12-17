# 来源与第三方服务

本项目面向 [Waveshare ESP32-C6-LCD-1.3](https://docs.waveshare.net/ESP32-C6-LCD-1.3/)，基于 [ESP-IDF](https://github.com/espressif/esp-idf) 构建。项目早期参考了 [cyber-fish-tank](https://github.com/zhangxianmao/cyber-fish-tank)。源码包只收录本项目的 C 工程、网页、后台、测试和文档。仓库中的效果图来自本项目渲染预览。

固件使用 ESP-IDF 提供的组件，包括 lwIP、mbedTLS、cJSON、FatFs 和 ROM miniz 接口。后台依赖 Flask、Waitress 及其依赖项，各第三方组件适用各自的许可。公开分发前请核对所用版本及所需的版权声明。

启用实时鱼缸会请求 [Draw a Fish](https://drawafish.com/tank.html?capacity=50) 的公开数据，将原始鱼图 URL 提交给 [SCDN](https://img.scdn.io/) 并下载处理后的图片。服务可用性和内容由第三方决定。请遵守相关服务条款及原作者权利。仓库与发布包均不包含在线鱼图、用户上传的作品或 TF 卡缓存。

## 许可范围

- **项目原创部分**　固件源码、共享网页、Windows 后台、工具、测试和随附文档采用 MIT 许可证。完整英文条款见随附的 `LICENSE`。
- **第三方组件**　原有许可和版权声明继续适用。固件依赖声明收录于 Release 的 `THIRD_PARTY_NOTICES.txt`。自行更换依赖后，请同步核对相应声明。
- **在线内容和个人作品**　Draw a Fish 鱼图、用户上传的 PNG 和自绘动画不随项目获得 MIT 授权。分享包含这些内容的作品前，请确认相应使用权限。
