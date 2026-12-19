# CZXT_ws63flash

[English](README_EN.md) | 简体中文

本仓库是 [ws63flash](https://github.com/goodspeed34/ws63flash) 的独立维护分支，面向 BearPi-Pico H3863（WS63）。我们重新逆向了 BurnTool 串口烧录流程，将烧录、固件包和镜像头工具合并为一个程序。

[版本历史](https://github.com/CQUT-OpenProject/CZXT_ws63flash/releases) · [协议说明](docs/protocol.md)

## 下载与发布

[GitHub Releases](https://github.com/CQUT-OpenProject/CZXT_ws63flash/releases) 提供 Linux amd64 和 arm64 静态程序、macOS arm64 程序、Windows amd64 可执行文件及 `SHA256SUMS`。在 Linux 上下载对应文件和清单后，可执行以下命令。

```sh
sha256sum --check --ignore-missing SHA256SUMS
chmod +x ws63flash-linux-amd64
./ws63flash-linux-amd64 help
```

发布时先更新 CMake 项目版本，再推送与版本一致的 `vX.Y.Z` 标签（例如 `v0.4.0`）。GitHub Actions 在四个平台构建和测试，核对可执行文件版本，全部通过后生成校验清单并发布 Release。

## 使用 CMake 构建

需要 CMake 3.16+ 和支持 C11 的编译器。Windows 使用 MSVC，Linux/macOS 使用系统 C 编译器：

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release -DBUILD_TESTING=ON
cmake --build build --config Release --parallel
ctest --test-dir build -C Release --output-on-failure
```

只安装一个可执行文件 `ws63flash`。Windows 使用静态运行库。可选的 Python 3 用于集成测试，运行工具无需 Python。

## CLI

运行 `ws63flash help` 查看全部命令，运行 `ws63flash help flash` 或 `ws63flash flash --help` 查看烧录参数、保护选项和离线预览示例。

```sh
ws63flash list --json
ws63flash probe COM3 --timeout 15 --retries 1
ws63flash probe COM3 --loader loader.bin -b921600 --late-baud
ws63flash info app.fwpkg --json
ws63flash extract app.fwpkg app.bin --out images
ws63flash extract app.fwpkg --out all-images
ws63flash build loader.bin app.bin@0x230000 --out app.fwpkg
ws63flash inject app.fwpkg extra.bin@0x300000 --out updated.fwpkg
ws63flash sign program.bin --out program.signed
ws63flash flash --dry-run app.fwpkg app.bin --layout board.conf --json
ws63flash flash COM3 app.fwpkg app.bin --layout board.conf
ws63flash write --dry-run loader.bin app.bin@0x230000 --protect 0x0:0x1000
```

- `probe` 默认只握手，之后可按 RST 恢复启动。仅对可信 loader 使用 `--loader`，它会在 RAM 执行该文件，完成后发送复位。工具不会发送擦写指令。握手默认每次 15 秒、重试 0 次，范围分别为 1–3600 秒和 0–10 次，写入失败不会自动重烧。
- `flash` 和 `probe` 默认使用 1,000,000 波特率，与 BurnTool_H3863 的 WS63 配置一致；串口适配器不稳定时可用 `-b115200` 降速。握手仍先以 115200 建立连接，再按协议切换到目标速率。
- `list` 显示可见串口和能读取到的 USB 信息。`info` 校验表 CRC 并计算各镜像 SHA-256。`extract` 只接受由英文字母、数字、点、下划线和连字符组成的普通文件名，不覆盖已有文件。
- `--json` 支持 list、info、probe 和烧录操作。使用退出码判断成功，标准错误保留诊断。烧录计数以镜像完成 ACK 为准，`verified` 固定为 false。
- `--dry-run` 省略串口，不连接设备。flash 省略镜像名会选中所有普通 Flash 镜像。实际擦写前请核对板型、备份和恢复条件。

## 分区保护

以下仅为格式示例，不能作为 H3863 的分区表。所有地址和长度均为十六进制字节数。使用实际 SDK 分区表填写容量和物理地址，分区 ID 不能直接作为地址。

```ini
# board.conf
size=0x400000
protect=0x0:0x1000
protect=0x3F8000:0x8000
```

每个 `--layout` 文件必须有一行 size，可重复写 protect，也可以追加多个 `--protect 起点:长度`。未提供布局时只检查 32 位地址边界、擦除对齐、重叠及显式保护区，无法自动识别物理容量。普通擦除起点要求 4 KiB 对齐。独立整片擦除命令为 `ws63flash erase PORT --allow-chip-erase`。包内整片擦除也要求同一授权，且只能出现在首个选中的 Flash 镜像。存在保护区时一律拒绝整片擦除。

## 安全性与准确性修正

- fwpkg 擦除大小使用镜像的 `burn_size`，按常规擦除规则向上对齐到 4 KiB；`0` 表示不擦除，`0xFFFFFFFF` 表示整片擦除。不再错误地按镜像长度 8 KiB 取整。
- 工具在传输 loaderBoot 前检查包内所有普通 Flash 镜像的写入范围和对齐后的擦除范围。除整片擦除标记外，拒绝含义未确认的 `0xF0FFFFFF` 至 `0xFFFFFFFE` 擦除值。
- `write` 没有 `burn_size` 元数据，因此按镜像长度向上对齐到 4 KiB。
- 所有 SEBOOT 帧都校验魔数、长度、类型反码和 CRC16/XMODEM；普通 bootloader 完成 ACK 只接受 `5A A5`，ROM 握手的 `5A 00` 不会用于擦除、写入或复位完成判断。
- 烧录只执行已经验证的写入计划；未知包条目的类型会拒绝烧录，`flash` 和 `write` 执行时不再重新筛选镜像。
- H3863 仅有 RST 键时，以 10 ms 间隔持续发送握手，以覆盖 ROM 启动窗口。
- 每次 `DOWNLOAD` 在擦除完成后等待 ACK，YMODEM 完成后再等待 bootloader 的镜像完成 ACK。
- YMODEM 在 NAK/超时时重传，写入失败或读取不足会报错，不会无限循环。
- 所有固件、签名和包文件均使用二进制模式；`inject` 使用显式小端编解码，而不是直接写入主机内存结构。
- fwpkg 解析和注入检查表 CRC、偏移/长度越界、地址回绕、重复镜像名和同文件覆盖风险。

## 重要限制

已完成 H3863 实板验证：在 Linux 环境下使用 CH340，以 1,000,000 波特率完成 ROM 握手、loaderBoot RAM 上传、应用分区 `[0x230000, 0x470000)` 的擦除/写入、镜像完成 ACK 和复位；复位后应用正常启动，原有用户区数据保持不变。旧版 921600 late-baud 路径也已有实板记录。整片擦除、整包恢复和 Windows 实机写入仍未验证；写入前必须确认板型匹配的已知正常固件，并保留原厂固件与恢复方式。

`ws63flash sign` 保留了上游反向实现的行为：生成 0x300 字节元数据头、代码长度、SHA-256 哈希和 16 字节对齐填充，但公钥区、证书区和厂商 ECC 签名区保持为零。它不是使用厂商私钥生成完整安全启动签名的工具。安全启动/量产镜像应使用官方签名体系。

## 致谢

感谢上游原作者及维护者 Gong Zhile <gongzl@stu.hebust.edu.cn>、改进 macOS 支持的 qi-xmu，以及为上游提供硬件赞助的 HiFoss Community。

## 许可

采用 GNU GPL 第 3 版或后续版本，详见 [LICENSE](LICENSE)。
