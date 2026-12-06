# PartyBox __TAG__

ESP32-S3 固件，内嵌版本 `__TAG__`（与 git tag 一致，可在串口日志里对照）。

## 资产

| 文件 | 用途 |
|------|------|
| `partybox-__TAG__.bin` | 应用镜像，**OTA 上传用这个** |
| `partybox-__TAG__-full.bin` | bootloader + 分区表 + 应用合并镜像，USB 一次性烧录用 |
| `SHA256SUMS.txt` | 两个镜像的校验和 |

## 校验

```bash
sha256sum -c SHA256SUMS.txt
```

## USB 烧录（首次烧录 / 救砖）

```bash
esptool.py --chip esp32s3 -p COM3 -b 460800 write_flash 0x0 partybox-__TAG__-full.bin
```

## OTA 更新（已经在跑的设备）

管理后台 `http://<设备IP>/admin` → 固件更新（OTA）→ 选择 `partybox-__TAG__.bin`。
镜像必须小于 6 MB（OTA 槽大小），当前固件远低于这个上限。

## 验证

串口日志应出现 `firmware __TAG__ on partition factory`；启动后按
[docs/BUILD.md](https://github.com/__REPO__/blob/__TAG__/docs/BUILD.md) 完成配网。

## 变更
