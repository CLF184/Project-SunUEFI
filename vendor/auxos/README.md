# AuxOS 镜像

`AuxiliaryOS.img` 不再存放在仓库中。产品构建只生成空的 `AuxOsBootTemplate.efi`，不会预置带镜像的 `AuxOsBoot.efi`。

主要路径是在平板上打开引导助手的 **维护** 页，选择本地 AuxOS APK 或 Android boot v0 `auxos.img`，由同一设备端工具生成 ESP 上的 `\EFI\AuxiliaryOS\AuxOsBoot.efi`。APK 输入读取 `assets/builtin/kernel.zst` 并直接输出其中自带的 AArch64 UEFI 内核 PE；安装时从当前 Android 的 `/sys/firmware/fdt` 生成 ESP 根目录 `\dtb.dtb`，清除 Android 遗留的 `/chosen` initrd/bootargs 等属性，并写入包含当前槽位、序列号和面板参数的 `\cmdline.txt`，不把静态 DTB 打进模块。`img` 输入继续按原 boot v0 格式读取并封装，使用镜像内嵌的 DTB 和 cmdline。

生成工具保留在仓库中：

- 设备端：`android/native/piano-auxos-efi.c`，模块包含编译后的静态二进制和 `AuxOsBootTemplate.efi`。
- PC 端：`tools/build_auxos_efi.py`，需要先运行 `./build.sh uefi` 生成模板。

PC 端用法：

```sh
python3 tools/build_auxos_efi.py AuxOS-release.apk \
  -o AuxOsBoot.efi --template artifacts/product/AuxOsBootTemplate.efi
```
