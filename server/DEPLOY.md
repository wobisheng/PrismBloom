# 棱镜万花 Windows 遥控后台

使用 Python 3.10 或更高版本。单个进程同时运行 Flask / Waitress 网页和设备 TCP 服务，一个实例管理一台开发板。仅使用热点遥控时可以跳过后台部署。

## 1. 启动

解压 Windows 发布包，在含有 `run.py` 的文件夹打开 PowerShell。若使用源码，请在仓库的 `server/` 目录运行。发布包从同级 `web/` 加载网页，源码默认从 `../main/web/` 加载。

```powershell
python --version
python -m venv .venv
.\.venv\Scripts\python.exe -m pip install -r requirements.txt
.\.venv\Scripts\python.exe run.py
```

首次启动自动创建 `prismfish-keys.json`。限制此文件和终端日志的访问权限，备份到私密位置，不要提交到 Git 或打包分发。需要重新查看两种口令时，在本机执行 `.\.venv\Scripts\python.exe run.py --show-keys`。

| 用途 | 默认地址或端口 | 使用的口令 |
| --- | --- | --- |
| 服务器本机浏览器 | [http://127.0.0.1:8080](http://127.0.0.1:8080) | Web login key |
| 开发板主动连接 | 服务器主机名或 IPv4 地址，TCP 8765 | Device key |

配置防火墙时只允许所需来源连接。网页默认仅监听本机，设备端口默认监听所有 IPv4 接口。设备协议使用 HMAC-SHA256 验证消息，数据以明文传输。建议使用可信网络或 VPN。

## 2. 配对

1. 连接开发板热点 `PrismFish-XXXX`，访问 [http://192.168.4.1](http://192.168.4.1)。
2. 打开 **联网与远程控制**，填写 2.4 GHz 路由器的 SSID 和密码。TCP 地址填写开发板能访问的 `主机名:8765` 或 `IPv4地址:8765`，省略协议和路径。粘贴 **Device key**，点击 **保存联网设置**。
3. 使用 **Web login key** 登录后台，确认设备在线。设备联网时热点仍可用于本地控制。

## 3. 可选的局域网访问

把下例中的 `192.168.1.20` 换为服务器实际的局域网 IP，浏览器打开与 `--web-origin` 完全相同的地址。若改动 `--device-port`，开发板也要同步修改。两个端口必须不同。

```powershell
.\.venv\Scripts\python.exe run.py --device-port 8765 --web-host 192.168.1.20 --web-port 8333 --web-origin http://192.168.1.20:8333
```

HTTP 会明文传输口令和会话。跨网访问可使用 VPN、远程桌面或已有 SSH 隧道。若使用 HTTPS 反向代理，保留原始 Host，设置 `--web-origin` 为浏览器实际使用的 HTTPS 源地址，网页仍可在本机端口监听。

## 4. 更新与检查

1. 确认没有升级任务，停止旧进程并备份服务目录。用新版完整替换 `app.py`、`ota.py`、`run.py`、`requirements.txt` 和 `web/`，保留原有 `prismfish-keys.json` 与 `.venv/`。
2. 重新安装依赖，沿用原参数启动。默认配置下，在另一窗口运行 `curl.exe -i http://127.0.0.1:8080/healthz`，应返回 HTTP 200、`X-PrismFish-OTA: chunked-v2` 和 `OK`。这只验证服务可访问，设备在线状态请在登录后检查。
3. 已具有兼容双 OTA 分区和签名校验配置的开发板可用 **远程固件升级**。选择与设备签名密钥匹配的 `neon_aquarium.bin`，点击 **上传并升级**，等待写入、重启和设备回报。首次建立分区布局需 USB 烧录。勿上传引导程序、分区表或整片合并镜像。

后台检查应用头、尺寸和签名标记，签名验证由开发板完成。上传和队列仅保存在进程内存中，升级过程中请保持供电及服务运行。进程意外重启后，先确认设备状态，再重新提交必要的任务。

| 现象 | 检查方法 |
| --- | --- |
| 403 Forbidden | 确认协议、主机名和端口与 `--web-origin` 一致，重新打开登录页。 |
| 上传提示 413 | 检查反向代理请求体限制。网页默认按 64 KiB 分块上传。 |
| 设备离线 | 检查 2.4 GHz 网络、TCP 地址、端口、设备密钥、路由及防火墙。 |
| 登录页样式异常 | 检查是否完整更新了含 `theme.css` 的 `web/` 目录，再强制刷新。 |

## 许可与分发

Windows 发布包中的项目原创代码和共享网页采用 MIT 许可证。重新打包时请保留 `LICENSE` 与 `NOTICE.md`。从源码运行时，这两个文件位于仓库根目录。Flask、Waitress 等依赖保留各自的许可。
