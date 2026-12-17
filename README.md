# CZXT_ws63flash

[English](README_EN.md) | 简体中文

本仓库是 [ws63flash](https://github.com/goodspeed34/ws63flash) 的独立维护分支，面向 BearPi-Pico H3863（WS63）。我们重新逆向了 BurnTool 串口烧录流程，保留了上游命令行接口。

[版本历史](CHANGELOG.md) · [协议说明](docs/protocol.md)

## 使用 CMake 构建

需要 CMake 3.16+ 和支持 C11 的编译器。Windows 使用 MSVC，Linux/macOS 使用系统 C 编译器：

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release -DBUILD_TESTING=ON
cmake --build build --config Release --parallel
ctest --test-dir build -C Release --output-on-failure
```

Windows 发布构建使用 `/MT` 静态链接 C 运行库，产物不依赖 MSYS2、Qt、`libburn.dll` 或 MSVC 可再发行运行库：

- `ws63flash.exe`
- `ws63fwpkg.exe`
- `ws63sign.exe`

如需安装到本地目录，可执行 `cmake --install build --config Release --prefix ./install`。

## 使用方法

刷写 fwpkg：

```sh
ws63flash --flash COM3 path/to/fwpkg
ws63flash --flash /dev/ttyUSB0 /path/to/fwpkg
```

使用 921600 波特率：

```sh
ws63flash -b921600 --flash COM3 path/to/fwpkg
```

选择性刷写某个镜像（loaderBoot 会自动包含）：

```sh
ws63flash --flash COM3 path/to/fwpkg ws63-liteos-app-sign.bin
```

直接写入指定地址，或擦除整片 Flash：

```sh
ws63flash --write COM3 root_loaderboot_sign.bin ws63-liteos-app-sign.bin@0x230000
ws63flash --erase COM3
```

可用选项：`-b`/`--baud`、`--late-baud`、`-v`/`--verbose`、`--help`、`--version`。Windows 下 `COM3` 会自动转换为 `\\.\COM3`。

固件包工具：

```sh
ws63fwpkg --build LOADERBOOT [BIN@ADDR...] --out out.fwpkg
ws63fwpkg --inject in.fwpkg BIN@ADDR --out out.fwpkg
```

## 安全性与准确性修正

- fwpkg 擦除大小使用镜像的 `burn_size`，按常规擦除规则向上对齐到 4 KiB；`0` 表示不擦除，`0xFFFFFFFF` 表示整片擦除。不再错误地按镜像长度 8 KiB 取整。
- 工具在传输 loaderBoot 前检查包内所有普通 Flash 镜像的写入范围和对齐后的擦除范围。除整片擦除标记外，拒绝含义未确认的 `0xF0FFFFFF` 至 `0xFFFFFFFE` 擦除值。
- `--write` 没有 `burn_size` 元数据，因此按镜像长度向上对齐到 4 KiB。
- 所有 SEBOOT 帧都校验魔数、长度、类型反码和 CRC16/XMODEM；ACK 校验结果并处理超时。
- H3863 仅有 RST 键时，以 10 ms 间隔持续发送握手，以覆盖 ROM 启动窗口。
- 每次 `DOWNLOAD` 在擦除完成后等待 ACK，YMODEM 完成后再等待 bootloader 的镜像完成 ACK。
- YMODEM 在 NAK/超时时重传，写入失败或读取不足会报错，不会无限循环。
- 所有固件、签名和包文件均使用二进制模式；`--inject` 使用显式小端编解码，而不是直接写入主机内存结构。
- fwpkg 解析和注入检查表 CRC、偏移/长度越界、地址回绕、重复镜像名和同文件覆盖风险。

## 重要限制

已完成 H3863 实板的非破坏性验证（CH340、`COM3`、仅 RST 键）：握手、loaderBoot RAM 上传、YMODEM、921600 late-baud 两阶段切换和复位均已通过。实际 Flash 擦除/写入尚未验证；写入前必须确认板型匹配的已知正常固件，并保留原厂固件与恢复方式。

`ws63sign` 保留了上游反向实现的行为：生成 0x300 字节元数据头、代码长度、SHA-256 哈希和 16 字节对齐填充，但公钥区、证书区和厂商 ECC 签名区保持为零。它不是使用厂商私钥生成完整安全启动签名的工具；`--write-program` 依赖该行为。安全启动/量产镜像应使用官方签名体系。

## 致谢

感谢上游原作者及维护者 Gong Zhile <gongzl@stu.hebust.edu.cn>、改进 macOS 支持的 qi-xmu，以及为上游提供硬件赞助的 HiFoss Community。

## 许可

采用 GNU GPL 第 3 版或后续版本，详见 [LICENSE](LICENSE)。
