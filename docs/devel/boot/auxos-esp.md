# AuxOS 单 EFI 启动

早期选择器选择 `WINDOWS` 后，固件从 ESP 加载 `\EFI\AuxiliaryOS\AuxOsBoot.efi`。这个 EFI 同时包含加载器和 AuxOS 的未压缩内核、initrd、DTB；固件不再读取单独的 `auxos.bin`，也不再解析 AuxOS 的容器格式。

## 转换

`tools/build_auxos_efi.py` 读取 `vendor/auxos/AuxiliaryOS.img`（Android boot v0）：

1. 取出 gzip 内核、cpio initrd、appended DTB 和 cmdline；
2. 解压 gzip 内核；
3. 生成 `SUNUEFI-AUXv1` 头，`Version=2` 表示未压缩，记录各段偏移、大小和 SHA-256；
4. 把载荷追加到 `AuxOsBootTemplate.efi` 的可加载 PE 节，更新节表和 `SizeOfImage`；
5. 输出单个 `AuxOsBoot.efi`（约 41 MB）。

PC 端需要先用 `./build.sh uefi` 生成模板：

```sh
python3 tools/build_auxos_efi.py vendor/auxos/AuxiliaryOS.img \
  -o AuxOsBoot.efi --template artifacts/product/AuxOsBootTemplate.efi
```

`./build.sh esp` 会自动执行同样的转换并把 `AuxOsBoot.efi` 放进 ESP 的 `\EFI\AuxiliaryOS\`。

## 启动

1. 固件在 UFS 发布后找到产品 ESP，`LoadImage` 启动 `AuxOsBoot.efi`；
2. 应用扫描自身镜像，找到 `SUNUEFI-AUXv1` 头（Version=2），先比对内核、initrd、DTB 的 SHA-256；
3. 把内核复制到 `0xA8000000 + KernelOffset`，复制 initrd 和 DTB；
4. 用 BootShim 的 FDT 替换 `/memory/reg`、选择面板、修补 Gunyah，设置 initrd 和 bootargs；
5. 调用 `PianoProductBeforeExitBootServices`，由 owner ledger 关闭 UFS、USB、输入和显示；
6. ExitBootServices 后跳入 AuxOS 内核。

应用缺失、载荷头无效或 SHA 不匹配时停在错误页，不会回退到其他镜像。
