# AuxOS 镜像

`AuxiliaryOS.img` 不再存放在仓库中。产品构建只生成空的 `AuxOsBootTemplate.efi`，不会预置带镜像的 `AuxOsBoot.efi`。

主要路径是在平板上打开引导助手的 **维护** 页，选择本地 `auxos.img`，由设备端工具转换成 ESP 上的 `\EFI\AuxiliaryOS\AuxOsBoot.efi`。

生成工具保留在仓库中：

- 设备端：`android/native/piano-auxos-efi.c`，模块包含编译后的静态二进制和 `AuxOsBootTemplate.efi`。
- PC 端：`tools/build_auxos_efi.py`，需要先运行 `./build.sh uefi` 生成模板。

PC 端用法：

```sh
python3 tools/build_auxos_efi.py AuxiliaryOS.img \
  -o AuxOsBoot.efi --template artifacts/product/AuxOsBootTemplate.efi
```
