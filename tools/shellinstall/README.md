# 系统内安装（原型）

给没有可用官方升级包的机型用：在原厂系统的 root 命令行里粘贴一段命令，然后在浏览器里完成核对、备份、写入。测试版 `shellinstall-test.2` 开放锐捷 RG-MA3063 硬件 1.00（台架一台样机验收）和 V3（AP-MP03.5-C1，只在一台真机的整机备份上做过 qemu 模拟，U-Boot 还没上过 V3 实机）。一个安装包带多个机型的 U-Boot，安装程序按设备树型号和原厂标记挑对应的那份，所以各机型粘贴的是同一条命令。`profile.c` 里的 MR3000D-CI 还没上过真机，发布包里不带它的 U-Boot，安装程序会拒绝。

## 流程

1. 用户用该机型已有的方法拿到 root shell，粘贴网站给的一段命令：
   `echo '<base64>' | base64 -d | gunzip | sh`（约 3.7 KB，由 `mkpkg.py` 生成）。base64 每 76 个字符换一行，
   因为原厂 busybox 的命令行一行最多 1023 字节，超长的一行会被截断（MA3063 实测）。
2. 这段脚本（`stub/stub.sh.in`）先按顺序尝试从各个地址下载安装包（有 curl 用 `curl -k`，否则用 wget），
   用命令里写死的 SHA-256 核对。下载不到时，用原厂自带的 uhttpd 在 8088 端口开一个上传页，
   用户上传从 GitHub Releases 下载的安装包，同样核对 SHA-256 和大小。
3. 核对通过后启动安装包（静态 ARM 程序 `ipqi`，附带各机型的 U-Boot），接管同一个端口：
   - 核对：机型（设备树 + 原厂固件标记）、分区表、安全启动、U-Boot 分区可写、无坏块、能完整读出、BOOTCONFIG；
   - 备份：启动相关分区打成 ZIP，必须在浏览器里完整下载后才允许写入；
   - 写入：先写备用的那份 APPSBL，再写正在用的那份，每块写完读回，最后整分区读回核对。

只写 APPSBL 两份，其余分区和原厂系统都不动。程序只在 `/tmp/ipqi` 里运行。

OpenWrt 一类的第三方固件默认的 busybox 没有 `base64`，上面那条命令跑不了。这类系统用 `command-openwrt.txt` 里的一行：
用系统自带的 `wget`（uclient-fetch）下载和安装包放在一起发布的 `stub.sh`，用 `sha256sum` 核对后运行，后面的流程一样。
每个下载地址一行，第一行不通时换下一行。

OpenWrt 的 arm64 版本（例如我们的 H3C-Magic-NSS）内核不带 32 位支持，直接运行 32 位的 `ipqi` 会报 `Exec format error`。
所以安装包里还放了一份静态 aarch64 的 `ipqi`（包内条目 `bin/aarch64`，按 4 KiB 对齐）。stub 写出的启动脚本 `run`
在 `uname -m` 为 `aarch64` 时用 `dd` 取出这一份、核对 SHA-256 后运行，并用环境变量 `IPQI_PKG` 告诉它从原安装包读取 U-Boot；
其他情况照旧运行 32 位程序。下载、上传、核对和写入的流程都不变，安装包仍然只有一个文件、一个 SHA-256。

## 构建

```bash
make ARM_CC=arm-openwrt-linux-muslgnueabi-gcc A64_CC=aarch64-openwrt-linux-musl-gcc
python3 mkpkg.py --bin out/arm/ipqi --bin64 out/aarch64/ipqi --version <版本> \
  --entry uboot/ruijie-rg-ma3063.mbn=<u-boot.mbn> --entry uboot/ruijie-rg-ma3063-v3.mbn=<u-boot.mbn> \
  --url <下载地址> --out out/pkg
```

`--entry` 的路径要和 `profile.c` 里该机型的 `.payload` 一致。

## 测试（qemu，不碰设备）

`tests/qemu-sim.sh` 把原厂 rootfs 复制一份当作 chroot（用户命名空间，不需要 root），stub、uhttpd 和上传 CGI
都在里面跑，用的是原厂 busybox 的 `/bin/sh`。模拟 NAND 用一台真机的分区备份拼成。覆盖：

- 上传：篡改的包、大小不对的包被拒，正确的包上传后安装程序接管端口；
- 下载：有 curl 的机型用 curl，没有 curl 的机型用 busybox wget（`ROOTFS_WGET` 给一个没有 curl 的原厂 rootfs），
  第一个地址不通时换下一个；下载到的包校验不对时不启动，改开上传页；
- 下载出错：HTTPS 握手失败、跳转到连不上的 HTTPS、跳转死循环、连上后服务器不回数据、文件只传了一半，
  curl 和 busybox wget 各测一遍，每种都必须在 60 秒内落到上传页；跨主机 302 跳转能正常下载；
  前面全失败时仍会用上最后一个能用的地址；curl 报 TLS 错误时改用 busybox wget；
