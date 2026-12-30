# AuxOS 镜像

`AuxiliaryOS.img` 不存放在仓库中，产品构建也不会读取或内嵌它。构建只生成空的 `AuxOsBootTemplate.efi`，BOOT 中不包含 AuxOS；Windows 路线需要在平板上手动安装 AuxOS。

主要路径是在引导助手的 **维护** 页选择本地 AuxOS APK 或 Android boot v0 `auxos.img`，由设备端工具生成 ESP 上的 `\EFI\AuxiliaryOS\AuxOsBoot.efi`。安装器不写 ESP 根目录的 `dtb.dtb` 或 `cmdline.txt`：

- APK 输入读取 `assets/asset-manifest.txt` 和 `assets/builtin/kernel.zst`，校验摘要并解压其中的 AArch64 UEFI 内核；安装时读取当前 Android 的 `/sys/firmware/fdt`，清除 `/chosen` 中 Android 遗留的 initrd、bootargs 和随机种子等属性，按 fastboot 等效的运行时参数集合生成 cmdline，再把内核、空 newc 归档、实时 DTB 和 cmdline 封装进 `SUNUEFI-AUXv1` 载荷并追加到 `AuxOsBootTemplate.efi`。
- `img` 输入按 Android boot v0 格式读取 gzip 内核、cpio initrd、appended DTB 和内嵌 cmdline，生成附加的运行时参数并封装成同样的单文件 `AuxOsBoot.efi`。允许内核自带 initramfs 的零长度外部 ramdisk。

生成工具保留在仓库中：

- 设备端：`android/native/piano-auxos-efi.c`，模块包含编译后的静态二进制和 `AuxOsBootTemplate.efi`。
- PC 端：`tools/build_auxos_efi.py`，需要先运行 `./build.sh uefi` 生成模板。

PC 端用法：

```sh
python3 tools/build_auxos_efi.py AuxOS-release.apk \
  -o AuxOsBoot.efi --template artifacts/product/AuxOsBootTemplate.efi
```
