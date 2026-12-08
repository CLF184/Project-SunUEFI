# ESP 中的 AuxOS 载荷

早期选择器选择 `WINDOWS` 后，ProductCore 不再从合体 BOOT 的 APPv2 内嵌区读取 AuxOS，而是从产品 ESP 读取 `\EFI\AuxiliaryOS\auxos.bin`。

## 数据流

1. 构建时把 `vendor/auxos/AuxiliaryOS.img` 中的 gzip 内核、initrd 和自带 DTB 转成 `SUNUEFI-AUXv1` 紧凑载荷。AuxOS 镜像内容不变，只有内核使用 EDK2 的 `LzmaCompress` 重新压缩。
2. `./build.sh uefi` 把载荷写到 `build/product/auxos.bin`，并把整文件 SHA-256 编进固件。
3. `./build.sh esp` 或发布打包把它放到 ESP 的 `\EFI\AuxiliaryOS\auxos.bin`。
4. 早期菜单的 `WINDOWS` 目标只触发启动动作。ProductCore 完成 UFS 初始化并发布产品 FAT 子设备后，用文件源读取并校验该载荷，然后由 owner ledger 关闭 UFS、USB、输入和显示，最后把内核交接给 AuxOS。

## 与内嵌方案的区别

- 合体 BOOT 只保留选择器、BootShim、FD 和 APPv1（SimpleInit），不再携带 AuxOS 载荷。96 MiB BOOT 的剩余空间不再随 AuxOS 变化。
- AuxOS 可以用 ESP 上的文件单独更新，不需要重新打包 BOOT。
- `WINDOWS` 目标会先经过 UFS 初始化，因此交接前必须走完整的 owner 退休流程；提前交接授权只保留给不访问存储的路径。

## 构建与验证

```sh
./build.sh uefi        # 生成 artifacts/product/PianoUEFI-product.img 和 build/product/auxos.bin
./build.sh esp         # 生成包含 \EFI\AuxiliaryOS\auxos.bin 的 ESP 镜像
```

`tools/package_auxos_boot.py --compact` 生成同一格式，可用 `--json` 核对源镜像、内核、initrd 和 DTB 的 SHA-256。ESP 文件缺失或摘要不匹配时，`WINDOWS` 目标停在错误页，不会回退到其他载荷。
