# AuxOS 单 EFI 启动

早期选择器选择 `WINDOWS` 后，固件从 ESP 加载 `\EFI\AuxiliaryOS\AuxOsBoot.efi`。这个 EFI 同时包含加载器和 AuxOS 的未压缩内核、initrd、DTB；固件不再读取单独的 `auxos.bin`，也不再解析 AuxOS 的容器格式。

引导助手的启动页提供 Android、UEFI、Windows 三条路线。选择 Windows 并保存后，启动请求写入值 4，早期选择器默认选中 `WINDOWS`，倒计时结束直接进入 AuxOS。选择 UEFI 时仍按 Linux／启动菜单／固件设置的持久请求工作。切换 Windows 前，助手会检查 ESP 上是否存在 `\EFI\AuxiliaryOS\AuxOsBoot.efi`。

## 转换

镜像不随产品和仓库分发。用户在引导助手维护页选择本地 `auxos.img`，设备端 `android/native/piano-auxos-efi.c` 完成转换并写入 ESP；`tools/build_auxos_efi.py` 是同一转换的 PC 版本。设备端按存储页镜像选择相同的范围查找所选文件：本地共享存储根目录、最多 32 层、不跟随目录符号链接，同名同大小的文件必须唯一。

转换读取 Android boot v0 镜像：

1. 取出 gzip 内核、cpio initrd、appended DTB 和 cmdline；
2. 解压 gzip 内核，限制内核、initrd 和 DTB 的大小；
3. 生成 `SUNUEFI-AUXv1` 头，`Version=2` 表示未压缩，记录各段偏移、大小和 SHA-256；
4. 把载荷追加到 `AuxOsBootTemplate.efi` 的可加载 PE 节，更新节表和 `SizeOfImage`；
5. 输出单个 `AuxOsBoot.efi`。

生成 EFI 时，设备端和 PC 端都从 cmdline 中移除原有的自动重启设置及其原因，写入 `panic=0 reboot_timeout=0`。这会关闭 AuxOS 内核 panic 后和开机超时后的自动重启。已生成的 EFI 需要重新导入镜像或在 PC 上重新转换。

PC 端需要先用 `./build.sh uefi` 生成模板：

```sh
python3 tools/build_auxos_efi.py AuxiliaryOS.img \
  -o AuxOsBoot.efi --template artifacts/product/AuxOsBootTemplate.efi
```

产品构建只生成空的 `AuxOsBootTemplate.efi`；`./build.sh esp` 不预置带镜像的 `AuxOsBoot.efi`。

## 启动

1. 固件在 UFS 发布后找到产品 ESP，`LoadImage` 启动 `AuxOsBoot.efi`；
2. 应用扫描自身镜像，找到 `SUNUEFI-AUXv1` 头（Version=2），先比对内核、initrd、DTB 的 SHA-256；
3. 把内核复制到 `0xA8000000 + KernelOffset`，复制 initrd 和 DTB；
4. 用 BootShim 的 FDT 替换 `/memory/reg`、选择面板、修补 Gunyah，设置 initrd 和 bootargs。AuxOS 占位 DTB 必须由同一个 `/memory` 节点覆盖内核、DTB 和 initrd 三个区间；拆成多个 memory 节点会拒绝启动；
5. 调用 `PianoProductBeforeExitBootServices`，由 owner ledger 关闭 UFS、USB、输入和显示；
6. ExitBootServices 后跳入 AuxOS 内核。

应用缺失、载荷头无效或 SHA 不匹配时停在错误页，不会回退到其他镜像。