- 核对、备份、写入、重复写入、退出，以及各项拒绝的情况；
- 写入顺序：每次擦除都记在模拟 NAND 的 `write.log` 里，断言先整份写完备用的 APPSBL 再写正在用的那份
  （两种启动选择都测）；用 `fail.txt` 让某一份写失败，断言备用那份失败时正在用的那份没被擦过，
  正在用的那份失败后重试只写这一份。

输入都是私有文件，用环境变量给出：`ROOTFS`、`ROOTFS_WGET`（可选）、`DUMP`、`UBOOT`、`MODEL`、`ARM_CC`、`A64_CC`。
`ROOTFS64`（可选）给一个 64 位 OpenWrt 的 rootfs 时多跑第 7 节：在它的 busybox、uhttpd、uclient-fetch 下上传、下载、安装，
确认运行的是包里的 aarch64 程序，包里这一份被改过时拒绝运行。
不设下面这些时按 MR3000D-CI 跑；测别的机型时给出：`ENTRY`（包里的路径）、`MARKER_FILE` / `MARKER_TEXT`（原厂标记）、
`LAYOUT`（整张分区表，每行 `名字 偏移 大小`，十六进制，按机器当时的分区名，互为备份的两份可以是对调的名字）、
`EXTRA_ENTRY`（再放一个别的机型的 U-Boot，确认本机拿到的是自己那份）、`BAD_MODELS`（每行一个必须被拒绝的设备树型号）。
没有原厂标记的机型（HW3000B1、TCL T30 Pro）把 `MARKER_FILE` 设成空，此时必须给 `TP_COMPAT`；`TP_MODEL` 是第 6 节里第三方固件报的型号
（默认 `CMCC RAX3000Q`）。第 8 节用到的可选变量：`SECOND_COMPAT`（另一个板号相同的机型的 compatible，8c）、
`DENY_INFO`（被 `.deny_file` 排除的那款机型的 `/etc/device_info`，8f）。

第 8 节每次都跑，测 0:CDT 里的板号和手动选择：

- 8a CDT 板号（最后一字节）被改掉，原厂标记、设备树 compatible、闪存分区表三种识别方式都拒绝（先各跑一遍未改的对照）；
- 8b 两份 CDT 都能读但板号不同时拒绝；CDT_1 被擦掉、或和 CDT 相同时照常通过；
- 8c 设备树 compatible 同时列出两个板号相同的机型：拒绝（“同时像”）；
- 8d 分区表被换成“前 15 项 + 一个大 rootfs”、没有标记也没有 compatible：认不出；不带确认或确认写错时 `/api/force/<id>` 被拒、`forced` 仍为 false；
  确认正确后全部检查通过，下载备份、安装，NAND 只有两份 APPSBL 变成新 U-Boot（先写备用那份），其余字节不变；`/api/auto` 回到未识别；
- 8e 手动选一个板号不同的机型被拒（CDT）；选对但 SBL1 到 TRAINING 中某一项被改掉也被拒（启动区），拒绝后改选正确的仍可用；
- 8f `.deny_file` 命中（VS010 MAX 的 `/etc/device_info`）时在原厂系统上拒绝；同一台机器换成第三方固件后认得出——这是已知的限制，
  第三方固件上分不出 MAX 和 LYW-30M（分区表和板号都一样）。
需要 binfmt_misc 的 qemu-arm（第 7 节还要 qemu-aarch64）带 F 标志（chroot 里才能用）。

## 任何固件都能装的机型（RAX3000Q(Y)）

大多数 RAX3000Q(Y) 跑的是第三方固件和第三方 U-Boot，原厂标记和设备树型号都靠不住，所以这个机型（`profile.c` 里 `.any_firmware = 1`）
满足下面任意一条就算认出来：原厂系统（设备树 `AP-MP02.1` 加 `/version` 标记）、当前系统设备树的 `compatible` 里有 `cmcc,rax3000q`、
或者闪存里 MIBIB 的分区表和机型资料的 19 项完全一致（RAX 独有 TZPARAM/TZBAK）。认出来以后：分区只按偏移和大小找，不看名字，
只要求 APPSBL 两份、BOOTCONFIG 两份和 ART；读不到安全启动状态时按样机（未开启）继续，读到已开启仍然拒绝；
坏块、读出、BOOTCONFIG 一致、先写备用那份、读回核对这些写入保护照旧。`tests/qemu-sim.sh` 设 `TP_COMPAT=cmcc,rax3000q` 时多跑第 6 节。

## 加一个机型

在 `src/profile.c` 里加一项：设备树 model、原厂固件标记、完整分区表（来自 TTL 实机调查）、备份分区、启动槽方式。只有已经用 TTL 实机验证、确认能救回来的机型才可以加。
