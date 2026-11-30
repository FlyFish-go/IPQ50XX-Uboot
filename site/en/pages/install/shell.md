---
title: In-system install (Telnet / SSH)
description: Install U-Boot from the system the router is running, without opening the case. Test build shellinstall-test.6 supports the Ruijie RG-MA3063, CMCC RAX3000Q(Y), MR3000D-CI, Hangxin HW3000B1, Xiaomi CR8806, TCL T30 Pro, Lingyan LYW-30M and CUCC VS010.
---

# In-system install (Telnet / SSH)

No need to open the case or use TTL: run our installer on the system the router is running. The installer checks the router, makes a backup, writes U-Boot and reads it back to check it. It stops if any check fails. For H3C models use the [BootBridge web install](/install/bootbridge).

**Requirement: you can already log in to the router as root over SSH or Telnet.** The stock system and third-party firmware such as OpenWrt both work, including units with a modified (big-partition) partition table. This site does not cover how to enable SSH or Telnet; use your model's community method. Only the RG-MA3063 method is [described below](#ma3063-stock-shell).

Current test build: [shellinstall-test.6](https://github.com/FlyFish-go/IPQ50XX-Uboot/releases/tag/shellinstall-test.6). In this build the U-Boot rescue page adds a "boot once" button on dual-system models other than the Xiaomi CR8806; see [switch systems](/use/firmware#switch-systems).

## Supported models { #models }

The installer recognises the model by the board ID in the CDT on flash and by the partition table, not by the label on the case.

| Model | CDT board ID | In-system install |
|---|---|---|
| [Ruijie RG-MA3063 hardware 1.00](/devices/ruijie-rg-ma3063) | `0x08040000` | Tested on our bench unit |
| [Ruijie RG-MA3063 V3](/devices/ruijie-rg-ma3063-v3) | `0x08040004` | Installed by a user on real hardware |
| [CMCC RAX3000Q / RAX3000QY](/devices/cmcc-rax3000q) | `0x08040000` | Installed by users on real hardware (incl. third-party firmware and big partitions) |
| [CMCC MR3000D-CI](/devices/cmcc-mr3000d-ci) | `0x08040802` | Simulated from this model's partition backup |
| [Hangxin HW3000B1](/devices/hw3000b1) | `0x08040002` | Same |
| [Xiaomi CR8806](/devices/xiaomi-cr8806) | `0x08040000` | Same |
| [TCL T30 Pro (1A, 1.5A)](/devices/tcl-t30-pro) | `0x08040000` | Same |
| [Lingyan LYW-30M](/devices/lyw-30m), and the same-board CUCC VS010 (MP03.3) | `0x08040002` | Same |
| CUCC VS010, China Telecom CMLYQ706X (MP02.1) | `0x08040000` | Same; this U-Boot has only run on one user's 706X, we have not verified it on real hardware |

**CUCC VS010 MAX is not supported.** Its board ID and partition table are the same as the LYW-30M's. On its stock system the installer recognises it and refuses; on third-party firmware it cannot tell it apart and treats it as an LYW-30M. Do not run the installer on a MAX.

## Install steps { #install }

1. Log in to the router as root over SSH or Telnet.
2. Open the [shellinstall-test.6 release page](https://github.com/FlyFish-go/IPQ50XX-Uboot/releases/tag/shellinstall-test.6), pick the file for your system, copy **the whole content**, paste it into the command line and press Enter:
   - Stock systems: `command.txt`. It is several dozen lines, but it is one command.
   - OpenWrt-style systems (no `base64` command): `command-openwrt.txt`. Each line is one download address; if the first fails, use the next.
3. The command first tries to download the package from GitHub and Gitee. If the router has no internet access, it asks you to open an upload page: download `ipqi-shellinstall-test.6.bin` from the release page to the computer and select it there. Use the address the command prints, usually `http://<router address>:8088/`.
4. On the install page: read the checks → create the backup and download it → write → reboot.

The backup holds this unit's calibration data and MACs. Keep it to yourself; do not upload it anywhere. Whether it works or not, please [tell us the result](https://github.com/FlyFish-go/IPQ50XX-Uboot/issues/new?template=board-report.yml).

## What the installer checks

Before writing, every item below must match. Otherwise the installer refuses to write:

1. Model: one of the three ways below recognises the model, **and** the board ID in the CDT on flash matches it:
   - Stock system: the board model in the device tree plus the stock firmware marker;
   - Third-party firmware: the board name in the device tree (`compatible`);
   - Neither: the partition table on flash exactly matches the model data.

   Some models have identical partition tables (MR3000D-CI and HW3000B1, LYW-30M and VS010); only the board ID tells them apart. If a unit looks like two models at once, the installer refuses instead of guessing.
2. The offsets and sizes of the U-Boot, BOOTCONFIG and ART partitions match the model data;
3. Secure boot is off (if a third-party system cannot read it, the installer goes on with what is known for this model; if it reads as on, it refuses);
4. The U-Boot partitions are writable, have no bad blocks and both copies read completely; both BOOTCONFIG copies agree on which U-Boot copy is in use;
5. The package contains U-Boot for this model.

Then it packs the boot-related partitions into a backup, which must be downloaded in the browser before writing is allowed. It writes the spare U-Boot copy first and the one in use second, and reads each back byte by byte. It writes only these two U-Boot copies; other partitions and the current system are left alone.

## Picking the model by hand (forced install) { #force }

When automatic recognition fails (most often third-party firmware with a modified partition table), the install page lists all models and you can pick one and force the install. You must type the chosen model's code on the page to confirm.

**A forced install is at your own risk. The author takes no responsibility whatsoever.**

After a manual pick the installer still checks:

- The board ID in the CDT on flash matches the chosen model;
- The boot area of the partition table on flash (SBL1 to TRAINING) matches the chosen model;
- Items 2 to 5 above, plus the backup, the write order and the read-back check, all unchanged.

It cannot tell apart different models with the same board ID, and their boot areas are the same too:

- `0x08040000`: RG-MA3063 hardware 1.00, RAX3000Q(Y), CR8806, T30 Pro, VS010 / 706X (MP02.1);
- `0x08040002`: HW3000B1, LYW-30M / VS010 (MP03.3), VS010 MAX.

Pick the wrong one among these and the installer will not stop you; the unit may not boot afterwards and only TTL or a programmer can recover it. Make sure of your model first.

This project's U-Boot is dual-system and works with big-partition layouts: on a RAX3000QY a user force-installed it on third-party firmware with big partitions, and it booted normally.

## RG-MA3063: enable stock SSH { #ma3063-stock-shell }

On our RG-MA3063 hardware 1.00 unit, the factory endpoint enabled SSH and Telnet in the stock system. Logging in as `admin` gave a Linux root shell. **Both close again after a reboot**, so open the address in step 2 again after every reboot.

### Enable and log in

1. Disconnect the WAN cable, connect the computer to a LAN port, and confirm that the stock web admin opens. The default address is `192.168.10.1`; use the current address if changed. This endpoint enables debug services with a public factory password. Use an isolated management network.
2. Open `http://192.168.10.1/__factory_verify_mode__` in a browser. Our unit returned:

   ```json
   {"result": "Pass"}
   ```

3. Connect from a terminal on the computer:

   ```sh
   ssh -o HostKeyAlgorithms=+ssh-rsa admin@192.168.10.1
   ```

   Verify and save the host key on the first connection. Enter the public factory password `wifi@cmcc`. The old Dropbear on our unit required the `ssh-rsa` host-key compatibility option above.
4. Run `id` after logging in. Our unit returned:

   ```text
   uid=0(root) gid=0(root)
   ```

   Although the login name is `admin`, the session has root privileges. You can then run read-only checks such as `cat /proc/mtd`. This section contains no install or partition-write commands.

### Test scope

- Recorded hardware: revision 1.00, AP-MP02.1, machid `0x8040000`. The system identifier read during this test was `wuhu-cmcc-main`; the kernel was `4.4.60`, built on 2022-01-13. The full stock firmware version was not rechecked during this test.
- Ports 22 and 23 refused connections before activation and opened after the endpoint returned success. Both SSH and Telnet accept the `admin` login, and root privileges were confirmed.
- After a power cycle, ports 22 and 23 refused connections again; opening the factory address again restored them.
- We did not test V3, V4, MA3064 or other firmware versions. A V3 user enabled SSH the same way and ran the shellinstall-test.1 install command: the install page opened normally and refused to write because test.1 did not support V3.

Method source: [Enabling SSH on the Ruijie RG-MA3063](https://blog.kokomi.me/posts/enable-ssh-for-rg-ma3063/). The results within the scope above were reproduced on the project maintainer's unit.

### Install { #ma3063-install }

First complete "Enable and log in" above, then follow the [install steps](#install). You can run `cat /proc/device-tree/model` to see the board: ending in `AP-MP02.1` is hardware 1.00, `AP-MP03.5-C1` is V3, `AP-MP03.5-C2` is V4 (not supported, the installer refuses it). The stock LuCI already uses port 8088, so the install page is usually at `http://192.168.10.1:8089/`; use the address the command prints. After the reboot SSH is closed and the stock system starts as usual.

### In-system install on the bench { #ma3063-bench }

On the same unit, both U-Boot copies were first restored to the stock version (2022-01-13) and a cold boot confirmed stock U-Boot was back. Then we followed the user steps: enable SSH, paste the install command, upload the package from the browser because the router had no internet access, run the checks, download the backup, write.

- All checks passed: model, partition table (20 partitions), secure boot off, U-Boot partitions writable, no bad blocks, both copies read completely, boot selection record;
- Both U-Boot copies in the backup matched the stock version; pressing install before downloading the backup was refused;
- Both U-Boot copies read back correctly after writing. 9 cold boots followed, each one started the stock system through this U-Boot, with LAN reachable after about 65 seconds;
- The stock LuCI already uses port 8088, so the install page moved to 8089 automatically; use the address the command prints;
- The stock command line accepts at most 1023 bytes per line, so the install command spans several lines but is still one paste.

Then the release package of the test build was run through in a browser: upgrading from an older development build to v0.2.0, writing and the reboot button on the page worked, followed by 9 normal cold boots.

Only this one unit has been verified. If a write fails, recovery needs a TTL serial console.

## Progress by model

{{shell_table}}

## How you can help

- Tell us the result after installing, success or failure: [send a report](https://github.com/FlyFish-go/IPQ50XX-Uboot/issues/new?template=board-report.yml);
- If the installer refused your router, paste the "model" line from the install page into [GitHub Issues](https://github.com/FlyFish-go/IPQ50XX-Uboot/issues);
- Please do not upload a whole-flash backup, the ART partition, the backup made by the install page, or stock firmware files.
