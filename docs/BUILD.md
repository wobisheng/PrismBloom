# 编译、烧录与验证

[项目首页](../README.md) · [硬件引脚](STRUCTURE.md) · [Windows 后台](../server/DEPLOY.md)

适用于 Waveshare ESP32-C6-LCD-1.3。以下命令在 ESP-IDF v5.5.6 的 PowerShell 终端中运行，工作目录为仓库根目录。示例串口 `COM5` 请替换为实际端口。

## 准备签名密钥

- **已有设备** 使用首次烧录时的原始私钥，放在 `signing/prismfish-ota.pem`，或在本地 `menuconfig` 指定其路径。私钥不在仓库、发布包或服务器中。
- **新建自己的签名体系** 仅在没有旧密钥的新工程中执行下列命令。离线备份生成的私钥。自行签名的镜像不能通过原发布版的 OTA 校验，切换签名体系需要重新进行 USB 初始化。

```powershell
New-Item -ItemType Directory -Force signing | Out-Null
if (Test-Path signing/prismfish-ota.pem) { throw "Signing key already exists" }
python -m espsecure generate_signing_key --version 2 signing/prismfish-ota.pem
```

## 构建

```powershell
idf.py --version
idf.py set-target esp32c6
idf.py menuconfig
idf.py build
idf.py merge-bin -o lingjing-wanhua-factory.bin
```

仅在初始化工程或切换目标时运行 `set-target`，它会重新生成本地配置。在 **棱镜万花 → Local Wi-Fi hotspot password** 设置私有热点密码，长度 8–63 字节。后续修改代码可直接运行 `idf.py build`。构建版本来自根目录 `CMakeLists.txt`，保留项目名 `neon_aquarium` 和版本前缀 `ota-`。

| 生成物 | 用途 |
| --- | --- |
| `build/neon_aquarium.bin` | 已签名应用，供网页 OTA 使用 |
| `build/lingjing-wanhua-factory.bin` | 合并引导程序、分区表、应用及 OTA 初始数据，供 USB 首次烧录 |

## 首次烧录

从源码构建后运行 `idf.py -p COM5 flash monitor`。仅有 Release 文件时，在下载目录中执行以下命令，将合并镜像从 `0x0` 写入。先确认型号和备份数据，完整镜像会覆盖原有分区和设置。

```powershell
python -m esptool --chip esp32c6 --port COM5 write_flash 0x0 lingjing-wanhua-esp32c6-v1.11.13-factory.bin
```

分区表见 [partitions.csv](../partitions.csv)。两个应用槽起始地址为 `0x10000` 和 `0x200000`，各 `0x1F0000` 字节。不要用合并镜像执行网页 OTA。

## 远程升级

1. 使用同一签名体系且已具备双 OTA 分区的设备。升级前备份作品，保持供电和远控连接。后台升级时保留 `prismfish-keys.json`。
2. 登录 Windows 遥控页，在 **远程固件升级** 选择 `lingjing-wanhua-esp32c6-v1.11.13-ota.bin`，或本地构建的 `build/neon_aquarium.bin`。
3. 上传后等待设备写入备用分区、重启并回报。新固件待验证时需要画面就绪和后台回应，180 秒内未确认会尝试回滚。不要在此期间关停后台。
4. 重新打开控制页，检查场景、联网和屏幕偏移。若网页仍显示旧内容，确认服务器端 `web/` 已更新并刷新浏览器缓存。

## 开发检查

在装有 Python 3.10+ 的独立虚拟环境中运行以下命令。没有构建产物时会跳过完整 OTA 上传测试。可用环境变量 `PRISMFISH_OTA` 指定要测试的应用镜像。

```powershell
python -m pip install -r server/requirements.txt
python -m unittest discover -s tests -v
python tools/package_server.py dist/lingjing-wanhua-windows.zip
```

打包脚本仅收录后台和网页清单中的文件，输出路径需尚未存在。格式工具为 clang-format 19、Prettier 3.6.2 和 Ruff（行宽 100）。CI 使用一次性测试密钥构建，不生成可给现有设备升级的正式版本。
