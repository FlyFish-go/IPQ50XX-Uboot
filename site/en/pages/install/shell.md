---
title: In-system install (Telnet / SSH)
description: Install U-Boot from the stock system without opening the case. Test build shellinstall-test.2 supports the Ruijie RG-MA3063 hardware 1.00 and V3 (2FEM).
---

# In-system install (Telnet / SSH)

The in-system install test build [shellinstall-test.2](https://github.com/FlyFish-go/IPQ50XX-Uboot/releases/tag/shellinstall-test.2) is released and **supports the Ruijie RG-MA3063 hardware 1.00 and V3 (2FEM)**. Both use the same command; the installer detects which one it runs on. [Steps below](#ma3063-install). Hardware 1.00 was tested on our bench unit; V3 was only simulated on a full backup of a real unit, and U-Boot has not run on a real V3 yet, see the [V3 model page](/devices/ruijie-rg-ma3063-v3). Other models are not open yet; use the method on the model page: [BootBridge web install](/install/bootbridge) for H3C, [TTL serial install](/install/ttl) for other models.

## What it is

No need to open the case: enable Telnet or SSH in the stock system, get a root command line, and run our installer. The installer checks the router, makes a backup, writes U-Boot and reads it back to check it. It stops if any check fails.

This will be the main install method for ordinary users in the future. TTL is reserved for the first person to verify each model and for debricking when something goes wrong.

## Why it is not open yet

- Every model has a different way to get root: some stock systems include SSH, some need community tools, some need a flaw in the stock web page, and some have no public method at all;
- The stock kernel may mark the partition holding U-Boot as read-only. In that case you cannot write it from the system. We need to check this first;
- If a write from the system fails, you cannot recover without a serial console. So someone must first walk through the process with TTL on real hardware for each model and confirm that recovery works, before we open it to ordinary users.

## What the installer checks

Before writing, every item below must match. Otherwise the installer refuses to write:

1. Model: the board model in the device tree and the stock firmware marker both match the model data;
2. The partition table names, sizes and offsets match the model data;
3. Secure boot is off: `/sys/devices/system/qfprom/qfprom0/authenticate` must be `0`;
4. The partition holding U-Boot is readable and writable;
5. The package contains U-Boot for this model.

It also reads both U-Boot copies to confirm there are no bad blocks and that each reads completely, and uses BOOTCONFIG to tell which copy is in use.

Then it packs the boot-related partitions into a backup, which must be downloaded in the browser before writing is allowed. It writes the spare U-Boot copy first and the one in use second, and reads each back byte by byte.

## Progress by model

{{shell_table}}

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

### Install the test build { #ma3063-install }

First complete "Enable and log in" above. You can run `cat /proc/device-tree/model` to see the board: ending in `AP-MP02.1` is hardware 1.00, `AP-MP03.5-C1` is V3, `AP-MP03.5-C2` is V4 (not supported, the installer refuses it). Then:

1. Open the [shellinstall-test.2 release page](https://github.com/FlyFish-go/IPQ50XX-Uboot/releases/tag/shellinstall-test.2), copy **the whole content** of `command.txt`, paste it into SSH and press Enter. It is several dozen lines, but it is one command.
2. The command first tries to download the package from GitHub and Gitee. If the router has no internet access, it asks you to open an upload page: download `ipqi-shellinstall-test.2.bin` from the release page to the computer and select it there. Use the address the command prints, usually `http://192.168.10.1:8089/`.
3. On the install page: read the checks → create the backup and download it → write → reboot.

After the reboot SSH is closed and the stock system starts as usual. The backup holds this unit's calibration data and MACs; do not upload it anywhere.

**V3 users:** U-Boot has not run on a real V3 yet. If the unit does not boot after the write, only TTL or a programmer can recover it. Before the first install, save the backup and have someone with TTL ready; whether it works or not, please [tell us](https://github.com/FlyFish-go/IPQ50XX-Uboot/issues/new?template=board-report.yml).

### In-system install on the bench { #ma3063-bench }

On the same unit, both U-Boot copies were first restored to the stock version (2022-01-13) and a cold boot confirmed stock U-Boot was back. Then we followed the user steps: enable SSH, paste the install command, upload the package from the browser because the router had no internet access, run the checks, download the backup, write.

- All checks passed: model, partition table (20 partitions), secure boot off, U-Boot partitions writable, no bad blocks, both copies read completely, boot selection record;
- Both U-Boot copies in the backup matched the stock version; pressing install before downloading the backup was refused;
- Both U-Boot copies read back correctly after writing. 9 cold boots followed, each one started the stock system through this U-Boot, with LAN reachable after about 65 seconds;
- The stock LuCI already uses port 8088, so the install page moved to 8089 automatically; use the address the command prints;
- The stock command line accepts at most 1023 bytes per line, so the install command spans several lines but is still one paste.

Then the release package of the test build was run through in a browser: upgrading from an older development build to v0.2.0, writing and the reboot button on the page worked, followed by 9 normal cold boots.

Only this one unit has been verified. If a write fails, recovery needs a TTL serial console.

## How you can help

- Tell us how to get root: how to enable Telnet or SSH in the stock system on your model. Include a source link and post it in [GitHub Issues](https://github.com/FlyFish-go/IPQ50XX-Uboot/issues);
- Provide read-only information. Run `cat /proc/mtd` and `cat /sys/devices/system/qfprom/qfprom0/authenticate` on the stock command line, and paste the output into an Issue (without private information);
- Please do not upload a whole-flash backup, the ART partition, or stock firmware files.
